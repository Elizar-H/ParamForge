#pragma once

#include "nc_plan.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace pf::compute
{
// This is an isolated candidate-block API. A contract describes a reviewed
// wire dialect, not authorization for a machine, project, or export.
enum class XzArcContract
{
    Unknown,
    Axioma67014RelativeIK,
    Siemens840Dsl491RelativeIK,
};

enum class ArcSense { Unknown, Cw, Ccw };
enum class ArcExtent { Unknown, Minor, Semicircle, Major };

inline constexpr std::int64_t ArcWireTicksPerMillimetre = 10'000;
inline constexpr std::int64_t ArcPhysicalTicksPerMillimetre = 20'000;
inline constexpr std::int64_t ArcPhysicalCoordinateLimit = 1'000'000'000;

struct XzTickPoint
{
    std::int64_t z = 0, r = 0; // physical 1/20000 mm; r is a radius
    bool operator==(const XzTickPoint&) const = default;
};

// Strict bridge for an already-known drawing/tool point: accept the double
// representation of an exact lattice coordinate, never snap an off-grid point.
std::optional<XzTickPoint> exactXzTickPoint(double zMm, double radiusMm) noexcept;

struct NcCircularCut
{
    XzTickPoint from, to, center; // final planned tool point in active G54
    ArcSense sense = ArcSense::Unknown;
    ArcExtent expectedExtent = ArcExtent::Unknown;
    std::string transitionId;
    double feedMmPerTurn = 0;
    int rpm = 0;
};
using CircularCandidateInstruction = std::variant<NcInstruction, NcCircularCut>;

struct ArcPostEpoch
{
    std::string setupId;
    std::uint64_t coordinateEpoch = 0; // new nonzero identity after zero/offset changes
    int tool = 0, corrector = 0, rpm = 0;
    bool operator==(const ArcPostEpoch&) const = default;
};

struct ArcPostStart
{
    XzTickPoint wireTip, plannedTip;
    ArcPostEpoch epoch;
};

struct QualifiedArcPostState
{
    // Caller has established metric G18/G90, diameter X, G54/G40, active
    // T/D, M3/M8, fixed rpm, G95, and a known full position within this epoch.
    // These synthetic/replayed assertions are NOT a release credential.
    XzArcContract contract = XzArcContract::Unknown;
    ArcPostEpoch epoch;
    std::optional<ArcPostStart> previous;
};

enum class ArcWireError
{
    UnsupportedContract,
    UnknownEpoch,
    MissingStart,
    StaleStartEpoch,
    DiscontinuousStart,
    MissingTransition,
    InvalidSpindle,
    InvalidFeed,
    InvalidSense,
    InvalidExtent,
    CoordinateOutOfRange,
    OffGridEndpoint,
    OffGridCenter,
    CoincidentEndpoints,
    ZeroRadius,
    RadiusMismatch,
    SweepMismatch,
    AxisCrossing,
    InvalidTiming,
};

struct ArcWireFailure
{
    ArcWireError reason;
};

std::string_view arcWireErrorCode(ArcWireError error) noexcept;

struct ArcCandidateBlock
{
    std::string words; // no N label, line ending, or effect on the input state
    std::int64_t radiusSquaredTicks = 0;
    double signedSweepRadians = 0, lengthMm = 0, cutMinutes = 0;
};

using ArcCandidateResult = std::variant<ArcCandidateBlock, ArcWireFailure>;

// Encodes only an already-chosen, exact, directed, nonfull circular cut.
// No linear fallback, implicit arc mode, state update, or publication.
ArcCandidateResult encodeCandidateCircularBlock(const QualifiedArcPostState&, const NcCircularCut&);
} // namespace pf::compute