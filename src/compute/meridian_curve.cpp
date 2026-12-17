#include "meridian_curve.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace pf::compute
{
namespace
{
using Error = MeridianCurveError;
constexpr double fullTurn = 2. * std::numbers::pi;

bool finite(Point p)
{
    return std::isfinite(p.z) && std::isfinite(p.r);
}
bool finite(const MeridianBounds& bounds)
{
    return std::isfinite(bounds.minZ) && std::isfinite(bounds.maxZ) &&
           std::isfinite(bounds.minR) && std::isfinite(bounds.maxR);
}

struct ArcFrame
{
    Point offset;
    double radius;
};

ArcFrame arcFrame(const MeridianArc& arc)
{
    const Point offset{arc.from.z - arc.center.z, arc.from.r - arc.center.r};
    return {offset, std::hypot(offset.z, offset.r)};
}

Point rotated(const MeridianArc& arc, const ArcFrame& frame, double angle)
{
    const auto [z, r] = frame.offset;
    const double sinAngle = std::sin(angle);
    const double sinHalf = std::sin(angle / 2.);
    // Near the start (or nearly a whole turn), retain the small motion even
    // when cos(angle) would round to one or the center is far from the point.
    if (std::abs(sinHalf) < .25)
    {
        const double cosMinusOne = -2. * sinHalf * sinHalf;
        return {arc.from.z + std::fma(z, cosMinusOne, -r * sinAngle),
                arc.from.r + std::fma(z, sinAngle, r * cosMinusOne)};
    }
    const double cosAngle = std::cos(angle);
    return {arc.center.z + std::fma(z, cosAngle, -r * sinAngle),
            arc.center.r + std::fma(z, sinAngle, r * cosAngle)};
}

MeridianBounds endpointBounds(Point from, Point to)
{
    return {std::min(from.z, to.z), std::max(from.z, to.z), std::min(from.r, to.r), std::max(from.r, to.r)};
}

bool traversesDirection(const MeridianArc& arc, const ArcFrame& frame, Point unitDirection)
{
    const double z = frame.offset.z / frame.radius, r = frame.offset.r / frame.radius;
    const double cross = z * unitDirection.r - r * unitDirection.z;
    const double dot = z * unitDirection.z + r * unitDirection.r;
    const double angularOffset = std::atan2(arc.signedSweepRadians > 0 ? cross : -cross, dot);
    const double distance = angularOffset < 0 ? fullTurn + angularOffset : angularOffset;
    return distance <= std::abs(arc.signedSweepRadians);
}

MeridianBounds arcBounds(const MeridianArc& arc, const ArcFrame& frame)
{
    auto result = endpointBounds(arc.from, arc.to);
    if (traversesDirection(arc, frame, {-1., 0.}))
        result.minZ = std::min(result.minZ, arc.center.z - frame.radius);
    if (traversesDirection(arc, frame, {1., 0.}))
        result.maxZ = std::max(result.maxZ, arc.center.z + frame.radius);
    if (traversesDirection(arc, frame, {0., -1.}))
        result.minR = std::min(result.minR, arc.center.r - frame.radius);
    if (traversesDirection(arc, frame, {0., 1.}))
        result.maxR = std::max(result.maxR, arc.center.r + frame.radius);
    return result;
}
} // namespace

std::optional<MeridianCurveError> validateMeridianCurve(const MeridianCurve& curve, double endpointTolerance)
{
    if (!std::isfinite(endpointTolerance) || endpointTolerance < 0.)
        return Error::InvalidTolerance;
    if (const auto* line = std::get_if<MeridianLine>(&curve))
    {
        if (!finite(line->from) || !finite(line->to))
            return Error::NonFinite;
        if (line->from == line->to)
            return Error::DegenerateLine;
        if (line->from.r < 0. || line->to.r < 0.)
            return Error::AxisCrossing;
        return std::nullopt;
    }

    const auto& arc = std::get<MeridianArc>(curve);
    if (!finite(arc.from) || !finite(arc.to) || !finite(arc.center) || !std::isfinite(arc.signedSweepRadians))
        return Error::NonFinite;
    const double sweep = std::abs(arc.signedSweepRadians);
    if (!(sweep > 0. && sweep < fullTurn))
        return Error::InvalidSweep;
    const auto frame = arcFrame(arc);
    const double endRadius = std::hypot(arc.to.z - arc.center.z, arc.to.r - arc.center.r);
    if (!std::isfinite(frame.radius) || !std::isfinite(endRadius))
        return Error::NonFinite;
    if (frame.radius == 0. || endRadius == 0.)
        return Error::ZeroRadius;

    const double magnitude = std::max({frame.radius, endRadius, std::abs(arc.from.z), std::abs(arc.from.r),
                                       std::abs(arc.to.z), std::abs(arc.to.r), std::abs(arc.center.z),
                                       std::abs(arc.center.r)});
    const double roundoff = (16. * std::numeric_limits<double>::epsilon()) * magnitude;
    const double tolerance = std::max(endpointTolerance, roundoff);
    if (std::abs(frame.radius - endRadius) > tolerance)
        return Error::RadiusMismatch;
    const Point projectedEnd = rotated(arc, frame, arc.signedSweepRadians);
    if (!finite(projectedEnd))
        return Error::NonFinite;
    if (arc.from == arc.to || std::hypot(projectedEnd.z - arc.to.z, projectedEnd.r - arc.to.r) > tolerance)
        return Error::EndpointMismatch;

    const auto bounds = arcBounds(arc, frame);
    if (!finite(bounds))
        return Error::NonFinite;
    // Do not waive a negative analytic extremum using the endpoint fit tolerance.
    // The separate magnitude-scaled floor only covers roundoff of the trig evaluation.
    const double radialMagnitude = std::max({frame.radius, std::abs(arc.from.r), std::abs(arc.to.r), std::abs(arc.center.r)});
    const double radialRoundoff = (16. * std::numeric_limits<double>::epsilon()) * radialMagnitude;
    if (bounds.minR < 0. || projectedEnd.r < -radialRoundoff)
        return Error::AxisCrossing;
    return std::nullopt;
}

Point pointAt(const MeridianCurve& curve, double t)
{
    if (!std::isfinite(t) || t < 0. || t > 1.)
        throw std::out_of_range("Meridian curve parameter must be in [0, 1].");
    if (const auto* line = std::get_if<MeridianLine>(&curve))
    {
        if (t == 0.)
            return line->from;
        if (t == 1.)
            return line->to;
        return {std::lerp(line->from.z, line->to.z, t), std::lerp(line->from.r, line->to.r, t)};
    }
    const auto& arc = std::get<MeridianArc>(curve);
    if (t == 0.)
        return arc.from;
    if (t == 1.)
        return arc.to;
    return rotated(arc, arcFrame(arc), arc.signedSweepRadians * t);
}

MeridianBounds meridianBounds(const MeridianCurve& curve)
{
    if (const auto* line = std::get_if<MeridianLine>(&curve))
        return endpointBounds(line->from, line->to);
    const auto& arc = std::get<MeridianArc>(curve);
    const auto frame = arcFrame(arc);
    auto bounds = arcBounds(arc, frame);
    // A tolerated endpoint mismatch still leaves both the supplied endpoint
    // and the one-sided limit of pointAt(t) inside the published bounds.
    const auto endLimit = rotated(arc, frame, arc.signedSweepRadians);
    bounds.minZ = std::min(bounds.minZ, endLimit.z);
    bounds.maxZ = std::max(bounds.maxZ, endLimit.z);
    bounds.minR = std::min(bounds.minR, endLimit.r);
    bounds.maxR = std::max(bounds.maxR, endLimit.r);
    return bounds;
}

MeridianCurve reverseMeridianCurve(const MeridianCurve& curve)
{
    if (const auto* line = std::get_if<MeridianLine>(&curve))
        return MeridianLine{line->to, line->from};
    const auto& arc = std::get<MeridianArc>(curve);
    return MeridianArc{arc.to, arc.from, arc.center, -arc.signedSweepRadians};
}

MeridianCurve mirrorMeridianCurve(const MeridianCurve& curve, double length)
{
    if (!std::isfinite(length) || length < 0.)
        throw std::invalid_argument("Meridian reflection length must be finite and nonnegative.");
    const auto reflect = [=](Point p)
    {
        const double z = -length - p.z;
        if (!std::isfinite(z))
            throw std::overflow_error("Meridian reflection exceeds the coordinate range.");
        return Point{z, p.r};
    };
    if (const auto* line = std::get_if<MeridianLine>(&curve))
        return MeridianLine{reflect(line->from), reflect(line->to)};
    const auto& arc = std::get<MeridianArc>(curve);
    return MeridianArc{reflect(arc.from), reflect(arc.to), reflect(arc.center), -arc.signedSweepRadians};
}
} // namespace pf::compute
