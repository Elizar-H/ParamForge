#include "sleeve_readiness.h"
#include "numerics.h"
#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace pf::compute
{
namespace
{
bool usable(std::initializer_list<double> values)
{
    return std::ranges::all_of(values, [](double value) {
        return std::isfinite(value) && std::abs(value) <= 10000;
    });
}
}
double minimumSleeveStockDiameter(const SleeveDimension& flange, double finishAllowance)
{
    return roundedDimensionSum({target(flange.nominal, flange.lowerDeviation, flange.upperDeviation),
                                finishAllowance, finishAllowance, .1});
}
std::pair<double, double> sleeveBoreLimits(const SleeveDimension& bore, double minToolBore,
                                          double clearanceX, double finishAllowance)
{
    const auto minimum = dimensionTicks(minToolBore) + 2 * dimensionTicks(clearanceX);
    const auto maximum = dimensionTicks(target(bore.nominal, bore.lowerDeviation, bore.upperDeviation)) -
                         2 * dimensionTicks(finishAllowance) - dimensionTicks(.1);
    return {static_cast<double>(minimum) / 10000, static_cast<double>(maximum) / 10000};
}
bool sleeveAutomaticDiameterUsable(const SleeveStockInput& input, double finishAllowance)
{
    const auto& flange = input.flangeDiameter;
    return usable({flange.nominal, flange.lowerDeviation, flange.upperDeviation, finishAllowance});
}
bool sleeveAutomaticBoreUsable(const SleeveStockInput& input, double finishAllowance)
{
    const auto& bore = input.boreDiameter;
    return usable({bore.nominal, bore.lowerDeviation, bore.upperDeviation, finishAllowance, input.clearanceX});
}
bool resolveSleeveAxialBlank(SleeveStockInput& input)
{
    if (usable({input.length.nominal, input.length.lowerDeviation, input.length.upperDeviation,
                input.trimAllowance, input.cutoffWidth, input.frontFacingAllowance, input.gripLength,
                input.chuckClearance, input.blankLength, input.blankOverhang}))
    {
        const auto stock = calculateSleeveStock(input);
        input.blankLength = stock.rawStockLength;
        input.blankOverhang = stock.stockOverhang;
        return true;
    }
    return false;
}
double automaticSleeveStockDiameter(const SleeveDimension& flange, double finishAllowance)
{
    return std::ceil(std::max(flange.nominal + 4, minimumSleeveStockDiameter(flange, finishAllowance)));
}
double automaticSleeveStockBore(const SleeveDimension& bore, double minimumToolBore,
                               double clearanceX, double finishAllowance)
{
    const auto [minimum, maximum] = sleeveBoreLimits(bore, minimumToolBore, clearanceX, finishAllowance);
    return std::max(minimum, std::floor(std::min(bore.nominal - 2, maximum)));
}

NumericFieldProblem checkNumericField(double value, double minimum, double maximum, int decimals)
{
    if (!std::isfinite(value))
        return NumericFieldProblem::NonFinite;
    if (value < minimum || value > maximum)
        return NumericFieldProblem::OutsideRange;
    if (std::abs(value - roundTo(value, decimals)) > 1.e-10)
        return NumericFieldProblem::TooManyDecimals;
    return NumericFieldProblem::None;
}
std::vector<SleeveDimensionProblem> sleeveDimensionProblems(const SleeveDimension& size)
{
    const auto [nominal, lo, hi] = size;
    std::vector<SleeveDimensionProblem> errors;
    if (hi < lo)
        errors.push_back(SleeveDimensionProblem::ReversedLimits);
    if (nominal + lo <= 0)
        errors.push_back(SleeveDimensionProblem::NonPositiveMinimum);
    const auto aim = target(nominal, lo, hi);
    if (hi >= lo && (aim < nominal + lo - 1.e-10 || aim > nominal + hi + 1.e-10))
        errors.push_back(SleeveDimensionProblem::NoReachableTarget);
    return errors;
}

std::vector<SleeveManufacturingIssue> sleeveManufacturingProblems(const SleeveStockInput& stock,
    const SleeveStock& c, const SleeveManufacturingInput& process, const std::optional<SleeveBoringLimits>& tool)
{
    using R = SleeveManufacturingReason;
    std::vector<SleeveManufacturingIssue> errors;
    const auto add = [&](R reason) { errors.push_back({reason, std::nullopt}); };
    const auto minRemoval = 2 * (process.finishAllowance + .05);
    if (stock.stockDiameter < minimumSleeveStockDiameter(stock.flangeDiameter, process.finishAllowance) - 1.e-8)
        add(R::InsufficientOutsideAllowance);
    if (c.targetBoreDiameter - stock.stockBore < minRemoval - 1.e-8)
    {
        add(R::InsufficientBoreAllowance);
        const auto allowed = c.targetBoreDiameter - minRemoval;
        if (tool && tool->minimumBore + 2 * stock.clearanceX > allowed)
            errors.back().obstructingOpening = std::pair{tool->minimumBore + 2 * stock.clearanceX, allowed};
    }
    if (c.targetFlangeDiameter - c.targetBodyDiameter < minRemoval - 1.e-8)
        add(R::OutsideStepTooSmall);
    if (c.targetCounterboreDiameter - c.targetBoreDiameter < minRemoval - 1.e-8)
        add(R::InsideStepTooSmall);
    if (process.finishAllowance > std::min(process.depthOutside, process.depthInside))
        add(R::FinishAllowanceExceedsDepth);
    if (tool)
    {
        if (stock.stockBore < tool->minimumBore)
            add(R::ToolCannotEnterRawOpening);
        if (c.clearIn < tool->minimumBore - 1.e-8)
            add(R::ToolCannotEnterAfterClearance);
    }
    if (c.cutLength > process.boringOverhang - 5 + 1.e-8)
        add(R::InsufficientBoringReach);
    if (c.gripLength < 25 - 1.e-8)
        add(R::FirstGripTooShort);
    if (c.chuckClearance < 10 - 1.e-8)
        add(R::ChuckClearanceTooSmall);
    return errors;
}
} // namespace pf::compute
