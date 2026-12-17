#pragma once

#include "qualified_arc_plan.h"
#include <cstddef>
#include <optional>

namespace pf::compute::qualified_job
{
// Legacy offline fixture value. Production derives the geometry from the
// immutable Aim and uses only explicitly supplied installation evidence.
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
    UnsupportedAim,
    UnsupportedController,
    UnsupportedTraversal,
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
ArcClearanceResult verifyOfflineArcClearance(const std::array<Setup, 2>&, const ArcClearanceFixture&);
// The program boundary supplies final, independently decoded virtual-tip
// motions (not encoder metadata). The proof reconstructs the intended recipe
// without asking the planner and uses the separately declared physical stock,
// workholding and tool envelopes. It is an application check, not machine
// qualification. No swept result is returned if either setup fails.
ArcClearanceResult verifyProductionArcClearance(const MeridianProfile& aim, const ArcPlanningInput&,
                                                const std::array<Setup, 2>& decoded);
} // namespace pf::compute::qualified_job
