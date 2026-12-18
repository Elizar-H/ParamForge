#include "profile_geometry_validation.h"
#include "axial_metric.h"
#include "numerics.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace pf::compute
{
namespace
{
using Reason = GeometryIssueReason;
using Side = GeometryEdge;
constexpr double eps = 1.e-8;

Side edgeSide(bool front)
{
    return front ? Side::Front : Side::Back;
}

struct AxialBounds
{
    std::vector<double> minimum{0.}, maximum{0.};

    explicit AxialBounds(const std::vector<AxialLand>& chain)
    {
        for (const auto& land : chain)
        {
            minimum.push_back(minimum.back() + land.length.nominal + land.length.lower);
            maximum.push_back(maximum.back() + land.length.nominal + land.length.upper);
        }
    }

    double farMin(std::size_t i) const { return minimum.back() - minimum[i]; }
    double farMax(std::size_t i) const { return maximum.back() - maximum[i]; }
};

// At the nearest point along the opposite land, the radial leg is longest.
double chamferLoss(const ChamferSpec& chamfer, double distance)
{
    if (!chamfer.present() || distance >= chamfer.axial)
        return 0.;
    return chamfer.radial * (1. - std::max(0., distance) / chamfer.axial);
}

bool validChamfer(const ChamferSpec& chamfer)
{
    return (chamfer.axial == 0 && chamfer.radial == 0) ||
           (std::isfinite(chamfer.axial) && std::isfinite(chamfer.radial) && chamfer.present());
}

bool validBoreArc(const ProfileGeometry& profile, const AxialLand& land, bool calculated)
{
    if (profile.inner.size() != 2 || profile.outer.empty() ||
        (&land != &profile.inner.front() && &land != &profile.inner.back()))
        return false;
    const bool rear = &land == &profile.inner.back();
    const auto& through = profile.inner[!rear];
    const auto& entrance = rear ? land.backChamfer : land.frontChamfer;
    if (land.id == profile.derivedBoreId || (profile.derivedBoreId.empty() && rear != profile.firstEndLeft) ||
        land.length.nominal + std::min(0., land.length.lower) <= land.boreArc.axial + entrance.axial + eps ||
        !boreArcGeometry(profile, calculated))
        return false;

    // Include the crown behind the mouth. Endpoint diameters alone underestimate
    // the cavity. Check the diameter tolerances and every overlapping OD band.
    auto limits = profile;
    double peak = 0;
    for (double d : {std::min(0., land.diameter.lower), std::max(0., land.diameter.upper)})
        for (double t : {std::min(0., through.diameter.lower), std::max(0., through.diameter.upper)})
        {
            limits.inner[rear].diameter.nominal = land.diameter.nominal + d;
            limits.inner[!rear].diameter.nominal = through.diameter.nominal + t;
            const auto arc = boreArcGeometry(limits, false);
            if (!arc)
                return false;
            peak = std::max(peak, arc->peak());
        }
    const double from = land.length.nominal + std::min(0., land.length.lower) - land.boreArc.axial;
    const double to = land.length.nominal + std::max(0., land.length.upper);
    double begin = 0., end = 0.;
    for (std::size_t i = 0; i < profile.outer.size(); ++i)
    {
        const auto& od = profile.outer[rear ? profile.outer.size() - i - 1 : i];
        end += od.length.nominal + std::max(0., od.length.upper);
        const double r = (od.diameter.nominal + std::min(0., od.diameter.lower)) / 2;
        const double widestStart = end - od.length.nominal - std::max(0., od.length.upper);
        const double earliestEnd = begin + od.length.nominal + std::min(0., od.length.lower);
        const double loss = std::max(chamferLoss(rear ? od.backChamfer : od.frontChamfer, from - widestStart),
                                     chamferLoss(rear ? od.frontChamfer : od.backChamfer, earliestEnd - to));
        if (begin <= to + eps && end >= from - eps && peak + loss >= r - eps)
            return false;
        begin += od.length.nominal + std::min(0., od.length.lower);
    }
    return true;
}

bool validBlindBore(const ProfileGeometry& profile)
{
    const auto& tip = *profile.blind;
    const bool rear = profile.firstEndLeft;
    if (profile.inner.empty() || !profile.derivedBoreId.empty() || !tip.valid() ||
        tip.diameter != roundTo(tip.diameter) || tip.angle != roundTo(tip.angle, 2) ||
        (rear ? profile.inner.front().frontChamfer : profile.inner.back().backChamfer).present())
        return false;
    double near = 0, far = 0;
    for (const auto& bore : profile.inner)
    {
        if (bore.diameter.nominal + std::min(bore.diameter.lower, 0.) <= tip.diameter + eps)
            return false;
        near += bore.length.nominal + std::min(bore.length.lower, 0.);
        far += bore.length.nominal + std::max(bore.length.upper, 0.);
    }
    const double end = far + tip.programmedTipLength();
    // Bound the entire cone against every overlapping outer land, including
    // positions reached only at tolerance limits or by rounding the NC depth.
    double startMin = 0, startMax = 0;
    for (std::size_t i = 0; i < profile.outer.size(); ++i)
    {
        const auto& land = profile.outer[rear ? profile.outer.size() - i - 1 : i];
        const double endMin = startMin + land.length.nominal + std::min(0., land.length.lower);
        const double endMax = startMax + land.length.nominal + std::max(0., land.length.upper);
        if (startMin <= end + eps && endMax >= near - eps)
        {
            const double loss = std::max(chamferLoss(rear ? land.backChamfer : land.frontChamfer, near - startMax),
                                         chamferLoss(rear ? land.frontChamfer : land.backChamfer, endMin - end));
            const double radius = (land.diameter.nominal + std::min(0., land.diameter.lower)) / 2 - loss;
            const double cone = tip.diameter / 2 * std::min(1., (end - startMin) / tip.programmedTipLength());
            if (radius <= cone + eps)
                return false;
        }
        startMin = endMin;
        startMax = endMax;
    }
    return startMin > end + eps;
}

std::string_view surfaceOf(std::string_view edge)
{
    return edge.substr(0, edge.find('/'));
}
} // namespace

void visitProfileChamferIssues(const ProfileGeometry& profile, bool calculated, const GeometryIssueSink& report)
{
    bool any = false, hadIssues = false;
    const auto value = [=](const SizeSpec& size) { return calculated ? size.aim() : size.nominal; };
    const auto issue = [&](const GeometryIssue& error)
    {
        report(error);
        hadIssues = true;
    };
    if (profile.blind && !validBlindBore(profile))
        issue({Reason::InvalidBlindBore, profile.inner.empty() ? std::string{} :
                  (profile.firstEndLeft ? profile.inner.front() : profile.inner.back()).id});
    for (const auto* chain : {&profile.outer, &profile.inner})
        for (std::size_t i = 0; i < chain->size(); ++i)
        {
            const auto& land = (*chain)[i];
            const auto& front = land.frontChamfer;
            const auto& back = land.backChamfer;
            if (land.boreArc.present() && !validBoreArc(profile, land, calculated))
                issue({Reason::InvalidBoreArc, land.id});
            if (const double radius = land.shoulderRadius; radius != 0)
            {
                const auto fits = [&]
                {
                    // Validate the OD independently while the user edits the bore.
                    const bool mixed = std::ranges::any_of(profile.inner, [](const auto& inner)
                    { return inner.boreArc.present(); });
                    if (chain != &profile.outer || chain->size() < 2 || (i != 0 && i + 1 != chain->size()) ||
                        (!mixed && (chain->size() != 2 || !profile.inner.empty())) ||
                        !std::isfinite(radius) || radius <= 0 || radius > MaxShoulderFilletRadius || radius != roundTo(radius))
                        return false;
                    const auto& other = (*chain)[i ? i - 1 : 1];
                    const double minimumLength = land.length.nominal + std::min(0., land.length.lower);
                    const double maximumDiameter = land.diameter.nominal + std::max(0., land.diameter.upper);
                    const double minimumDiameter = other.diameter.nominal + std::min(0., other.diameter.lower);
                    const auto& entrance = i ? back : front;
                    return (mixed || !entrance.present()) && !(i ? front : back).present() &&
                           !(i ? other.backChamfer : other.frontChamfer).present() &&
                           (mixed || (!other.frontChamfer.present() && !other.backChamfer.present())) &&
                           other.shoulderRadius == 0 && radius + entrance.axial < minimumLength - eps &&
                           2 * radius < minimumDiameter - maximumDiameter - eps;
                };
                if (!fits())
                    issue({Reason::InvalidShoulderFillet, land.id});
            }
            if (!validChamfer(front) || !validChamfer(back))
            {
                issue({Reason::InvalidChamferLegs, land.id, edgeSide(!validChamfer(front))});
                continue;
            }
            if (!front.present() && !back.present())
                continue;
            any = true;
            const auto length = calculated ? axialSpan(profile, land.id).second - axialSpan(profile, land.id).first
                                           : land.length.nominal;
            if (front.axial + back.axial >= length - eps)
            {
                const auto where = front.present() && back.present() ? Side::Both : edgeSide(front.present());
                issue({Reason::ChamferConsumesLand, land.id, where, length});
                continue;
            }
            const bool inside = chain == &profile.inner;
            for (const bool onFront : {true, false})
            {
                const auto& chamfer = onFront ? front : back;
                if (!chamfer.present())
                    continue;
                const auto radius = value(land.diameter) / 2;
                double available = inside ? std::numeric_limits<double>::infinity() : radius;
                if (onFront ? i > 0 : i + 1 < chain->size())
                {
                    const auto neighbor = onFront ? i - 1 : i + 1;
                    const double adjacent = value((*chain)[neighbor].diameter) / 2;
                    available = inside ? adjacent - radius : radius - adjacent;
                }
                if (chamfer.radial >= available - eps)
                    issue({Reason::ChamferLeavesNoFlat, land.id, edgeSide(onFront)});
            }
        }
    if (!any || hadIssues || profile.inner.empty())
        return;

    // Straight edges are checked at both ends. The circular recess has a separate peak bound above.
    const auto drawing = profileOutline(profile, calculated);
    struct Edge
    {
        std::string_view id;
        Segment line;
    };
    std::vector<Edge> outer, inner;
    std::unordered_set<std::string_view> bores;
    for (const auto& bore : profile.inner)
        bores.insert(bore.id);
    for (std::size_t i = 0; i < drawing.points.size(); ++i)
    {
        const Segment line{drawing.points[i], drawing.points[(i + 1) % drawing.points.size()]};
        if (std::abs(line.to.z - line.from.z) <= eps)
            continue;
        const std::string_view edge = drawing.surfaces[i];
        if (!edge.empty() && edge != "drill")
            (bores.contains(surfaceOf(edge)) ? inner : outer).push_back({edge, line});
    }
    const auto radiusAt = [](const Segment& line, double z)
    {
        return line.from.r + (z - line.from.z) * (line.to.r - line.from.r) / (line.to.z - line.from.z);
    };
    for (const auto& [id, bore] : inner)
        for (const auto& [outerId, outside] : outer)
        {
            const double lo = std::max(std::min(bore.from.z, bore.to.z), std::min(outside.from.z, outside.to.z));
            const double hi = std::min(std::max(bore.from.z, bore.to.z), std::max(outside.from.z, outside.to.z));
            if (hi < lo - eps)
                continue;
            const auto wallAt = [&](double z) -> std::optional<double>
            {
                const double outsideRadius = radiusAt(outside, z), boreRadius = radiusAt(bore, z);
                if (outsideRadius <= boreRadius + eps)
                    return outsideRadius - boreRadius;
                return std::nullopt;
            };
            auto wall = wallAt(lo);
            if (!wall)
                wall = wallAt(hi);
            if (wall)
            {
                const auto where = id.find('/') != std::string_view::npos ? id
                                 : outerId.find('/') != std::string_view::npos ? outerId : id;
                const auto edge = where.find('/') == std::string_view::npos ? Side::None
                                                                           : edgeSide(where.ends_with("/frontChamfer"));
                issue({Reason::ChamferIntersectsWall, std::string(surfaceOf(where)), edge, 0, 0, 0, *wall});
                return;
            }
        }
}

void visitProfileToleranceIssues(const ProfileGeometry& profile, bool hadPriorIssues, const GeometryIssueSink& report)
{
    const auto& outer = profile.outer;
    const auto& inner = profile.inner;
    const auto closing = detail::findDerivedBoreIndex(inner.size(), profile.firstEndLeft, !profile.derivedBoreId.empty(),
        [&](std::size_t i) { return inner[i].id == profile.derivedBoreId; });
    const auto closesById = [&](const std::string& id) { return !profile.blind && closing && inner[*closing].id == id; };

    bool checkChamfers = !hadPriorIssues;
    if (!profile.blind && inner.size() > 1)
    {
        std::int64_t minimumLength = 0, maximumDepth = 0;
        for (const auto& od : outer)
            minimumLength += dimensionTicks(od.length.nominal) + dimensionTicks(od.length.lower);
        for (const auto& bore : inner)
            if (!closesById(bore.id))
                maximumDepth += dimensionTicks(bore.length.nominal) + dimensionTicks(bore.length.upper);
        if (minimumLength <= maximumDepth)
        {
            report({Reason::ClosingBoreConsumesLength, inner[*closing].id, Side::None,
                    static_cast<double>(minimumLength - maximumDepth) / 10000.,
                    static_cast<double>(minimumLength) / 10000., static_cast<double>(maximumDepth) / 10000.});
            checkChamfers = false;
        }
    }

    const AxialBounds outside(outer), bore(inner);
    if (checkChamfers)
        for (const auto* chain : {&outer, &inner})
            for (const auto& land : *chain)
            {
                if (!land.frontChamfer.present() && !land.backChamfer.present())
                    continue;
                // The closing bore has no independent length tolerance of its own.
                const auto length = chain == &inner && closesById(land.id)
                    ? outside.minimum.back() - bore.maximum[*closing] - bore.farMax(*closing + 1)
                    : land.length.nominal + land.length.lower;
                if (land.frontChamfer.axial + land.backChamfer.axial >= length - eps)
                    report({Reason::TolerancedChamferConsumesLand, land.id, Side::None, length});
                if (inner.empty() && std::max(land.frontChamfer.radial, land.backChamfer.radial) >=
                                      (land.diameter.nominal + land.diameter.lower) / 2 - eps)
                    report({Reason::TolerancedChamferAtAxis, land.id});
            }
    for (std::size_t i = 0; i < outer.size(); ++i)
        for (std::size_t j = 0; j < inner.size(); ++j)
        {
            // Match positions from the same face, including depths measured past the closing bore.
            const bool before = profile.blind ? !profile.firstEndLeft : j < *closing;
            const bool after = profile.blind ? profile.firstEndLeft : j > *closing;
            const double endMargin = before ? bore.maximum[j + 1] - outside.minimum[i]
                                                   : outside.farMax(i) - bore.farMin(j + 1);
            const double startMargin = !after ? outside.maximum[i + 1] - bore.minimum[j]
                                                      : bore.farMax(j) - outside.farMin(i + 1);
            if (endMargin < -eps || startMargin < -eps)
                continue;
            const bool openOverlap = endMargin > eps && startMargin > eps;
            const auto& id = inner[j];
            const auto& od = outer[i];
            // A common shoulder needs positive radial overlap. Exact decimal limits avoid false roundoff walls.
            const auto wallTicks = dimensionTicks(od.diameter.nominal) + dimensionTicks(od.diameter.lower) -
                                   dimensionTicks(id.diameter.nominal) - dimensionTicks(id.diameter.upper);
            const double wall = static_cast<double>(wallTicks) / 20000.;
            if (wallTicks <= 0)
                report({openOverlap ? Reason::TolerancedBoreIntersectsOutside : Reason::TolerancedShoulderWithoutWall,
                        id.id, Side::None, 0, 0, 0, wall});
            else if (checkChamfers && openOverlap)
            {
                const auto fromFront = !after ? bore.minimum[j] : outside.minimum.back() - bore.farMax(j);
                const auto fromBack = !before ? bore.farMin(j + 1) : outside.minimum.back() - bore.maximum[j + 1];
                const double front = chamferLoss(od.frontChamfer, fromFront) +
                                     chamferLoss(id.frontChamfer, outside.minimum[i]);
                const double back = chamferLoss(od.backChamfer, fromBack) +
                                    chamferLoss(id.backChamfer, outside.farMin(i + 1));
                const double loss = std::max(front, back);
                if (loss > 0. && loss >= wall - eps)
                {
                    const bool first = front >= back;
                    const auto& edge = (first ? id.frontChamfer : id.backChamfer).present() ? id : od;
                    report({Reason::TolerancedChamferIntersectsWall, edge.id, edgeSide(first), 0, 0, 0, wall, loss});
                }
            }
        }
}
} // namespace pf::compute
