#include "legacy_tooling.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace pf::compute
{
namespace
{
using Key = LegacyNumericKey;
using Issue = LegacyToolIssueKind;

constexpr std::array<LegacyBoringTool, 2> Catalog{{
    {LegacyBoringHolder::A32T, "a32t", "A32T-SCLCR 12", 32, 40, 22, 300, 48, 128},
    {LegacyBoringHolder::A40T, "a40t", "A40T-SCLCR 12", 40, 50, 27, 300, 60, 160},
}};

constexpr std::array positions{
    std::pair{Key::outerToolNumber, false}, std::pair{Key::outerCorrector, true},
    std::pair{Key::bodyToolNumber, false}, std::pair{Key::bodyCorrector, true},
    std::pair{Key::boringToolNumber, false}, std::pair{Key::boringCorrector, true},
};

constexpr std::array toolDimensions{
    Key::boringOverhang, Key::boringClamp, Key::customBoringDiameter, Key::customBoringMinBore,
    Key::customBoringOffset, Key::customBoringLength, Key::customBoringMaxOverhang,
};
} // namespace

std::span<const LegacyBoringTool> legacyBoringCatalog() noexcept
{
    return Catalog;
}

std::optional<LegacyBoringTool> resolveLegacyBoringTool(std::string_view id, const LegacyNumericInputs& numeric)
{
    if (id == LegacyCustomToolId)
        return LegacyBoringTool{LegacyBoringHolder::Custom, LegacyCustomToolId, {},
                                numeric.get(Key::customBoringDiameter), numeric.get(Key::customBoringMinBore),
                                numeric.get(Key::customBoringOffset), numeric.get(Key::customBoringLength), 1,
                                numeric.get(Key::customBoringMaxOverhang)};
    const auto it = std::ranges::find(Catalog, id, &LegacyBoringTool::id);
    return it != Catalog.end() ? std::optional(*it) : std::nullopt;
}

LegacyToolValidation validateLegacyToolSetup(const LegacyToolInput& input, const LegacyNumericInputs& numeric)
{
    LegacyToolValidation result{resolveLegacyBoringTool(input.boringTool, numeric), {}};
    auto& issues = result.issues;
    const auto fail = [&](Issue reason, std::optional<Key> field = {}, double minimum = 0, double maximum = 0,
                          double actual = 0)
    {
        issues.push_back({reason, field, minimum, maximum, actual});
    };
    if (!result.boringTool)
    {
        fail(Issue::UnknownBoringTool);
        return result;
    }
    const auto& tool = *result.boringTool;
    if (input.outerTool != LegacyOuterToolId && input.outerTool != LegacyCustomToolId)
        fail(Issue::UnknownOuterTool);
    if (input.bodyTool != LegacyBodyToolId && input.bodyTool != LegacyCustomToolId)
        fail(Issue::UnknownBodyTool);
    if (input.outerTool == LegacyCustomToolId && !input.names.outerCustomAccepted)
        fail(Issue::CustomOuterName);
    if (input.bodyTool == LegacyCustomToolId && !input.names.bodyCustomAccepted)
        fail(Issue::CustomBodyName);

    for (const auto& [key, corrector] : positions)
    {
        const int maximum = corrector && input.controller == "axioma" ? 4 : 99;
        const auto value = numeric.get(key);
        if (!std::isfinite(value) || value < 1 || value > maximum || value != std::floor(value))
            fail(corrector ? Issue::CorrectorNumberRange : Issue::ToolNumberRange, key, 1, maximum, value);
    }
    const auto outside = numeric.get(Key::outerToolNumber);
    const auto boring = numeric.get(Key::boringToolNumber);
    const auto body = numeric.get(Key::bodyToolNumber);
    if (outside == boring)
        fail(Issue::OuterBoringNumberCollision, Key::boringToolNumber, 0, 0, boring);
    if (body == outside || body == boring)
        fail(Issue::BodyNumberCollision, Key::bodyToolNumber, 0, 0, body);

    // Dormant custom values have always been validated for all catalog selections.
    for (const auto key : toolDimensions)
    {
        const auto value = numeric.get(key);
        if (!std::isfinite(value) || value <= 0 || value > 1000)
            fail(Issue::ToolDimensionRange, key, 0, 1000, value);
    }
    if (!issues.empty())
        return result;

    if (tool.holder == LegacyBoringHolder::Custom)
    {
        if (!input.names.boringLengthAccepted)
            fail(Issue::CustomBoringNameLength);
        if (!input.names.boringPrintable)
            fail(Issue::CustomBoringNamePrintable);
        if (tool.minBore < tool.diameter)
            fail(Issue::CustomBoringMinimumOpening, Key::customBoringMinBore, tool.diameter, 0, tool.minBore);
        const double minOffset = tool.diameter / 2;
        const double maxOffset = tool.minBore - tool.diameter / 2;
        if (tool.offset < minOffset || tool.offset > maxOffset)
            fail(Issue::CustomBoringOffset, Key::customBoringOffset, minOffset, maxOffset, tool.offset);
    }
    const auto overhang = numeric.get(Key::boringOverhang);
    const auto clamp = numeric.get(Key::boringClamp);
    if (overhang < tool.minOverhang || overhang > tool.maxOverhang)
        fail(Issue::BoringOverhang, Key::boringOverhang, tool.minOverhang, tool.maxOverhang, overhang);
    if (clamp < 4 * tool.diameter)
        fail(Issue::BoringClamp, Key::boringClamp, 4 * tool.diameter, 0, clamp);
    if (overhang + clamp > tool.length + 1e-8)
        fail(Issue::BoringCombinedLength, Key::boringOverhang, 0, tool.length, overhang + clamp);
    return result;
}
} // namespace pf::compute
