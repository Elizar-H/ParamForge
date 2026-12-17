#pragma once

namespace pf::compute
{
// Fixed-sleeve geometry only. All dimensions and deviations are in mm.
struct SleeveDimension
{
    double nominal = 0, lowerDeviation = 0, upperDeviation = 0;
};

struct SleeveStockInput
{
    SleeveDimension length, boreDiameter, counterboreDiameter, flangeDiameter;
    SleeveDimension counterboreDepth, bodyDiameter, flangeWidth;
    double cutoffWidth = 0, trimAllowance = 0, frontFacingAllowance = 0;
    double chuckClearance = 0, gripLength = 0;
    // The adapter provides the previously resolved blank diameters.
    double stockDiameter = 0, stockBore = 0, clearanceX = 0;
    double blankOverhang = 0, blankLength = 0;
    bool autoBlankOverhang = false, autoBlankLength = false;
};

struct SleeveStock
{
    double stockLength = 0, cutLength = 0, clearOut = 0, clearIn = 0;
    double boreEntryDiameter = 0, targetBoreDiameter = 0, targetCounterboreDiameter = 0;
    double targetFlangeDiameter = 0, targetLength = 0, targetCounterboreDepth = 0;
    double cutoffWidth = 0, partingFrontZ = 0, partingBackZ = 0, jawsFrontZ = 0;
    double rawStockLength = 0, stockOverhang = 0, gripLength = 0, chuckClearance = 0;
    double secondClampStart = 0, secondClampEnd = 0;
    double softJawPocketDiameter = 0, softJawPocketDepth = 0;
    double targetBodyDiameter = 0, targetFlangeWidth = 0;
};

SleeveStock calculateSleeveStock(const SleeveStockInput&);

struct FirstSleeveFixtureInput
{
    double stockDiameter = 0, stockLength = 0, gripLength = 0, jawsFrontZ = 0;
};

struct SecondSleeveFixtureInput
{
    double trimAllowance = 0, targetLength = 0, secondClampEnd = 0, targetBodyDiameter = 0;
};

// Numerical setup only: the route supplies the operation number independently.
struct SetupFixture
{
    bool flipped = false;
    double stockFrontZ = 0, jawsFrontZ = 0, gripLength = 0, gripDiameter = 0, rearZ = 0;
};

SetupFixture firstSleeveFixture(const FirstSleeveFixtureInput&);
SetupFixture secondSleeveFixture(const SecondSleeveFixtureInput&);
} // namespace pf::compute
