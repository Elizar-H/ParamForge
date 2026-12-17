#include "nc_circular_candidate.h"
#include "wire_number.h"

#include <charconv>
#include <cmath>
#include <limits>
#include <numbers>
#include <system_error>
#include <utility>

namespace pf::compute
{
namespace
{
constexpr auto coordinateLimit = ArcPhysicalCoordinateLimit;
constexpr double physicalScale = static_cast<double>(ArcPhysicalTicksPerMillimetre);
static_assert(ArcPhysicalTicksPerMillimetre == 2 * ArcWireTicksPerMillimetre);
static_assert(coordinateLimit <= (std::numeric_limits<std::int64_t>::max() / 8) / coordinateLimit);

std::optional<std::int64_t> exactTick(double value) noexcept
{
    constexpr auto mmLimit = coordinateLimit / physicalScale;
    if (!std::isfinite(value) || value < -mmLimit || value > mmLimit)
        return std::nullopt;
    const auto ticks = static_cast<std::int64_t>(std::llround(value * physicalScale));
    // The multiplication only locates a candidate integer. Do not retain it
    // unless that integer's exact decimal coordinate denotes the input double.
    if (static_cast<double>(ticks) / physicalScale != value)
        return std::nullopt;
    return ticks;
}

bool withinArithmeticRange(XzTickPoint value) noexcept
{
    return value.z >= -coordinateLimit && value.z <= coordinateLimit &&
           value.r >= -coordinateLimit && value.r <= coordinateLimit;
}

XzTickPoint difference(XzTickPoint a, XzTickPoint b) noexcept
{
    return {a.z - b.z, a.r - b.r};
}

std::int64_t dot(XzTickPoint a, XzTickPoint b) noexcept
{
    return a.z * b.z + a.r * b.r;
}

std::int64_t cross(XzTickPoint a, XzTickPoint b) noexcept
{
    return a.z * b.r - a.r * b.z;
}

std::string wireWord(std::int64_t ticks)
{
    // Arithmetic before this function bounds every wire operand and excludes
    // INT64_MIN. These are decimal ticks, not floating-place rounding.
    const auto magnitude = ticks < 0 ? -ticks : ticks;
    auto word = std::to_string(magnitude / ArcWireTicksPerMillimetre);
    if (ticks < 0)
        word.insert(word.begin(), '-');
    const auto remainder = magnitude % ArcWireTicksPerMillimetre;
    if (remainder != 0)
    {
        auto fraction = std::to_string(ArcWireTicksPerMillimetre + remainder).substr(1);
        while (fraction.back() == '0')
            fraction.pop_back();
        word += '.' + fraction;
    }
    return word;
}

std::optional<std::string> exactFeedWord(double feed)
{
    if (!std::isfinite(feed) || feed <= 0)
        return std::nullopt;
    auto spelling = number(feed);
    double decoded = 0;
    const auto end = spelling.data() + spelling.size();
    const auto parsed = std::from_chars(spelling.data(), end, decoded, std::chars_format::fixed);
    if (parsed.ec != std::errc{} || parsed.ptr != end || decoded <= 0 || decoded != feed)
        return std::nullopt;
    return spelling;
}

bool includesDownwardRay(XzTickPoint start, XzTickPoint end, ArcSense sense, ArcExtent extent) noexcept
{
    // The swept set is unchanged if a CW traversal is read backwards as CCW.
    if (sense == ArcSense::Cw)
        std::swap(start, end);
    constexpr XzTickPoint downward{0, -1};
    const auto fromRay = cross(start, downward);
    const auto toRay = cross(downward, end);
    if (extent == ArcExtent::Minor)
        return fromRay >= 0 && toRay >= 0;
    if (extent == ArcExtent::Major)
        return fromRay >= 0 || toRay >= 0;
    return fromRay >= 0; // exact semicircle, including its endpoint rays
}
} // namespace

std::optional<XzTickPoint> exactXzTickPoint(double zMm, double radiusMm) noexcept
{
    const auto z = exactTick(zMm), r = exactTick(radiusMm);
    if (!z || !r)
        return std::nullopt;
    return XzTickPoint{*z, *r};
}

std::string_view arcWireErrorCode(ArcWireError error) noexcept
{
    switch (error)
    {
    case ArcWireError::UnsupportedContract: return "unsupported-contract";
    case ArcWireError::UnknownEpoch: return "unknown-epoch";
    case ArcWireError::MissingStart: return "missing-start";
    case ArcWireError::StaleStartEpoch: return "stale-start-epoch";
    case ArcWireError::DiscontinuousStart: return "discontinuous-start";
    case ArcWireError::MissingTransition: return "missing-transition";
    case ArcWireError::InvalidSpindle: return "invalid-spindle";
    case ArcWireError::InvalidFeed: return "invalid-feed";
    case ArcWireError::InvalidSense: return "invalid-sense";
    case ArcWireError::InvalidExtent: return "invalid-extent";
    case ArcWireError::CoordinateOutOfRange: return "coordinate-out-of-range";
    case ArcWireError::OffGridEndpoint: return "off-grid-endpoint";
    case ArcWireError::OffGridCenter: return "off-grid-center";
    case ArcWireError::CoincidentEndpoints: return "coincident-endpoints";
    case ArcWireError::ZeroRadius: return "zero-radius";
    case ArcWireError::RadiusMismatch: return "radius-mismatch";
    case ArcWireError::SweepMismatch: return "sweep-mismatch";
    case ArcWireError::AxisCrossing: return "axis-crossing";
    case ArcWireError::InvalidTiming: return "invalid-timing";
    }
    return "unknown-arc-wire-error";
}

ArcCandidateResult encodeCandidateCircularBlock(const QualifiedArcPostState& state, const NcCircularCut& cut)
{
    using Err = ArcWireError;
    const bool axioma = state.contract == XzArcContract::Axioma67014RelativeIK;
    if (!axioma && state.contract != XzArcContract::Siemens840Dsl491RelativeIK)
        return ArcWireFailure{Err::UnsupportedContract};
    if (state.epoch.setupId.empty() || state.epoch.coordinateEpoch == 0 ||
        state.epoch.tool <= 0 || state.epoch.corrector <= 0)
        return ArcWireFailure{Err::UnknownEpoch};
    if (!state.previous)
        return ArcWireFailure{Err::MissingStart};
    if (state.previous->epoch != state.epoch)
        return ArcWireFailure{Err::StaleStartEpoch};
    if (state.previous->wireTip != cut.from || state.previous->plannedTip != cut.from)
        return ArcWireFailure{Err::DiscontinuousStart};
    if (cut.transitionId.empty())
        return ArcWireFailure{Err::MissingTransition};
    if (cut.rpm <= 0 || state.epoch.rpm != cut.rpm)
        return ArcWireFailure{Err::InvalidSpindle};
    if (cut.sense != ArcSense::Cw && cut.sense != ArcSense::Ccw)
        return ArcWireFailure{Err::InvalidSense};
    if (cut.expectedExtent != ArcExtent::Minor && cut.expectedExtent != ArcExtent::Semicircle &&
        cut.expectedExtent != ArcExtent::Major)
        return ArcWireFailure{Err::InvalidExtent};

    if (!withinArithmeticRange(cut.from) || !withinArithmeticRange(cut.to) ||
        !withinArithmeticRange(cut.center))
        return ArcWireFailure{Err::CoordinateOutOfRange};
    if (cut.from.z % 2 != 0 || cut.to.z % 2 != 0)
        return ArcWireFailure{Err::OffGridEndpoint};
    const auto offset = difference(cut.center, cut.from);
    if (offset.z % 2 != 0 || offset.r % 2 != 0)
        return ArcWireFailure{Err::OffGridCenter};
    if (cut.from == cut.to)
        return ArcWireFailure{Err::CoincidentEndpoints};

    const auto u = difference(cut.from, cut.center);
    const auto v = difference(cut.to, cut.center);
    const auto r2 = dot(u, u), endR2 = dot(v, v);
    if (r2 == 0 || endR2 == 0)
        return ArcWireFailure{Err::ZeroRadius};
    if (r2 != endR2)
        return ArcWireFailure{Err::RadiusMismatch};
    const auto det = cross(u, v), along = dot(u, v);
    if (det == 0 && along >= 0)
        return ArcWireFailure{Err::SweepMismatch};
    const auto orientedDet = cut.sense == ArcSense::Ccw ? det : -det;
    const auto extent = det == 0 ? ArcExtent::Semicircle
                                 : orientedDet > 0 ? ArcExtent::Minor : ArcExtent::Major;
    if (extent != cut.expectedExtent)
        return ArcWireFailure{Err::SweepMismatch};
    if (cut.from.r < 0 || cut.to.r < 0 ||
        (includesDownwardRay(u, v, cut.sense, extent) &&
         (cut.center.r < 0 || r2 > cut.center.r * cut.center.r)))
        return ArcWireFailure{Err::AxisCrossing};

    auto feed = exactFeedWord(cut.feedMmPerTurn);
    if (!feed)
        return ArcWireFailure{Err::InvalidFeed};
    const bool ccw = cut.sense == ArcSense::Ccw;
    const double minor = std::atan2(std::abs(static_cast<double>(det)), static_cast<double>(along));
    const double amount = extent == ArcExtent::Major ? 2 * std::numbers::pi - minor : minor;
    const double length = (std::sqrt(static_cast<double>(r2)) / physicalScale) * amount;
    const double minutes = (length / cut.feedMmPerTurn) / cut.rpm;
    if (!(amount > 0 && amount < 2 * std::numbers::pi && std::isfinite(minutes) && minutes > 0))
        return ArcWireFailure{Err::InvalidTiming};

    std::string words = axioma ? (ccw ? "G191 G03" : "G191 G02") : (ccw ? "G3" : "G2");
    words += " X" + wireWord(cut.to.r) + " Z" + wireWord(cut.to.z / 2) +
             " I" + wireWord(offset.r / 2) + " K" + wireWord(offset.z / 2) + " F" + *feed;
    return ArcCandidateBlock{std::move(words), r2, ccw ? amount : -amount, length, minutes};
}
} // namespace pf::compute