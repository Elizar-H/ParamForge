// Included by compute_tests.cpp after compute/stock_setup.h, inside its anonymous namespace.
void sleeveStockSetup()
{
    c::SleeveStockInput in{};
    in.length = {116., -1., 0.};
    in.boreDiameter = {47.3, 0., 1.};
    in.counterboreDiameter = {75., 0., .74};
    in.flangeDiameter = {120., -.87, 0.};
    in.counterboreDepth = {28., -.18, .18};
    in.bodyDiameter = {100., -.2, 0.};
    in.flangeWidth = {12., -.4, .2};
    in.cutoffWidth = 3.;
    in.trimAllowance = 1.2;
    in.frontFacingAllowance = .4;
    in.chuckClearance = 5.;
    in.gripLength = 25.;
    in.stockDiameter = 124.;
    in.stockBore = 44.;
    in.clearanceX = 2.;
    in.blankOverhang = 132.;
    in.blankLength = 160.;
    in.autoBlankOverhang = true;
    in.autoBlankLength = true;

    const auto setup = c::calculateSleeveStock(in);
    checkNear(setup.targetLength, 115.5, "aim at the middle of one-sided overall length tolerance");
    checkNear(setup.targetBoreDiameter, 47.8, "legacy bore aim");
    checkNear(setup.targetCounterboreDiameter, 75.37, "legacy counterbore aim");
    checkNear(setup.targetFlangeDiameter, 119.565, "legacy flange aim");
    checkNear(setup.targetCounterboreDepth, 28., "symmetric depth tolerance");
    checkNear(setup.targetBodyDiameter, 99.9, "legacy body aim");
    checkNear(setup.targetFlangeWidth, 11.9, "legacy flange length aim");
    checkNear(setup.cutLength, 116.7, "cut length includes rear trim but not front facing");
    checkNear(setup.cutoffWidth, 3., "cutoff is separate from trim allowance");
    checkNear(setup.stockOverhang, 125.1, "auto protrusion includes cutoff, chuck clearance, and front facing");
    checkNear(setup.rawStockLength, 150.1, "auto raw length includes gripping length");
    checkNear(setup.stockLength, 149.7, "front facing is removed in usable setup coordinates");
    checkNear(setup.chuckClearance, 5., "actual auto clearance");
    checkNear(setup.gripLength, 25., "actual auto grip");
    checkNear(setup.jawsFrontZ, -124.7, "first front datum to jaws");
    checkNear(setup.partingFrontZ, -116.7, "parting front farther from working zero");
    checkNear(setup.partingBackZ, -119.7, "parting back includes insert width");
    checkNear(setup.clearOut, 128., "external X uses two radial clearances");
    checkNear(setup.clearIn, 40., "internal X uses two radial clearances");
    checkNear(setup.boreEntryDiameter, 44., "selected raw bore is not replaced by the final bore diameter");
    checkNear(setup.secondClampStart, 14.2, "second fixture starts beyond actual upper flange length");
    checkNear(setup.secondClampEnd, 39.2, "second fixed fixture uses 25 mm");
    checkNear(setup.softJawPocketDiameter, 121., "soft jaw leaves 1 mm over upper flange diameter");
    checkNear(setup.softJawPocketDepth, 13.2, "soft jaw leaves 1 mm over upper flange length");

    const auto first = c::firstSleeveFixture(
        {in.stockDiameter, setup.stockLength, setup.gripLength, setup.jawsFrontZ});
    const auto second = c::secondSleeveFixture(
        {in.trimAllowance, setup.targetLength, setup.secondClampEnd, setup.targetBodyDiameter});
    check(!first.flipped && second.flipped, "two setups are not interchangeable");
    checkNear(first.stockFrontZ, 0., "first setup starts at its working origin");
    checkNear(first.jawsFrontZ, -124.7, "first setup jaws");
    checkNear(first.gripLength, 25., "first setup grip");
    checkNear(first.gripDiameter, 124., "first setup receives the raw external diameter");
    checkNear(first.rearZ, -149.7, "first setup rear is not the final part end");
    checkNear(second.stockFrontZ, 1.2, "second setup starts with rear trim allowance");
    checkNear(second.jawsFrontZ, -76.3, "second setup jaw coordinate changes with flipped datum");
    checkNear(second.gripLength, 25., "second setup grip");
    checkNear(second.gripDiameter, 99.9, "second setup clamps the working body diameter");
    checkNear(second.rearZ, -115.5, "second setup rear closes on the part aim");

    // All four manual/auto combinations: the two flags are independent.
    struct Example
    {
        bool autoOverhang, autoLength;
        double expectedOverhang, expectedLength, expectedGrip, expectedClearance;
    };
    constexpr std::array examples{
        Example{true,true,125.1,150.1,25.,5.},
        Example{true,false,125.1,160.,34.9,5.},
        Example{false,true,132.,157.,25.,11.9},
        Example{false,false,132.,160.,28.,11.9}};
    for (const auto& example : examples)
    {
        in.autoBlankOverhang = example.autoOverhang;
        in.autoBlankLength = example.autoLength;
        const auto actual = c::calculateSleeveStock(in);
        checkNear(actual.stockOverhang, example.expectedOverhang, "independent blank-overhang flag");
        checkNear(actual.rawStockLength, example.expectedLength, "independent blank-length flag");
        checkNear(actual.gripLength, example.expectedGrip, "protrusion subtracts from selected raw length");
        checkNear(actual.chuckClearance, example.expectedClearance, "actual chuck clearance reflects selected overhang");
    }
}
