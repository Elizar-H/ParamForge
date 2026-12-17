#pragma once

#include "qualified_arc_plan.h"
#include <cstddef>
#include <optional>

namespace pf::compute::qualified_job
{
// Bounded, independent certificate for one declared OFFLINE test. It is
// impossible to derive missing physical installation evidence from NC text.
struct ArcClearanceFixture
{
    std::int64_t length = 0, shoulderZ = 0, smallRadius = 0, largeRadius = 0, filletRadius = 0;
    std::int64_t programmedLeadBefore = 0, programmedLeadAfter = 0;
    ArcStockEvidence stock;
    std::array<ArcSetupEvidence, 2> evidence;
};

enum class ArcClearanceError
{
    UnsupportedFixture,
    MissingCalibration,
    InvalidGrip,
    InvalidMotion,
    UnexpectedPassage,
    TravelExceeded,
    EnvelopeExceeded,
    JawOverlap,
    HolderInterference,
    UnprovedAir,
    UnprovedCut,
};

struct ArcClearanceFailure
{
    ArcClearanceError reason;
    std::size_t setup = 0, move = 0; // zero based
};

struct ArcClearanceResult
{
    std::optional<ArcClearanceFailure> failure;
    std::array<Bounds, 2> sweptNose{};
    std::array<Bounds, 2> sweptHolder{};
    std::array<std::int64_t, 2> minimumJawGap{};
    explicit operator bool() const { return !failure; }
};

ArcClearanceFixture fixedOfflineArcClearanceFixture();
// Uses the received explicit physical calibration, stock and leads, not defaults.
ArcClearanceFixture fixedOfflineArcClearanceFixture(const ArcPlanningInput&);
// Input motions are final decoded/programmed virtual-tip moves. This proof
// does not confer any post, machine, project, or publication authorization.
ArcClearanceResult verifyOfflineArcClearance(const std::array<Setup, 2>&, const ArcClearanceFixture&);
} // namespace pf::compute::qualified_job
