#pragma once

#include "planned_setup.h"
#include "stock_setup.h"
#include <cstdint>
#include <optional>
#include <string>

namespace pf::compute
{
inline constexpr double LegacySleeveNoseRadius = .4;

struct LegacySleeveTool
{
    int number = 1, corrector = 1;
};

struct LegacySleeveSurfaceLabels
{
    // Missing uses the template caption; a present empty string intentionally overrides it.
    std::optional<std::string> flange, body, bore, counterbore, backFace;
};

struct LegacySleeveBoringNote
{
    std::string toolId = "a32t", catalogName;
    double diameter = 0, minBore = 0, overhang = 125, clamp = 128;
    bool included() const { return toolId != "a32t" || overhang != 125 || clamp != 128; }
};

struct LegacySleeveInput
{
    SleeveStock stock;
    NcSetup first, second; // Resolved geometry and visible (possibly renumbered) operation IDs.
    LegacySleeveTool outer, boring, body;
    double stockDiameter = 0, stockBore = 0, trimAllowance = 0;
    double clearanceX = 0, clearanceZ = 0, finishAllowance = 0;
    double feedRough = 0, feedFinish = 0, cuttingSpeed = 0, rpmMax = 0;
    double depthOutside = 0, depthInside = 0;
    bool simulationBlank = false;
    LegacySleeveSurfaceLabels labels;
    LegacySleeveBoringNote boringNote;
};

double roughSleevePocketDepth(const SleeveStock&, double finishAllowance);
double roughSleeveFlangeWidth(const SleeveStock&, double finishAllowance);
std::int64_t sleevePassCount(const LegacySleeveInput&);

// Legacy fixed-sleeve plan only. The caller retains parameter/release validation.
// Neither preparing a plan nor including a blank implies a simulator/equipment run.
PlannedSetup planFirstSleeveSetup(const LegacySleeveInput&);
PlannedSetup planSecondSleeveSetup(const LegacySleeveInput&);
} // namespace pf::compute
