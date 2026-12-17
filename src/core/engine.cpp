#include "engine.h"
#include "card_additions.h"
#include "compute/generation.h"
#include "compute/sha256.h"
#include "compute/sleeve_readiness.h"
#include "compute/legacy_geometry_validation.h"
#include "planning.h"
#include "postprocessor.h"
#include "profile_plan_adapter.h"
#include "sleeve_input_adapter.h"
#include "tolerances.h"
#include "tooling.h"
#include "turning_profile.h"
#include "verifier.h"
#include <QJsonDocument>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace pf
{
namespace
{
QString sleeveGeometryKey(compute::SleeveGeometryField field)
{
    using Field = compute::SleeveGeometryField;
    switch (field)
    {
    case Field::Length: return QStringLiteral("length");
    case Field::BoreDiameter: return QStringLiteral("boreDiameter");
    case Field::CounterboreDiameter: return QStringLiteral("counterboreDiameter");
    case Field::CounterboreDepth: return QStringLiteral("counterboreDepth");
    case Field::BodyDiameter: return QStringLiteral("bodyDiameter");
    case Field::FlangeWidth: return QStringLiteral("flangeWidth");
    }
    throw std::logic_error("Unknown sleeve geometry field");
}

QString sleeveGeometryMessage(compute::SleeveGeometryReason reason)
{
    using Reason = compute::SleeveGeometryReason;
    switch (reason)
    {
    case Reason::FlangeNotShorterThanPart:
        return QStringLiteral("Требуется b < L.");
    case Reason::CounterboreNotShallowerThanPart:
        return QStringLiteral("Требуется h < L.");
    case Reason::BodyNotSmallerThanFlange:
        return QStringLiteral("Требуется Db < D.");
    case Reason::BoreNotSmallerThanCounterbore:
        return QStringLiteral("Требуется d < d2.");
    case Reason::BoreNotSmallerThanBody:
        return QStringLiteral("Требуется d < Db.");
    case Reason::CounterboreNotSmallerThanFlange:
        return QStringLiteral("Требуется d2 < D.");
    case Reason::CounterboreNotSmallerThanBodyPastFlange:
        return QStringLiteral("При h ≥ b требуется d2 < Db.");
    case Reason::TolerancedFlangeNotShorterThanPart:
        return QStringLiteral("Ширина буртика по допускам должна быть меньше длины.");
    case Reason::TolerancedCounterboreNotShallowerThanPart:
        return QStringLiteral("Глубина расточки по допускам должна быть меньше длины.");
    case Reason::TolerancedBodyNotSmallerThanFlange:
        return QStringLiteral("Тело по допускам должно быть меньше буртика.");
    case Reason::TolerancedBoreNotSmallerThanCounterbore:
        return QStringLiteral("Расточка по допускам должна быть шире отверстия.");
    case Reason::BodyWallBelowMinimum:
        return QStringLiteral("Стенка тела по допускам должна быть не менее 3 мм.");
    case Reason::FlangeWallBelowMinimum:
        return QStringLiteral("Стенка буртика по допускам должна быть не менее 3 мм.");
    case Reason::BodyCounterboreWallBelowMinimum:
        return QStringLiteral("Стенка тела в зоне расточки должна быть не менее 3 мм.");
    case Reason::OutsideShoulderLacksFlat:
        return QStringLiteral("Недостаточно плоской части наружного уступа при R≤0,5.");
    case Reason::InsideShoulderLacksFlat:
        return QStringLiteral("Недостаточно плоской части внутреннего уступа при R≤0,5.");
    case Reason::SecondSetupTailTooShort:
        return QStringLiteral("Для второго установа нужны пояс зажима 25 мм и свободный участок 5 мм.");
    case Reason::BodyStraightTooShort:
        return QStringLiteral("После галтели должна оставаться прямая часть тела.");
    case Reason::FlangeWidthTooSmallForFillet:
        return QStringLiteral("Ширина буртика недостаточна для галтели R≤0,5.");
    case Reason::CounterboreTooShallowForFillet:
        return QStringLiteral("Глубина расточки недостаточна для галтели R≤0,5.");
    }
    throw std::logic_error("Unknown sleeve geometry reason");
}
Verification desktopVerification(const compute::NcVerification& native)
{
    Verification checked;
    checked.ok = native.ok;
    checked.errors.reserve(static_cast<qsizetype>(native.errors.size()));
    checked.moves.reserve(static_cast<qsizetype>(native.moves.size()));
    for (const auto& problem : native.errors)
        checked.errors.append(QString::fromStdString(problem));
    for (const auto& move : native.moves)
        checked.moves.append({move.x, move.z, move.mode == compute::MotionMode::Rapid ? "G0" : "G1",
                              move.line, move.physicalLine, move.tool, move.feed, move.rpm});
    checked.cutMinutes = native.cutMinutes;
    return checked;
}
} // namespace

static Calculations desktopSleeveStock(const compute::SleeveStock& c)
{
    return {.stockLength = c.stockLength,
            .cutLength = c.cutLength,
            .clearOut = c.clearOut,
            .clearIn = c.clearIn,
            .boreEntryDiameter = c.boreEntryDiameter,
            .targetBoreDiameter = c.targetBoreDiameter,
            .targetCounterboreDiameter = c.targetCounterboreDiameter,
            .targetFlangeDiameter = c.targetFlangeDiameter,
            .targetLength = c.targetLength,
            .targetCounterboreDepth = c.targetCounterboreDepth,
            .cutoffWidth = c.cutoffWidth,
            .partingFrontZ = c.partingFrontZ,
            .partingBackZ = c.partingBackZ,
            .jawsFrontZ = c.jawsFrontZ,
            .rawStockLength = c.rawStockLength,
            .stockOverhang = c.stockOverhang,
            .gripLength = c.gripLength,
            .chuckClearance = c.chuckClearance,
            .secondClampStart = c.secondClampStart,
            .secondClampEnd = c.secondClampEnd,
            .softJawPocketDiameter = c.softJawPocketDiameter,
            .softJawPocketDepth = c.softJawPocketDepth,
            .targetBodyDiameter = c.targetBodyDiameter,
            .targetFlangeWidth = c.targetFlangeWidth};
}

Calculations calculate(const Parameters& p)
{
    if (hasProfile(p))
        return profileCalculations(p, profileOf(p));
    return desktopSleeveStock(compute::calculateSleeveStock(sleeve_detail::stockInput(p)));
}
static bool validText(const QJsonValue& value, int maximum, bool required)
{
    if (!value.isString())
        return false;
    const auto text = value.toString();
    if (text.size() > maximum || (required && text.trimmed().isEmpty()))
        return false;
    for (qsizetype i = 0; i < text.size(); ++i)
    {
        const auto ch = text[i];
        if (ch.isHighSurrogate())
        {
            if (++i >= text.size() || !text[i].isLowSurrogate())
                return false;
        }
        else if (ch.isLowSurrogate() || ch.category() == QChar::Other_Control || ch == QChar(0x2028) ||
                 ch == QChar(0x2029) || ch == QChar(0xfffe) || ch == QChar(0xffff))
            return false;
    }
    return true;
}
QVector<Error> validate(const Parameters& input)
{
    if (hasProfile(input))
        return validateProfile(input);
    QVector<Error> errors;
    QVector<Error> independent;
    auto error = [&](const QString& key, const QString& message) { errors.append({key, message}); };
    for (const auto& key : {"bodyDiameter", "flangeWidth", "blankLength", "blankOverhang"})
    {
        const auto& f = field(key);
        const auto value = input.n(key);
        if (!std::isfinite(value) || value < f.minimum || value > f.maximum)
            error(key, f.label + ": размер вне диапазона.");
    }
    if (input.s("controller") != "axioma" && input.s("controller") != "sinumerik840dsl")
        independent.append(Error{"controller", "Неизвестный профиль ЧПУ."});
    if (!input.json().value("simulationBlank").isBool())
        independent.append(
            Error{"simulationBlank", "Настройка заготовки для моделирования должна быть включена или выключена."});
    auto p = input;
    const auto toolErrors = validateToolSetup(p);
    independent += toolErrors;
    for (const auto& item : {std::pair{"partName", 45}, std::pair{"material", 35}})
        if (!validText(p.json().value(item.first), item.second, true))
            independent.append(Error{item.first, "Введите короткое наименование без переносов строки."});
    for (const auto& item : schema()["cardFields"].toArray())
    {
        const auto f = item.toObject();
        if (!validText(p.json().value(f["key"].toString()), f["maximum"].toInt(), false))
            independent.append({f["key"].toString(), "Реквизит слишком длинный или содержит недопустимые символы."});
    }
    if (!errors.isEmpty())
        return errors + independent;
    try
    {
        p = toolErrors.isEmpty() ? resolveStock(p) : resolveTolerances(p);
    }
    catch (const std::exception& e)
    {
        error("tolerances", QString::fromUtf8(e.what()));
        return errors + independent;
    }
    for (const auto& f : fields())
    {
        using Reason = compute::NumericFieldProblem;
        const int precision = f.key.endsWith("Deviation") ? 4 : 3;
        switch (compute::checkNumericField(p.n(f.key), f.minimum, f.maximum, precision))
        {
        case Reason::None: break;
        case Reason::NonFinite:
            error(f.key, f.label + ": требуется конечное число.");
            break;
        case Reason::OutsideRange:
            error(f.key,
                  f.label + ": диапазон " + localized(f.minimum) + "…" + localized(f.maximum) + " " + f.unit + ".");
            break;
        case Reason::TooManyDecimals:
            error(f.key, f.label + ": слишком много знаков после запятой.");
            break;
        }
    }
    if (!errors.isEmpty())
        return errors + independent;
    for (const auto& d : dimensions())
    {
        using Reason = compute::SleeveDimensionProblem;
        for (const auto issue : compute::sleeveDimensionProblems({p.n(d.nominal), p.n(d.lower), p.n(d.upper)}))
            switch (issue)
            {
            case Reason::ReversedLimits:
                error(d.upper, "Верхнее отклонение должно быть не меньше нижнего.");
                break;
            case Reason::NonPositiveMinimum:
                error(d.lower, "Нижняя граница размера должна быть положительной.");
                break;
            case Reason::NoReachableTarget:
                error(d.upper, "В интервал допуска не попадает цель с точностью 0,001 мм.");
                break;
            }
    }
    if (!errors.isEmpty())
        return errors + independent;
    const auto geometry = sleeve_detail::geometryInput(p);
    const auto reportGeometry = [&](const std::vector<compute::SleeveGeometryIssue>& issues)
    {
        for (const auto& issue : issues)
            error(sleeveGeometryKey(issue.field), sleeveGeometryMessage(issue.reason));
    };
    reportGeometry(compute::sleeveNominalGeometryIssues(geometry));
    if (!errors.isEmpty())
        return errors + independent;
    const auto stock = sleeve_detail::stockInput(p);
    const auto native = compute::calculateSleeveStock(stock);
    const auto c = desktopSleeveStock(native);
    if (p.n("rpmMax") != std::floor(p.n("rpmMax")))
        error("rpmMax", "Ограничение оборотов задаётся целым числом.");
    reportGeometry(compute::sleeveToleranceGeometryIssues(geometry));
    const auto selectedTool = toolErrors.isEmpty() ? std::optional(boringTool(p)) : std::nullopt;
    const auto issues = compute::sleeveManufacturingProblems(stock, native,
        {p.n("finishAllowance"), p.n("depthOutside"), p.n("depthInside"), p.n("boringOverhang")},
        selectedTool ? std::optional(compute::SleeveBoringLimits{selectedTool->minBore}) : std::nullopt);
    for (const auto& issue : issues)
    {
        using Reason = compute::SleeveManufacturingReason;
        switch (issue.reason)
        {
        case Reason::InsufficientOutsideAllowance:
            error("stockDiameter", "Недостаточно наружного припуска на обработку буртика.");
            break;
        case Reason::InsufficientBoreAllowance:
        {
            QString message = "Недостаточно припуска на растачивание отверстия.";
            if (issue.obstructingOpening && selectedTool)
                message = "Оправка " + selectedTool->name + " требует исходное отверстие от " +
                          localized(issue.obstructingOpening->first) +
                          " мм с учётом отвода. Для этой детали нужно отверстие не больше " +
                          localized(issue.obstructingOpening->second) + " мм. Выберите меньшую оправку.";
            error("stockBore", message);
            break;
        }
        case Reason::OutsideStepTooSmall:
            error("bodyDiameter", "Перепад наружных диаметров слишком мал.");
            break;
        case Reason::InsideStepTooSmall:
            error("counterboreDiameter", "Перепад внутренних диаметров слишком мал.");
            break;
        case Reason::FinishAllowanceExceedsDepth:
            error("finishAllowance", "Чистовой припуск превышает глубину прохода.");
            break;
        case Reason::ToolCannotEnterRawOpening:
        case Reason::ToolCannotEnterAfterClearance:
            error(issue.reason == Reason::ToolCannotEnterRawOpening ? "stockBore" : "clearanceX",
                  "Для " + selectedTool->name + " с радиальным отводом " + localized(p.n("clearanceX")) +
                      " мм исходное отверстие должно быть не меньше " +
                      localized(selectedTool->minBore + 2 * p.n("clearanceX")) + " мм.");
            break;
        case Reason::InsufficientBoringReach:
            error("length",
                  "В этом маршруте отверстие растачивается целиком в первом установе. Второй установ обрабатывает задний торец. "
                  "При текущем вылете допустимая глубина с задним припуском — " +
                      localized(p.n("boringOverhang") - 5) + " мм, сейчас " + localized(c.cutLength) +
                      " мм. Двустороннее растачивание этим маршрутом не предусмотрено.");
            break;
        case Reason::FirstGripTooShort:
            error("blankLength", "Длина заготовки должна быть не меньше " + localized(c.stockOverhang + 25) +
                                     " мм: после вылета нужен участок зажима не менее 25 мм.");
            break;
        case Reason::ChuckClearanceTooSmall:
            error("blankOverhang", "Вылет должен быть не меньше " +
                                       localized(c.cutLength + c.cutoffWidth + p.n("frontFacingAllowance") + 10) +
                                       " мм: нужно место для детали, припусков, отрезки и зазора до кулачков 10 мм.");
            break;
        }
    }
    reportGeometry(compute::sleeveFinishingGeometryIssues(geometry, c.secondClampEnd));
    if (p.n("feedFinish") > p.n("feedRough"))
        error("feedFinish", "Чистовая подача превышает черновую.");
    if (sleevePassCount(p, c) > 400)
        error("depthOutside", "Слишком много проходов: более 400.");
    return errors + independent;
}
Generation generate(const Parameters& input)
{
    Generation result;
    QVector<Plan> plans;
    result.errors = hasProfile(input) ? validateProfile(input, &plans) : validate(input);
    if (const auto error = checkCardAdditions(input.json().value("cardAdditions")); !error.isEmpty())
        result.errors.append({"cardAdditions", error});
    if (!result.errors.isEmpty())
        return result;
    Project project;
    project.parameters = resolveStock(input);
    project.calculations = calculate(project.parameters);
    auto activeParameters = project.parameters.json();
    activeParameters.remove("cardOverrides");
    activeParameters.remove("cardAdditions");
    activeParameters.remove("surfaceNames");
    auto profile = activeParameters.value("turning").toObject();
    if (activeParameters.contains("turning"))
    {
        profile.remove("leftFaceName");
        profile.remove("rightFaceName");
        activeParameters.insert("turning", profile);
    }
    const auto canonical = QByteArray(Version) + "|" +
                           QJsonDocument(activeParameters).toJson(QJsonDocument::Compact);
    const auto digest = compute::sha256({canonical.constData(), static_cast<std::size_t>(canonical.size())});
    project.id = "V-" + QString::fromStdString(compute::sha256Hex(digest).substr(0, 16));
    if (!hasProfile(input))
        plans = {firstSetup(project.parameters, project.calculations), secondSetup(project.parameters, project.calculations)};
    // Persisted identity and desktop diagnostics are still compatibility
    // concerns here; wire generation and independent release are one native
    // transaction for every preflighted plan.
    if (plans.size() == 2 && std::ranges::all_of(plans, [&](const Plan& plan) {
            return preparedVerificationBlocker(project.parameters, project.calculations, plan).isEmpty();
        }))
    {
        const bool profiled = hasProfile(input);
        compute::PreparedGenerationInput request;
        request.controller = project.parameters.s("controller") == "sinumerik840dsl" ?
                             compute::Controller::Sinumerik840Dsl : compute::Controller::AxiomaControl;
        request.legacyHeading = (QStringLiteral("PARAMFORGE ") + QString::fromUtf8(Version) +
                                 QStringLiteral(" - ") + project.id).toStdString();
        try
        {
            if (profiled)
                request.turning = makeProfileReleaseInput(project.parameters, project.calculations);
            else
                request.turning = makeLegacyReleaseInput(project.parameters, project.calculations,
                                                         plans.front().setup, plans.back().setup);
            std::vector<compute::PlannedSetup> preparedPlans;
            preparedPlans.reserve(static_cast<std::size_t>(plans.size()));
            for (const auto& plan : plans)
                preparedPlans.push_back(nativePreparedPlan(plan));
            auto completed = compute::completePrepared(request, std::move(preparedPlans));
            if (!completed.ok())
            {
                for (const auto& problem : completed.errors)
                    result.errors.append({"nc", QString::fromStdString(problem)});
                return result;
            }
            project.ncRevision = QString::fromStdString(completed.release->revision);
            project.calculations.totalCutMinutes = completed.release->cutMinutes;
            for (qsizetype i = 0; i < plans.size(); ++i)
            {
                const auto& operation = completed.release->operations[static_cast<std::size_t>(i)];
                auto program = restorePostedProgram(plans[i], operation.posted);
                program.verification = desktopVerification(operation.verification);
                project.programs.append(std::move(program));
            }
        }
        catch (const std::invalid_argument& error)
        {
            result.errors.append({"nc", QString::fromUtf8(error.what())});
            return result;
        }
        updateOperations(project);
        result.project = std::move(project);
        return result;
    }
    // Preserve the complete old diagnostics for malformed/special records that
    // fail the Qt compatibility preflight. A native failure never falls back.
    try
    {
        postprocess(plans, project);
    }
    catch (const std::invalid_argument& error)
    {
        result.errors.append({"nc", QString::fromUtf8(error.what())});
        return result;
    }
    for (qsizetype i = 0; i < project.programs.size(); ++i)
    {
        auto& program = project.programs[i];
        program.verification = verifyGenerated(program.text, project.parameters, plans[i]);
        for (const auto& message : program.verification.errors)
            result.errors.append({"nc", program.setupId + ": " + message});
        if (program.moves.size() != program.verification.moves.size())
            result.errors.append(Error{"nc", "Разбор УП восстановил другое число движений."});
        else
            for (qsizetype moveIndex = 0; moveIndex < program.moves.size(); ++moveIndex)
            {
                const auto& a = program.moves[moveIndex];
                const auto& b = program.verification.moves[moveIndex];
                if (std::abs(a.x - b.x) > 1e-9 || std::abs(a.z - b.z) > 1e-9 || a.mode != b.mode || a.line != b.line ||
                    (a.mode == "G1" &&
                     (!b.feed || !b.rpm || std::abs(*a.feed - *b.feed) > 1e-9 || std::abs(a.rpm - *b.rpm) > 1e-9)))
                {
                    result.errors.append(Error{"nc", "Движения расчётного плана и сформированной УП различаются."});
                    break;
                }
            }
        double plannedTime = 0;
        for (const auto& t : program.transitions)
            plannedTime += t.cutMinutes;
        if (std::abs(plannedTime - program.verification.cutMinutes) > 1e-9)
            result.errors.append(Error{"nc", "Время G1 плана и УП различается."});
        project.calculations.totalCutMinutes += program.verification.cutMinutes;
    }
    if (!result.errors.isEmpty())
        return result;
    updateOperations(project);
    result.project = std::move(project);
    return result;
}
} // namespace pf
