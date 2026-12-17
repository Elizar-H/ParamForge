#include "profile_shape_readiness.h"
#include <initializer_list>
#include <string_view>
#include <unordered_set>

namespace pf::compute
{
void visitProfileShapeIssues(const ProfileGeometry& profile, const ProfileShapeIssueSink& sink,
                             const ProfileLandMetadataRejected& metadataRejected,
                             const ProfileChamferPassDone& onChamferPassDone)
{
    using Reason = ProfileShapeReason;
    using Chain = ProfileLandChain;
    using Side = GeometryEdge;
    using Stage = ProfileShapeStage;
    if (profile.outer.empty())
    {
        sink(Stage::Inspection, ProfileShapeStructuralIssue{Reason::MissingOuter, {}});
        return;
    }

    bool hasIssues = false;
    const auto report = [&](Stage stage, const ProfileShapeIssue& issue)
    {
        sink(stage, issue);
        hasIssues = true;
    };
    const auto chamferPass = [&](Stage stage)
    {
        visitProfileChamferIssues(profile, stage == Stage::AimChamfer,
            [&](const GeometryIssue& issue) { report(stage, issue); });
        if (onChamferPassDone)
            onChamferPassDone(stage);
    };
    chamferPass(Stage::NominalChamfer);
    if (!hasIssues)
        chamferPass(Stage::AimChamfer);

    std::unordered_set<std::string_view> surfaces{"front", "back"};
    for (const auto chain : {Chain::Outer, Chain::Inner})
    {
        const auto& lands = chain == Chain::Outer ? profile.outer : profile.inner;
        for (std::size_t i = 0; i < lands.size(); ++i)
        {
            const auto& land = lands[i];
            const auto atLand = [&](Reason reason, Side edge = Side::None)
            {
                report(Stage::Inspection, ProfileShapeStructuralIssue{reason, land.id, ProfileShapeLand{chain, i}, edge});
            };
            if (land.id.empty() || land.id == "drill" || surfaces.contains(land.id))
                atLand(Reason::DuplicateOrReservedSurface);
            surfaces.insert(land.id);
            if (i != 0 && land.frontChamfer.present())
                atLand(Reason::IntermediateChamfer, Side::Front);
            if (i + 1 != lands.size() && land.backChamfer.present())
                atLand(Reason::IntermediateChamfer, Side::Back);
            if (metadataRejected && metadataRejected(chain, i))
                atLand(Reason::RejectedLandMetadata);
            visitProfileLandSizeIssues(profile, chain, i, [&](ProfileLandSizeIssue issue)
            {
                using SizeIssue = ProfileLandSizeIssue;
                switch (issue)
                {
                case SizeIssue::InvalidDiameter: atLand(Reason::InvalidDiameter); break;
                case SizeIssue::InvalidLength: atLand(Reason::InvalidLength); break;
                case SizeIssue::NonPositiveSpan: atLand(Reason::NonPositiveSpan); break;
                }
            });
        }
    }

    if (!profileTotalWithinRange(axialTotal(profile, true)))
        report(Stage::Inspection, ProfileShapeStructuralIssue{Reason::TotalOutOfRange, {}});
    const bool hadPriorIssues = hasIssues;
    visitProfileToleranceIssues(profile, hadPriorIssues,
        [&](const GeometryIssue& issue) { report(Stage::Inspection, issue); });
}

std::vector<ProfileShapeIssue> profileShapeIssues(const ProfileGeometry& profile,
                                                 const ProfileLandMetadataRejected& metadataRejected)
{
    std::vector<ProfileShapeIssue> issues;
    visitProfileShapeIssues(profile,
        [&](ProfileShapeStage, const ProfileShapeIssue& issue) { issues.push_back(issue); }, metadataRejected);
    return issues;
}
} // namespace pf::compute
