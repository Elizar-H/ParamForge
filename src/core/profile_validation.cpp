#include "planning.h"
#include "card_additions.h"
#include "compute/profile_dimensions.h"
#include "compute/profile_geometry_validation.h"
#include "compute/profile_shape_readiness.h"
#include "geometry.h"
#include "turning_profile.h"
#include <QSet>
#include <cmath>
#include <stdexcept>

namespace pf
{
namespace
{
QString edgeLocation(const TurningProfile& profile, const QString& surface, bool front)
{
    return profile.label(surface) + (front ? QStringLiteral(", правая кромка") : QStringLiteral(", левая кромка"));
}

Error geometryError(const TurningProfile& profile, const compute::GeometryIssue& issue)
{
    using Reason = compute::GeometryIssueReason;
    using Side = compute::GeometryEdge;
    const auto surface = QString::fromStdString(issue.surfaceId);
    const auto edge = [&] { return edgeLocation(profile, surface, issue.edge == Side::Front); };
    switch (issue.reason)
    {
    case Reason::InvalidChamferLegs:
        return {surface, edge() + ". В файле детали некорректны катеты фаски."};
    case Reason::ChamferConsumesLand:
    {
        const auto where = issue.edge == Side::Both ? profile.label(surface) + ", фаски на обеих кромках" : edge();
        return {surface, where + ". Осевые катеты занимают всю длину участка (" +
                         localized(issue.length) + " мм). Уменьшите катет фаски или увеличьте длину участка."};
    }
    case Reason::ChamferLeavesNoFlat:
        return {surface, edge() + ". Фаска должна снимать выпуклую кромку и оставлять площадку на торце или уступе."};
    case Reason::ChamferIntersectsWall:
    {
        const auto where = issue.edge == Side::None ? profile.label(surface) : edge();
        return {surface, where + ". После снятия фаски не остаётся стенки между отверстием и наружным контуром."};
    }
    case Reason::ClosingBoreConsumesLength:
        return {surface, QString("Минимальная длина детали минус максимальная суммарная глубина расточки: "
                                 "%1 − %2 = %3 мм. Остаточная длина ступени должна быть положительной.")
                             .arg(localized(issue.minimumLength), localized(issue.maximumDepth), localized(issue.length))};
    case Reason::TolerancedChamferConsumesLand:
        return {surface, profile.label(surface) + ": при заданных допусках осевые катеты фасок занимают всю длину участка (" +
                         localized(issue.length) + " мм)."};
    case Reason::TolerancedChamferAtAxis:
        return {surface, profile.label(surface) + ": при заданных допусках фаска достигает оси детали."};
    case Reason::TolerancedBoreIntersectsOutside:
        return {surface, QStringLiteral("Отверстие пересекает наружную поверхность в пределах заданных допусков.")};
    case Reason::TolerancedShoulderWithoutWall:
        return {surface, QStringLiteral("На общем уступе не остаётся стенки между отверстием и наружным контуром в пределах заданных допусков.")};
    case Reason::TolerancedChamferIntersectsWall:
        return {surface, edge() + ": с учётом допусков после снятия фаски не остаётся стенки между отверстием и наружным контуром."};
    }
    throw std::logic_error("Unknown profile geometry issue");
}

using ShapeReason = compute::ProfileShapeReason;
using ShapeStage = compute::ProfileShapeStage;
using ShapeChain = compute::ProfileLandChain;
using ShapeSide = compute::GeometryEdge;

bool rejectLandName(const Land& land)
{
    return land.name.size() > 45 ||
           std::any_of(land.name.begin(), land.name.end(), [](QChar c) { return !c.isPrint() && !c.isSurrogate(); });
}

Error structuralError(const TurningProfile& profile, ShapeReason reason, const QString& surface = {},
                      ShapeSide edge = ShapeSide::None)
{
    switch (reason)
    {
    case ShapeReason::MissingOuter:
        return {"turning", "У детали нет наружного профиля."};
    case ShapeReason::DuplicateOrReservedSurface:
        return {"turning", "Повторяется обозначение поверхности."};
    case ShapeReason::IntermediateChamfer:
        return {surface, edgeLocation(profile, surface, edge == ShapeSide::Front) +
                         ": фаска промежуточного уступа требует отдельного контурного перехода. "
                         "Программа пока рассчитывает фаски на торцах детали и у входов в отверстие."};
    case ShapeReason::RejectedLandMetadata:
        return {surface, "Название участка должно занимать одну строку до 45 знаков."};
    case ShapeReason::InvalidDiameter:
    case ShapeReason::InvalidLength:
        return {surface, profile.label(surface) + ": проверьте размер и предельные отклонения."};
    case ShapeReason::NonPositiveSpan:
        return {surface, "Длина ступени должна быть положительной."};
    case ShapeReason::TotalOutOfRange:
        return {"turning", "Суммарная длина находится вне диапазона расчёта."};
    }
    throw std::logic_error("Unknown profile shape issue");
}

bool roundTripsShapeIds(const TurningProfile& original, const compute::ProfileGeometry& projected)
{
    if (QString::fromStdString(projected.derivedBoreId) != original.derivedBoreId)
        return false;
    const auto chain = [](const QVector<Land>& raw, const std::vector<compute::AxialLand>& native)
    {
        for (qsizetype i = 0; i < raw.size(); ++i)
            if (QString::fromStdString(native[static_cast<std::size_t>(i)].id) != raw[i].id)
                return false;
        return true;
    };
    return chain(original.outer, projected.outer) && chain(original.inner, projected.inner);
}

void validateShapeWithRawIds(const TurningProfile& pr, const compute::ProfileGeometry& geometry,
                             QSet<QString>& surfaces, QVector<Error>& errors)
{
    // JSON-normalized IDs use the native path. Internally constructed malformed UTF-16
    // must retain QString equality, especially when several keys map to the same UTF-8 replacement.
    errors += profileChamferProblems(pr);
    if (errors.isEmpty())
        errors += profileChamferProblems(pr, true);
    const auto report = [&](ShapeReason reason, const QString& where = {}, ShapeSide edge = ShapeSide::None)
    {
        errors.append(structuralError(pr, reason, where, edge));
    };
    for (const auto* chain : {&pr.outer, &pr.inner})
        for (const auto& land : *chain)
        {
            if (land.id.isEmpty() || land.id == "drill" || surfaces.contains(land.id))
                report(ShapeReason::DuplicateOrReservedSurface);
            surfaces.insert(land.id);
            if (&land != &chain->first() && land.frontChamfer.present())
                report(ShapeReason::IntermediateChamfer, land.id, ShapeSide::Front);
            if (&land != &chain->last() && land.backChamfer.present())
                report(ShapeReason::IntermediateChamfer, land.id, ShapeSide::Back);
            if (rejectLandName(land))
                report(ShapeReason::RejectedLandMetadata, land.id);
            if (!compute::profileSizeWithinRange({land.diameter.nominal, land.diameter.lower, land.diameter.upper}))
                report(ShapeReason::InvalidDiameter, land.id);
            if (!compute::profileSizeWithinRange({land.length.nominal, land.length.lower, land.length.upper}))
                report(ShapeReason::InvalidLength, land.id);
            if (!compute::profileSpanHasPositiveLength(pr.span(land.id)))
                report(ShapeReason::NonPositiveSpan, land.id);
        }
    if (!compute::profileTotalWithinRange(pr.total(true)))
        report(ShapeReason::TotalOutOfRange);
    compute::visitProfileToleranceIssues(geometry, !errors.isEmpty(),
        [&](const compute::GeometryIssue& issue) { errors.append(geometryError(pr, issue)); });
}

void validateShape(const TurningProfile& pr, QSet<QString>& surfaces, QVector<Error>& errors)
{
    const auto geometry = geometry_detail::axialProfile(pr);
    if (!roundTripsShapeIds(pr, geometry))
    {
        validateShapeWithRawIds(pr, geometry, surfaces, errors);
        return;
    }

    const auto landAt = [&](ShapeChain chain, std::size_t index) -> const Land&
    {
        return (chain == ShapeChain::Outer ? pr.outer : pr.inner).at(static_cast<qsizetype>(index));
    };
    QVector<Error> pendingChamfers;
    compute::visitProfileShapeIssues(geometry,
        [&](ShapeStage stage, const compute::ProfileShapeIssue& issue)
        {
            auto& destination = stage == ShapeStage::Inspection ? errors : pendingChamfers;
            if (const auto* frame = std::get_if<compute::GeometryIssue>(&issue))
                destination.append(geometryError(pr, *frame));
            else
            {
                const auto& shape = std::get<compute::ProfileShapeStructuralIssue>(issue);
                const auto where = shape.land ? landAt(shape.land->chain, shape.land->index).id : QString{};
                destination.append(structuralError(pr, shape.reason, where, shape.edge));
            }
        },
        [&](ShapeChain chain, std::size_t index)
        {
            const auto& land = landAt(chain, index);
            surfaces.insert(land.id); // Downstream route checks still consume original QString IDs.
            return rejectLandName(land);
        },
        [&](ShapeStage)
        {
            errors += pendingChamfers;
            pendingChamfers.clear();
        });
}
} // namespace

QVector<Error> profileChamferProblems(const TurningProfile& pr, bool calculated)
{
    QVector<Error> errors;
    compute::visitProfileChamferIssues(geometry_detail::axialProfile(pr), calculated,
        [&](const compute::GeometryIssue& issue) { errors.append(geometryError(pr, issue)); });
    return errors;
}
QVector<Error> validateProfile(const Parameters& input, QVector<Plan>* plans)
{
    QVector<Error> errors;
    auto report = [&](const QString& field, const QString& text) { errors.append({field, text}); };
    try
    {
        const auto p = resolveProfile(input);
        const auto pr = profileOf(p);
        if (pr.outer.isEmpty())
            return {{"turning", "У детали нет наружного профиля."}};
        QSet<QString> surfaces{"front", "back"}, toolIds, seen;
        QHash<int, QString> numbers;
        auto in = [](double n, double low, double high) { return std::isfinite(n) && n >= low && n <= high; };
        validateShape(pr, surfaces, errors);
        if (p.s("controller") != "axioma" && p.s("controller") != "sinumerik840dsl")
            report("controller", "Неизвестная система ЧПУ.");
        for (const auto& f :
             {QString("stockDiameter"), QString("blankLength"), QString("blankOverhang"), QString("trimAllowance"),
              QString("frontFacingAllowance"), QString("cutoffWidth"), QString("clearanceX"), QString("clearanceZ"),
              QString("gripLength"), QString("chuckClearance"), QString("rpmMax"), QString("finishAllowance")})
            if (!in(p.n(f), .001, 10000))
                report(f, "Требуется положительное значение в рабочем диапазоне.");
        if (!in(p.n("stockBore"), 0, p.n("stockDiameter") - .001))
            report("stockBore", "Проверьте отверстие исходной заготовки.");
        if (p.s("partName").trimmed().isEmpty() || p.s("partName").size() > 45)
            report("partName", "Введите наименование детали до 45 знаков.");
        if (p.s("material").trimmed().isEmpty() || p.s("material").size() > 35)
            report("material", "Введите материал до 35 знаков.");
        const auto validText = [](const QString& text)
        { return std::all_of(text.begin(), text.end(), [](QChar ch) { return ch.isPrint() || ch.isSurrogate(); }); };
        for (const auto& f : schema()["cardFields"].toArray())
        {
            const auto field = f.toObject();
            const auto key = field["key"].toString();
            if (!validText(p.s(key)) || p.s(key).size() > field["maximum"].toInt())
                report(key, "Реквизит карты слишком длинный или содержит управляющие символы.");
        }
        if (!validText(p.s("partName")) || !validText(p.s("material")))
            report("partName", "Название и материал должны занимать одну строку.");
        if (p.n("rpmMax") != std::floor(p.n("rpmMax")))
            report("rpmMax", "Ограничение оборотов задаётся целым числом.");
        const auto c = profileCalculations(p, pr);
        if (c.gripLength < ProfileGripLength - 1.e-8)
            report("blankLength", operationNumber(p, "010") + QString(": при вылете %1 мм длина заготовки должна быть не менее %2 мм, "
                                          "чтобы в патрон вошло %3 мм. Сейчас длина заготовки %4 мм.")
                                      .arg(localized(c.stockOverhang), localized(roundTo(c.stockOverhang + ProfileGripLength)),
                                           localized(ProfileGripLength), localized(c.rawStockLength)));
        if (c.chuckClearance < 10 - 1.e-8)
            report("blankOverhang", operationNumber(p, "010") + QString(": зазор от реза до кулачков %1 мм при требуемых 10 мм. "
                                            "Минимальный вылет заготовки %2 мм.")
                                        .arg(localized(c.chuckClearance), localized(roundTo(c.stockOverhang + 10 - c.chuckClearance))));
        if (c.secondClampEnd <= c.secondClampStart)
            report("firstSetupDatum", profileGripProblem(pr, c, oppositeGrip(pr, p), operationNumber(p, "020")));
        if (pr.inner.isEmpty() && p.n("stockBore") != 0)
            report("stockBore", "Для сплошного вала нужна сплошная заготовка.");
        for (const auto& l : pr.outer)
            if (p.n("stockDiameter") <= l.diameter.aim())
                report("stockDiameter", "Наружного припуска недостаточно для " + pr.label(l.id) + ".");
        const bool drilling = pr.needsDrilling(p);
        if (drilling)
        {
            const auto* t = pr.tool(pr.drilling.tool);
            if (!t || !t->drill)
                report("drill", "Для сплошного прутка выберите сверло.");
            else
            {
                if (c.boreEntryDiameter >= pr.smallestBoreTarget())
                    errors.append({"drillDiameter", operationNumber(p, "010") + QString(" · T%1. После сверления Ø%2 мм не останется припуска "
                                                             "на растачивание. Нужен диаметр меньше Ø%3 мм.")
                                                   .arg(t->number).arg(localized(c.boreEntryDiameter),
                                                                        localized(pr.smallestBoreTarget())), t->id});
                if (c.drillDepth > t->reach + 1.e-8)
                    errors.append({"reach", operationNumber(p, "010") + QString(" · T%1. До вершины сверла нужно %2 мм, рабочая длина %3 мм. "
                                                   "Не хватает %4 мм. Сверление с двух сторон не поддерживается.")
                                               .arg(t->number).arg(localized(c.drillDepth), localized(t->reach),
                                                                   localized(c.drillDepth - t->reach)), t->id});
                if (c.drillDepth + p.n("clearanceZ") > -c.jawsFrontZ + 1.e-8)
                    report("blankOverhang", "Для выхода вершины сверла с осевым запасом нужен вылет от " +
                               localized(roundTo(p.n("frontFacingAllowance") + c.drillDepth + p.n("clearanceZ"))) + " мм.");
                if (!in(pr.drilling.feed, .001, 10))
                    report("drillFeed", "Укажите подачу сверла от 0,001 до 10 мм/об.");
                if (!pr.drilling.rpm && !in(pr.drilling.speed, .1, 3000))
                    report("drillSpeed", "Укажите скорость резания при сверлении от 0,1 до 3000 м/мин или задайте обороты вручную.");
                if (pr.drilling.rpm && !in(pr.drilling.rpm, 1, p.n("rpmMax")))
                    report("drillRpm", "Укажите частоту вращения при сверлении от 1 до " + localized(p.n("rpmMax")) +
                                       " об/мин или выберите «Авто».");
            }
        }
        else if (!pr.inner.isEmpty() && p.n("stockBore") >= pr.smallestBoreTarget())
            report("stockBore", "Нужна полая заготовка с припуском на растачивание.");
        for (const auto& t : pr.tools)
        {
            const auto title = QString("T%1 D%2 — %3").arg(t.number).arg(t.corrector).arg(t.name);
            const auto problem = [&](const QString& field, const QString& reason) { errors.append({field, title + ". " + reason, t.id}); };
            if (t.id.isEmpty() || toolIds.contains(t.id))
                report("tools", "В файле детали у двух инструментов совпадает обозначение или оно пустое.");
            if (t.name.trimmed().isEmpty() || t.name.size() > 60 || !validText(t.name))
                problem("name", "Введите название инструмента одной строкой до 60 знаков.");
            if (t.number < 1 || t.number > 99)
                problem("number", "Введите номер T от 1 до 99.");
            else if (numbers.contains(t.number))
                problem("number", QString("Позиция T%1 уже занята инструментом %2. Выберите свободный номер T.")
                                      .arg(t.number).arg(numbers.value(t.number)));
            const int maxOffset = p.s("controller") == "axioma" ? 4 : 99;
            if (t.corrector < 1 || t.corrector > maxOffset)
                problem("corrector", QString("Корректор D%1 вне диапазона выбранной системы ЧПУ. Допустимо D1–D%2.")
                                        .arg(t.corrector).arg(maxOffset));
            if (t.drill)
            {
                if (t.internal || t.grooveWidth != 0)
                    problem("tools", "У сверла не может быть параметров оправки или канавочного резца.");
                if (!in(t.drill->diameter, .001, 10000))
                    problem("drillDiameter", "Проверьте диаметр сверла.");
                if (!in(t.drill->angle, .01, 179.99))
                    problem("pointAngle", "Укажите полный угол при вершине сверла больше 0° и меньше 180°.");
                if (!in(t.reach, .001, 10000))
                    problem("reach", "Укажите рабочую длину сверла до вершины.");
            }
            else if (!in(t.noseRadius, .001, 10))
                problem("noseRadius", "Радиус при вершине должен быть от 0,001 до 10 мм.");
            if (t.internal && !in(t.minBore, .001, 10000))
                problem("minBore", "Укажите минимальный диаметр отверстия для этой оправки от 0,001 до 10 000 мм.");
            if (t.internal && !in(t.reach, .001, 10000))
                problem("reach", "Осевая рабочая глубина оправки должна быть от 0,001 до 10 000 мм.");
            if (t.grooveWidth != 0 && (t.internal || !in(t.grooveWidth, .01, 100) || !in(t.reach, .01, 1000)))
            {
                if (t.internal)
                    problem("tools", "Для внутренней оправки задана ширина наружного канавочного резца.");
                if (!in(t.grooveWidth, .01, 100))
                    problem("grooveWidth", "Ширина пластины должна быть от 0,01 до 100 мм.");
                if (!in(t.reach, .01, 1000))
                    problem("reach", "Радиальная рабочая глубина должна быть от 0,01 до 1000 мм.");
            }
            toolIds.insert(t.id);
            numbers.insert(t.number, QString("D%1 «%2»").arg(t.corrector).arg(t.name));
        }
        const auto split = splitBores(pr, p, c);
        QHash<QString, QStringList> blockedBores;
        QString lastSetup;
        for (const auto& step : pr.cuts)
        {
            const auto id = step.surface;
            if (!surfaces.contains(id) || seen.contains(id))
            {
                report("route", "Переход имеет повторную или неизвестную поверхность.");
                continue;
            }
            seen.insert(id);
            if (accessibleSetup(pr, id).isEmpty())
            {
                report(id, pr.label(id) + ": участок закрыт уступами с обеих сторон. Потребуется канавочный переход.");
                continue;
            }
            if (step.setup != lastSetup)
            {
                if ((lastSetup.isEmpty() && step.setup != "010") || lastSetup == "020" ||
                    id != (step.setup == "010" ? "front" : "back"))
                    report(id, "Каждый установ начинается с торцевания, второй установ следует за первым.");
                lastSetup = step.setup;
            }
            const auto* l = pr.land(id);
            const auto* t = pr.tool(step.tool);
            if (!t || !pr.matchesToolType(id, *t))
            {
                report(id, pr.label(id) + ": выберите инструмент для этой поверхности.");
                continue;
            }
            const auto* finish = pr.tool(step.toolFor(true));
            if (!finish || !pr.matchesToolType(id, *finish))
            {
                report(id, pr.label(id) + ": выберите подходящий инструмент для чистового прохода.");
                continue;
            }
            if (!drilling || c.drillDepth > 0)
            {
                if (!t->fitsStockOpening(c))
                    blockedBores[t->id].append(id);
                if (finish != t && !finish->fitsStockOpening(c))
                    blockedBores[finish->id].append(id);
            }
            if (step.fixedRpm < 0 || step.fixedRpm > p.n("rpmMax"))
            {
                report(id, pr.label(id) + QString(": задано %1 об/мин при пределе %2 об/мин. "
                                                    "Уменьшите обороты или выберите «Авто».")
                                          .arg(step.fixedRpm).arg(localized(p.n("rpmMax"))));
                continue;
            }
            if (!in(step.depth, .001, 100) || !in(step.feed, .001, 10) || !in(step.finishFeed, .001, 10) ||
                !in(step.speed, .1, 3000))
            {
                report(id, pr.label(id) + ": проверьте глубину прохода, подачи и скорость.");
                continue;
            }
            if (l)
            {
                const auto problems = setupProblems(pr, step, p, c, false);
                if (!problems.isEmpty() && !split.contains(id))
                {
                    auto alternate = pr;
                    auto& other = alternate.cuts[&step - pr.cuts.constData()];
                    other.setup = step.setup == "020" ? "010" : "020";
                    const auto alternatives = setupProblems(alternate, other, p, profileCalculations(p, alternate));
                    auto message = pr.label(id) + ". " + operationNumber(p, step.setup) + ": " + problems.join(", ") + ".";
                    if (!alternatives.isEmpty())
                        message += " " + operationNumber(p, other.setup) + ": " + alternatives.join(", ") + ".";
                    if (t->internal && t->fitsStockOpening(c) && c.secondClampEnd > c.secondClampStart &&
                        !alternatives.isEmpty() && canApproach(pr, id, "010") && canApproach(pr, id, "020"))
                        message += " С двух сторон не хватает доступной длины для стыка с перекрытием и запасом.";
                    report(id, message);
                }
                if (t->grooveWidth > 0)
                    for (const auto& toolId : step.assignedTools())
                    {
                        const auto* insert = pr.tool(toolId);
                        const auto need = toolDemand(pr, step, *insert, p, split);
                        const double width = need.grooveWidth;
                        if (need.tooNarrow(*insert))
                            report(id, QString("%1 · T%2. %3. Ширина пластины %4 мм, ширина канавки %5 мм. "
                                               "Пластина шире на %6 мм.")
                                       .arg(operationNumber(p, step.setup)).arg(insert->number).arg(pr.label(id), localized(insert->grooveWidth),
                                           localized(width), localized(insert->grooveWidth - width)));
                        else if (in(width, .001, 10000) && insert->plungeColumns(width) == 0)
                            report(id, pr.label(id) + ": для плоского дна нужна прямая кромка между радиусами пластины. "
                                       "При нескольких врезаниях её ширина должна быть не меньше 0,001 мм. "
                                       "Выберите пластину с меньшим радиусом.");
                        if (need.tooDeep(*insert))
                            report(id, QString("%1 · T%2. %3. От поверхности заготовки нужно %4 мм по радиусу, "
                                               "рабочая глубина резца %5 мм. Не хватает %6 мм.")
                                       .arg(operationNumber(p, step.setup)).arg(insert->number).arg(pr.label(id), localized(need.depth),
                                           localized(insert->reach), localized(need.depth - insert->reach)));
                    }
            }
        }
        // The stock opening and the tool are shared by both setups and all bores using this tool.
        for (const auto& t : pr.tools)
        {
            const auto affected = blockedBores.take(t.id);
            if (affected.isEmpty())
                continue;
            QStringList names;
            for (const auto& step : pr.cuts)
                if (affected.contains(step.surface))
                    names << operationNumber(p, step.setup) + " · " + pr.label(step.surface);
            const auto required = roundTo(t.minBore + 2 * p.n("clearanceX"));
            auto message = QString("T%1. Отверстие %2 Ø%3 мм. Для входа оправки нужно Ø%4 мм. "
                                   "Не хватает %5 мм по диаметру.")
                .arg(t.number).arg(drilling ? "после сверления" : "заготовки", localized(c.boreEntryDiameter),
                                   localized(required), localized(required - c.boreEntryDiameter));
            message += "\n" + names.join(", ") + ". ";
            if (c.clearIn > 0)
                message += QString("У T%4 минимум Ø%1 мм. При отводе %2 мм на сторону подходит оправка "
                                   "с минимальным диаметром отверстия не больше Ø%3 мм.")
                               .arg(localized(t.minBore), localized(p.n("clearanceX")), localized(c.clearIn)).arg(t.number);
            else
                message += QString("Отвод %1 мм на сторону занимает весь диаметр входа. Проверьте отверстие и радиальный отвод.")
                               .arg(localized(p.n("clearanceX")));
            if (c.clearIn > 0)
                errors.append({affected.first(), message, t.id, affected});
            else
                report("clearanceX", message);
        }
        if (seen != surfaces)
            report("route", "Назначьте обработку всех цилиндрических поверхностей и обоих торцов.");
        if (errors.isEmpty())
        {
            auto planned = profilePlans(p, c);
            if (plans)
                *plans = std::move(planned);
        }
    }
    catch (const std::length_error& e)
    {
        report("route", QString::fromUtf8(e.what()));
    }
    catch (const std::domain_error& e)
    {
        report("route", QString::fromUtf8(e.what()));
    }
    catch (const std::exception& e)
    {
        report("turning", QString::fromUtf8(e.what()));
    }
    return errors;
}

QStringList TurningProfile::boresUsing(const QString& toolId) const
{
    QSet<QString> assigned;
    for (const auto& cut : cuts)
        if (cut.usesTool(toolId))
            assigned.insert(cut.surface);
    QStringList result;
    for (const auto& bore : inner)
        if (assigned.contains(bore.id))
            result.append(bore.id);
    return result;
}

QString boringReplacementProblem(const Parameters& p, const QString& oldId, const ProfileTool& next, TurningProfile* updated)
{
    auto trial = profileOf(p);
    const auto affected = trial.boresUsing(oldId);
    if (affected.isEmpty() || !next.internal || next.id == oldId || next.id.isEmpty())
        return QStringLiteral("Выберите другую расточную оправку для этих отверстий.");
    if (!trial.tool(next.id))
        trial.tools.append(next);
    for (const auto& tool : trial.tools)
        if (tool.id != next.id && tool.number == next.number)
            return QString("Номер T%1 занят инструментом «%2». Выберите свободный номер.").arg(next.number).arg(tool.name);
    for (auto& cut : trial.cuts)
        if (affected.contains(cut.surface))
        {
            if (cut.tool == oldId)
                cut.tool = next.id;
            if (cut.finishTool == oldId)
                cut.finishTool = next.id;
        }
    auto candidate = p;
    candidate.set("turning", trial.json());
    // The validator uses the same resolved route, reach, overlap and jaw clearance as the generated program.
    for (const auto& error : validateProfile(candidate))
        if (error.toolId == next.id || affected.contains(error.field) || error.field == "route" || error.field == "turning")
            return error.message;
    if (updated)
        *updated = std::move(trial);
    return {};
}
} // namespace pf
