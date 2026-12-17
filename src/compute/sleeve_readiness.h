#pragma once

#include "stock_setup.h"
#include <optional>
#include <utility>
#include <vector>

namespace pf::compute
{
double minimumSleeveStockDiameter(const SleeveDimension& flange, double finishAllowance);
std::pair<double, double> sleeveBoreLimits(const SleeveDimension& bore, double minToolBore,
                                          double clearanceX, double finishAllowance);
// Numeric gates for the existing optional automatic settings. The caller may
// omit an unavailable catalog tool while using manual blank dimensions.
bool sleeveAutomaticDiameterUsable(const SleeveStockInput&, double finishAllowance);
bool sleeveAutomaticBoreUsable(const SleeveStockInput&, double finishAllowance);
bool resolveSleeveAxialBlank(SleeveStockInput&);
double automaticSleeveStockDiameter(const SleeveDimension& flange, double finishAllowance);
double automaticSleeveStockBore(const SleeveDimension& bore, double minimumToolBore,
                               double clearanceX, double finishAllowance);

enum class NumericFieldProblem { None, NonFinite, OutsideRange, TooManyDecimals };
NumericFieldProblem checkNumericField(double value, double minimum, double maximum, int decimals);
enum class SleeveDimensionProblem { ReversedLimits, NonPositiveMinimum, NoReachableTarget };
std::vector<SleeveDimensionProblem> sleeveDimensionProblems(const SleeveDimension&);

struct SleeveBoringLimits
{
    double minimumBore = 0;
};
struct SleeveManufacturingInput
{
    double finishAllowance = 0, depthOutside = 0, depthInside = 0;
    // Keep entered reach/clearances even when optional catalog validation failed.
    double boringOverhang = 0;
};
enum class SleeveManufacturingReason
{
    InsufficientOutsideAllowance, InsufficientBoreAllowance, OutsideStepTooSmall, InsideStepTooSmall,
    FinishAllowanceExceedsDepth, ToolCannotEnterRawOpening, ToolCannotEnterAfterClearance,
    InsufficientBoringReach, FirstGripTooShort, ChuckClearanceTooSmall,
};
struct SleeveManufacturingIssue
{
    SleeveManufacturingReason reason;
    // For insufficient bore allowance only: required and maximum raw opening,
    // when a validated tool also prevents using any allowed opening.
    std::optional<std::pair<double, double>> obstructingOpening;
};
std::vector<SleeveManufacturingIssue> sleeveManufacturingProblems(const SleeveStockInput&, const SleeveStock&,
    const SleeveManufacturingInput&, const std::optional<SleeveBoringLimits>&);
} // namespace pf::compute
