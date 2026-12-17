#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pf::compute::arc_verify
{
// Test seam for independently decoding a deliberately small circular wire language.
// No dependency on, or eligibility token for, the application or its NC exporter.
enum class Dialect { Unknown, Axioma67014RelativeIK, Siemens840Dsl491RelativeIK };
enum class Sense { Unknown, Cw, Ccw };
enum class Extent { Unknown, Minor, Semicircle, Major };

struct Point
{
    std::int64_t z = 0, r = 0; // 1/20000 mm, physical radius (not controller X).
    bool operator==(const Point&) const = default;
};
struct Epoch
{
    std::string_view setupId;
    std::uint64_t coordinateEpoch = 0;
    int tool = 0, corrector = 0, rpm = 0;
    bool operator==(const Epoch&) const = default;
};
struct Modes
{
    bool metric = false, g18 = false, g90 = false, diameterX = false;
    bool g54 = false, g40 = false, g95 = false, m3 = false, m8 = false;
};
struct Envelope
{
    std::int64_t minZ = 0, maxZ = 0, minR = 0, maxR = 0; // Inclusive physical grid bounds.
};
struct Context
{
    Dialect dialect = Dialect::Unknown;
    Epoch active;
    Modes modes;
    Envelope envelope;
    int maxRpm = 0;
};
struct WireLine
{
    std::string_view raw; // Includes logical N. No comments/newline in this bounded subset.
    std::size_t physicalLine = 0; // Original 1-based physical line.
    Epoch observed;
};
struct Reference
{
    Point from, to, center; // Independent intended tool points in the same declared datum.
    Sense sense = Sense::Unknown;
    Extent extent = Extent::Unknown;
    std::int64_t feedQTicks = 0; // Decimal feed in 1/10000 mm/rev.
    int logicalN = -1;
    std::string_view transition; // N association; not a claim about a wire comment.
    Epoch epoch;
};

enum class Error
{
    UnsupportedDialect,
    UnqualifiedModes,
    InvalidEpoch,
    InvalidEnvelope,
    InvalidSpindle,
    InvalidSequence,
    InvalidPhysicalLine,
    InvalidBlock,
    InvalidLogicalNumber,
    WrongControllerForm,
    InvalidDecimal,
    CoordinateOutOfRange,
    UnexpectedFeed,
    StaleEpoch,
    InvalidReference,
    CoincidentEndpoints,
    ZeroRadius,
    InconsistentRadius,
    AxisCrossing,
    EnvelopeExceeded,
    DifferentToolPath,
    InvalidTiming,
};
struct Failure
{
    Error reason;
    std::size_t physicalLine = 0;
    std::optional<int> logicalN;
};
struct VerifiedArc
{
    Point from, to, center;
    Sense sense = Sense::Unknown;
    Extent extent = Extent::Unknown;
    std::int64_t radiusSquaredTicks = 0, feedQTicks = 0;
    std::size_t physicalLine = 0;
    int logicalN = -1, tool = 0, corrector = 0, rpm = 0;
    std::uint64_t coordinateEpoch = 0;
    std::string setupId, transition;
    double signedSweepRadians = 0, lengthMm = 0, cutMinutes = 0;
};
struct Result
{
    std::optional<Failure> failure;
    std::vector<VerifiedArc> arcs;
    double cutMinutes = 0;
};

// A separately qualified full G0/G1 position followed by contiguous literal
// candidate blocks in exactly one epoch. The modes and epoch are declared
// evidence for this test seam, not a reconstruction of a complete NC preamble.
// A failure returns no movements/time and does not advance any external state.
Result verifyCandidateArcs(const Context&, const WireLine& priorFullPosition,
                           std::span<const WireLine>, std::span<const Reference>);
} // namespace pf::compute::arc_verify
