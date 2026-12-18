#include "profile_preparation.h"
#include "profile_dimensions.h"
#include "profile_route.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace pf::compute
{
ProfileSetup profileSetupFor(const ProfilePlanModel& model, const ProfileBlankInput& blank)
{
    const auto targetLength = model.total(true);
    const auto& geometry = model.geometry;

    // Retain the first matching interior land, but let setup calculation check
    // the actual groove only when the first-fit search reaches this candidate.
    std::unordered_map<std::string_view, std::size_t> grooveCenters;
    for (std::size_t i = 1; i + 1 < geometry.outer.size(); ++i)
        grooveCenters.try_emplace(geometry.outer[i].id, i);
    std::unordered_set<std::string_view> firstSetupSurfaces;
    for (const auto& cut : model.cuts)
        if (cut.setup == "010")
            firstSetupSurfaces.insert(cut.surface);

    std::vector<ProfileGripLand> outer;
    outer.reserve(geometry.outer.size());
    for (const auto& land : geometry.outer)
    {
        const auto [begin, end] = model.span(land.id);
        const auto center = grooveCenters.find(land.id);
        outer.push_back({begin, end, land.diameter, land.frontChamfer, land.backChamfer,
                         firstSetupSurfaces.contains(land.id), center == grooveCenters.end()
                             ? std::nullopt : std::optional(center->second), land.shoulderRadius});
    }
    std::optional<ProfileDrillPoint> drill;
    if (!geometry.inner.empty() && blank.stockBore == 0)
        if (const auto* tool = model.tool(model.drilling.tool); tool && tool->drill)
            drill = tool->drill;

    return calculateProfileSetup({
        .targetLength = targetLength,
        .outer = outer,
        .lastBoreDiameter = geometry.inner.empty() ? std::nullopt : std::optional(geometry.inner.back().diameter),
        .drill = drill,
        .trimAllowance = blank.trimAllowance,
        .cutoffWidth = blank.cutoffWidth,
        .frontFacingAllowance = blank.frontFacingAllowance,
        .stockDiameter = blank.stockDiameter,
        .stockBore = blank.stockBore,
        .clearanceX = blank.clearanceX,
        .clearanceZ = blank.clearanceZ,
        .chuckClearance = blank.chuckClearance,
        .inputGripLength = blank.gripLength,
        .blankOverhang = blank.blankOverhang,
        .blankLength = blank.blankLength,
        .autoBlankOverhang = blank.autoBlankOverhang,
        .autoBlankLength = blank.autoBlankLength,
        .blindDepth = geometry.blind ? std::optional(boreDepth(geometry, true)) : std::nullopt,
    });
}

void assignProfileSetups(ProfilePlanModel& model, const ProfileBlankInput& blank)
{
    const ProfileCutCheckInput checks{blank.trimAllowance, blank.stockDiameter};
    const auto canMachine = [&](const ProfilePlanCut& cut, const ProfileSetup& c)
    {
        const auto fits = [&](std::string_view id)
        {
            const auto* tool = model.tool(id);
            return tool && fitsStockOpening(*tool, c);
        };
        const auto& finish = cut.toolFor(true);
        if (!fits(cut.tool) || (finish != cut.tool && !fits(finish)))
            return false;
        return setupProblems(model, cut, checks, c).empty();
    };
    const auto unavailable = [&](const ProfileSetup& c)
    {
        std::unordered_set<std::string_view> failed;
        for (const auto& cut : model.cuts)
            if (model.land(cut.surface) && !canMachine(cut, c))
                failed.insert(cut.surface);
        return failed;
    };

    auto failed = unavailable(profileSetupFor(model, blank));
    bool improved;
    do
    {
        improved = false;
        for (auto& cut : model.cuts)
        {
            if (!failed.contains(cut.surface))
                continue;
            const auto original = cut.setup;
            const auto other = original == "010" ? "020" : "010";
            if (!canApproach(model.geometry, cut.surface, other))
                continue;
            cut.setup = other;

            // Workholding depends on the entire trial route, not just the changed cut.
            const auto fixture = profileSetupFor(model, blank);
            if (!canMachine(cut, fixture))
            {
                cut.setup = original;
                continue;
            }
            auto candidate = unavailable(fixture);
            // A repaired valid cut removes its unique surface from the set.
            // Legacy subset comparison is inclusive for duplicate draft cuts.
            if (std::ranges::all_of(candidate, [&](std::string_view surface) { return failed.contains(surface); }))
            {
                failed = std::move(candidate);
                improved = true;
            }
            else
                cut.setup = original;
        }
    } while (improved && !failed.empty());
    orderProfileCuts(model);
}

PreparedProfile resolveProfileBlank(ProfilePlanModel model, ProfileBlankInput blank)
{
    orderProfileCuts(model);
    if (model.geometry.outer.empty())
        return {std::move(model), blank, {}};

    if (blank.autoStockDiameter)
        blank.stockDiameter = std::ceil(largestOuterLimit(model.geometry) + ProfileOuterStockAllowance);
    if (blank.autoStockBore)
        blank.stockBore = std::max(0., std::floor(smallestBoreTarget(model.geometry) - ProfileBoreStockAllowance));
    assignProfileSetups(model, blank);
    const auto stock = profileSetupFor(model, blank);
    blank.blankLength = stock.rawStockLength;
    blank.blankOverhang = stock.stockOverhang;
    return {std::move(model), blank, stock};
}

void expandBoreSplits(ProfilePlanModel& model, const ProfileBoreSplits& split)
{
    if (split.empty())
        return;
    auto& cuts = model.cuts;
    const auto assigned = cuts.size();
    for (std::size_t i = 0; i < assigned; ++i)
        if (split.contains(cuts[i].surface))
        {
            auto cut = cuts[i];
            cut.setup = cut.setup == "010" ? "020" : "010";
            cuts.push_back(std::move(cut));
        }
    orderProfileCuts(model);
}
} // namespace pf::compute
