#pragma once

#include "nc_plan.h"

namespace pf::compute
{
struct PlannedTransition
{
    std::string id, title, tool, kind;
    double diameter = 0, startDiameter = 0, rpm = 0, feed = 0, depth = 0;
    double referenceDiameter = 0, zStart = 0, zEnd = 0, cutMinutes = 0;
    std::vector<double> passes;
    std::string surface, toolName, templateRow;
    int corrector = 1;
    bool finishing = false, finishesShoulder = false, splitBore = false, endChamfer = false;
    double axialAllowance = 0;
    struct Stroke
    {
        double coordinate = 0;
        int moveCount = 0;
        double cutMinutes = 0;
    };
    std::vector<Stroke> strokes;
    // Other lands machined by this same roughing envelope, in traversal order.
    std::vector<std::string> sharedSurfaces = {};
};
struct PlannedSetup
{
    NcPlan nc;
    // Each transition keeps its stable surface or template ID for cards and UI.
    std::vector<PlannedTransition> transitions;
};
} // namespace pf::compute
