#include "legacy_numeric.h"
#include <cmath>
#include <stdexcept>

namespace pf::compute
{
namespace
{
constexpr LegacyNumericRules rules{{
#include "legacy_numeric_schema.inc"
}};
constexpr bool completeInSchemaOrder()
{
    for (std::size_t i = 0; i < rules.size(); ++i)
        if (static_cast<std::size_t>(rules[i].id) != i || rules[i].key.empty() || rules[i].minimum > rules[i].maximum)
            return false;
    return true;
}
static_assert(completeInSchemaOrder(), "Legacy rule identities and order must match schema.json");

using K = LegacyNumericKey;
constexpr LegacyToleranceDimensions dimensions{{
    {K::length, K::lengthLowerDeviation, K::lengthUpperDeviation},
    {K::flangeDiameter, K::flangeLowerDeviation, K::flangeUpperDeviation},
    {K::boreDiameter, K::boreLowerDeviation, K::boreUpperDeviation},
    {K::counterboreDiameter, K::counterboreLowerDeviation, K::counterboreUpperDeviation},
    {K::counterboreDepth, K::counterboreDepthLowerDeviation, K::counterboreDepthUpperDeviation},
    {K::bodyDiameter, K::bodyLowerDeviation, K::bodyUpperDeviation},
    {K::flangeWidth, K::flangeWidthLowerDeviation, K::flangeWidthUpperDeviation},
}};
} // namespace

const LegacyNumericRules& legacyNumericRules() noexcept { return rules; }
LegacyNumericInputs legacyNumericDefaults() noexcept
{
    LegacyNumericInputs out;
    for (const auto& rule : rules)
        out.set(rule.id, rule.initial);
    return out;
}
const LegacyToleranceDimensions& legacyToleranceDimensions() noexcept { return dimensions; }
std::vector<LegacyNumericIssue> legacyEarlyNumericIssues(const LegacyNumericInputs& in)
{
    std::vector<LegacyNumericIssue> errors;
    for (const auto key : {K::bodyDiameter, K::flangeWidth, K::blankLength, K::blankOverhang})
    {
        const auto& rule = rules[static_cast<std::size_t>(key)];
        auto value = in.get(key);
        if (!std::isfinite(value) || value < rule.minimum || value > rule.maximum)
            errors.push_back({key, NumericFieldProblem::OutsideRange});
    }
    return errors;
}
std::vector<LegacyNumericIssue> legacyNumericIssues(const LegacyNumericInputs& in)
{
    std::vector<LegacyNumericIssue> errors;
    for (const auto& rule : rules)
        if (const auto issue = checkNumericField(in.get(rule.id), rule.minimum, rule.maximum, rule.decimals);
            issue != NumericFieldProblem::None)
            errors.push_back({rule.id, issue});
    return errors;
}

void resolveLegacyTolerances(LegacyNumericInputs& in, const LegacyToleranceRequests& requests)
{
    using M = LegacyToleranceMode;
    using P = TolerancePosition;
    for (std::size_t i = 0; i < dimensions.size(); ++i)
    {
        const auto& request = requests[i];
        const auto& d = dimensions[i];
        if (request.mode == M::Explicit)
            continue;
        if (request.mode == M::Malformed)
            throw std::invalid_argument("Обозначение допуска должно быть строкой.");
        const bool outside = d.nominal == K::flangeDiameter || d.nominal == K::bodyDiameter;
        const bool bore = d.nominal == K::boreDiameter || d.nominal == K::counterboreDiameter;
        const auto p = request.position;
        const bool allowedPosition = outside ? (p == P::Shaft || p == P::SymmetricShaft) :
                                     bore ? (p == P::Hole || p == P::SymmetricHole) : p == P::Standard;
        std::pair<double, double> deviations;
        if (request.mode == M::Medium && (d.nominal == K::bodyDiameter || d.nominal == K::flangeWidth))
            deviations = mediumDeviations(in.get(d.nominal));
        else if (request.mode == M::Standard && allowedPosition && request.grade >= 6 && request.grade <= 16)
            deviations = standardDeviations(in.get(d.nominal), p, request.grade);
        else
            throw std::invalid_argument("Недопустимое обозначение допуска для выбранного размера.");
        in.set(d.lower, deviations.first);
        in.set(d.upper, deviations.second);
    }
}

SleeveStockInput legacySleeveStockInput(const LegacyNumericInputs& in, bool autoBlankOverhang, bool autoBlankLength)
{
    const auto size = [&](std::size_t index)
    {
        const auto& d = dimensions[index];
        return SleeveDimension{in.get(d.nominal), in.get(d.lower), in.get(d.upper)};
    };
    return {
        .length = size(0), .boreDiameter = size(2), .counterboreDiameter = size(3), .flangeDiameter = size(1),
        .counterboreDepth = size(4), .bodyDiameter = size(5), .flangeWidth = size(6),
        .cutoffWidth = in.get(K::cutoffWidth), .trimAllowance = in.get(K::trimAllowance),
        .frontFacingAllowance = in.get(K::frontFacingAllowance), .chuckClearance = in.get(K::chuckClearance),
        .gripLength = in.get(K::gripLength), .stockDiameter = in.get(K::stockDiameter), .stockBore = in.get(K::stockBore),
        .clearanceX = in.get(K::clearanceX), .blankOverhang = in.get(K::blankOverhang), .blankLength = in.get(K::blankLength),
        .autoBlankOverhang = autoBlankOverhang, .autoBlankLength = autoBlankLength,
    };
}
} // namespace pf::compute
