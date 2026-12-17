#pragma once

#include "legacy_numeric.h"
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace pf::compute
{
inline constexpr std::string_view LegacyCustomToolId = "custom";
inline constexpr std::string_view LegacyOuterToolId = "sclcr", LegacyOuterToolName = "SCLCR 2525M12";
inline constexpr std::string_view LegacyBodyToolId = "sclcl", LegacyBodyToolName = "SCLCL 2525M12";
inline constexpr std::string_view LegacyPartingToolWidth3Name = "QD-NN2G60C25A / QD-NG-0300-0002-CM 1125";

enum class LegacyBoringHolder { A32T, A40T, Custom };

struct LegacyBoringTool
{
    LegacyBoringHolder holder;
    std::string_view id, catalogName;
    double diameter, minBore, offset, length, minOverhang, maxOverhang;
};

std::span<const LegacyBoringTool> legacyBoringCatalog() noexcept;
// Select physical data, even if a custom dimension is invalid. Selection and
// validation are separate in the existing automatic-stock and display paths.
std::optional<LegacyBoringTool> resolveLegacyBoringTool(std::string_view, const LegacyNumericInputs&);

struct LegacyToolNameChecks
{
    // Legacy QString name length/trim/printability predicates provided by the boundary.
    bool outerCustomAccepted = true, bodyCustomAccepted = true;
    bool boringLengthAccepted = true, boringPrintable = true;
};

struct LegacyToolInput
{
    std::string_view controller, outerTool, bodyTool, boringTool;
    LegacyToolNameChecks names;
};

enum class LegacyToolIssueKind
{
    UnknownBoringTool, UnknownOuterTool, UnknownBodyTool,
    CustomOuterName, CustomBodyName, ToolNumberRange, CorrectorNumberRange, OuterBoringNumberCollision,
    BodyNumberCollision, ToolDimensionRange, CustomBoringNameLength, CustomBoringNamePrintable,
    CustomBoringMinimumOpening, CustomBoringOffset, BoringOverhang, BoringClamp, BoringCombinedLength,
};

struct LegacyToolIssue
{
    LegacyToolIssueKind kind;
    std::optional<LegacyNumericKey> field;
    double minimum = 0, maximum = 0, actual = 0;
};

struct LegacyToolValidation
{
    std::optional<LegacyBoringTool> boringTool;
    std::vector<LegacyToolIssue> issues;
};

LegacyToolValidation validateLegacyToolSetup(const LegacyToolInput&, const LegacyNumericInputs&);
} // namespace pf::compute
