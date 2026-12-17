#include "legacy_prepare.h"
#include <cmath>
#include <exception>
#include <utility>

namespace pf::compute
{
namespace
{
using K = LegacyNumericKey;
void copyFixture(NcSetup& setup, std::string id, const SetupFixture& f)
{
    setup = {std::move(id), f.flipped, f.stockFrontZ, f.jawsFrontZ, f.gripLength, f.gripDiameter, f.rearZ};
}
} // namespace
LegacyPreparation prepareLegacy(const RawLegacySleeve& request)
{
    LegacyPreparation result;
    auto& numerical = result.normalized;
    numerical = request.numeric;
    const auto get = [&](K key) { return numerical.get(key); };
    const auto fail = [&](LegacyPreparationFault reason, const char* detail = "") {
        result.issues.emplace_back(LegacyPreparationIssue{reason, detail});
    };
    const auto append = [&](const auto& issues) {
        for (const auto& issue : issues)
            result.issues.emplace_back(issue);
    };
    append(legacyEarlyNumericIssues(numerical));
    result.rejectedAtRawNumericGate = !result.issues.empty();
    if (request.controller == "axioma")
        result.controller = Controller::AxiomaControl;
    else if (request.controller == "sinumerik840dsl")
        result.controller = Controller::Sinumerik840Dsl;
    else
        result.independentIssues.emplace_back(LegacyPreparationIssue{LegacyPreparationFault::UnknownController, {}});
    if (!request.simulationBlank)
        result.independentIssues.emplace_back(LegacyPreparationIssue{LegacyPreparationFault::InvalidSimulationBlank, {}});
    const auto tooling = validateLegacyToolSetup({request.controller, request.outerTool, request.bodyTool,
                                                   request.boringTool, request.toolNames}, numerical);
    for (const auto& issue : tooling.issues)
        result.independentIssues.emplace_back(issue);
    if (!result.issues.empty())
        return result;

    try
    {
        resolveLegacyTolerances(numerical, request.tolerance);
        if (tooling.issues.empty())
        {
            auto blank = legacySleeveStockInput(numerical, request.autoBlankOverhang, request.autoBlankLength);
            if (resolveSleeveAxialBlank(blank))
            {
                numerical.set(K::blankLength, blank.blankLength);
                numerical.set(K::blankOverhang, blank.blankOverhang);
            }
            const auto finish = get(K::finishAllowance);
            if (request.autoStockDiameter && sleeveAutomaticDiameterUsable(blank, finish))
                numerical.set(K::stockDiameter, automaticSleeveStockDiameter(blank.flangeDiameter, finish));
            if (request.autoStockBore && sleeveAutomaticBoreUsable(blank, finish))
                numerical.set(K::stockBore, automaticSleeveStockBore(blank.boreDiameter, tooling.boringTool->minBore,
                                                                    blank.clearanceX, finish));
        }
    }
    catch (const std::exception& e)
    {
        fail(LegacyPreparationFault::Tolerance, e.what());
        return result;
    }
    append(legacyNumericIssues(numerical));
    if (!result.issues.empty())
        return result;
    for (const auto& d : legacyToleranceDimensions())
        for (const auto issue : sleeveDimensionProblems({get(d.nominal), get(d.lower), get(d.upper)}))
            result.issues.emplace_back(LegacyDimensionIssue{
                issue == SleeveDimensionProblem::NonPositiveMinimum ? d.lower : d.upper, issue});
    if (!result.issues.empty())
        return result;
    const auto blank = legacySleeveStockInput(numerical, request.autoBlankOverhang, request.autoBlankLength);
    append(sleeveNominalGeometryIssues(blank));
    if (!result.issues.empty())
        return result;
    try
    {
        LegacySleeveInput recipe;
        recipe.stock = calculateSleeveStock(blank);
        result.stock = recipe.stock;
        recipe.stockDiameter = blank.stockDiameter;
        recipe.stockBore = blank.stockBore;
        recipe.trimAllowance = blank.trimAllowance;
        recipe.clearanceX = blank.clearanceX;
        recipe.clearanceZ = get(K::clearanceZ);
        recipe.finishAllowance = get(K::finishAllowance);
        recipe.feedRough = get(K::feedRough);
        recipe.feedFinish = get(K::feedFinish);
        recipe.cuttingSpeed = get(K::cuttingSpeed);
        recipe.rpmMax = get(K::rpmMax);
        recipe.depthOutside = get(K::depthOutside);
        recipe.depthInside = get(K::depthInside);
        if (recipe.rpmMax != std::floor(recipe.rpmMax))
            fail(LegacyPreparationFault::NonIntegralRpm);
        append(sleeveToleranceGeometryIssues(blank));
        const auto boringLimits = tooling.issues.empty() && tooling.boringTool ?
            std::optional(SleeveBoringLimits{tooling.boringTool->minBore}) : std::nullopt;
        append(sleeveManufacturingProblems(blank, recipe.stock,
            {recipe.finishAllowance, recipe.depthOutside, recipe.depthInside, get(K::boringOverhang)}, boringLimits));
        append(sleeveFinishingGeometryIssues(blank, recipe.stock.secondClampEnd));
        if (recipe.feedFinish > recipe.feedRough)
            fail(LegacyPreparationFault::FinishFeedAboveRough);
        if (sleevePassCount(recipe) > 400)
            fail(LegacyPreparationFault::PassBudget);
        if (!result.issues.empty() || !result.independentIssues.empty())
            return result;
        const auto& stock = recipe.stock;
        copyFixture(recipe.first, request.firstSetupId, firstSleeveFixture({
            recipe.stockDiameter, stock.stockLength, stock.gripLength, stock.jawsFrontZ}));
        copyFixture(recipe.second, request.secondSetupId, secondSleeveFixture({
            recipe.trimAllowance, stock.targetLength, stock.secondClampEnd, stock.targetBodyDiameter}));
        const auto tool = [&](K number, K corrector) {
            return LegacySleeveTool{static_cast<int>(get(number)), static_cast<int>(get(corrector))};
        };
        recipe.outer = tool(K::outerToolNumber, K::outerCorrector);
        recipe.body = tool(K::bodyToolNumber, K::bodyCorrector);
        recipe.boring = tool(K::boringToolNumber, K::boringCorrector);
        recipe.simulationBlank = request.simulationBlank.value_or(false);
        recipe.labels = request.labels;
        const auto& holder = *tooling.boringTool;
        recipe.boringNote = {
            std::string(holder.id),
            holder.holder == LegacyBoringHolder::Custom ? request.customBoringName : std::string(holder.catalogName),
            holder.diameter, holder.minBore, get(K::boringOverhang), get(K::boringClamp),
        };
        result.recipe = std::move(recipe);
    }
    catch (const std::exception& e)
    {
        fail(LegacyPreparationFault::Calculation, e.what());
    }
    return result;
}
RawLegacyGeneration generateLegacy(const RawLegacySleeve& request, std::string legacyHeading)
{
    RawLegacyGeneration result{prepareLegacy(request), {}};
    if (result.preparation.ok())
        result.generation = generatePrepared({*result.preparation.controller, std::move(legacyHeading),
                                               *result.preparation.recipe});
    return result;
}
} // namespace pf::compute
