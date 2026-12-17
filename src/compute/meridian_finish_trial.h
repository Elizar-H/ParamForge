#pragma once

#include "meridian_profile.h"
#include <optional>
#include <string>
#include <string_view>

namespace pf::compute
{
enum class MeridianFinishDatum { Undeclared, CadEndToolCenter };
enum class MeridianFinishTraversal { ProfileForward, ProfileBackward };

struct MeridianFinishTrialRequest
{
    std::string_view outerEdgeId;
    double insertRadiusMm = 0.;
    // Measured on the physical predecessor and successor of the fillet, in
    // canonical profile order. Reversing trace traversal swaps lead roles.
    double leadBeforeMm = 0., leadAfterMm = 0.;
    MeridianFinishDatum datum = MeridianFinishDatum::Undeclared;
    MeridianFinishTraversal traversal = MeridianFinishTraversal::ProfileForward;
};

enum class MeridianFinishTrialIssueCode
{
    UncertifiedProfile,
    UndeclaredToolCenterDatum,
    InvalidTraversal,
    InvalidInsertRadius,
    InvalidLeadLength,
    UnknownOuterEdge,
    UnsupportedFillet,
    MissingStraightNeighbours,
    NotTangentCylinderAndShoulder,
    InsertDoesNotFit,
    InsufficientStraightLead,
    UnrepresentableOffset,
};

struct MeridianFinishTrialTrace
{
    std::string edgeId, leadInEdgeId, leadOutEdgeId;
    MeridianLine leadIn;
    MeridianArc fillet;
    MeridianLine leadOut;
    double insertRadiusMm;
    MeridianFinishDatum datum;
    MeridianFinishTraversal traversal;
    MeridianProfileRole profileRole;
};

struct MeridianFinishTrialResult
{
    std::optional<MeridianFinishTrialTrace> trace;
    std::optional<MeridianFinishTrialIssueCode> issue;
};

// Analytic local trace of an ideal circular insert center in the declared
// CAD-end (Z=0, R measured from the axis) frame. This is not a tool-tip/G54
// conversion and does not assess stock, holder, jaw, approach or clearance.
// No machine motion, tool/offset table, project, STEP or release result.
MeridianFinishTrialResult trialMeridianFinish(const MeridianProfile&, const MeridianFinishTrialRequest&);
} // namespace pf::compute
