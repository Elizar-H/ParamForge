#pragma once

#include "axial_profile.h"
#include <functional>
#include <string>

namespace pf::compute
{
enum class GeometryIssueReason
{
    InvalidChamferLegs,
    ChamferConsumesLand,
    ChamferLeavesNoFlat,
    ChamferIntersectsWall,
    ClosingBoreConsumesLength,
    TolerancedChamferConsumesLand,
    TolerancedChamferAtAxis,
    TolerancedBoreIntersectsOutside,
    TolerancedShoulderWithoutWall,
    TolerancedChamferIntersectsWall,
    InvalidShoulderFillet,
    InvalidBoreArc,
    InvalidBlindBore,
};
enum class GeometryEdge { None, Front, Back, Both };

struct GeometryIssue
{
    GeometryIssueReason reason;
    std::string surfaceId;
    GeometryEdge edge = GeometryEdge::None;
    // Length is the land/remaining length; minimumLength and maximumDepth are set for a closing bore.
    // Wall thickness and chamfer loss are radial, not diametric. All scalars are in millimetres.
    double length = 0, minimumLength = 0, maximumDepth = 0, radialWall = 0, radialLoss = 0;
};

using GeometryIssueSink = std::function<void(const GeometryIssue&)>;
// Report immediately, in the legacy order, even if a later conversion or traversal throws.
void visitProfileChamferIssues(const ProfileGeometry&, bool calculated, const GeometryIssueSink&);
void visitProfileToleranceIssues(const ProfileGeometry&, bool hadPriorIssues, const GeometryIssueSink&);
} // namespace pf::compute
