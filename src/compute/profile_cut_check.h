#pragma once

#include "profile_plan_input.h"
#include <string>
#include <unordered_map>
#include <vector>

namespace pf::compute
{
using ProfileBoreSplits = std::unordered_map<std::string, ProfileSplitBore>;

struct ProfileCutCheckInput
{
    double trimAllowance = 0, stockDiameter = 0;
};

struct ProfileToolDemand
{
    double depth = 0, grooveWidth = 0;

    bool tooDeep(const ProfilePlanTool& tool) const
    {
        return depth > tool.reach + (tool.internal ? 1.e-8 : .00001);
    }

    bool tooNarrow(const ProfilePlanTool& tool) const
    {
        return grooveWidth < tool.grooveWidth - .00001;
    }
};

enum class ProfileCutIssueKind
{
    ApproachCrossesShoulder,
    MissingTool,
    BoreRunout,
    BoreReach,
    PartingRunout,
    MissingSecondGrip,
    JawClearance,
};

struct ProfileCutIssue
{
    ProfileCutIssueKind kind;
    double required = 0, available = 0, deficit = 0;
    int toolNumber = 0;
};

bool fitsStockOpening(const ProfilePlanTool&, const ProfileSetup&);
ProfileToolDemand toolDemand(const ProfilePlanModel&, const ProfilePlanCut&, const ProfilePlanTool&,
                             const ProfileCutCheckInput&, const ProfileBoreSplits&);
std::vector<ProfileCutIssue> toolSetupProblems(const ProfilePlanModel&, const ProfilePlanCut&, const ProfilePlanTool&,
                                               const ProfileCutCheckInput&, const ProfileSetup&, bool reportMissingGrip);
// Issues are in legacy display order. The caller can localize them and remove
// repeated rendered messages, retaining their first occurrence.
std::vector<ProfileCutIssue> setupProblems(const ProfilePlanModel&, const ProfilePlanCut&,
                                           const ProfileCutCheckInput&, const ProfileSetup&, bool reportMissingGrip = true);
ProfileBoreSplits splitBores(const ProfilePlanModel&, const ProfileCutCheckInput&, const ProfileSetup&);
} // namespace pf::compute
