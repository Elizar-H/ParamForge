#pragma once

#include "meridian_profile.h"
#include <optional>
#include <string_view>
#include <vector>

namespace pf::compute
{
enum class MeridianFilletEditIssueCode
{
    UncertifiedProfile,
    NonNominalProfile,
    InvalidRadius,
    UnknownOuterEdge,
    NotCircularFillet,
    MissingStraightNeighbours,
    NonOrthogonalCorner,
    NonQuarterTurn,
    NotExactTangentFillet,
    SharedJoinVertex,
    ConsumesStraight,
    UnrepresentableRadius,
    InvalidRebuiltProfile,
};

struct MeridianFilletEditResult
{
    std::optional<MeridianProfile> profile;
    std::optional<MeridianFilletEditIssueCode> issue;
    double maximumExclusiveRadius = 0;
    std::vector<MeridianProfileIssue> validationIssues;
};

// Local, immutable nominal edit only: one exact tangent quarter-circle between
// an axial line and a radial line of the outer chain. All IDs are retained.
// The candidate is admitted by the same topology/wall factory as the original.
MeridianFilletEditResult trialMeridianFilletRadius(const MeridianProfile&, std::string_view outerEdgeId, double radius,
                                                  MeridianProfileTolerance = {});
} // namespace pf::compute
