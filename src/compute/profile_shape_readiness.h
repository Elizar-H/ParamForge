#pragma once

#include "profile_dimensions.h"
#include "profile_geometry_validation.h"
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace pf::compute
{
enum class ProfileShapeReason
{
    MissingOuter,
    DuplicateOrReservedSurface,
    IntermediateChamfer,
    RejectedLandMetadata,
    InvalidDiameter,
    InvalidLength,
    NonPositiveSpan,
    TotalOutOfRange,
};

struct ProfileShapeLand
{
    ProfileLandChain chain;
    std::size_t index;
};

struct ProfileShapeStructuralIssue
{
    ProfileShapeReason reason;
    std::string surfaceId;
    std::optional<ProfileShapeLand> land = std::nullopt;
    GeometryEdge edge = GeometryEdge::None;
};

using ProfileShapeIssue = std::variant<ProfileShapeStructuralIssue, GeometryIssue>;
enum class ProfileShapeStage { NominalChamfer, AimChamfer, Inspection };
using ProfileShapeIssueSink = std::function<void(ProfileShapeStage, const ProfileShapeIssue&)>;
using ProfileLandMetadataRejected = std::function<bool(ProfileLandChain, std::size_t)>;
using ProfileChamferPassDone = std::function<void(ProfileShapeStage)>;

// Inspects an already-resolved native profile with canonical UTF-8 surface IDs. Resolve raw
// grades and the closing bore first. A metadata predicate, if supplied, runs once per land
// after intermediate chamfer reports and before numeric reports. It can perform host checks
// for metadata not stored in ProfileGeometry (e.g. original display names).
//
// During a chamfer stage, immediately format findings into a pending group; commit only when
// onChamferPassDone is called. It is not called if that pass or the sink raises an exception.
// Inspection findings are final as emitted, including findings preceding a later exception.
void visitProfileShapeIssues(const ProfileGeometry&, const ProfileShapeIssueSink&,
                             const ProfileLandMetadataRejected& = {}, const ProfileChamferPassDone& = {});
std::vector<ProfileShapeIssue> profileShapeIssues(const ProfileGeometry&, const ProfileLandMetadataRejected& = {});
} // namespace pf::compute
