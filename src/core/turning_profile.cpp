#include "turning_profile.h"
#include "card_additions.h"
#include "tolerances.h"
#include "compute/axial_metric.h"
#include "compute/profile_setup.h"
#include <QHash>
#include <QSet>
#include <algorithm>
#include <iterator>
#include <tuple>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace pf
{
namespace
{
[[noreturn]] void invalid(const QString& message)
{
    throw std::invalid_argument(message.toStdString());
}
QString stringValue(const QJsonObject& o, const char* key)
{
    if (!o.value(key).isString())
        invalid("В проекте профиля требуется строка в поле " + QString(key));
    return o.value(key).toString();
}
double numeric(const QJsonObject& o, const char* key)
{
    if (!o.value(key).isDouble() || !std::isfinite(o.value(key).toDouble()))
        invalid("В проекте профиля требуется число в поле " + QString(key));
    return o.value(key).toDouble();
}
int whole(const QJsonObject& o, const char* key)
{
    const auto n = numeric(o, key);
    if (n != std::floor(n) || n < 1 || n > 99)
        invalid("Номер инструмента или корректора должен быть целым числом 1…99.");
    return int(n);
}
bool flag(const QJsonObject& o, const char* key)
{
    if (!o.value(key).isBool())
        invalid("В проекте профиля требуется переключатель " + QString(key));
    return o.value(key).toBool();
}
QJsonArray list(const QJsonObject& o, const char* key)
{
    if (!o.value(key).isArray() || o.value(key).toArray().size() > 256)
        invalid("Повреждён список профиля " + QString(key));
    return o.value(key).toArray();
}
QJsonObject encodeSize(const ProfileSize& s)
{
    return {{"nominal", s.nominal}, {"lower", s.lower}, {"upper", s.upper}, {"grade", s.grade}};
}
ProfileSize decodeSize(const QJsonObject& o)
{
    return {numeric(o, "nominal"), numeric(o, "lower"), numeric(o, "upper"), stringValue(o, "grade")};
}
void applyGrade(ProfileSize& s, bool diameter, bool inner)
{
    if (s.grade.isEmpty())
        return;
    Dimension rule;
    rule.positions = diameter ? (inner ? QStringList{"H", "JS"} : QStringList{"h", "js"}) : QStringList{"IT"};
    const auto dev = deviations(rule, s.nominal, s.grade);
    s.lower = dev.first;
    s.upper = dev.second;
}
} // namespace
double SurfaceCut::spindleRpm(double diameter, double limit) const
{
    if (fixedRpm)
    {
        if (fixedRpm < 1 || fixedRpm > limit)
            invalid("Заданные обороты выходят за допустимые пределы.");
        return fixedRpm;
    }
    return std::clamp(std::floor(1000 * speed / (std::numbers::pi * diameter)), 1., limit);
}
SurfaceCut TurningProfile::AxialDrilling::asCut() const
{
    SurfaceCut cut{"drill", "010", tool, false};
    cut.feed = feed;
    cut.speed = speed;
    cut.fixedRpm = rpm;
    return cut;
}

void TurningProfile::setDrillRpm(int rpm)
{
    if (!rpm && drilling.rpm > 0 && drilling.speed == 0)
    {
        // Existing projects only stored RPM. Round up to 0.001 m/min so
        // flooring the calculated RPM preserves the previous whole number.
        if (const auto* bit = tool(drilling.tool); bit && bit->drill)
            drilling.speed = std::ceil(std::numbers::pi * bit->drill->diameter * drilling.rpm) / 1000.;
    }
    drilling.rpm = rpm;
}

int ProfileTool::plungeColumns(double width) const
{
    if (grooveWidth <= 0)
        return 1;
    // At the specified bottom diameter only the flat between the two nose radii cuts.
    const double flat = grooveWidth - 2 * noseRadius;
    if (flat <= 1.e-8)
        return 0;
    const int travel = int(std::lround(1000 * (width - grooveWidth)));
    if (travel <= 0)
        return 1;
    // Z is posted to 0.001 mm. Round the maximum pitch down so adjacent flats still meet after posting.
    const int pitch = int(std::floor(1000 * std::min(flat, .8 * grooveWidth) + 1.e-8));
    return pitch > 0 ? 1 + (travel + pitch - 1) / pitch : 0;
}
bool hasProfile(const Parameters& p)
{
    return p.json().contains("turning");
}
TurningProfile profileOf(const Parameters& p)
{
    return TurningProfile::fromJson(p.json()["turning"].toObject());
}
double TurningProfile::total(bool calculated) const
{
    return compute::detail::sumAxialLengths(static_cast<std::size_t>(outer.size()), [&](std::size_t i)
    {
        const auto& length = outer.at(static_cast<qsizetype>(i)).length;
        return calculated ? length.aim() : length.nominal;
    });
}
const Land* TurningProfile::land(const QString& id) const
{
    for (const auto* chain : {&outer, &inner})
        for (const auto& l : *chain)
            if (l.id == id)
                return &l;
    return nullptr;
}
const ProfileTool* TurningProfile::tool(const QString& id) const
{
    for (const auto& t : tools)
        if (t.id == id)
            return &t;
    return nullptr;
}
bool TurningProfile::externalGroove(const QString& surface) const
{
    for (qsizetype i = 1; i + 1 < outer.size(); ++i)
        if (outer[i].id == surface)
            return outer[i].diameter.aim() <
                   std::min(outer[i - 1].diameter.aim(), outer[i + 1].diameter.aim()) - .00001;
    return false;
}
QString TurningProfile::datumCaption(bool back) const
{
    const bool left = firstEndLeft != back;
    const auto caption = QString("%1 торец чертежа Ø%2").arg(left ? "левый" : "правый",
                                      localized((back ? outer.last() : outer.first()).diameter.nominal));
    const auto& name = left ? leftFaceName : rightFaceName;
    return name.isEmpty() ? caption : QString("«%1» (%2)").arg(name, caption);
}
QString TurningProfile::label(const QString& surface) const
{
    if (surface == "drill")
        return "Осевое сверление";
    if (surface == "front" || surface == "back")
    {
        const auto& name = (firstEndLeft != (surface == "back")) ? leftFaceName : rightFaceName;
        return name.isEmpty() ? (surface == "front" ? QString("Передний торец") : QString("Задний торец")) : name;
    }
    for (const auto* chain : {&outer, &inner})
        for (qsizetype i = 0; i < chain->size(); ++i)
            if (chain->at(i).id == surface)
            {
                const auto& name = chain->at(i).name;
                if (!name.isEmpty())
                    return name;
                if (chain == &outer && externalGroove(surface))
                    return "Канавка " + QString::number(i + 1);
                return (chain == &outer ? QString("Шейка ") : QString("Отверстие ")) + QString::number(i + 1);
            }
    return surface;
}
qsizetype TurningProfile::derivedBoreIndex() const
{
    const auto index = compute::detail::findDerivedBoreIndex(
        static_cast<std::size_t>(inner.size()), firstEndLeft, !derivedBoreId.isEmpty(),
        [&](std::size_t i) { return inner.at(static_cast<qsizetype>(i)).id == derivedBoreId; });
    return index ? static_cast<qsizetype>(*index) : -1;
}
bool TurningProfile::derivedBoreLength(const QString& id) const
{
    const auto index = derivedBoreIndex();
    return index >= 0 && inner[index].id == id;
}
std::pair<double, double> TurningProfile::span(const QString& id) const
{
    using compute::detail::ProfileChain;
    const auto landAt = [&](ProfileChain chain, std::size_t i) -> const Land&
    {
        return (chain == ProfileChain::outer ? outer : inner).at(static_cast<qsizetype>(i));
    };
    // Resolve once and only after the first inner land's own aim was checked.
    const QString* closingId = nullptr;
    return compute::detail::findAxialSpan(
        static_cast<std::size_t>(outer.size()), static_cast<std::size_t>(inner.size()),
        [&](ProfileChain chain, std::size_t i) { return landAt(chain, i).length.aim(); },
        [&](ProfileChain chain, std::size_t i) { return landAt(chain, i).id == id; },
        [&](std::size_t i)
        {
            // A nonempty inner chain always has an explicit or inferred closing land.
            if (!closingId)
                closingId = &inner.at(derivedBoreIndex()).id;
            return *closingId == inner.at(static_cast<qsizetype>(i)).id;
        },
        [&](std::size_t a, std::size_t b)
        {
            return inner.at(static_cast<qsizetype>(a)).id == inner.at(static_cast<qsizetype>(b)).id;
        });
}
TurningProfile::BorePassEnd TurningProfile::borePassEnd(const QString& surface, bool flipped, double noseRadius,
                                                        double trimAllowance) const
{
    const auto [begin, end] = span(surface);
    BorePassEnd result{flipped ? roundTo(total(true) - begin) : end};
    for (qsizetype i = 0; i < inner.size(); ++i)
        if (inner[i].id == surface)
        {
            const int direction = flipped ? -1 : 1;
            const auto next = i + direction;
            if (next < 0 || next >= inner.size())
            {
                if (!flipped)
                    result.depth = roundTo(result.depth + trimAllowance);
            }
            else if (inner[next].diameter.aim() > inner[i].diameter.aim())
            {
                // A virtual sharp tip must pass the step by R for its cylindrical tangent to reach it.
                result.runout = std::ceil(noseRadius * 1000 - 1.e-8) / 1000;
                auto lastOpen = next;
                for (auto j = next + direction; j >= 0 && j < inner.size(); j += direction)
                {
                    if (inner[j].diameter.aim() < inner[i].diameter.aim())
                        break;
                    lastOpen = j;
                }
                const auto [openBegin, openEnd] = span(inner[lastOpen].id);
                result.availableRunout = flipped ? roundTo(begin - openBegin) : roundTo(openEnd - end);
                result.depth = roundTo(result.depth + result.runout);
            }
            break;
        }
    return result;
}
void TurningProfile::resolveSizes()
{
    for (auto* chain : {&outer, &inner})
        for (auto& l : *chain)
        {
            applyGrade(l.diameter, true, chain == &inner);
            if (chain == &outer || !derivedBoreLength(l.id))
                applyGrade(l.length, false, false);
        }
    if (!inner.isEmpty())
    {
        auto& remainder = inner[derivedBoreIndex()];
        double length = total();
        for (const auto& segment : inner)
            if (segment.id != remainder.id)
                length -= segment.length.nominal;
        remainder.length = {roundTo(length), 0, 0, {}};
    }
}
std::optional<TurningProfile> TurningProfile::movedEdge(const QString& id, bool diameter, double nominal) const
{
    if (!std::isfinite(nominal) || nominal < .001 || nominal > 10000 || (!diameter && derivedBoreLength(id)))
        return {};
    auto result = *this;
    auto* chain = &result.outer;
    auto indexOf = [&](const QVector<Land>& lands)
    {
        return std::find_if(lands.cbegin(), lands.cend(), [&](const Land& l) { return l.id == id; }) - lands.cbegin();
    };
    auto index = indexOf(*chain);
    if (index == chain->size())
    {
        chain = &result.inner;
        index = indexOf(*chain);
        if (index == chain->size())
            return {};
    }
    auto& picked = (*chain)[index];
    if (diameter)
        picked.diameter.nominal = nominal;
    else
    {
        // Bore dimensions on either side of the dependent segment run in opposite directions.
        // Transfer the length between immediate neighbours, including the dependent one.
        const auto delta = nominal - picked.length.nominal;
        picked.length.nominal = nominal;
        const auto adjacent = index + ((chain == &result.inner && index > derivedBoreIndex()) ? -1 : 1);
        if (adjacent < chain->size())
        {
            auto& neighbour = (*chain)[adjacent].length;
            neighbour.nominal = roundTo(neighbour.nominal - delta);
        }
        else if (!result.inner.isEmpty())
        {
            // Moving the free end changes the last OD and the last bore by the same amount.
            auto& bore = result.inner.last().length;
            bore.nominal = roundTo(bore.nominal + delta);
        }
    }
    try
    {
        result.resolveSizes();
    }
    catch (const std::exception&)
    {
        return {};
    }
    for (const auto* lands : {&result.outer, &result.inner})
        for (const auto& land : *lands)
            if (land.length.nominal < .001 || land.length.nominal > 10000)
                return {};
    double a = 0;
    for (const auto& od : std::as_const(result.outer))
    {
        const double end = roundTo(a + od.length.nominal);
        double b = 0;
        for (const auto& bore : std::as_const(result.inner))
        {
            const double last = roundTo(b + bore.length.nominal);
            if (a <= last && b <= end && bore.diameter.nominal >= od.diameter.nominal)
                return {};
            b = last;
        }
        a = end;
    }
    if (!profileChamferProblems(result).isEmpty())
        return {};
    return result;
}
QJsonObject TurningProfile::json() const
{
    const auto lands = [](const QVector<Land>& chain)
    {
        QJsonArray a;
        for (const auto& l : chain)
        {
            QJsonObject entry{{"id", l.id}, {"diameter", encodeSize(l.diameter)}, {"length", encodeSize(l.length)}};
            if (!l.name.isEmpty())
                entry.insert("name", l.name);
            const auto writeChamfer = [&](const char* key, const Chamfer& chamfer)
            {
                if (chamfer.present())
                    entry.insert(key, QJsonObject{{"axial", chamfer.axial}, {"radial", chamfer.radial}});
            };
            writeChamfer("frontChamfer", l.frontChamfer);
            writeChamfer("backChamfer", l.backChamfer);
            a.append(entry);
        }
        return a;
    };
    QJsonArray library, route;
    for (const auto& t : tools)
    {
        QJsonObject entry{{"id", t.id},
                          {"name", t.name},
                          {"internal", t.internal},
                          {"number", t.number},
                          {"corrector", t.corrector},
                          {"minBore", t.minBore},
                          {"reach", t.reach},
                          {"noseRadius", t.noseRadius}};
        if (t.grooveWidth > 0)
            entry.insert("grooveWidth", t.grooveWidth);
        if (t.drill)
            entry.insert("drill", QJsonObject{{"diameter", t.drill->diameter}, {"angle", t.drill->angle}});
        library.append(entry);
    }
    for (const auto& c : cuts)
    {
        QJsonObject entry{{"surface", c.surface}, {"setup", c.setup}, {"tool", c.tool},
                          {"finishPass", c.finishPass}, {"depth", c.depth}, {"feed", c.feed},
                          {"finishFeed", c.finishFeed}, {"speed", c.speed}};
        if (!c.finishTool.isEmpty())
            entry.insert("finishTool", c.finishTool);
        if (c.fixedRpm)
            entry.insert("fixedRpm", c.fixedRpm);
        route.append(entry);
    }
    QJsonObject data{{"outer", lands(outer)}, {"inner", lands(inner)}, {"tools", library}, {"cuts", route}};
    if (!drilling.tool.isEmpty() || drilling.feed != 0 || drilling.rpm != 0 || drilling.speed != 0)
    {
        QJsonObject entry{{"tool", drilling.tool}, {"feed", drilling.feed}, {"rpm", drilling.rpm}};
        if (drilling.speed != 0)
            entry.insert("speed", drilling.speed);
        data.insert("drilling", entry);
    }
    if (!derivedBoreId.isEmpty())
        data.insert("derivedBoreId", derivedBoreId);
    if (firstEndLeft)
        data.insert("firstEndLeft", true);
    if (!leftFaceName.isEmpty())
        data.insert("leftFaceName", leftFaceName);
    if (!rightFaceName.isEmpty())
        data.insert("rightFaceName", rightFaceName);
    return data;
}
TurningProfile TurningProfile::fromJson(const QJsonObject& o)
{
    TurningProfile pr;
    if (o.contains("leftFaceName"))
        pr.leftFaceName = stringValue(o, "leftFaceName");
    if (o.contains("rightFaceName"))
        pr.rightFaceName = stringValue(o, "rightFaceName");
    pr.firstEndLeft = o.contains("firstEndLeft") && flag(o, "firstEndLeft");
    if (o.contains("derivedBoreId"))
        pr.derivedBoreId = stringValue(o, "derivedBoreId");
    const auto readLands = [&](const char* key)
    {
        QVector<Land> result;
        for (const auto& item : list(o, key))
        {
            const auto l = item.toObject();
            const auto readChamfer = [&](const char* key) -> Chamfer
            {
                if (!l.contains(key))
                    return {};
                const auto shape = l.value(key).toObject();
                const Chamfer value{numeric(shape, "axial"), numeric(shape, "radial")};
                if (!value.present())
                    invalid("Катеты фаски должны быть положительными.");
                return value;
            };
            result.append({stringValue(l, "id"), decodeSize(l["diameter"].toObject()),
                           decodeSize(l["length"].toObject()),
                           l.contains("name") ? stringValue(l, "name") : QString(),
                           readChamfer("frontChamfer"), readChamfer("backChamfer")});
        }
        return result;
    };
    pr.outer = readLands("outer");
    pr.inner = readLands("inner");
    for (const auto& item : list(o, "tools"))
    {
        const auto t = item.toObject();
        pr.tools.append({stringValue(t, "id"), stringValue(t, "name"), flag(t, "internal"), whole(t, "number"),
                         whole(t, "corrector"), numeric(t, "minBore"), numeric(t, "reach"),
                         t.contains("noseRadius") ? numeric(t, "noseRadius") : .4,
                         t.contains("grooveWidth") ? numeric(t, "grooveWidth") : 0});
        if (t.contains("drill"))
        {
            const auto d = t.value("drill").toObject();
            pr.tools.last().drill = ProfileTool::DrillPoint{numeric(d, "diameter"), numeric(d, "angle")};
        }
    }
    if (o.contains("drilling"))
    {
        const auto d = o.value("drilling").toObject();
        const int rpm = d.value("rpm").toInt(-1);
        if (rpm < 0)
            invalid("Для сверления задайте обороты целым числом.");
        pr.drilling = {stringValue(d, "tool"), numeric(d, "feed"), rpm, d.contains("speed") ? numeric(d, "speed") : 0.};
    }
    for (const auto& item : list(o, "cuts"))
    {
        const auto c = item.toObject();
        const int rpm = c.contains("fixedRpm") ? c.value("fixedRpm").toInt(-1) : 0;
        if (rpm < 0)
            invalid("Обороты поверхности должны быть целым неотрицательным числом.");
        pr.cuts.append({stringValue(c, "surface"), stringValue(c, "setup"), stringValue(c, "tool"),
                        flag(c, "finishPass"), numeric(c, "depth"), numeric(c, "feed"), numeric(c, "finishFeed"),
                        numeric(c, "speed"), c.contains("finishTool") ? stringValue(c, "finishTool") : QString{}, rpm});
    }
    pr.orderCuts();
    return pr;
}
bool canApproach(const TurningProfile& p, const QString& id, const QString& setup)
{
    if (setup != "010" && setup != "020")
        return false;
    if (id == "front" || p.externalGroove(id))
        return setup == "010";
    if (id == "back")
        return setup == "020";
    for (const auto* chain : {&p.outer, &p.inner})
        for (qsizetype i = 0; i < chain->size(); ++i)
        {
            const auto& l = chain->at(i);
            if (l.id != id)
                continue;
            const auto obstructs = [&](const Land& other)
            {
                return chain == &p.outer ? other.diameter.aim() > l.diameter.aim() + .00001
                                         : other.diameter.aim() < l.diameter.aim() - .00001;
            };
            return setup == "010" ? std::none_of(chain->begin(), chain->begin() + i, obstructs)
                                  : std::none_of(chain->begin() + i + 1, chain->end(), obstructs);
        }
    return false;
}
QString accessibleSetup(const TurningProfile& p, const QString& id)
{
    if (canApproach(p, id, "010"))
        return "010";
    if (canApproach(p, id, "020"))
        return "020";
    return {};
}
bool TurningProfile::continuesToPartingPlane(const SurfaceCut& cut) const
{
    if (cut.setup != "010" || outer.isEmpty())
        return false;
    if (outer.last().id == cut.surface)
        return true;
    for (qsizetype i = 0; i + 1 < outer.size(); ++i)
        if (outer[i].id == cut.surface)
        {
            // The whole remaining blank must fit inside this diameter; otherwise extending would gouge another land.
            if (!canApproach(*this, cut.surface, "020"))
                return false;
            return std::any_of(cuts.cbegin(), cuts.cend(), [&](const SurfaceCut& next)
                               { return next.surface == outer[i + 1].id && next.setup == "020"; });
        }
    return false;
}
void proposeRoute(TurningProfile& pr, const Parameters& p)
{
    // Start with one tool per type. A separate finishing tool can be assigned per surface.
    pr.tools = {{"outside", "Наружный проходной резец", false, 1, 1, 0, 0}};
    if (!pr.inner.isEmpty())
        pr.tools.append({"boring", "Расточная оправка Ø32", true, 2, 1, 40, 125});
    if (std::any_of(pr.outer.begin(), pr.outer.end(), [&](const Land& l) { return pr.externalGroove(l.id); }))
        pr.tools.append({"grooving", "Наружный канавочный резец", false, 4, 1, 0, 12, .2, 3});
    pr.cuts.clear();
    auto add = [&](const QString& id, bool internal)
    {
        auto side = accessibleSetup(pr, id);
        if (internal && side == "010" && canApproach(pr, id, "020"))
        {
            const auto* boring = pr.tool("boring");
            const auto fits = [&](bool flipped)
            {
                const auto pass = pr.borePassEnd(id, flipped, boring->noseRadius, p.n("trimAllowance"));
                return pass.depth <= boring->reach + 1.e-8 && pass.runout <= pass.availableRunout + 1.e-8;
            };
            if (!fits(false) && fits(true))
                side = "020";
        }
        pr.cuts.append({id, side,
                        internal                ? "boring"
                        : pr.externalGroove(id) ? "grooving"
                                                : "outside",
                        true, p.n(internal ? "depthInside" : "depthOutside"), p.n("feedRough"), p.n("feedFinish"),
                        p.n("cuttingSpeed")});
    };
    add("front", false);
    for (const auto* chain : {&pr.outer, &pr.inner})
        for (const auto& land : *chain)
            add(land.id, chain == &pr.inner);
    add("back", false);
    pr.orderCuts();
}

void TurningProfile::orderCuts()
{
    for (auto& cut : cuts)
    {
        if (land(cut.surface) && !canApproach(*this, cut.surface, cut.setup))
        {
            const auto reachable = accessibleSetup(*this, cut.surface);
            if (!reachable.isEmpty())
                cut.setup = reachable;
        }
    }
    // Build the turning envelope first. Equal diameters progress from the working face.
    struct Surface
    {
        int group;
        double diameter;
        qsizetype index;
    };
    QHash<QString, Surface> surfaces;
    surfaces.insert("front", {0, 0, 0});
    surfaces.insert("back", {0, 0, 0});
    for (const auto* chain : {&outer, &inner})
        for (qsizetype i = 0; i < chain->size(); ++i)
        {
            const auto& land = chain->at(i);
            const bool inside = chain == &inner;
            surfaces.insert(land.id, {inside ? 2 : 1, (inside ? 1 : -1) * land.diameter.aim(), i});
        }
    const auto order = [&](const SurfaceCut& cut)
    {
        const auto key = surfaces.value(cut.surface, {3, 0, 0});
        return std::tuple(cut.setup, key.group, key.diameter, cut.setup == "020" ? -key.index : key.index, cut.surface);
    };
    std::stable_sort(cuts.begin(), cuts.end(),
                     [&](const SurfaceCut& a, const SurfaceCut& b) { return order(a) < order(b); });
}

void TurningProfile::reverseGeometry()
{
    for (auto* lands : {&outer, &inner})
    {
        std::reverse(lands->begin(), lands->end());
        for (auto& land : *lands)
            std::swap(land.frontChamfer, land.backChamfer);
    }
}
void TurningProfile::changeFirstEnd(const Parameters& p)
{
    const auto originalTools = tools;
    const auto originalCuts = cuts;
    firstEndLeft = !firstEndLeft;
    reverseGeometry();
    resolveSizes();
    proposeRoute(*this, p);
    tools = originalTools;
    for (auto& cut : cuts)
    {
        const auto physical = cut.surface == "front"  ? QString("back")
                              : cut.surface == "back" ? QString("front")
                                                      : cut.surface;
        const auto previous = std::find_if(originalCuts.cbegin(), originalCuts.cend(),
                                           [&](const SurfaceCut& c) { return c.surface == physical; });
        if (previous != originalCuts.cend())
        {
            const auto surface = cut.surface;
            const auto setup = cut.setup;
            cut = *previous;
            cut.surface = surface;
            cut.setup = setup;
        }
    }
    orderCuts();
}
double TurningProfile::largestOuterLimit() const
{
    double limit = 0;
    for (const auto& land : outer)
        limit = std::max(limit, land.diameter.nominal + land.diameter.upper);
    return limit;
}
double TurningProfile::smallestBoreTarget() const
{
    if (inner.isEmpty())
        return 0;
    double bore = inner.front().diameter.aim();
    for (const auto& land : inner)
        bore = std::min(bore, land.diameter.aim());
    return bore;
}
double TurningProfile::suggestedOpening() const
{
    return std::max(0., std::floor(smallestBoreTarget() - ProfileBoreStockAllowance));
}
QString drillName(double diameter)
{
    return "Сверло Ø" + localized(diameter);
}
void proposeInitialStock(TurningProfile& pr, Parameters& p)
{
    // Only on a fresh import. Resolving a saved project must never replace its stock or drill.
    p.set("autoStockDiameter", true);
    p.set("autoStockBore", pr.inner.isEmpty());
    p.set("stockBore", 0.);
    if (pr.inner.isEmpty())
        return;

    // Offer a project copy of the largest standard drill leaving the boring allowance.
    // The usual reach, entry clearance and clamping checks still apply.
    const auto limit = pr.suggestedOpening();
    const auto next = std::ranges::upper_bound(StandardDrillDiameters, limit);
    if (next == std::begin(StandardDrillDiameters))
        return;
    const double d = *std::prev(next);
    pr.tools.append({"axial", drillName(d), false, 3, 1, 0, StandardDrillReach, .4, 0,
                     ProfileTool::DrillPoint{d, StandardDrillAngle}});
    pr.drilling = {"axial", .12, 340};
}
bool TurningProfile::matchesToolType(const QString& id, const ProfileTool& t) const
{
    if (t.drill || id == "drill")
        return t.drill && id == "drill";
    const bool bore = std::any_of(inner.cbegin(), inner.cend(), [&](const Land& l) { return l.id == id; });
    return t.internal == bore && (t.grooveWidth > 0) == externalGroove(id);
}
ToolDemand toolDemand(const TurningProfile& pr, const SurfaceCut& cut, const ProfileTool& t,
                      const Parameters& p, const QHash<QString, SplitBore>& split)
{
    const auto* land = pr.land(cut.surface);
    if (!land)
        return {};
    if (t.internal)
    {
        const auto depths = split.constFind(cut.surface);
        if (depths != split.cend())
            return {std::max(depths->frontDepth, depths->backDepth)};
        return {pr.borePassEnd(cut.surface, cut.setup == "020", t.noseRadius, p.n("trimAllowance")).depth};
    }
    if (t.grooveWidth <= 0)
        return {};
    const auto [start, end] = pr.span(cut.surface);
    return {(p.n("stockDiameter") - land->diameter.aim()) / 2, roundTo(end - start)};
}
static QStringList toolSetupProblems(const TurningProfile& pr, const SurfaceCut& cut, const ProfileTool& tool,
                                     const Parameters& p, const Calculations& c, bool reportMissingGrip)
{
    const bool flipped = cut.setup == "020";
    const auto [start, end] = pr.span(cut.surface);
    double depth = flipped ? roundTo(c.targetLength - start) : end;
    QStringList problems;
    if (tool.internal)
    {
        const auto pass = pr.borePassEnd(cut.surface, flipped, tool.noseRadius, p.n("trimAllowance"));
        depth = pass.depth;
        if (pass.runout > pass.availableRunout + 1.e-8)
            problems << QString("для выхода вершины нужно %1 мм, доступно %2 мм")
                            .arg(localized(pass.runout), localized(pass.availableRunout));
        if (ToolDemand{depth}.tooDeep(tool))
            problems << QString("нужна глубина %1 мм, рабочая глубина оправки T%2 — %3 мм, не хватает %4 мм")
                            .arg(localized(depth)).arg(tool.number).arg(localized(tool.reach), localized(depth - tool.reach));
    }
    else if (pr.continuesToPartingPlane(cut))
    {
        depth = c.cutLength;
        if (depth - end + 1.e-8 < tool.noseRadius)
            problems << QString("до плоскости отрезки не хватает места для выхода вершины R%1 мм")
                            .arg(localized(tool.noseRadius));
    }
    if (flipped && c.secondClampEnd <= c.secondClampStart)
    {
        if (reportMissingGrip)
            problems << "нет пояса для закрепления в " + operationNumber(p, "020");
        return problems;
    }
    const double gap = roundTo((flipped ? c.targetLength - c.secondClampEnd : -c.jawsFrontZ) - depth);
    if (gap < 2 - 1.e-8)
        problems << QString("зазор до кулачков %1 мм, требуется не менее 2 мм").arg(localized(gap));
    return problems;
}
QStringList setupProblems(const TurningProfile& pr, const SurfaceCut& cut, const Parameters& p, const Calculations& c,
                          bool reportMissingGrip)
{
    if (!canApproach(pr, cut.surface, cut.setup))
        return {"подход пересекает соседний уступ"};
    if (!pr.land(cut.surface))
        return {};
    QStringList problems;
    for (const auto& id : cut.assignedTools())
    {
        const auto* tool = pr.tool(id);
        if (!tool)
            return {"выберите инструмент для этой поверхности"};
        problems += toolSetupProblems(pr, cut, *tool, p, c, reportMissingGrip);
    }
    problems.removeDuplicates();
    return problems;
}

QHash<QString, SplitBore> splitBores(const TurningProfile& pr, const Parameters& p, const Calculations& c)
{
    QHash<QString, SplitBore> result;
    if (c.secondClampEnd <= c.secondClampStart)
        return result;
    // Leave working reach in reserve, and avoid assigning a token length of new material to either setup.
    constexpr double reachReserve = 2., minimumNewLength = 2.;
    for (const auto& cut : pr.cuts)
    {
        const auto* tool = pr.tool(cut.tool);
        const auto* finish = pr.tool(cut.toolFor(true));
        if (!tool || !finish || !tool->internal || !finish->internal || !tool->fitsStockOpening(c) ||
            !finish->fitsStockOpening(c) ||
            !canApproach(pr, cut.surface, "010") || !canApproach(pr, cut.surface, "020"))
            continue;
        if (setupProblems(pr, cut, p, c).isEmpty())
            continue;
        auto other = cut;
        other.setup = cut.setup == "010" ? "020" : "010";
        if (setupProblems(pr, other, p, c).isEmpty())
            continue;

        // At either end of a stroke the cylindrical contact trails the programmed tip by R.
        // Carry each cylinder one R past the junction. All limits below refer to the programmed tip.
        // Both stages use the same split. Respect the larger nose and the shorter boring bar.
        const double radius = std::ceil(std::max(tool->noseRadius, finish->noseRadius) * 1000 - 1.e-8) / 1000;
        const auto [begin, end] = pr.span(cut.surface);
        const double reach = std::min(tool->reach, finish->reach) - reachReserve;
        const double frontLimit = std::min(reach, -c.jawsFrontZ - 2.);
        const double backLimit = std::min(reach, c.targetLength - c.secondClampEnd - 2.);
        const double endMargin = std::max(minimumNewLength + radius, 2 * radius);
        const double low = std::max(begin + endMargin, c.targetLength - backLimit + 2 * radius);
        const double high = std::min(end - endMargin, frontLimit - 2 * radius);
        const double first = std::ceil(low * 1000 - 1.e-8) / 1000;
        const double last = std::floor(high * 1000 + 1.e-8) / 1000;
        if (first <= last)
        {
            const double joint = std::clamp(roundTo((begin + end) / 2), first, last);
            result.insert(cut.surface, {roundTo(joint + 2 * radius), roundTo(c.targetLength - joint + 2 * radius),
                                        roundTo(2 * radius)});
        }
    }
    return result;
}

static void assignSetups(TurningProfile& pr, const Parameters& p)
{
    const auto canMachine = [&](const SurfaceCut& cut, const Calculations& c)
    {
        for (const auto& id : cut.assignedTools())
        {
            const auto* tool = pr.tool(id);
            if (!tool || !tool->fitsStockOpening(c))
                return false;
        }
        return setupProblems(pr, cut, p, c).isEmpty();
    };
    // Moving an outside cut can also change which finished cylinder is gripped after the flip.
    const auto unavailable = [&](const Calculations& c)
    {
        QSet<QString> failed;
        for (const auto& cut : pr.cuts)
            if (pr.land(cut.surface) && !canMachine(cut, c))
                failed.insert(cut.surface);
        return failed;
    };
    auto failed = unavailable(profileCalculations(p, pr));
    bool improved;
    do
    {
        improved = false;
        for (auto& cut : pr.cuts)
        {
            if (!failed.contains(cut.surface))
                continue;
            const auto old = cut.setup;
            const auto other = old == "010" ? QStringLiteral("020") : QStringLiteral("010");
            if (!canApproach(pr, cut.surface, other))
                continue;
            cut.setup = other;
            const auto fixture = profileCalculations(p, pr);
            if (!canMachine(cut, fixture))
            {
                cut.setup = old;
                continue;
            }
            const auto candidate = unavailable(fixture);
            if (failed.contains(candidate))
            {
                failed = candidate;
                improved = true;
            }
            else
                cut.setup = old;
        }
    } while (improved && !failed.isEmpty());
    pr.orderCuts();
}

Parameters resolveProfile(Parameters p)
{
    auto pr = profileOf(p);
    pr.resolveSizes();
    pr.orderCuts();
    if (pr.outer.isEmpty())
    {
        p.set("turning", pr.json());
        return p;
    }
    if (p.b("autoStockDiameter"))
        p.set("stockDiameter", std::ceil(pr.largestOuterLimit() + ProfileOuterStockAllowance));
    if (p.b("autoStockBore"))
        p.set("stockBore", pr.suggestedOpening());
    assignSetups(pr, p);
    p.set("turning", pr.json());
    const auto c = profileCalculations(p, pr);
    p.set("blankLength", c.rawStockLength);
    p.set("blankOverhang", c.stockOverhang);
    return p;
}
std::optional<Calculations> oppositeGrip(const TurningProfile& pr, const Parameters& p)
{
    auto alternate = pr;
    try
    {
        alternate.changeFirstEnd(p);
        assignSetups(alternate, p);
        return profileCalculations(p, alternate);
    }
    catch (const std::exception&)
    {
        return std::nullopt;
    }
}

static_assert(ProfileGripLength == compute::ProfileGripLength);
using compute::SecondGripFaceClearance;

QString profileGripProblem(const TurningProfile& pr, const Calculations& c, const std::optional<Calculations>& opposite,
                           const QString& second)
{
    QString text = QString("Для зажима детали после переворота (" + second + ") нужно %1 мм одного диаметра. "
                           "Доступно %2 мм, не хватает %3 мм. ")
                       .arg(localized(ProfileGripLength), localized(c.availableSecondGrip),
                            localized(roundTo(ProfileGripLength - c.availableSecondGrip)));
    if (c.firstGripLand >= 0)
    {
        const auto& first = pr.outer[c.firstGripLand];
        const auto& last = pr.outer[c.lastGripLand];
        auto name = pr.label(first.id);
        if (first.id != last.id)
            name += " – " + pr.label(last.id);
        const double length = roundTo(pr.span(last.id).second - last.backChamfer.axial -
                                      pr.span(first.id).first - first.frontChamfer.axial);
        text += QString("Пояс на детали — «%1», Ø%2, длина %3 мм. ")
                    .arg(name, localized(first.diameter.aim()), localized(length));
        if (c.availableSecondGrip < length)
            text += QString("У торца в " + second + " остаются свободными %1 мм. ").arg(localized(SecondGripFaceClearance));
    }
    if (opposite && opposite->secondClampEnd > opposite->secondClampStart)
        return text + "Для этого зажима подходит " + pr.datumCaption(true) + ". Выберите его над схемой или нажмите на сам торец.";
    if (opposite)
        text += QString("Если начать с другого торца, доступно %1 мм. Для этой детали нужна другая схема закрепления.")
                    .arg(localized(opposite->availableSecondGrip));
    else
        text += "Проверить зажим с другого торца по текущей геометрии не удалось.";
    return text;
}
Calculations profileCalculations(const Parameters& p, const TurningProfile& pr)
{
    const auto targetLength = pr.total(true);
    const auto size = [](const ProfileSize& spec) { return compute::SizeSpec{spec.nominal, spec.lower, spec.upper}; };
    const auto chamfer = [](const Chamfer& edge) { return compute::ChamferSpec{edge.axial, edge.radial}; };

    // Keep the first matching interior surface as in TurningProfile::externalGroove,
    // without calculating the diameters of bands that the first-fit algorithm never reaches.
    QHash<QString, std::size_t> grooveCenters;
    for (qsizetype i = 1; i + 1 < pr.outer.size(); ++i)
        if (!grooveCenters.contains(pr.outer[i].id))
            grooveCenters.insert(pr.outer[i].id, static_cast<std::size_t>(i));
    QSet<QString> firstSetupSurfaces;
    for (const auto& cut : pr.cuts)
        if (cut.setup == "010")
            firstSetupSurfaces.insert(cut.surface);

    std::vector<compute::ProfileGripLand> outer;
    outer.reserve(static_cast<std::size_t>(pr.outer.size()));
    for (const auto& land : pr.outer)
    {
        const auto [begin, end] = pr.span(land.id);
        const auto center = grooveCenters.constFind(land.id);
        outer.push_back({begin, end, size(land.diameter), chamfer(land.frontChamfer), chamfer(land.backChamfer),
                         firstSetupSurfaces.contains(land.id), center == grooveCenters.cend()
                             ? std::nullopt : std::optional<std::size_t>(*center)});
    }

    std::optional<compute::ProfileDrillPoint> drill;
    if (pr.needsDrilling(p))
    {
        if (const auto* tool = pr.tool(pr.drilling.tool); tool && tool->drill)
            drill = compute::ProfileDrillPoint{tool->drill->diameter, tool->drill->angle};
    }

    const auto c = compute::calculateProfileSetup({
        .targetLength = targetLength,
        .outer = outer,
        .lastBoreDiameter = pr.inner.isEmpty() ? std::nullopt : std::optional(size(pr.inner.last().diameter)),
        .drill = drill,
        .trimAllowance = p.n("trimAllowance"),
        .cutoffWidth = p.n("cutoffWidth"),
        .frontFacingAllowance = p.n("frontFacingAllowance"),
        .stockDiameter = p.n("stockDiameter"),
        .stockBore = p.n("stockBore"),
        .clearanceX = p.n("clearanceX"),
        .clearanceZ = p.n("clearanceZ"),
        .chuckClearance = p.n("chuckClearance"),
        .inputGripLength = p.n("gripLength"),
        .blankOverhang = p.n("blankOverhang"),
        .blankLength = p.n("blankLength"),
        .autoBlankOverhang = p.b("autoBlankOverhang"),
        .autoBlankLength = p.b("autoBlankLength"),
    });
    return {
        .stockLength = c.stockLength,
        .cutLength = c.cutLength,
        .clearOut = c.clearOut,
        .clearIn = c.clearIn,
        .boreEntryDiameter = c.boreEntryDiameter,
        .drillDepth = c.drillDepth,
        .targetBoreDiameter = c.targetBoreDiameter,
        .targetFlangeDiameter = c.targetFlangeDiameter,
        .targetLength = c.targetLength,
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
        .availableSecondGrip = c.availableSecondGrip,
        .firstGripLand = static_cast<qsizetype>(c.firstGripLand),
        .lastGripLand = static_cast<qsizetype>(c.lastGripLand),
        .softJawPocketDiameter = c.softJawPocketDiameter,
        .softJawPocketDepth = c.softJawPocketDepth,
        .targetBodyDiameter = c.targetBodyDiameter,
    };
}
} // namespace pf
