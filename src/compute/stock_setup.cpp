#include "stock_setup.h"
#include "numerics.h"

namespace pf::compute
{
namespace
{
double sleeveTarget(const SleeveDimension& dimension)
{
    return target(dimension.nominal, dimension.lowerDeviation, dimension.upperDeviation);
}
} // namespace

SleeveStock calculateSleeveStock(const SleeveStockInput& p)
{
    SleeveStock c;
    c.cutoffWidth = p.cutoffWidth;
    c.targetLength = sleeveTarget(p.length);
    c.cutLength = roundTo(c.targetLength + p.trimAllowance);
    const auto front = p.frontFacingAllowance;
    c.stockOverhang = p.autoBlankOverhang ? roundedDimensionSum({c.cutLength, c.cutoffWidth, p.chuckClearance, front})
                                         : p.blankOverhang;
    c.rawStockLength = p.autoBlankLength ? roundedDimensionSum({c.stockOverhang, p.gripLength}) : p.blankLength;
    c.stockLength = roundTo(c.rawStockLength - front);
    c.gripLength = roundTo(c.rawStockLength - c.stockOverhang);
    c.chuckClearance = roundTo(c.stockOverhang - front - c.cutLength - c.cutoffWidth);
    c.clearOut = roundTo(p.stockDiameter + 2 * p.clearanceX);
    c.boreEntryDiameter = p.stockBore;
    c.clearIn = roundTo(c.boreEntryDiameter - 2 * p.clearanceX);
    c.targetBoreDiameter = sleeveTarget(p.boreDiameter);
    c.targetCounterboreDiameter = sleeveTarget(p.counterboreDiameter);
    c.targetFlangeDiameter = sleeveTarget(p.flangeDiameter);
    c.targetCounterboreDepth = sleeveTarget(p.counterboreDepth);
    c.targetBodyDiameter = sleeveTarget(p.bodyDiameter);
    c.targetFlangeWidth = sleeveTarget(p.flangeWidth);
    c.partingFrontZ = -c.cutLength;
    c.partingBackZ = -roundTo(c.cutLength + c.cutoffWidth);
    c.jawsFrontZ = roundTo(front - c.stockOverhang);
    c.secondClampStart = roundedDimensionSum({p.flangeWidth.nominal, p.flangeWidth.upperDeviation, 2});
    c.secondClampEnd = roundedDimensionSum({c.secondClampStart, 25});
    c.softJawPocketDiameter = roundedDimensionSum({p.flangeDiameter.nominal, p.flangeDiameter.upperDeviation, 1});
    c.softJawPocketDepth = roundedDimensionSum({p.flangeWidth.nominal, p.flangeWidth.upperDeviation, 1});
    return c;
}

SetupFixture firstSleeveFixture(const FirstSleeveFixtureInput& p)
{
    return {false, 0, p.jawsFrontZ, p.gripLength, p.stockDiameter, -p.stockLength};
}

SetupFixture secondSleeveFixture(const SecondSleeveFixtureInput& p)
{
    return {true, p.trimAllowance, roundTo(-p.targetLength + p.secondClampEnd), 25, p.targetBodyDiameter,
            -p.targetLength};
}
} // namespace pf::compute
