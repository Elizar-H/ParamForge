#include "turning_profile.h"
#include "card_additions.h"
#include "profile_plan_adapter.h"
#include "tolerances.h"
#include "compute/axial_metric.h"
#include "compute/profile_cut_check.h"
#include "compute/profile_preparation.h"
#include "compute/profile_dimensions.h"
#include "compute/profile_setup.h"
#include <QHash>
#include <QRegularExpression>
#include <algorithm>
#include <iterator>
#include <tuple>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <unordered_map>
#include <utility>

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
std::optional<compute::ProfileGrade> parseProfileGrade(const QString& designation)
{
    if (designation.isEmpty())
        return std::nullopt;
    static const QRegularExpression pattern("^(H|h|JS|js|IT)([6-9]|1[0-6])$");
    const auto match = pattern.match(designation);
    if (!match.hasMatch())
        invalid(QStringLiteral("Недопустимое обозначение допуска для выбранного размера."));
    using Position = compute::TolerancePosition;
    const auto symbol = match.captured(1);
    const auto position = symbol == "H" ? Position::Hole
                          : symbol == "h" ? Position::Shaft
                          : symbol == "JS" ? Position::SymmetricHole
                          : symbol == "js" ? Position::SymmetricShaft
                                           : Position::Standard;
    return compute::ProfileGrade{position, match.captured(2).toInt()};
}

