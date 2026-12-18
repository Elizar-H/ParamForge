#include "profile_process_readiness.h"
#include "numerics.h"
#include "profile_dimensions.h"
#include "profile_route.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace pf::compute
{
namespace
{
using Reason = ProfileProcessReason;
using Field = ProfileProcessParameter;

bool in(double n, double low, double high)
{
    return std::isfinite(n) && n >= low && n <= high;
}

bool needsDrilling(const ProfilePlanModel& model, const ProfileProcessInput& input)
{
    return !model.geometry.inner.empty() && input.blank.stockBore == 0;
}

std::size_t toolIndex(const ProfilePlanModel& model, const ProfilePlanTool& tool)
{
    return static_cast<std::size_t>(&tool - model.tools.data());
}

bool matchesToolType(const ProfileGeometry& geometry, std::string_view surface, const ProfilePlanTool& tool)
{
    if (tool.drill || surface == "drill")
        return tool.drill && surface == "drill";
    const bool bore = std::ranges::any_of(geometry.inner, [&](const auto& land) { return land.id == surface; });
    return tool.internal == bore && (tool.grooveWidth > 0) == externalGroove(geometry, surface);
}
} // namespace

void visitProfileParameterIssues(const ProfilePlanModel& model, const ProfileProcessInput& input,
                                 const ProfileProcessSink& report)
{
    const auto& b = input.blank;
    if (input.controller != "axioma" && input.controller != "sinumerik840dsl")
        report({.reason = Reason::UnknownController});
    for (const auto& [field, value] : {
             std::pair{Field::StockDiameter, b.stockDiameter}, std::pair{Field::BlankLength, b.blankLength},
             std::pair{Field::BlankOverhang, b.blankOverhang}, std::pair{Field::TrimAllowance, b.trimAllowance},
             std::pair{Field::FrontFacingAllowance, b.frontFacingAllowance}, std::pair{Field::CutoffWidth, b.cutoffWidth},
             std::pair{Field::ClearanceX, b.clearanceX}, std::pair{Field::ClearanceZ, b.clearanceZ},
             std::pair{Field::GripLength, b.gripLength}, std::pair{Field::ChuckClearance, b.chuckClearance},
             std::pair{Field::RpmMax, input.rpmMax}})
        if (!in(value, .001, 10000))
            report({.reason = Reason::PositiveParameterRange, .parameter = field});
    if (std::ranges::any_of(model.cuts, &ProfilePlanCut::finishPass) && !in(input.finishAllowance, .001, 10000))
        report({.reason = Reason::PositiveParameterRange, .parameter = Field::FinishAllowance});
    if (!in(b.stockBore, 0, b.stockDiameter - .001))
        report({.reason = Reason::InvalidStockOpening});
}

void visitProfileSpeedLimitIssues(const ProfileProcessInput& input, const ProfileProcessSink& report)
{
    if (input.rpmMax != std::floor(input.rpmMax))
        report({.reason = Reason::FractionalRpmLimit});
}

void visitProfileStockIssues(const ProfilePlanModel& model, const ProfileProcessInput& input, const ProfileSetup& c,
                             const ProfileProcessSink& report)
{
    const auto& b = input.blank;
    if (c.gripLength < ProfileGripLength - 1.e-8)
        report({.reason = Reason::FirstGripTooShort, .required = roundTo(c.stockOverhang + ProfileGripLength),
                .available = c.rawStockLength, .auxiliary = c.stockOverhang});
    if (c.chuckClearance < 10 - 1.e-8)
        report({.reason = Reason::ChuckClearance, .required = 10, .available = c.chuckClearance,
                .auxiliary = roundTo(c.stockOverhang + 10 - c.chuckClearance)});
    if (c.secondClampEnd <= c.secondClampStart)
        report({.reason = Reason::NoSecondGrip});
    if (model.geometry.blind)
    {
        if (b.stockBore != 0 || b.autoStockBore)
            report({.reason = Reason::BlindBoreStock});
        if (model.geometry.firstEndLeft)
            report({.reason = Reason::BlindBoreSetup});
    }
    if (model.geometry.inner.empty() && b.stockBore != 0)
        report({.reason = Reason::SolidPartWithBoredStock});
    for (std::size_t i = 0; i < model.geometry.outer.size(); ++i)
        if (b.stockDiameter <= model.geometry.outer[i].diameter.aim())
            report({.reason = Reason::OutsideAllowance, .outerLand = i});

    if (needsDrilling(model, input))
    {
        const auto* tool = model.tool(model.drilling.tool);
        if (!tool || !tool->drill)
            report({.reason = Reason::MissingDrill});
        else
        {
            const auto index = toolIndex(model, *tool);
            if (model.geometry.blind && tool->drill != model.geometry.blind)
                report({.reason = Reason::BlindBoreDrill, .tool = index,
                        .required = model.geometry.blind->diameter, .auxiliary = model.geometry.blind->angle});
            const auto bore = smallestBoreTarget(model.geometry);
            if (c.boreEntryDiameter >= bore)
                report({.reason = Reason::NoBoringAllowanceAfterDrill, .tool = index, .required = bore,
                        .available = c.boreEntryDiameter});
            if (c.drillDepth > tool->reach + 1.e-8)
                report({.reason = Reason::InsufficientDrillReach, .tool = index, .required = c.drillDepth,
                        .available = tool->reach, .deficit = c.drillDepth - tool->reach});
            if (c.drillDepth + b.clearanceZ > -c.jawsFrontZ + 1.e-8)
                report({.reason = Reason::DrillOverhang,
                        .required = roundTo(b.frontFacingAllowance + c.drillDepth + b.clearanceZ)});
            if (!in(model.drilling.feed, .001, 10))
                report({.reason = Reason::DrillFeed});
            if (!model.drilling.rpm && !in(model.drilling.speed, .1, 3000))
                report({.reason = Reason::DrillSpeed});
            if (model.drilling.rpm && !in(model.drilling.rpm, 1, input.rpmMax))
                report({.reason = Reason::DrillRpm, .available = input.rpmMax});
        }
    }
    else if (!model.geometry.inner.empty() && b.stockBore >= smallestBoreTarget(model.geometry))
        report({.reason = Reason::NoBoringAllowanceInStock});
}

void visitProfileToolIssues(const ProfilePlanModel& model, const ProfileProcessInput& input,
                            const ProfileProcessSink& report, const ProfileToolMetadataRejected& metadataRejected)
{
    std::unordered_set<std::string_view> toolIds;
    std::unordered_map<int, std::size_t> numbers;
    for (std::size_t i = 0; i < model.tools.size(); ++i)
    {
        const auto& tool = model.tools[i];
        const auto issue = [&](Reason reason) { report({.reason = reason, .tool = i}); };
        if (tool.id.empty() || toolIds.contains(tool.id))
            issue(Reason::DuplicateToolId);
        if (metadataRejected && metadataRejected(i))
            issue(Reason::ToolName);
        if (tool.number < 1 || tool.number > 99)
            issue(Reason::ToolNumber);
        else if (const auto previous = numbers.find(tool.number); previous != numbers.end())
            report({.reason = Reason::DuplicateToolNumber, .tool = i, .previousTool = previous->second});
        const int maxOffset = input.controller == "axioma" ? 4 : 99;
        if (tool.corrector < 1 || tool.corrector > maxOffset)
            report({.reason = Reason::Corrector, .tool = i, .available = static_cast<double>(maxOffset)});
        if (tool.drill)
        {
            if (tool.internal || tool.grooveWidth != 0)
                issue(Reason::DrillToolType);
            if (!in(tool.drill->diameter, .001, 10000))
                issue(Reason::DrillDiameter);
            if (!in(tool.drill->angle, .01, 179.99))
                issue(Reason::DrillAngle);
            if (!in(tool.reach, .001, 10000))
                issue(Reason::DrillReach);
        }
        else if (!in(tool.noseRadius, .001, 10))
            issue(Reason::ToolNoseRadius);
        if (tool.internal && !in(tool.minBore, .001, 10000))
            issue(Reason::BoringMinimumOpening);
        if (tool.internal && !in(tool.reach, .001, 10000))
            issue(Reason::BoringReach);
        if (tool.grooveWidth != 0 && (tool.internal || !in(tool.grooveWidth, .01, 100) || !in(tool.reach, .01, 1000)))
        {
            if (tool.internal)
                issue(Reason::InternalGrooveTool);
            if (!in(tool.grooveWidth, .01, 100))
                issue(Reason::GrooveWidth);
            if (!in(tool.reach, .01, 1000))
                issue(Reason::GrooveReach);
        }
        toolIds.insert(tool.id);
        numbers.insert_or_assign(tool.number, i);
    }
}

ProfileBoreSplits visitProfileRouteIssues(const ProfilePlanModel& model, const ProfileProcessInput& input,
                                         const ProfileSetup& c, const ProfileProcessSink& report)
{
    const auto& b = input.blank;
    const auto& geometry = model.geometry;
    const bool drilling = needsDrilling(model, input);
    const ProfileCutCheckInput checks{b.trimAllowance, b.stockDiameter};
    auto split = splitBores(model, checks, c);
    std::unordered_set<std::string_view> surfaces{"front", "back"}, seen;
    for (const auto* chain : {&geometry.outer, &geometry.inner})
        for (const auto& land : *chain)
            surfaces.insert(land.id);
    std::unordered_map<std::string_view, std::vector<std::string>> blockedBores;
    std::string_view lastSetup;

    for (std::size_t i = 0; i < model.cuts.size(); ++i)
    {
        const auto& step = model.cuts[i];
        const auto& id = step.surface;
        const auto issue = [&](Reason reason) { report({.reason = reason, .cut = i}); };
        if (!surfaces.contains(id) || seen.contains(id))
        {
            issue(Reason::DuplicateOrUnknownCut);
            continue;
        }
        seen.insert(id);
        if (accessibleSetup(geometry, id).empty())
        {
            issue(Reason::NoAccessibleSetup);
            continue;
        }
        // Face rows are not reassigned as cylinders are. An unknown setup ID
        // must never silently disappear from a successfully compiled route.
        if (step.setup != "010" && step.setup != "020")
        {
            issue(Reason::FacingOrSetupOrder);
            continue;
        }
        if (step.setup != lastSetup)
        {
            if ((lastSetup.empty() && step.setup != "010") || lastSetup == "020" ||
                id != (step.setup == "010" ? "front" : "back"))
                issue(Reason::FacingOrSetupOrder);
            lastSetup = step.setup;
        }
        const auto* land = model.land(id);
        const auto* tool = model.tool(step.tool);
        if (!tool || !matchesToolType(geometry, id, *tool))
        {
            issue(Reason::MissingCutTool);
            continue;
        }
        const auto* finish = model.tool(step.toolFor(true));
        if (!finish || !matchesToolType(geometry, id, *finish))
        {
            issue(Reason::MissingFinishTool);
            continue;
        }
        if (!drilling || c.drillDepth > 0)
        {
            if (!fitsStockOpening(*tool, c))
                blockedBores[tool->id].push_back(id);
            if (finish != tool && !fitsStockOpening(*finish, c))
                blockedBores[finish->id].push_back(id);
        }
        if (step.fixedRpm < 0 || step.fixedRpm > input.rpmMax)
        {
            report({.reason = Reason::FixedRpmLimit, .cut = i, .required = static_cast<double>(step.fixedRpm),
                    .available = input.rpmMax});
            continue;
        }
        if (!in(step.depth, .001, 100) || !in(step.feed, .001, 10) ||
            (!step.fixedRpm && !in(step.speed, .1, 3000)))
        {
            issue(Reason::CuttingConditions);
            continue;
        }
        if (step.finishPass && !in(step.finishFeed, .001, 10))
        {
            issue(Reason::FinishFeed);
            continue;
        }
        if (!land)
            continue;

        auto problems = setupProblems(model, step, checks, c, false);
        if (!problems.empty() && !split.contains(id))
        {
            auto alternate = model;
            auto& other = alternate.cuts[i];
            other.setup = step.setup == "020" ? "010" : "020";
            auto otherProblems = setupProblems(alternate, other, checks, profileSetupFor(alternate, b));
            const bool lacksSplitReserve = tool->internal && fitsStockOpening(*tool, c) &&
                c.secondClampEnd > c.secondClampStart && !otherProblems.empty() &&
                canApproach(geometry, id, "010") && canApproach(geometry, id, "020");
            report({.reason = Reason::SetupFit, .tool = toolIndex(model, *tool), .cut = i,
                    .lacksSplitReserve = lacksSplitReserve, .setup = std::move(problems),
                    .alternate = std::move(otherProblems)});
        }
        if (tool->grooveWidth > 0)
        {
            const auto checkGroove = [&](const ProfilePlanTool& insert)
            {
                const auto need = toolDemand(model, step, insert, checks, split);
                const double width = need.grooveWidth;
                const auto index = toolIndex(model, insert);
                if (need.tooNarrow(insert))
                    report({.reason = Reason::GrooveTooNarrow, .tool = index, .cut = i, .required = insert.grooveWidth,
                            .available = width, .deficit = insert.grooveWidth - width});
                else if (in(width, .001, 10000) && insert.plungeColumns(width) == 0)
                    report({.reason = Reason::NoFlatGrooveEdge, .tool = index, .cut = i});
                if (need.tooDeep(insert))
                    report({.reason = Reason::GrooveInsufficientDepth, .tool = index, .cut = i, .required = need.depth,
                            .available = insert.reach, .deficit = need.depth - insert.reach});
            };
            checkGroove(*tool);
            if (finish != tool)
                checkGroove(*finish);
        }
    }

    // The first matching tool record consumes the shared set of affected surfaces.
    for (std::size_t i = 0; i < model.tools.size(); ++i)
    {
        const auto& tool = model.tools[i];
        const auto it = blockedBores.find(tool.id);
        if (it == blockedBores.end())
            continue;
        auto affected = std::move(it->second);
        blockedBores.erase(it);
        if (affected.empty())
            continue;
        std::vector<std::size_t> affectedCuts;
        for (std::size_t j = 0; j < model.cuts.size(); ++j)
            if (std::ranges::find(affected, model.cuts[j].surface) != affected.cend())
                affectedCuts.push_back(j);
        const auto required = roundTo(tool.minBore + 2 * b.clearanceX);
        report({.reason = Reason::BlockedBoreTool, .tool = i, .required = required, .available = c.boreEntryDiameter,
                .deficit = required - c.boreEntryDiameter, .auxiliary = c.clearIn,
                .affectedSurfaces = std::move(affected), .affectedCuts = std::move(affectedCuts)});
    }
    if (seen != surfaces)
        report({.reason = Reason::IncompleteRoute});
    return split;
}
} // namespace pf::compute
