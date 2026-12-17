#pragma once

#include "axial_profile.h"
#include <optional>
#include <variant>

namespace pf::compute
{
// Meridional section of a part of revolution: Z and radial R in millimetres.
struct MeridianLine
{
    Point from, to;
    bool operator==(const MeridianLine&) const = default;
};
struct MeridianArc
{
    Point from, to, center;
    // Positive is counterclockwise with Z right and R up. A full circle must
    // be represented as separate edges; do not normalize major arcs to minor ones.
    double signedSweepRadians = 0;
    bool operator==(const MeridianArc&) const = default;
};
using MeridianCurve = std::variant<MeridianLine, MeridianArc>;

enum class MeridianCurveError
{
    NonFinite,
    DegenerateLine,
    ZeroRadius,
    RadiusMismatch,
    InvalidSweep,
    EndpointMismatch,
    AxisCrossing,
    InvalidTolerance,
};
struct MeridianBounds
{
    double minZ = 0, maxZ = 0, minR = 0, maxR = 0;
    bool operator==(const MeridianBounds&) const = default;
};

// Tests finite data, nonzero edges, arc endpoints/radius/sweep consistency, and
// axis admission. endpointTolerance is in mm and independent of the physical
// axis criterion. A circle center may lie below the axis if its swept arc does not.
std::optional<MeridianCurveError> validateMeridianCurve(const MeridianCurve&, double endpointTolerance = 1.e-8);

// Query validated geometry. t is normalized [0, 1]; the two supplied endpoints
// are returned verbatim. Bounds use endpoints and analytically included extremes.
Point pointAt(const MeridianCurve&, double t);
MeridianBounds meridianBounds(const MeridianCurve&);

// A traversal reversal exchanges the ends; a datum reflection keeps traversal
// order and mirrors Z through the middle of the part. Each reverses arc handedness.
MeridianCurve reverseMeridianCurve(const MeridianCurve&);
MeridianCurve mirrorMeridianCurve(const MeridianCurve&, double length);
} // namespace pf::compute
