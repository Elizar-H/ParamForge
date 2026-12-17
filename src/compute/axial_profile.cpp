#include "axial_profile.h"
#include "numerics.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>

namespace pf::compute
{
namespace
{
std::optional<std::size_t> derivedBoreIndex(const ProfileGeometry& profile)
{
    if (profile.inner.empty())
        return std::nullopt;
    if (!profile.derivedBoreId.empty())
        for (std::size_t i = 0; i < profile.inner.size(); ++i)
            if (profile.inner[i].id == profile.derivedBoreId)
                return i;
    // Older projects specify depths from the physical right face of the drawing.
    return profile.firstEndLeft ? 0 : profile.inner.size() - 1;
}
bool sameRadius(double a, double b)
{
    // Preserve Qt's double relative comparison, including its behavior at zero.
    return std::abs(a - b) * 1000000000000. <= std::min(std::abs(a), std::abs(b));
}
}

double SizeSpec::aim() const
{
    return target(nominal, lower, upper);
}
double axialTotal(const ProfileGeometry& profile, bool calculated)
{
    double sum = 0;
    for (const auto& l : profile.outer)
        sum += calculated ? l.length.aim() : l.length.nominal;
    return roundTo(sum);
}
std::pair<double, double> axialSpan(const ProfileGeometry& profile, std::string_view surface)
{
    const auto derived = derivedBoreIndex(profile);
    for (const auto* chain : {&profile.outer, &profile.inner})
    {
        double start = 0;
        for (const auto& l : *chain)
        {
            double length = l.length.aim();
            if (chain == &profile.inner && derived && profile.inner[*derived].id == l.id)
            {
                length = axialTotal(profile, true);
                for (const auto& other : profile.inner)
                    if (other.id != l.id)
                        length -= other.length.aim();
            }
            const auto end = roundTo(start + length);
            if (l.id == surface)
                return {start, end};
            start = end;
        }
    }
    return {};
}
bool isSelectableSurface(bool face, double z0, double z1)
{
    // A neck or bore refers to its cylinder; the adjacent radial shoulder is a different face.
    return face || z0 != z1;
}
Outline profileOutline(const ProfileGeometry& profile, bool calculated)
{
    Outline result;
    if (profile.outer.empty())
        return result;
    // A shoulder belongs to the smaller OD or the larger bore, in either setup.
    const auto shoulderId = [](const AxialLand& a, const AxialLand& b, bool inside = false)
    {
        return ((a.diameter.aim() < b.diameter.aim()) != inside ? a.id : b.id) + "/shoulder";
    };
    auto edge = [&](const Point& start, const std::string& id)
    {
        result.points.push_back(start);
        result.surfaces.push_back(id);
    };
    const auto diameter = [&](const AxialLand& l) { return (calculated ? l.diameter.aim() : l.diameter.nominal) / 2; };
    double z = 0;
    const auto appendLand = [&](const AxialLand& land, double endZ, bool inside, const std::string& shoulder)
    {
        const double r = diameter(land);
        const double direction = inside ? 1. : -1.;
        const auto& start = inside ? land.backChamfer : land.frontChamfer;
        const auto& end = inside ? land.frontChamfer : land.backChamfer;
        if (start.present())
            edge({z, r + direction * start.radial}, land.id + (inside ? "/backChamfer" : "/frontChamfer"));
        edge({z + direction * start.axial, r}, land.id);
        if (end.present())
            edge({endZ - direction * end.axial, r}, land.id + (inside ? "/frontChamfer" : "/backChamfer"));
        edge({endZ, r + direction * end.radial}, shoulder);
        z = endZ;
    };
    for (std::size_t i = 0; i < profile.outer.size(); ++i)
    {
        const auto& l = profile.outer[i];
        appendLand(l, z - (calculated ? l.length.aim() : l.length.nominal), false,
                   i + 1 < profile.outer.size() ? shoulderId(l, profile.outer[i + 1]) : std::string("back"));
    }
    if (profile.inner.empty())
    {
        edge({z, 0}, {});
        edge({0, 0}, "front");
    }
    else
        for (std::size_t i = profile.inner.size(); i-- > 0;)
        {
            const auto& l = profile.inner[i];
            appendLand(l, calculated ? -axialSpan(profile, l.id).first : z + l.length.nominal, true,
                       i > 0 ? shoulderId(l, profile.inner[i - 1], true) : std::string("front"));
        }
    return result;
}
std::vector<Segment> sectionProjectionEdges(const ProfileGeometry& profile, bool calculated)
{
    std::vector<Segment> edges;
    double z = 0, previousRadius = 0;
    for (const auto& land : profile.inner)
    {
        const double radius = (calculated ? land.diameter.aim() : land.diameter.nominal) / 2;
        const double frontRadius = radius + land.frontChamfer.radial;
        if (!sameRadius(previousRadius, frontRadius))
        {
            const double opening = previousRadius > 0 ? std::min(previousRadius, frontRadius) : frontRadius;
            edges.push_back({{z, opening}, {z, -opening}});
        }
        if (land.frontChamfer.present())
            edges.push_back({{z - land.frontChamfer.axial, radius}, {z - land.frontChamfer.axial, -radius}});
        z = calculated ? -axialSpan(profile, land.id).second : z - land.length.nominal;
        if (land.backChamfer.present())
            edges.push_back({{z + land.backChamfer.axial, radius}, {z + land.backChamfer.axial, -radius}});
        previousRadius = radius + land.backChamfer.radial;
    }
    if (!profile.inner.empty())
        edges.push_back({{z, previousRadius}, {z, -previousRadius}});
    return edges;
}
Outline sleeveOutline(const SleeveGeometry& sleeve)
{
    const auto [length, flange, body, bore, cb, width, depth] = sleeve;
    return {{{0, flange / 2},     {-width, flange / 2}, {-width, body / 2}, {-length, body / 2},
             {-length, bore / 2}, {-depth, bore / 2},   {-depth, cb / 2},   {0, cb / 2}},
            {"flangeDiameter", "bodyDiameter/shoulder", "bodyDiameter", "back", "boreDiameter",
             "counterboreDiameter/shoulder", "counterboreDiameter", "front"}};
}
std::vector<Segment> sectionProjectionEdges(const SleeveGeometry& sleeve)
{
    const auto length = sleeve.length;
    const auto depth = sleeve.counterboreDepth;
    const auto bore = sleeve.boreDiameter / 2;
    const auto counterbore = sleeve.counterboreDiameter / 2;
    return {
        {{-length, bore}, {-length, -bore}}, {{-depth, bore}, {-depth, -bore}}, {{0, counterbore}, {0, -counterbore}}};
}
// Stock after facing and axial drilling, before the bore is enlarged by a bar.
Outline drilledStock(double stockDiameter, double boreEntryDiameter, double stockLength, double cutLength, double drillDepth)
{
    const double r = stockDiameter / 2, hole = boreEntryDiameter / 2;
    if (!(hole > 0 && hole < r && cutLength > 0 && drillDepth > cutLength && drillDepth < stockLength))
        return {};
    return {{{0, r}, {-stockLength, r}, {-stockLength, 0}, {-drillDepth, 0},
             {-cutLength, hole}, {0, hole}}, {{}, {}, {}, "drill/tip", "drill", {}}};
}
} // namespace pf::compute
