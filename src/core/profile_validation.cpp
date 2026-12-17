#include "planning.h"
#include "card_additions.h"
#include "geometry.h"
#include "turning_profile.h"
#include <QSet>
#include <cmath>
#include <limits>

namespace pf
{
namespace
{
struct AxialBounds
{
    QVector<double> minimum{0.}, maximum{0.};
    explicit AxialBounds(const QVector<Land>& chain)
    {
        for (const auto& land : chain)
        {
            minimum.append(minimum.last() + land.length.nominal + land.length.lower);
            maximum.append(maximum.last() + land.length.nominal + land.length.upper);
        }
    }
    double farMin(qsizetype i) const { return minimum.last() - minimum[i]; }
    double farMax(qsizetype i) const { return maximum.last() - maximum[i]; }
};
// A face chamfer removes the most material at the nearest possible point of the
// opposite land. Both legs are lengths; the radial leg is not a diameter.
double chamferLoss(const Chamfer& c, double distance)
{
    if (!c.present() || distance >= c.axial)
        return 0.;
    return c.radial * (1. - std::max(0., distance) / c.axial);
}
QString edgeLocation(const TurningProfile& profile, const QString& surface, bool front)
{
    return profile.label(surface) + (front ? QStringLiteral(", правая кромка") : QStringLiteral(", левая кромка"));
}
}
QVector<Error> profileChamferProblems(const TurningProfile& pr, bool calculated)
{
    QVector<Error> errors;
    constexpr double eps = 1.e-8;
    bool any = false;
    const auto value = [=](const ProfileSize& size) { return calculated ? size.aim() : size.nominal; };
    for (const auto* chain : {&pr.outer, &pr.inner})
        for (qsizetype i = 0; i < chain->size(); ++i)
        {
            const auto& land = chain->at(i);
            const auto valid = [](const Chamfer& c) {
                return (c.axial == 0 && c.radial == 0) ||
                       (std::isfinite(c.axial) && std::isfinite(c.radial) && c.present());
            };
            if (!valid(land.frontChamfer) || !valid(land.backChamfer))
            {
                errors.append({land.id, edgeLocation(pr, land.id, !valid(land.frontChamfer)) +
                    ". В файле детали некорректны катеты фаски."});
                continue;
            }
            if (!land.frontChamfer.present() && !land.backChamfer.present())
                continue;
            any = true;
            const auto length = calculated ? pr.span(land.id).second - pr.span(land.id).first : land.length.nominal;
            if (land.frontChamfer.axial + land.backChamfer.axial >= length - eps)
            {
                const auto where = land.frontChamfer.present() && land.backChamfer.present()
                    ? pr.label(land.id) + ", фаски на обеих кромках"
                    : edgeLocation(pr, land.id, land.frontChamfer.present());
                errors.append({land.id, where + ". Осевые катеты занимают всю длину участка (" +
                                      localized(length) + " мм). Уменьшите катет фаски или увеличьте длину участка."});
                continue;
            }
            const bool inside = chain == &pr.inner;
            for (const bool front : {true, false})
            {
                const auto& chamfer = front ? land.frontChamfer : land.backChamfer;
                if (!chamfer.present())
                    continue;
                const auto neighbor = front ? i - 1 : i + 1;
                const auto radius = value(land.diameter) / 2;
                double available = inside ? std::numeric_limits<double>::infinity() : radius;
                if (neighbor >= 0 && neighbor < chain->size())
                {
                    const double adjacent = value(chain->at(neighbor).diameter) / 2;
                    available = inside ? adjacent - radius : radius - adjacent;
                }
                if (chamfer.radial >= available - eps)
                    errors.append({land.id, edgeLocation(pr, land.id, front) + ". Фаска должна снимать выпуклую кромку и оставлять "
                                                                "площадку на торце или уступе."});
            }
        }
    if (!any || !errors.isEmpty() || pr.inner.isEmpty())
        return errors;
    // On the common axial interval the wall thickness is linear. Checking both
    // endpoints also covers a chamfer which extends past an opposite shoulder.
    const auto drawing = profileOutline(pr, calculated);
    QVector<std::pair<QString, QLineF>> outer, inner;
    QSet<QString> bores;
    for (const auto& bore : pr.inner)
        bores.insert(bore.id);
    for (qsizetype i = 0; i < drawing.points.size(); ++i)
    {
        const QLineF line(drawing.points[i], drawing.points[(i + 1) % drawing.points.size()]);
        if (std::abs(line.dx()) <= eps)
            continue;
        const auto& edge = drawing.surfaces[i];
        (bores.contains(edge.section('/', 0, 0)) ? inner : outer).append({edge, line});
    }
    const auto radiusAt = [](const QLineF& line, double z) {
        return line.y1() + (z - line.x1()) * line.dy() / line.dx();
    };
    for (const auto& [id, bore] : inner)
        for (const auto& [outerId, outside] : outer)
        {
            const double lo = std::max(std::min(bore.x1(), bore.x2()), std::min(outside.x1(), outside.x2()));
            const double hi = std::min(std::max(bore.x1(), bore.x2()), std::max(outside.x1(), outside.x2()));
            if (hi < lo - eps)
                continue;
            if (radiusAt(outside, lo) <= radiusAt(bore, lo) + eps || radiusAt(outside, hi) <= radiusAt(bore, hi) + eps)
            {
                const QString where = id.contains('/') ? id : outerId.contains('/') ? outerId : id;
                const auto surface = where.section('/', 0, 0);
                const auto location = where.contains('/') ? edgeLocation(pr, surface, where.endsWith("/frontChamfer")) :
                                                           pr.label(surface);
                errors.append({surface, location + ". После снятия фаски не остаётся стенки между отверстием и наружным контуром."});
                return errors;
            }
        }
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
        errors += profileChamferProblems(pr);
        if (errors.isEmpty())
            errors += profileChamferProblems(pr, true);
        QSet<QString> surfaces{"front", "back"}, toolIds, seen;
        QHash<int, QString> numbers;
        auto in = [](double n, double low, double high) { return std::isfinite(n) && n >= low && n <= high; };
        for (auto* chain : {&pr.outer, &pr.inner})
            for (const auto& l : *chain)
            {
                if (l.id.isEmpty() || l.id == "drill" || surfaces.contains(l.id))
                    report("turning", "Повторяется обозначение поверхности.");
                surfaces.insert(l.id);
                for (const bool front : {true, false})
                    if (front ? (&l != &chain->first() && l.frontChamfer.present()) :
                                (&l != &chain->last() && l.backChamfer.present()))
                        report(l.id, edgeLocation(pr, l.id, front) + ": фаска промежуточного уступа требует отдельного "
                                     "контурного перехода. Программа пока рассчитывает фаски на торцах детали и у входов в отверстие.");
                if (l.name.size() > 45 ||
                    std::any_of(l.name.begin(), l.name.end(), [](QChar c) { return !c.isPrint() && !c.isSurrogate(); }))
                    report(l.id, "Название участка должно занимать одну строку до 45 знаков.");
                for (const auto* size : {&l.diameter, &l.length})
                    if (!in(size->nominal, .001, 10000) || size->lower > size->upper ||
                        size->nominal + size->lower <= 0 ||
                        !in(size->aim(), size->nominal + size->lower - 1.e-8, size->nominal + size->upper + 1.e-8))
                        report(l.id, pr.label(l.id) + ": проверьте размер и предельные отклонения.");
                if (pr.span(l.id).second - pr.span(l.id).first <= .00001)
                    report(l.id, "Длина ступени должна быть положительной.");
            }
        const auto total = pr.total(true);
        if (!in(total, .001, 9900))
            report("turning", "Суммарная длина находится вне диапазона расчёта.");
        // Accumulated axial tolerances can expose an inner step beside either neighbouring outside land.
        const auto& outer = pr.outer;
        const auto& inner = pr.inner;
        const auto closing = pr.derivedBoreIndex();
        if (inner.size() > 1)
        {
            qint64 minimumLength = 0, maximumDepth = 0;
            for (const auto& od : outer)
                minimumLength += dimensionTicks(od.length.nominal) + dimensionTicks(od.length.lower);
            for (const auto& bore : inner)
                if (!pr.derivedBoreLength(bore.id))
                    maximumDepth += dimensionTicks(bore.length.nominal) + dimensionTicks(bore.length.upper);
            if (minimumLength <= maximumDepth)
                report(inner[closing].id,
                       QString("Минимальная длина детали минус максимальная суммарная глубина расточки: "
                               "%1 − %2 = %3 мм. Остаточная длина ступени должна быть положительной.")
                           .arg(localized(minimumLength / 10000.), localized(maximumDepth / 10000.),
                                localized((minimumLength - maximumDepth) / 10000.)));
        }
        const AxialBounds outside(outer), bore(inner);
        constexpr double eps = 1.e-8;
        const bool checkChamfers = errors.isEmpty();
        if (checkChamfers)
            for (const auto* chain : {&outer, &inner})
                for (const auto& land : *chain)
                {
                    if (!land.frontChamfer.present() && !land.backChamfer.present())
                        continue;
                    // The closing bore has no independent length tolerance of its own.
                    const auto length = chain == &inner && pr.derivedBoreLength(land.id)
                        ? outside.minimum.last() - bore.maximum[closing] - bore.farMax(closing + 1)
                        : land.length.nominal + land.length.lower;
                    if (land.frontChamfer.axial + land.backChamfer.axial >= length - eps)
                        report(land.id, pr.label(land.id) + ": при заданных допусках осевые катеты фасок занимают "
                                     "всю длину участка (" + localized(length) + " мм).");
                    if (inner.isEmpty() && std::max(land.frontChamfer.radial, land.backChamfer.radial) >=
                                             (land.diameter.nominal + land.diameter.lower) / 2 - eps)
                        report(land.id, pr.label(land.id) + ": при заданных допусках фаска достигает оси детали.");
                }
        for (qsizetype i = 0; i < outer.size(); ++i)
            for (qsizetype j = 0; j < inner.size(); ++j)
            {
                // Compare positions from the same measuring face. Beyond the closing
                // section bore shoulders are fixed by the depths measured from the far face.
                const double endMargin = j < closing ? bore.maximum[j + 1] - outside.minimum[i]
                                                      : outside.farMax(i) - bore.farMin(j + 1);
                const double startMargin = j <= closing ? outside.maximum[i + 1] - bore.minimum[j]
                                                         : bore.farMax(j) - outside.farMin(i + 1);
                if (endMargin < -eps || startMargin < -eps)
                    continue;
                const bool openOverlap = endMargin > eps && startMargin > eps;
                const auto& id = inner[j];
                const auto& od = outer[i];
                // At a common shoulder, adjacent annuli need positive radial overlap.
                // Compare exact decimal limits so a roundoff residue is not a wall.
                const auto wallTicks = dimensionTicks(od.diameter.nominal) + dimensionTicks(od.diameter.lower) -
                                       dimensionTicks(id.diameter.nominal) - dimensionTicks(id.diameter.upper);
                const double wall = wallTicks / 20000.;
                if (wallTicks <= 0)
                    report(id.id, openOverlap
                        ? QStringLiteral("Отверстие пересекает наружную поверхность в пределах заданных допусков.")
                        : QStringLiteral("На общем уступе не остаётся стенки между отверстием и наружным контуром в пределах заданных допусков."));
                else if (checkChamfers && openOverlap)
                {
                    // A long chamfer can extend beyond an opposite shoulder. On the far
                    // side of the closing bore, measure the depths from the other face.
                    const auto fromFront = j <= closing ? bore.minimum[j] : outside.minimum.last() - bore.farMax(j);
                    const auto fromBack = j >= closing ? bore.farMin(j + 1) : outside.minimum.last() - bore.maximum[j + 1];
                    const double front = chamferLoss(od.frontChamfer, fromFront) +
                                         chamferLoss(id.frontChamfer, outside.minimum[i]);
                    const double back = chamferLoss(od.backChamfer, fromBack) +
                                        chamferLoss(id.backChamfer, outside.farMin(i + 1));
                    const double loss = std::max(front, back);
                    if (loss > 0. && loss >= wall - eps)
                    {
                        const bool first = front >= back;
                        const auto& edge = (first ? id.frontChamfer : id.backChamfer).present() ? id : od;
                        report(edge.id, edgeLocation(pr, edge.id, first) + ": с учётом допусков после снятия "
                                        "фаски не остаётся стенки между отверстием и наружным контуром.");
                    }
                }
            }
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
