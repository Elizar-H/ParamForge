#pragma once

#include "sleeve_readiness.h"
#include "tolerance_math.h"
#include <array>
#include <cstddef>
#include <string_view>

namespace pf::compute
{
// These are the typed engineering keys, not persisted field/value maps. The
// presentation titles, units and legacy aliases remain with the application.
enum class LegacyNumericKey : std::size_t
{
    bodyToolNumber, bodyCorrector, outerToolNumber, outerCorrector, boringToolNumber, boringCorrector,
    length, flangeDiameter, bodyDiameter, flangeWidth, boreDiameter, counterboreDiameter, counterboreDepth,
    stockDiameter, stockBore, blankLength, blankOverhang, trimAllowance, cutoffWidth, gripLength, chuckClearance,
    frontFacingAllowance, depthOutside, depthInside, finishAllowance, cuttingSpeed, feedRough, feedFinish, rpmMax,
    clearanceX, clearanceZ, boreLowerDeviation, boreUpperDeviation, counterboreLowerDeviation,
    counterboreUpperDeviation, flangeLowerDeviation, flangeUpperDeviation, lengthLowerDeviation,
    lengthUpperDeviation, counterboreDepthLowerDeviation, bodyLowerDeviation, bodyUpperDeviation,
    flangeWidthLowerDeviation, flangeWidthUpperDeviation, counterboreDepthUpperDeviation, boringOverhang, boringClamp,
    customBoringDiameter, customBoringMinBore, customBoringOffset, customBoringLength, customBoringMaxOverhang,
    count
};
inline constexpr auto LegacyNumericCount = static_cast<std::size_t>(LegacyNumericKey::count);
struct LegacyNumericRule
{
    LegacyNumericKey id;
    std::string_view key;
    double minimum, maximum, initial;
    int decimals;
};
using LegacyNumericRules = std::array<LegacyNumericRule, LegacyNumericCount>;
struct LegacyNumericInputs
{
    std::array<double, LegacyNumericCount> values{};
    double get(LegacyNumericKey key) const noexcept { return values[static_cast<std::size_t>(key)]; }
    void set(LegacyNumericKey key, double value) noexcept { values[static_cast<std::size_t>(key)] = value; }
};
struct LegacyNumericIssue
{
    LegacyNumericKey key;
    NumericFieldProblem reason;
};
const LegacyNumericRules& legacyNumericRules() noexcept;
LegacyNumericInputs legacyNumericDefaults() noexcept;
std::vector<LegacyNumericIssue> legacyEarlyNumericIssues(const LegacyNumericInputs&);
std::vector<LegacyNumericIssue> legacyNumericIssues(const LegacyNumericInputs&);
struct LegacyToleranceDimension
{
    LegacyNumericKey nominal, lower, upper;
};
using LegacyToleranceDimensions = std::array<LegacyToleranceDimension, 7>;
const LegacyToleranceDimensions& legacyToleranceDimensions() noexcept;
enum class LegacyToleranceMode { Explicit, Standard, Medium, Malformed };
struct LegacyToleranceRequest
{
    LegacyToleranceMode mode = LegacyToleranceMode::Explicit;
    TolerancePosition position = TolerancePosition::Standard;
    int grade = 0;
};
using LegacyToleranceRequests = std::array<LegacyToleranceRequest, 7>;
void resolveLegacyTolerances(LegacyNumericInputs&, const LegacyToleranceRequests&);
SleeveStockInput legacySleeveStockInput(const LegacyNumericInputs&, bool autoBlankOverhang, bool autoBlankLength);
} // namespace pf::compute
