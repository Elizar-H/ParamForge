#pragma once

#include "generation.h"
#include "legacy_geometry_validation.h"
#include "legacy_tooling.h"

namespace pf::compute
{
struct RawLegacySleeve
{
    LegacyNumericInputs numeric = legacyNumericDefaults();
    LegacyToleranceRequests tolerance;
    std::string controller = "sinumerik840dsl";
    std::string outerTool = "sclcr", bodyTool = "sclcl", boringTool = "a32t";
    std::string customBoringName;
    LegacyToolNameChecks toolNames;
    std::string firstSetupId = "010", secondSetupId = "020";
    bool autoStockDiameter = false, autoStockBore = false, autoBlankOverhang = true, autoBlankLength = true;
    std::optional<bool> simulationBlank = false;
    LegacySleeveSurfaceLabels labels;
};

struct LegacyDimensionIssue
{
    LegacyNumericKey key;
    SleeveDimensionProblem reason;
};
enum class LegacyPreparationFault
{
    UnknownController,
    InvalidSimulationBlank,
    Tolerance,
    NonIntegralRpm,
    FinishFeedAboveRough,
    PassBudget,
    Calculation,
};
struct LegacyPreparationIssue
{
    LegacyPreparationFault reason;
    std::string detail;
};
using LegacyIssue = std::variant<LegacyNumericIssue, LegacyToolIssue, LegacyDimensionIssue, SleeveGeometryIssue,
                                 SleeveManufacturingIssue, LegacyPreparationIssue>;
struct LegacyPreparation
{
    LegacyNumericInputs normalized;
    std::optional<Controller> controller;
    std::optional<SleeveStock> stock;
    bool rejectedAtRawNumericGate = false;
    std::vector<LegacyIssue> issues;
    std::vector<LegacyIssue> independentIssues; // App compatibility inserts unrelated text errors here.
    std::optional<LegacySleeveInput> recipe;
    bool ok() const noexcept { return recipe.has_value() && issues.empty() && independentIssues.empty(); }
};

LegacyPreparation prepareLegacy(const RawLegacySleeve&);
// The legacy identity is a persistence concern; the native library never needs the JSON.
struct RawLegacyGeneration
{
    LegacyPreparation preparation;
    PreparedGeneration generation;
    bool ok() const noexcept { return preparation.ok() && generation.ok(); }
};
RawLegacyGeneration generateLegacy(const RawLegacySleeve&, std::string legacyHeading);
} // namespace pf::compute
