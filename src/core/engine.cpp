#include "engine.h"
#include "card_additions.h"
#include "compute/legacy_prepare.h"
#include "compute/sha256.h"
#include "compute/sleeve_readiness.h"
#include "compute/legacy_geometry_validation.h"
#include "legacy_prepare_adapter.h"
#include "native_plan_adapter.h"
#include "postprocessor.h"
#include "profile_plan_adapter.h"
#include "raw_profile_job.h"
#include "sleeve_input_adapter.h"
#include "tolerances.h"
#include "tooling.h"
#include "turning_profile.h"
#include "verifier.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace pf
{
namespace
{
// Keep dormant values in the editable project for re-enabling a pass. Only
// settings used by the current route belong in the heading shared by both NCs.
QJsonObject releaseParameters(const Project& project)
{
    auto values = project.parameters.json();
    // The title block is validated, saved and printed, but never posted to either NC.
    for (const auto& field : schema()["cardFields"].toArray())
        values.remove(field.toObject()["key"].toString());
    values.remove("cardOverrides");
    values.remove("cardAdditions");
    values.remove("surfaceNames");
    if (!values.contains("turning"))
        return values;

    auto profile = values.value("turning").toObject();
    profile.remove("leftFaceName");
    profile.remove("rightFaceName");
    QSet<QString> assignedTools;
    auto cuts = profile.value("cuts").toArray();
    bool finishing = false;
    for (qsizetype i = 0; i < cuts.size(); ++i)
    {
        auto cut = cuts.at(i).toObject();
        if (cut.value("finishPass").toBool())
            finishing = true;
        else
        {
            cut.remove("finishFeed");
            cut.remove("finishTool");
        }
        assignedTools.insert(cut.value("tool").toString());
        if (cut.contains("finishTool"))
            assignedTools.insert(cut.value("finishTool").toString());
        if (cut.value("fixedRpm").toInt())
            cut.remove("speed");
        cuts.replace(i, cut);
    }
    if (!finishing)
        values.remove("finishAllowance");
    profile.insert("cuts", cuts);
    if (project.calculations.drillDepth <= 0)
        profile.remove("drilling");
    else
    {
        auto drill = profile.value("drilling").toObject();
        assignedTools.insert(drill.value("tool").toString());
        if (drill.value("rpm").toInt())
            drill.remove("speed");
        profile.insert("drilling", drill);
    }
    // Keep labels and spare tools in the editable project. Only tools assigned
    // to enabled passes contribute their geometry, station and offset to the ID.
    for (const auto& key : QStringList{"outer", "inner", "tools"})
    {
        QJsonArray rows;
        for (const auto& value : profile.value(key).toArray())
        {
            auto row = value.toObject();
            if (key == "tools" && !assignedTools.contains(row.value("id").toString()))
                continue;
            row.remove("name");
            rows.append(row);
        }
        profile.insert(key, rows);
    }
    values.insert("turning", profile);
    return values;
}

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
        checked.moves.append(desktopParsedMove(move));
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
static QVector<Error> legacyPreparationErrors(const Parameters& p, const compute::LegacyPreparation& ready)
{
    QVector<Error> errors;
    auto error = [&](const QString& key, const QString& message) { errors.append({key, message}); };
    const auto fieldName = [](compute::LegacyNumericKey key) {
        const auto name = compute::legacyNumericRules()[static_cast<std::size_t>(key)].key;
        return QString::fromLatin1(name.data(), static_cast<qsizetype>(name.size()));
    };
    const auto report = [&](const compute::LegacyIssue& item)
    {
        if (const auto* numeric = std::get_if<compute::LegacyNumericIssue>(&item))
        {
            using R = compute::NumericFieldProblem;
            const auto& f = field(fieldName(numeric->key));
            if (ready.rejectedAtRawNumericGate)
                error(f.key, f.label + ": размер вне диапазона.");
            else if (numeric->reason == R::NonFinite)
                error(f.key, f.label + ": требуется конечное число.");
            else if (numeric->reason == R::OutsideRange)
                error(f.key, f.label + ": диапазон " + localized(f.minimum) + "…" + localized(f.maximum)
                                 + " " + f.unit + ".");
            else if (numeric->reason == R::TooManyDecimals)
                error(f.key, f.label + ": слишком много знаков после запятой.");
        }
        else if (const auto* toolIssue = std::get_if<compute::LegacyToolIssue>(&item))
            errors.append(legacyToolIssue(p, *toolIssue));
        else if (const auto* dimension = std::get_if<compute::LegacyDimensionIssue>(&item))
        {
            using R = compute::SleeveDimensionProblem;
            const auto key = fieldName(dimension->key);
            switch (dimension->reason)
            {
            case R::ReversedLimits:
                error(key, "Верхнее отклонение должно быть не меньше нижнего.");
                break;
            case R::NonPositiveMinimum:
                error(key, "Нижняя граница размера должна быть положительной.");
                break;
            case R::NoReachableTarget:
                error(key, "В интервал допуска не попадает цель с точностью 0,001 мм.");
                break;
            }
        }
        else if (const auto* geometry = std::get_if<compute::SleeveGeometryIssue>(&item))
            error(sleeveGeometryKey(geometry->field), sleeveGeometryMessage(geometry->reason));
        else if (const auto* issue = std::get_if<compute::SleeveManufacturingIssue>(&item))
        {
            using R = compute::SleeveManufacturingReason;
            const auto& c = ready.stock.value();
            switch (issue->reason)
            {
            case R::InsufficientOutsideAllowance:
                error("stockDiameter", "Недостаточно наружного припуска на обработку буртика.");
                break;
            case R::InsufficientBoreAllowance:
            {
                QString message = "Недостаточно припуска на растачивание отверстия.";
                if (issue->obstructingOpening)
                    message = "Оправка " + boringTool(p).name + " требует исходное отверстие от " +
                              localized(issue->obstructingOpening->first) +
                              " мм с учётом отвода. Для этой детали нужно отверстие не больше " +
                              localized(issue->obstructingOpening->second) + " мм. Выберите меньшую оправку.";
                error("stockBore", message);
                break;
            }
            case R::OutsideStepTooSmall:
                error("bodyDiameter", "Перепад наружных диаметров слишком мал.");
                break;
            case R::InsideStepTooSmall:
                error("counterboreDiameter", "Перепад внутренних диаметров слишком мал.");
                break;
            case R::FinishAllowanceExceedsDepth:
                error("finishAllowance", "Чистовой припуск превышает глубину прохода.");
                break;
            case R::ToolCannotEnterRawOpening:
            case R::ToolCannotEnterAfterClearance:
            {
                const auto tool = boringTool(p);
                error(issue->reason == R::ToolCannotEnterRawOpening ? "stockBore" : "clearanceX",
                      "Для " + tool.name + " с радиальным отводом " + localized(p.n("clearanceX")) +
                          " мм исходное отверстие должно быть не меньше " +
                          localized(tool.minBore + 2 * p.n("clearanceX")) + " мм.");
                break;
            }
            case R::InsufficientBoringReach:
                error("length",
                      "В этом маршруте отверстие растачивается целиком в первом установе. Второй установ обрабатывает задний торец. "
                      "При текущем вылете допустимая глубина с задним припуском — " +
                          localized(p.n("boringOverhang") - 5) + " мм, сейчас " + localized(c.cutLength) +
                          " мм. Двустороннее растачивание этим маршрутом не предусмотрено.");
                break;
            case R::FirstGripTooShort:
                error("blankLength", "Длина заготовки должна быть не меньше " + localized(c.stockOverhang + 25) +
                                         " мм: после вылета нужен участок зажима не менее 25 мм.");
                break;
            case R::ChuckClearanceTooSmall:
                error("blankOverhang", "Вылет должен быть не меньше " +
                                           localized(c.cutLength + c.cutoffWidth + p.n("frontFacingAllowance") + 10) +
                                           " мм: нужно место для детали, припусков, отрезки и зазора до кулачков 10 мм.");
                break;
            }
        }
        else if (const auto* fault = std::get_if<compute::LegacyPreparationIssue>(&item))
        {
            using R = compute::LegacyPreparationFault;
            switch (fault->reason)
            {
            case R::UnknownController:
                error("controller", "Неизвестный профиль ЧПУ.");
                break;
            case R::InvalidSimulationBlank:
                error("simulationBlank", "Настройка заготовки для моделирования должна быть включена или выключена.");
                break;
            case R::Tolerance:
                error("tolerances", QString::fromStdString(fault->detail));
                break;
            case R::NonIntegralRpm:
                error("rpmMax", "Ограничение оборотов задаётся целым числом.");
                break;
            case R::FinishFeedAboveRough:
                error("feedFinish", "Чистовая подача превышает черновую.");
                break;
            case R::PassBudget:
                error("depthOutside", "Слишком много проходов: более 400.");
                break;
            case R::Calculation:
                error("nc", QString::fromStdString(fault->detail));
                break;
            }
        }
    };
    for (const auto& issue : ready.issues)
        report(issue);
    for (const auto& issue : ready.independentIssues)
        report(issue);
    for (const auto& item : {std::pair{"partName", 45}, std::pair{"material", 35}})
        if (!validText(p.json().value(item.first), item.second, true))
            error(item.first, "Введите короткое наименование без переносов строки.");
    for (const auto& item : schema()["cardFields"].toArray())
    {
        const auto f = item.toObject();
        if (!validText(p.json().value(f["key"].toString()), f["maximum"].toInt(), false))
            error(f["key"].toString(), "Реквизит слишком длинный или содержит недопустимые символы.");
    }
    return errors;
}

QVector<Error> validate(const Parameters& input)
{
    if (hasProfile(input))
        return validateProfile(input);
    return legacyPreparationErrors(input, compute::prepareLegacy(makeRawLegacyInput(input)));
}
Generation generate(const Parameters& input)
{
    Generation result;
    QVector<Plan> plans;
    const bool profiled = hasProfile(input);
    std::optional<compute::LegacyPreparation> legacy;
    std::optional<ProfileJob> profile;
    if (profiled)
    {
        profile = prepareProfileJob(input);
        if (profile)
        {
            result.errors = profile->errors;
            if (result.errors.isEmpty() && profile->prepared.ok())
                for (const auto& plan : profile->prepared.plans)
                    plans.append(desktopPlan(plan));
        }
        else
            result.errors = validateProfile(input, &plans);
    }
    else
    {
        legacy = compute::prepareLegacy(makeRawLegacyInput(input));
        result.errors = legacyPreparationErrors(input, *legacy);
    }
    if (const auto error = checkCardAdditions(input.json().value("cardAdditions")); !error.isEmpty())
        result.errors.append({"cardAdditions", error});
    if (!result.errors.isEmpty())
        return result;
    Project project;
    if (legacy)
    {
        if (!legacy->ok())
        {
            result.errors.append(Error{"turning", "Не удалось подготовить расчёт втулки."});
            return result;
        }
        project.parameters = materializeLegacyParameters(input, *legacy);
        project.calculations = desktopSleeveStock(legacy->stock.value());
    }
    else if (profile)
    {
        if (!profile->prepared.ok())
        {
            result.errors.append(Error{"turning", "Не удалось подготовить обработку профиля."});
            return result;
        }
        project.parameters = *profile->parameters;
        project.calculations = profile->stock;
    }
    else
    {
        project.parameters = resolveStock(input);
        project.calculations = calculate(project.parameters);
    }
    const auto canonical = QByteArray(Version) + "|" +
                           QJsonDocument(releaseParameters(project)).toJson(QJsonDocument::Compact);
    const auto digest = compute::sha256({canonical.constData(), static_cast<std::size_t>(canonical.size())});
    project.id = "V-" + QString::fromStdString(compute::sha256Hex(digest).substr(0, 16));
    const auto heading = (QStringLiteral("PARAMFORGE ") + QString::fromUtf8(Version) +
                          QStringLiteral(" - ") + project.id).toStdString();
    if (legacy)
    {
        const auto checked = compute::generatePrepared({*legacy->controller, heading, std::move(*legacy->recipe)});
        if (!checked.ok())
        {
            for (const auto& problem : checked.errors)
                result.errors.append({"nc", QString::fromStdString(problem)});
            return result;
        }
        project.ncRevision = QString::fromStdString(checked.release->revision);
        project.calculations.totalCutMinutes = checked.release->cutMinutes;
        for (const auto& operation : checked.release->operations)
        {
            auto program = restorePostedProgram(desktopPlan(operation.planned), operation.posted);
            program.verification = desktopVerification(operation.verification);
            project.programs.append(std::move(program));
        }
        updateOperations(project);
        result.project = std::move(project);
        return result;
    }
    // Persisted identity and desktop diagnostics are still compatibility
    // concerns here; wire generation and independent release are one native
    // transaction for every preflighted plan.
    if (plans.size() == 2 && std::ranges::all_of(plans, [&](const Plan& plan) {
            return preparedVerificationBlocker(project.parameters, project.calculations, plan).isEmpty();
        }))
    {
        compute::PreparedGenerationInput request;
        request.controller = project.parameters.s("controller") == "sinumerik840dsl" ?
                             compute::Controller::Sinumerik840Dsl : compute::Controller::AxiomaControl;
        request.legacyHeading = heading;
        try
        {
            std::vector<compute::PlannedSetup> preparedPlans;
            if (profile)
            {
                request.turning = std::move(*profile->prepared.recipe);
                preparedPlans = std::move(profile->prepared.plans);
            }
            else
            {
                request.turning = makeProfileReleaseInput(project.parameters, project.calculations);
                preparedPlans.reserve(static_cast<std::size_t>(plans.size()));
                for (const auto& plan : plans)
                    preparedPlans.push_back(nativePreparedPlan(plan));
            }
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
                    (a.mode != "G0" &&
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