compute::ProfileGeometry sizeGeometry(const TurningProfile& profile, bool needsIdentity)
{
    const auto identity = [&](const QString& id) -> std::string
    {
        if (!needsIdentity || id.isEmpty())
            return {};
        // These keys are only compared for equality. Preserve even unmatched
        // UTF-16 surrogates instead of merging distinct IDs on a UTF-8 replacement.
        const auto* text = id.utf16();
        return {reinterpret_cast<const char*>(text), static_cast<std::size_t>(id.size()) * sizeof(*text)};
    };
    const auto size = [](const ProfileSize& value) { return compute::SizeSpec{value.nominal, value.lower, value.upper}; };
    const auto chain = [&](const QVector<Land>& lands)
    {
        std::vector<compute::AxialLand> result;
        result.reserve(static_cast<std::size_t>(lands.size()));
        for (const auto& land : lands)
            result.push_back({identity(land.id), size(land.diameter), size(land.length), {}, {}});
        return result;
    };
    return {chain(profile.outer), chain(profile.inner), profile.firstEndLeft, identity(profile.derivedBoreId)};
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
    using Chain = compute::ProfileLandChain;
    using Slot = compute::ProfileSizeSlot;
    auto geometry = sizeGeometry(*this, true);
    const auto targetSize = [&](Chain chain, std::size_t index, Slot slot) -> ProfileSize&
    {
        auto& land = (chain == Chain::Outer ? outer : inner)[static_cast<qsizetype>(index)];
        return slot == Slot::Diameter ? land.diameter : land.length;
    };
    compute::resolveProfileDimensions(geometry,
        [&](Chain chain, std::size_t index, Slot slot) { return parseProfileGrade(targetSize(chain, index, slot).grade); },
        [&](const compute::ProfileSizeChange& change)
        {
            auto& size = targetSize(change.chain, change.index, change.slot);
            if (change.source == compute::ProfileSizeSource::ClosingBore)
                size = {change.size.nominal, change.size.lower, change.size.upper, {}};
            else
            {
                size.lower = change.size.lower;
                size.upper = change.size.upper;
            }
        });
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
    if (!compute::editorAllowsNominalProfile(sizeGeometry(result, false)))
        return {};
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
    return compute::detail::largestOuterLimitAt(static_cast<std::size_t>(outer.size()), [&](std::size_t i)
    {
        const auto& diameter = outer.at(static_cast<qsizetype>(i)).diameter;
        return diameter.nominal + diameter.upper;
    });
}
double TurningProfile::smallestBoreTarget() const
{
    return compute::detail::smallestBoreTargetAt(static_cast<std::size_t>(inner.size()),
        [&](std::size_t i) { return inner.at(static_cast<qsizetype>(i)).diameter.aim(); });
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
static compute::ProfileCutCheckInput cutCheckInput(const Parameters& p)
{
    return {p.n("trimAllowance"), p.n("stockDiameter")};
}

ToolDemand toolDemand(const TurningProfile& pr, const SurfaceCut& cut, const ProfileTool& t,
                      const Parameters& p, const QHash<QString, SplitBore>& split)
{
    compute::ProfileBoreSplits nativeSplit;
    nativeSplit.reserve(static_cast<std::size_t>(split.size()));
    for (auto it = split.cbegin(); it != split.cend(); ++it)
        nativeSplit.emplace(it.key().toStdString(), compute::ProfileSplitBore{it->frontDepth, it->backDepth, it->overlap});
    const auto demand = compute::toolDemand(makeProfilePlanModel(pr, false), makeProfilePlanCut(cut),
                                             makeProfilePlanTool(t), cutCheckInput(p), nativeSplit);
    return {demand.depth, demand.grooveWidth};
}

static QString profileCutIssueText(const compute::ProfileCutIssue& issue, const Parameters& p)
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

QStringList setupProblems(const TurningProfile& pr, const SurfaceCut& cut, const Parameters& p, const Calculations& c,
                          bool reportMissingGrip)
{
    const auto issues = compute::setupProblems(makeProfilePlanModel(pr, false), makeProfilePlanCut(cut),
                                               cutCheckInput(p), makeProfileStock(c), reportMissingGrip);
    QStringList problems;
    problems.reserve(static_cast<qsizetype>(issues.size()));
    for (const auto& issue : issues)
        problems.append(profileCutIssueText(issue, p));
    problems.removeDuplicates();
    return problems;
}

QHash<QString, SplitBore> splitBores(const TurningProfile& pr, const Parameters& p, const Calculations& c)
{
    const auto split = compute::splitBores(makeProfilePlanModel(pr, false), cutCheckInput(p), makeProfileStock(c));
    QHash<QString, SplitBore> result;
    result.reserve(static_cast<qsizetype>(split.size()));
    for (const auto& [surface, joint] : split)
        result.insert(QString::fromStdString(surface), {joint.frontDepth, joint.backDepth, joint.overlap});
    return result;
}

static compute::ProfileBlankInput blankInput(const Parameters& p)
{
    return {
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
}

static void restoreProfileCutOrder(TurningProfile& pr, const std::vector<compute::ProfilePlanCut>& cuts)
{
    // Reuse the original Qt records so names, identifiers and dormant fields
    // are not normalized by encoding them back from the calculation model.
    std::unordered_map<std::string, std::vector<qsizetype>> bySurface;
    bySurface.reserve(static_cast<std::size_t>(pr.cuts.size()));
    for (qsizetype i = 0; i < pr.cuts.size(); ++i)
        bySurface[pr.cuts[i].surface.toStdString()].push_back(i);

    QVector<SurfaceCut> ordered;
    ordered.reserve(static_cast<qsizetype>(cuts.size()));
    for (const auto& cut : cuts)
    {
        auto& candidates = bySurface.at(cut.surface);
        if (candidates.empty())
            throw std::logic_error("Порядок переходов не соответствует исходным поверхностям.");
        auto chosen = candidates.begin();
        if (candidates.size() > 1)
        {
            const auto same = std::ranges::find_if(candidates, [&](qsizetype index)
            {
                const auto old = makeProfilePlanCut(pr.cuts[index]);
                return old.tool == cut.tool && old.finishPass == cut.finishPass && old.depth == cut.depth &&
                       old.feed == cut.feed && old.finishFeed == cut.finishFeed && old.speed == cut.speed &&
                       old.finishTool == cut.finishTool && old.fixedRpm == cut.fixedRpm;
            });
            if (same != candidates.end())
                chosen = same;
        }
        auto record = pr.cuts[*chosen];
        candidates.erase(chosen);
        if (record.setup.toStdString() != cut.setup)
            record.setup = QString::fromStdString(cut.setup);
        ordered.append(std::move(record));
    }
    pr.cuts = std::move(ordered);
}

static void assignSetups(TurningProfile& pr, const Parameters& p)
{
    auto model = makeProfilePlanModel(pr);
    compute::assignProfileSetups(model, blankInput(p));
    restoreProfileCutOrder(pr, model.cuts);
}

Parameters resolveProfile(Parameters p)
{
    auto pr = profileOf(p);
    pr.resolveSizes();
    const auto prepared = compute::resolveProfileBlank(makeProfilePlanModel(pr), blankInput(p));
    restoreProfileCutOrder(pr, prepared.model.cuts);
    if (pr.outer.isEmpty())
    {
        p.set("turning", pr.json());
        return p;
    }
    if (prepared.blank.autoStockDiameter)
        p.set("stockDiameter", prepared.blank.stockDiameter);
    if (prepared.blank.autoStockBore)
        p.set("stockBore", prepared.blank.stockBore);
    p.set("turning", pr.json());
    p.set("blankLength", prepared.blank.blankLength);
    p.set("blankOverhang", prepared.blank.blankOverhang);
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
    const auto c = compute::profileSetupFor(makeProfilePlanModel(pr), blankInput(p));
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
