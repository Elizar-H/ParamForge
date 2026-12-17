#include "profile_cut_check.h"
#include "numerics.h"
#include "profile_route.h"
#include <algorithm>
#include <cmath>

namespace pf::compute
{
bool fitsStockOpening(const ProfilePlanTool& tool, const ProfileSetup& c)
{
    return !tool.internal || c.clearIn >= tool.minBore - 1.e-8;
}

ProfileToolDemand toolDemand(const ProfilePlanModel& pr, const ProfilePlanCut& cut, const ProfilePlanTool& tool,
                             const ProfileCutCheckInput& input, const ProfileBoreSplits& split)
{
    const auto* land = pr.land(cut.surface);
    if (!land)
        return {};
    if (tool.internal)
    {
        const auto depths = split.find(cut.surface);
        if (depths != split.cend())
            return {std::max(depths->second.frontDepth, depths->second.backDepth)};
        return {pr.borePassEnd(cut.surface, cut.setup == "020", tool.noseRadius, input.trimAllowance).depth};
    }
    if (tool.grooveWidth <= 0)
        return {};
    const auto [start, end] = pr.span(cut.surface);
    return {(input.stockDiameter - land->diameter.aim()) / 2, roundTo(end - start)};
}

std::vector<ProfileCutIssue> toolSetupProblems(const ProfilePlanModel& pr, const ProfilePlanCut& cut,
                                               const ProfilePlanTool& tool, const ProfileCutCheckInput& input,
                                               const ProfileSetup& c, bool reportMissingGrip)
{
    using Issue = ProfileCutIssueKind;
    const bool flipped = cut.setup == "020";
    const auto [start, end] = pr.span(cut.surface);
    double depth = flipped ? roundTo(c.targetLength - start) : end;
    std::vector<ProfileCutIssue> problems;
    if (tool.internal)
    {
        const auto pass = pr.borePassEnd(cut.surface, flipped, tool.noseRadius, input.trimAllowance);
        depth = pass.depth;
        if (pass.runout > pass.availableRunout + 1.e-8)
            problems.push_back({Issue::BoreRunout, pass.runout, pass.availableRunout});
        if (ProfileToolDemand{depth}.tooDeep(tool))
            problems.push_back({Issue::BoreReach, depth, tool.reach, depth - tool.reach, tool.number});
    }
    else if (pr.continuesToPartingPlane(cut))
    {
        depth = c.cutLength;
        if (depth - end + 1.e-8 < tool.noseRadius)
            problems.push_back({Issue::PartingRunout, tool.noseRadius});
    }
    if (flipped && c.secondClampEnd <= c.secondClampStart)
    {
        if (reportMissingGrip)
            problems.push_back({Issue::MissingSecondGrip});
        return problems;
    }
    const double gap = roundTo((flipped ? c.targetLength - c.secondClampEnd : -c.jawsFrontZ) - depth);
    if (gap < 2 - 1.e-8)
        problems.push_back({Issue::JawClearance, 2, gap});
    return problems;
}

std::vector<ProfileCutIssue> setupProblems(const ProfilePlanModel& pr, const ProfilePlanCut& cut,
                                           const ProfileCutCheckInput& input, const ProfileSetup& c,
                                           bool reportMissingGrip)
{
    using Issue = ProfileCutIssueKind;
    if (!canApproach(pr.geometry, cut.surface, cut.setup))
        return {{Issue::ApproachCrossesShoulder}};
    if (!pr.land(cut.surface))
        return {};

    std::vector<ProfileCutIssue> problems;
    const auto append = [&](const std::string& id)
    {
        const auto* tool = pr.tool(id);
        if (!tool)
            return false;
        const auto stage = toolSetupProblems(pr, cut, *tool, input, c, reportMissingGrip);
        problems.insert(problems.end(), stage.cbegin(), stage.cend());
        return true;
    };
    // A missing finishing tool replaces, rather than follows, any roughing problems.
    const auto& finish = cut.toolFor(true);
    if (!append(cut.tool) || (finish != cut.tool && !append(finish)))
        return {{Issue::MissingTool}};
    return problems;
}

ProfileBoreSplits splitBores(const ProfilePlanModel& pr, const ProfileCutCheckInput& input, const ProfileSetup& c)
{
    ProfileBoreSplits result;
    if (c.secondClampEnd <= c.secondClampStart)
        return result;
    // Leave working reach in reserve; avoid assigning a token length of new material to either setup.
    constexpr double reachReserve = 2., minimumNewLength = 2.;
    for (const auto& cut : pr.cuts)
    {
        const auto* tool = pr.tool(cut.tool);
        const auto* finish = pr.tool(cut.toolFor(true));
        if (!tool || !finish || !tool->internal || !finish->internal || !fitsStockOpening(*tool, c) ||
            !fitsStockOpening(*finish, c) ||
            !canApproach(pr.geometry, cut.surface, "010") || !canApproach(pr.geometry, cut.surface, "020"))
            continue;
        if (setupProblems(pr, cut, input, c).empty())
            continue;
        auto other = cut;
        other.setup = cut.setup == "010" ? "020" : "010";
        if (setupProblems(pr, other, input, c).empty())
            continue;

        // The cylindrical contact trails the programmed tip by R at the junction.
        // Both stages use the same split: the larger nose and the shorter boring bar govern it.
        const double radius = std::ceil(std::max(tool->noseRadius, finish->noseRadius) * 1000 - 1.e-8) / 1000;
        const auto [begin, end] = pr.span(cut.surface);
        const double reach = std::min(tool->reach, finish->reach) - reachReserve;
        const double frontLimit = std::min(reach, -c.jawsFrontZ - 2.);
        const double backLimit = std::min(reach, c.targetLength - c.secondClampEnd - 2.);
        const double endMargin = std::max(minimumNewLength + radius, 2 * radius);
        const double low = std::max(begin + endMargin, c.targetLength - backLimit + 2 * radius);
        const double high = std::min(end - endMargin, frontLimit - 2 * radius);
        const double first = std::ceil(low * 1000 - 1.e-8) / 1000;
        const double last = std::floor(high * 1000 + 1.e-8) / 1000;
        if (first <= last)
        {
            const double joint = std::clamp(roundTo((begin + end) / 2), first, last);
            result.insert_or_assign(cut.surface,
                ProfileSplitBore{roundTo(joint + 2 * radius), roundTo(c.targetLength - joint + 2 * radius),
                                 roundTo(2 * radius)});
        }
    }
    return result;
}
} // namespace pf::compute
