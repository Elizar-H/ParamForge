#pragma once

#include "compute/stock_setup.h"
#include "model.h"

namespace pf::sleeve_detail
{
inline compute::SleeveStockInput geometryInput(const Parameters& p)
{
    const auto dimension = [&](const char* nominal, const char* lower, const char* upper)
    {
        return compute::SleeveDimension{p.n(nominal), p.n(lower), p.n(upper)};
    };
    return {
        .length = dimension("length", "lengthLowerDeviation", "lengthUpperDeviation"),
        .boreDiameter = dimension("boreDiameter", "boreLowerDeviation", "boreUpperDeviation"),
        .counterboreDiameter = dimension("counterboreDiameter", "counterboreLowerDeviation", "counterboreUpperDeviation"),
        .flangeDiameter = dimension("flangeDiameter", "flangeLowerDeviation", "flangeUpperDeviation"),
        .counterboreDepth = dimension("counterboreDepth", "counterboreDepthLowerDeviation", "counterboreDepthUpperDeviation"),
        .bodyDiameter = dimension("bodyDiameter", "bodyLowerDeviation", "bodyUpperDeviation"),
        .flangeWidth = dimension("flangeWidth", "flangeWidthLowerDeviation", "flangeWidthUpperDeviation"),
    };
}

inline compute::SleeveStockInput stockInput(const Parameters& p)
{
    auto input = geometryInput(p);
    input.cutoffWidth = p.n("cutoffWidth");
    input.trimAllowance = p.n("trimAllowance");
    input.frontFacingAllowance = p.n("frontFacingAllowance");
    input.chuckClearance = p.n("chuckClearance");
    input.gripLength = p.n("gripLength");
    input.stockDiameter = p.n("stockDiameter");
    input.stockBore = p.n("stockBore");
    input.clearanceX = p.n("clearanceX");
    input.blankOverhang = p.n("blankOverhang");
    input.blankLength = p.n("blankLength");
    input.autoBlankOverhang = p.b("autoBlankOverhang");
    input.autoBlankLength = p.b("autoBlankLength");
    return input;
}
} // namespace pf::sleeve_detail
