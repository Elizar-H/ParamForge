#include "axial_profile.h"
#include "axial_metric.h"
#include "numerics.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace pf::compute
{
namespace
{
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
bool ProfileDrillPoint::valid() const
{
    return angle >= .01 && angle <= 179.99 && diameter >= .001 && diameter <= 10000;
}
double ProfileDrillPoint::tipLength() const
{
    return diameter / (2 * std::tan(angle * std::numbers::pi / 360.));
}
double ProfileDrillPoint::programmedTipLength() const
{
    // Do not leave a lip at the full-diameter depth on the 0.001-mm NC grid.
    return std::ceil(tipLength() * 1000. - 1.e-8) / 1000.;
}

double boreDepth(const ProfileGeometry& profile, bool calculated)
{
    return detail::sumAxialLengths(profile.inner.size(), [&](std::size_t i)
    {
        const auto& length = profile.inner[i].length;
        return calculated ? length.aim() : length.nominal;
    });
}
double axialTotal(const ProfileGeometry& profile, bool calculated)
{
    return detail::sumAxialLengths(profile.outer.size(), [&](std::size_t i)
    {
        const auto& length = profile.outer[i].length;
        return calculated ? length.aim() : length.nominal;
    });
}
std::pair<double, double> axialSpan(const ProfileGeometry& profile, std::string_view surface)
{
    using detail::ProfileChain;
    const auto derived = detail::findDerivedBoreIndex(
        profile.inner.size(), profile.firstEndLeft, !profile.derivedBoreId.empty(),
        [&](std::size_t i) { return profile.inner[i].id == profile.derivedBoreId; });
    const auto landAt = [&](ProfileChain chain, std::size_t i) -> const AxialLand&
    {
        return (chain == ProfileChain::outer ? profile.outer : profile.inner)[i];
    };
    return detail::findAxialSpan(
        profile.outer.size(), profile.inner.size(),
        [&](ProfileChain chain, std::size_t i) { return landAt(chain, i).length.aim(); },
        [&](ProfileChain chain, std::size_t i) { return landAt(chain, i).id == surface; },
        [&](std::size_t i) { return !profile.blind && derived && profile.inner[*derived].id == profile.inner[i].id; },
        [&](std::size_t a, std::size_t b) { return profile.inner[a].id == profile.inner[b].id; },
        profile.blind && profile.firstEndLeft);
}
double BoreArcGeometry::radiusAt(double depth) const
{
    const double d = depth - centerDepth;
    return centerR + std::sqrt(std::max(0., radius * radius - d * d));
}

std::optional<BoreArcGeometry> boreArcGeometry(const ProfileGeometry& profile, bool calculated)
{
    if (profile.inner.size() != 2)
        return {};
    const bool rear = profile.inner.back().boreArc.present();
    const auto& mouth = profile.inner[rear];
    const auto& through = profile.inner[!rear];
    const auto [width, radius] = mouth.boreArc;
    if (through.boreArc.present() || width <= 0 || radius <= 0 || width != roundTo(width) ||
        radius != roundTo(radius) || !std::isfinite(width) || !std::isfinite(radius))
        return {};
    const auto size = [calculated](const SizeSpec& s) { return calculated ? s.aim() : s.nominal; };
    const double entry = size(mouth.diameter) / 2, exit = size(through.diameter) / 2;
    const double end = size(mouth.length), start = roundTo(end - width);
    const double drop = entry - exit, chord = std::hypot(width, drop);
    if (!(exit > 0 && drop > 0 && chord < 2 * radius &&
          start > (rear ? mouth.backChamfer : mouth.frontChamfer).axial &&
          !(rear ? mouth.frontChamfer : mouth.backChamfer).present() &&
          !(rear ? through.backChamfer : through.frontChamfer).present()))
        return {};
    // The center lies below the chord. The crown must lie strictly inside the recess.
    const double h = std::sqrt(radius * radius - chord * chord / 4) / chord;
    const double depth = start + width / 2 - h * drop;
    const double center = (entry + exit) / 2 - h * width;
    // The *center* may be on or across the spindle axis. Only the trimmed
    // upper branch is cut, and its minimum radius is the positive exit.
    if (!(depth > start && depth < end && std::isfinite(center) && center < exit))
        return {};
    return BoreArcGeometry{start, end, entry, exit, depth, center, radius};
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
    const auto boreArc = boreArcGeometry(profile, calculated);
    const auto appendLand = [&](const AxialLand& land, double endZ, bool inside, const std::string& shoulder)
    {
        const double r = diameter(land);
        const double direction = inside ? 1. : -1.;
        const auto& start = inside ? land.backChamfer : land.frontChamfer;
        const auto& end = inside ? land.frontChamfer : land.backChamfer;
        // Only a drawing mesh. STEP and the tool path use the analytical circle.
        if (inside && land.boreArc.present() && boreArc)
        {
            const auto& a = *boreArc;
            const bool rear = &land == &profile.inner.back();
            const auto plane = [&](double depth) { return rear ? z + depth : endZ - depth; };
            if (rear)
            {
                if (start.present())
                    edge({z, r + start.radial}, land.id + "/backChamfer");
                edge({z + start.axial, r}, land.id);
            }
            const auto arcId = land.id + "/boreArc";
            // Include the deepest radius exactly, even when the sides are unequal.
            const auto draw = [&](double first, double last)
            {
                constexpr int count = 32;
                for (int j = 0; j < count; ++j)
                {
                    const double d = std::lerp(first, last, double(j) / count);
                    edge({plane(d), a.radiusAt(d)}, arcId);
                }
            };
            const auto first = result.points.size();
            draw(rear ? a.start : a.end, a.centerDepth);
            draw(a.centerDepth, rear ? a.end : a.start);
            result.arcs.push_back({first, result.points.size() - first, {plane(a.centerDepth), a.centerR}});
            if (!rear)
            {
                edge({plane(a.start), r}, land.id);
                if (end.present())
                    edge({endZ - end.axial, r}, land.id + "/frontChamfer");
                edge({endZ, r + end.radial}, shoulder);
            }
            z = endZ;
            return;
        }
        if (!inside && land.shoulderRadius > 0)
        {
            const bool reverse = &land != &profile.outer.front();
            const double radius = land.shoulderRadius;
            const double centerZ = reverse ? z - radius : endZ + radius;
            if (!reverse)
            {
                if (start.present())
                    edge({z, r - start.radial}, land.id + "/frontChamfer");
                edge({z - start.axial, r}, land.id);
            }
            constexpr int samples = 48;
            result.arcs.push_back({result.points.size(), samples, {centerZ, r + radius}});
            for (int j = 0; j < samples; ++j)
            {
                const double a = (reverse ? samples - j : j) * std::numbers::pi / (2 * samples);
                edge({centerZ + (reverse ? radius : -radius) * std::sin(a),
                      r + radius * (1 - std::cos(a))}, land.id + "/shoulderRadius");
            }
            if (reverse)
            {
                edge({centerZ, r}, land.id);
                if (end.present())
                    edge({endZ + end.axial, r}, land.id + "/backChamfer");
            }
            edge({endZ, reverse ? r - end.radial : r + radius}, shoulder);
            z = endZ;
            return;
        }
        if (start.present())
            edge({z, r + direction * start.radial}, land.id + (inside ? "/backChamfer" : "/frontChamfer"));
        edge({z + direction * start.axial, r}, land.id);
        if (end.present())
            edge({endZ - direction * end.axial, r}, land.id + (inside ? "/frontChamfer" : "/backChamfer"));
        // The small cylinder meets the arc directly, with no radial wall at the junction.
        if (!(inside && boreArc && &land == &profile.inner.back() && profile.inner.front().boreArc.present()))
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
    {
        const auto& tip = profile.blind;
        const bool reversed = tip && profile.firstEndLeft;
        if (tip && !reversed)
        {
            edge({z, 0}, {});
            z = -boreDepth(profile, calculated);
            edge({z - tip->tipLength(), 0}, "drill");
            edge({z, tip->diameter / 2}, profile.inner.back().id + "/shoulder");
        }
        for (std::size_t i = profile.inner.size(); i-- > 0;)
        {
            const auto& l = profile.inner[i];
            const auto shoulder = i > 0 ? shoulderId(l, profile.inner[i - 1], true)
                                        : reversed ? l.id + "/shoulder" : std::string("front");
            appendLand(l, calculated ? -axialSpan(profile, l.id).first : z + l.length.nominal, true, shoulder);
        }
        if (reversed)
        {
            edge({z, tip->diameter / 2}, "drill");
            edge({z + tip->tipLength(), 0}, {});
            edge({0, 0}, "front");
        }
    }
    return result;
}
std::vector<Segment> sectionProjectionEdges(const ProfileGeometry& profile, bool calculated)
{
    std::vector<Segment> edges;
    const bool rear = profile.blind && profile.firstEndLeft;
    double z = rear ? boreDepth(profile, calculated) - axialTotal(profile, calculated) : 0.;
    double previousRadius = rear ? profile.blind->diameter / 2 : 0.;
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
        const double next = calculated ? -axialSpan(profile, land.id).second : z - land.length.nominal;
        if (land.boreArc.present() && boreArcGeometry(profile, calculated))
        {
            const double lip = &land == &profile.inner.front() ? next + land.boreArc.axial : z - land.boreArc.axial;
            edges.push_back({{lip, radius}, {lip, -radius}});
        }
        z = next;
        if (land.backChamfer.present())
            edges.push_back({{z + land.backChamfer.axial, radius}, {z + land.backChamfer.axial, -radius}});
        previousRadius = radius + land.backChamfer.radial;
    }
    if (profile.blind && !rear)
        previousRadius = profile.blind->diameter / 2;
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
