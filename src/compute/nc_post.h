#pragma once

#include "nc_plan.h"
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pf::compute
{
struct NcDisplayTargets
{
    double drillDepth = 0;
    double targetFlangeDiameter = 0, targetBoreDiameter = 0, targetCounterboreDiameter = 0;
    double targetLength = 0, targetCounterboreDepth = 0;
};

struct NcPostedMotion
{
    NcMotion motion;
    int line = 0; // Logical N label, not the physical program line.
    bool operator==(const NcPostedMotion&) const = default;
};

struct NcPostedProgram
{
    std::string setupId, name, fileName, text;
    std::vector<NcPostedMotion> moves;
    std::vector<std::vector<int>> transitionBlocks; // Same order as NcPlan::transitionIds.
    bool operator==(const NcPostedProgram&) const = default;
};

struct NcPostResult
{
    std::string revision;
    std::vector<NcPostedProgram> programs;
    bool operator==(const NcPostResult&) const = default;
};

// UTF-8 inputs. The external compatibility adapter supplies the exact existing
// heading with software version/Project.id. No returned result on invalid input;
// the output must still be checked by the independent verifier before release.
NcPostResult postprocess(Controller, std::string_view legacyHeading, std::span<const NcPlan>,
                         const NcDisplayTargets&);
} // namespace pf::compute
