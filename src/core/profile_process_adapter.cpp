#include "profile_process_adapter.h"
#include "card_additions.h"
#include "profile_plan_adapter.h"
#include "turning_profile.h"
#include <algorithm>
#include <stdexcept>

namespace pf
{
namespace
{
QString parameterField(compute::ProfileProcessParameter parameter)
{
    using Field = compute::ProfileProcessParameter;
    switch (parameter)
    {
    case Field::StockDiameter: return "stockDiameter";
    case Field::BlankLength: return "blankLength";
    case Field::BlankOverhang: return "blankOverhang";
    case Field::TrimAllowance: return "trimAllowance";
    case Field::FrontFacingAllowance: return "frontFacingAllowance";
    case Field::CutoffWidth: return "cutoffWidth";
    case Field::ClearanceX: return "clearanceX";
    case Field::ClearanceZ: return "clearanceZ";
    case Field::GripLength: return "gripLength";
    case Field::ChuckClearance: return "chuckClearance";
    case Field::RpmMax: return "rpmMax";
    case Field::FinishAllowance: return "finishAllowance";
    }
    throw std::logic_error("Неизвестное поле проверки подготовки.");
}

QString cutIssueText(const Parameters& p, const compute::ProfileCutIssue& issue)
{
    using Kind = compute::ProfileCutIssueKind;
    switch (issue.kind)
    {
    case Kind::ApproachCrossesShoulder:
        return "подход пересекает соседний уступ";
    case Kind::MissingTool:
        return "выберите инструмент для этой поверхности";
    case Kind::BoreRunout:
        return QString("для выхода вершины нужно %1 мм, доступно %2 мм")
            .arg(localized(issue.required), localized(issue.available));
    case Kind::BoreReach:
        return QString("нужна глубина %1 мм, рабочая глубина оправки T%2 — %3 мм, не хватает %4 мм")
            .arg(localized(issue.required)).arg(issue.toolNumber).arg(localized(issue.available), localized(issue.deficit));
    case Kind::PartingRunout:
        return QString("до плоскости отрезки не хватает места для выхода вершины R%1 мм").arg(localized(issue.required));
    case Kind::MissingSecondGrip:
        return "нет пояса для закрепления в " + operationNumber(p, "020");
    case Kind::JawClearance:
        return QString("зазор до кулачков %1 мм, требуется не менее 2 мм").arg(localized(issue.available));
    }
    throw std::logic_error("Неизвестная причина недоступности перехода.");
}
} // namespace

compute::ProfileProcessInput makeProfileProcessInput(const Parameters& p, std::string_view controller)
{
    const compute::ProfileBlankInput blank{
        .stockDiameter = p.n("stockDiameter"),
        .stockBore = p.n("stockBore"),
        .trimAllowance = p.n("trimAllowance"),
        .cutoffWidth = p.n("cutoffWidth"),
        .frontFacingAllowance = p.n("frontFacingAllowance"),
        .clearanceX = p.n("clearanceX"),
        .clearanceZ = p.n("clearanceZ"),
        .chuckClearance = p.n("chuckClearance"),
        .gripLength = p.n("gripLength"),
        .blankOverhang = p.n("blankOverhang"),
        .blankLength = p.n("blankLength"),
        .autoStockDiameter = p.b("autoStockDiameter"),
        .autoStockBore = p.b("autoStockBore"),
        .autoBlankOverhang = p.b("autoBlankOverhang"),
        .autoBlankLength = p.b("autoBlankLength"),
    };
    return {blank, controller, p.n("rpmMax"), p.n("finishAllowance")};
}

bool rejectProfileToolMetadata(const TurningProfile& pr, std::size_t index)
{
    const auto& name = pr.tools.at(static_cast<qsizetype>(index)).name;
    return name.trimmed().isEmpty() || name.size() > 60 ||
           std::any_of(name.begin(), name.end(), [](QChar ch) { return !ch.isPrint() && !ch.isSurrogate(); });
}

QStringList formatProfileSetupIssues(const Parameters& p, std::span<const compute::ProfileCutIssue> issues)
{
    QStringList problems;
    problems.reserve(static_cast<qsizetype>(issues.size()));
    for (const auto& issue : issues)
        problems.append(cutIssueText(p, issue));
    problems.removeDuplicates();
    return problems;
}

Error formatProfileProcessIssue(const Parameters& p, const TurningProfile& pr, const Calculations& c,
                                const compute::ProfileProcessIssue& issue)
{
    using Reason = compute::ProfileProcessReason;
    const auto tool = [&]() -> const ProfileTool& { return pr.tools.at(static_cast<qsizetype>(issue.tool)); };
    const auto cut = [&]() -> const SurfaceCut& { return pr.cuts.at(static_cast<qsizetype>(issue.cut)); };
    const auto toolProblem = [&](const QString& field, const QString& reason) -> Error
    {
        const auto& t = tool();
        const auto title = QString("T%1 D%2 — %3").arg(t.number).arg(t.corrector).arg(t.name);
        return {field, title + ". " + reason, t.id};
    };
    const auto cutProblem = [&](const QString& reason) -> Error { return {cut().surface, reason}; };
    const auto labelledCut = [&](const QString& reason) -> Error
    {
        return cutProblem(pr.label(cut().surface) + ": " + reason);
    };

    switch (issue.reason)
    {
    case Reason::UnknownController:
        return {"controller", "Неизвестная система ЧПУ."};
    case Reason::PositiveParameterRange:
        return {parameterField(issue.parameter.value()), "Требуется положительное значение в рабочем диапазоне."};
    case Reason::InvalidStockOpening:
        return {"stockBore", "Проверьте отверстие исходной заготовки."};
    case Reason::FractionalRpmLimit:
        return {"rpmMax", "Ограничение оборотов задаётся целым числом."};
    case Reason::FirstGripTooShort:
        return {"blankLength", operationNumber(p, "010") + QString(": при вылете %1 мм длина заготовки должна быть не менее %2 мм, "
                                  "чтобы в патрон вошло %3 мм. Сейчас длина заготовки %4 мм.")
                              .arg(localized(issue.auxiliary), localized(issue.required),
                                   localized(ProfileGripLength), localized(issue.available))};
    case Reason::ChuckClearance:
        return {"blankOverhang", operationNumber(p, "010") + QString(": зазор от реза до кулачков %1 мм при требуемых 10 мм. "
                                    "Минимальный вылет заготовки %2 мм.")
                                .arg(localized(issue.available), localized(issue.auxiliary))};
    case Reason::NoSecondGrip:
        return {"firstSetupDatum", profileGripProblem(pr, c, oppositeGrip(pr, p), operationNumber(p, "020"))};
    case Reason::SolidPartWithBoredStock:
        return {"stockBore", "Для сплошного вала нужна сплошная заготовка."};
    case Reason::OutsideAllowance:
        return {"stockDiameter", "Наружного припуска недостаточно для " +
                    pr.label(pr.outer.at(static_cast<qsizetype>(issue.outerLand)).id) + "."};
    case Reason::BlindBoreStock:
        return {"stockBore", "Для глухого отверстия выберите сплошную заготовку."};
    case Reason::BlindBoreSetup:
        return {"front", "Для глухого отверстия выберите первым торец с открытым входом под сверление."};
    case Reason::BlindBoreDrill:
        return {"drill", QString("Для дна глухого отверстия нужно сверло Ø%1 с углом при вершине %2°.")
                    .arg(localized(issue.required), localized(issue.auxiliary))};
    case Reason::MissingDrill:
        return {"drill", "Для сплошного прутка выберите сверло."};
    case Reason::NoBoringAllowanceAfterDrill:
        return {"drillDiameter", operationNumber(p, "010") + QString(" · T%1. После сверления Ø%2 мм не останется припуска "
                                                      "на растачивание. Нужен диаметр меньше Ø%3 мм.")
                                           .arg(tool().number).arg(localized(issue.available), localized(issue.required)),
                tool().id};
    case Reason::InsufficientDrillReach:
        return {"reach", operationNumber(p, "010") + QString(" · T%1. До вершины сверла нужно %2 мм, рабочая длина %3 мм. "
                                       "Не хватает %4 мм. Сверление с двух сторон не поддерживается.")
                                   .arg(tool().number).arg(localized(issue.required), localized(issue.available),
                                                          localized(issue.deficit)), tool().id};
    case Reason::DrillOverhang:
        return {"blankOverhang", "Для выхода вершины сверла с осевым запасом нужен вылет от " +
                    localized(issue.required) + " мм."};
    case Reason::DrillFeed:
        return {"drillFeed", "Укажите подачу сверла от 0,001 до 10 мм/об."};
    case Reason::DrillSpeed:
        return {"drillSpeed", "Укажите скорость резания при сверлении от 0,1 до 3000 м/мин или задайте обороты вручную."};
    case Reason::DrillRpm:
        return {"drillRpm", "Укажите частоту вращения при сверлении от 1 до " + localized(issue.available) +
                    " об/мин или выберите «Авто»."};
    case Reason::NoBoringAllowanceInStock:
        return {"stockBore", "Нужна полая заготовка с припуском на растачивание."};
    case Reason::DuplicateToolId:
        return {"tools", "В файле детали у двух инструментов совпадает обозначение или оно пустое."};
    case Reason::ToolName:
        return toolProblem("name", "Введите название инструмента одной строкой до 60 знаков.");
    case Reason::ToolNumber:
        return toolProblem("number", "Введите номер T от 1 до 99.");
    case Reason::DuplicateToolNumber:
    {
        const auto& previous = pr.tools.at(static_cast<qsizetype>(issue.previousTool));
        return toolProblem("number", QString("Позиция T%1 уже занята инструментом %2. Выберите свободный номер T.")
            .arg(tool().number).arg(QString("D%1 «%2»").arg(previous.corrector).arg(previous.name)));
    }
    case Reason::Corrector:
        return toolProblem("corrector", QString("Корректор D%1 вне диапазона выбранной системы ЧПУ. Допустимо D1–D%2.")
            .arg(tool().corrector).arg(static_cast<int>(issue.available)));
    case Reason::DrillToolType:
        return toolProblem("tools", "У сверла не может быть параметров оправки или канавочного резца.");
    case Reason::DrillDiameter:
        return toolProblem("drillDiameter", "Проверьте диаметр сверла.");
    case Reason::DrillAngle:
        return toolProblem("pointAngle", "Укажите полный угол при вершине сверла больше 0° и меньше 180°.");
    case Reason::DrillReach:
        return toolProblem("reach", "Укажите рабочую длину сверла до вершины.");
    case Reason::ToolNoseRadius:
        return toolProblem("noseRadius", "Радиус при вершине должен быть от 0,001 до 10 мм.");
    case Reason::BoringMinimumOpening:
        return toolProblem("minBore", "Укажите минимальный диаметр отверстия для этой оправки от 0,001 до 10 000 мм.");
    case Reason::BoringReach:
        return toolProblem("reach", "Осевая рабочая глубина оправки должна быть от 0,001 до 10 000 мм.");
    case Reason::InternalGrooveTool:
        return toolProblem("tools", "Для внутренней оправки задана ширина наружного канавочного резца.");
    case Reason::GrooveWidth:
        return toolProblem("grooveWidth", "Ширина пластины должна быть от 0,01 до 100 мм.");
    case Reason::GrooveReach:
        return toolProblem("reach", "Радиальная рабочая глубина должна быть от 0,01 до 1000 мм.");
    case Reason::DuplicateOrUnknownCut:
        return {"route", "Переход имеет повторную или неизвестную поверхность."};
    case Reason::NoAccessibleSetup:
        return labelledCut("участок закрыт уступами с обеих сторон. Потребуется канавочный переход.");
    case Reason::FacingOrSetupOrder:
        return cutProblem("Каждый установ начинается с торцевания, второй установ следует за первым.");
    case Reason::MissingCutTool:
        return labelledCut("выберите инструмент для этой поверхности.");
    case Reason::MissingFinishTool:
        return labelledCut("выберите подходящий инструмент для чистового прохода.");
    case Reason::FixedRpmLimit:
        return labelledCut(QString("задано %1 об/мин при пределе %2 об/мин. "
                                   "Уменьшите обороты или выберите «Авто».")
            .arg(cut().fixedRpm).arg(localized(issue.available)));
    case Reason::CuttingConditions:
        return labelledCut("проверьте глубину прохода, подачи и скорость.");
    case Reason::FinishFeed:
        return labelledCut("задайте чистовую подачу от 0,001 до 10 мм/об.");
    case Reason::SetupFit:
    {
        const auto& step = cut();
        const auto problems = formatProfileSetupIssues(p, issue.setup);
        const auto alternatives = formatProfileSetupIssues(p, issue.alternate);
        auto message = pr.label(step.surface) + ". " + operationNumber(p, step.setup) + ": " +
                       problems.join(", ") + ".";
        if (!alternatives.isEmpty())
        {
            const auto other = step.setup == "020" ? "010" : "020";
            message += " " + operationNumber(p, other) + ": " + alternatives.join(", ") + ".";
        }
        if (issue.lacksSplitReserve)
            message += " С двух сторон не хватает доступной длины для стыка с перекрытием и запасом.";
        return cutProblem(message);
    }
    case Reason::GrooveTooNarrow:
        return cutProblem(QString("%1 · T%2. %3. Ширина пластины %4 мм, ширина канавки %5 мм. "
                                  "Пластина шире на %6 мм.")
            .arg(operationNumber(p, cut().setup)).arg(tool().number).arg(pr.label(cut().surface), localized(issue.required),
                localized(issue.available), localized(issue.deficit)));
    case Reason::NoFlatGrooveEdge:
        return labelledCut("для плоского дна нужна прямая кромка между радиусами пластины. "
                           "При нескольких врезаниях её ширина должна быть не меньше 0,001 мм. "
                           "Выберите пластину с меньшим радиусом.");
    case Reason::GrooveInsufficientDepth:
        return cutProblem(QString("%1 · T%2. %3. От поверхности заготовки нужно %4 мм по радиусу, "
                                   "рабочая глубина резца %5 мм. Не хватает %6 мм.")
            .arg(operationNumber(p, cut().setup)).arg(tool().number).arg(pr.label(cut().surface), localized(issue.required),
                localized(issue.available), localized(issue.deficit)));
    case Reason::BlockedBoreTool:
    {
        const auto& t = tool();
        QStringList names;
        names.reserve(static_cast<qsizetype>(issue.affectedCuts.size()));
        for (const auto index : issue.affectedCuts)
        {
            const auto& step = pr.cuts.at(static_cast<qsizetype>(index));
            names << operationNumber(p, step.setup) + " · " + pr.label(step.surface);
        }
        auto message = QString("T%1. Отверстие %2 Ø%3 мм. Для входа оправки нужно Ø%4 мм. "
                               "Не хватает %5 мм по диаметру.")
            .arg(t.number).arg(pr.needsDrilling(p) ? "после сверления" : "заготовки", localized(issue.available),
                               localized(issue.required), localized(issue.deficit));
        message += "\n" + names.join(", ") + ". ";
        if (!(c.clearIn > 0))
        {
            message += QString("Отвод %1 мм на сторону занимает весь диаметр входа. Проверьте отверстие и радиальный отвод.")
                .arg(localized(p.n("clearanceX")));
            return {"clearanceX", message};
        }
        message += QString("У T%4 минимум Ø%1 мм. При отводе %2 мм на сторону подходит оправка "
                           "с минимальным диаметром отверстия не больше Ø%3 мм.")
                       .arg(localized(t.minBore), localized(p.n("clearanceX")), localized(c.clearIn)).arg(t.number);
        QStringList affected;
        affected.reserve(static_cast<qsizetype>(issue.affectedSurfaces.size()));
        for (const auto& surface : issue.affectedSurfaces)
            affected.append(QString::fromStdString(surface));
        return {affected.first(), message, t.id, affected};
    }
    case Reason::IncompleteRoute:
        return {"route", "Назначьте обработку всех цилиндрических поверхностей и обоих торцов."};
    }
    throw std::logic_error("Неизвестная проверка подготовки профиля.");
}

ProfileProcessReview appendProfileProcessIssues(const Parameters& p, const TurningProfile& pr, QVector<Error>& errors,
                                                 const std::function<void()>& metadata)
{
    const auto controller = p.s("controller").toStdString();
    const auto input = makeProfileProcessInput(p, controller);
    ProfileProcessReview result;
    const auto report = [&](const compute::ProfileProcessIssue& issue)
    {
        errors.append(formatProfileProcessIssue(p, pr, result.stock, issue));
    };
    const auto model = makeProfilePlanModel(pr);
    compute::visitProfileParameterIssues(model, input, report);
    if (metadata)
        metadata();
    compute::visitProfileSpeedLimitIssues(input, report);
    result.stock = profileCalculations(p, pr);
    const auto stock = makeProfileStock(result.stock);
    compute::visitProfileStockIssues(model, input, stock, report);
    compute::visitProfileToolIssues(model, input, report,
        [&](std::size_t index) { return rejectProfileToolMetadata(pr, index); });
    result.split = compute::visitProfileRouteIssues(model, input, stock, report);
    return result;
}
} // namespace pf
