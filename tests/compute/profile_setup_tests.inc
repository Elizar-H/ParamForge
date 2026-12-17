void profileSetupCalculation()
{
    const auto empty = c::calculateProfileSetup({});
    check(empty.cutoffWidth == 3 && empty.targetLength == 0 && empty.firstGripLand == -1 && empty.lastGripLand == -1,
          "empty profile retains legacy result defaults");

    const std::array<c::ProfileGripLand, 3> fromDatum{{
        {.begin = 0, .end = 13, .diameter = {40}, .turnedInFirstSetup = true},
        {.begin = 13, .end = 25, .diameter = {40}, .turnedInFirstSetup = true, .grooveCenter = 1},
        {.begin = 25, .end = 60, .diameter = {64}, .turnedInFirstSetup = true},
    }};
    c::ProfileSetupInput input{
        .targetLength = 60, .outer = fromDatum, .trimAllowance = 2, .cutoffWidth = 3, .frontFacingAllowance = 2,
        .stockDiameter = 74, .clearanceX = 2, .clearanceZ = 12, .chuckClearance = 10, .inputGripLength = 25,
        .blankOverhang = 85, .blankLength = 120, .autoBlankOverhang = true, .autoBlankLength = true,
    };
    const auto solid = c::calculateProfileSetup(input);
    checkNear(solid.targetBodyDiameter, 64, "last land diameter comes from the selected datum");
    checkNear(solid.targetFlangeDiameter, 40, "first land diameter comes from the selected datum");
    check(solid.targetBoreDiameter == 0 && solid.boreEntryDiameter == 0 && solid.drillDepth == 0,
          "solid part has no bore and no drilling");
    check(solid.cutLength == 62 && solid.partingFrontZ == -62 && solid.partingBackZ == -65,
          "profile uses the prepared face, trim and slot for the two parting planes");
    check(solid.stockOverhang == 77 && solid.rawStockLength == 102 && solid.stockLength == 100,
          "automatic overhang and raw/prepared stock lengths are separate");
    check(solid.jawsFrontZ == -75 && solid.chuckClearance == 10 && solid.gripLength == 25,
          "automatic stock preserves available first grip and clearance");
    check(solid.clearOut == 78 && solid.clearIn == -4, "clearances use the diameter coordinate");
    check(solid.firstGripLand == 0 && solid.lastGripLand == 1 && solid.availableSecondGrip == 25,
          "adjacent fixed equal diameters make the first exact 25 mm band");
    check(solid.secondClampStart == 0 && solid.secondClampEnd == 25 && solid.softJawPocketDiameter == 40 &&
          solid.softJawPocketDepth == 25, "select the first feasible band, not a wider later band");

    const std::array<c::ProfileGripLand, 3> oppositeDatum{{
        {.begin = 0, .end = 35, .diameter = {64}, .turnedInFirstSetup = true},
        {.begin = 35, .end = 47, .diameter = {40}, .turnedInFirstSetup = true, .grooveCenter = 1},
        {.begin = 47, .end = 60, .diameter = {40}, .turnedInFirstSetup = true},
    }};
    input.outer = oppositeDatum;
    const auto reversed = c::calculateProfileSetup(input);
    check(reversed.targetBodyDiameter == 40 && reversed.targetFlangeDiameter == 64 &&
          reversed.firstGripLand == 0 && reversed.lastGripLand == 0 && reversed.availableSecondGrip == 35 &&
          reversed.secondClampEnd == 25 && reversed.softJawPocketDiameter == 64,
          "opposite working order changes available grip and soft jaw diameter, not the grip target length");

    auto toleranced = fromDatum;
    toleranced[1].diameter = {40, -.01, .01};
    input.outer = toleranced;
    const auto separate = c::calculateProfileSetup(input);
    check(separate.firstGripLand == 2 && separate.lastGripLand == 2 && separate.availableSecondGrip == 30 &&
          separate.secondClampStart == 25 && separate.secondClampEnd == 50 && separate.softJawPocketDepth == 50,
          "independently toleranced equal aims cannot be joined as a gripping cylinder");

    auto tie = fromDatum;
    tie[0].end = 20;
    tie[1].begin = 20;
    tie[1].end = 40;
    tie[1].diameter = {50};
    tie[2].begin = 40;
    tie[2].turnedInFirstSetup = false;
    input.outer = tie;
    const auto shortBand = c::calculateProfileSetup(input);
    check(shortBand.firstGripLand == 0 && shortBand.lastGripLand == 0 && shortBand.availableSecondGrip == 20 &&
          shortBand.secondClampEnd == 0, "best insufficient bands tie in favor of the first");

    auto grooved = fromDatum;
    grooved[1].diameter = {30};
    grooved[1].end = 43;
    grooved[2].diameter = {40};
    grooved[2].begin = 43;
    input.outer = grooved;
    const auto groove = c::calculateProfileSetup(input);
    check(groove.firstGripLand == 0 && groove.lastGripLand == 0 && groove.availableSecondGrip == 13 &&
          groove.secondClampEnd == 0, "geometrically recessed exterior groove is not a grip band");

    std::array<c::ProfileGripLand, 1> single{{
        {.begin = 0, .end = 30, .diameter = {42}, .turnedInFirstSetup = true},
    }};
    input.targetLength = 30;
    input.outer = single;
    const auto exact = c::calculateProfileSetup(input);
    check(exact.availableSecondGrip == 25 && exact.secondClampEnd == 25 && exact.firstGripLand == 0 &&
          exact.lastGripLand == 0, "reserve exactly 5 mm at the opposite face");
    single[0].frontChamfer = {1, 1};
    const auto frontEdge = c::calculateProfileSetup(input);
    check(frontEdge.availableSecondGrip == 24 && frontEdge.secondClampEnd == 0,
          "front chamfer loses one millimetre of grip length");
    single[0].frontChamfer = {};
    single[0].backChamfer = {6, 1};
    const auto backEdge = c::calculateProfileSetup(input);
    check(backEdge.availableSecondGrip == 24 && backEdge.secondClampEnd == 0,
          "back chamfer longer than face reserve limits the available length");
    single[0].turnedInFirstSetup = false;
    const auto unturned = c::calculateProfileSetup(input);
    check(unturned.firstGripLand == -1 && unturned.lastGripLand == -1 && unturned.availableSecondGrip == 0,
          "unturned lands cannot supply a grip band");

    auto lateMalformed = fromDatum;
    lateMalformed[0].end = 25;
    lateMalformed[1].begin = 25;
    lateMalformed[1].end = 35;
    lateMalformed[1].diameter.nominal = std::numeric_limits<double>::quiet_NaN();
    lateMalformed[2].begin = 35;
    input.targetLength = 60;
    input.outer = lateMalformed;
    const auto firstFit = c::calculateProfileSetup(input);
    check(firstFit.firstGripLand == 0 && firstFit.lastGripLand == 0 && firstFit.secondClampEnd == 25,
          "later groove dimensions are not evaluated after the first fit");
    lateMalformed[0].end = 13;
    lateMalformed[1].begin = 13;
    lateMalformed[1].turnedInFirstSetup = false;
    const auto skipped = c::calculateProfileSetup(input);
    check(skipped.firstGripLand == 2 && skipped.lastGripLand == 2 && skipped.availableSecondGrip == 20 &&
          skipped.secondClampEnd == 0, "unturned groove dimensions are not evaluated on the way to the next band");

    input.outer = fromDatum;
    input.drill = c::ProfileDrillPoint{10, 90};
    check(c::calculateProfileSetup(input).drillDepth == 0, "a drill in the tool list does not drill a solid finished part");
    input.lastBoreDiameter = c::SizeSpec{24, -.18, .18};
    const auto drilled = c::calculateProfileSetup(input);
    check(drilled.targetBoreDiameter == 24 && drilled.boreEntryDiameter == 10 && drilled.clearIn == 6,
          "finished bore and opening produced by the drill are different dimensions");
    check(drilled.drillDepth == 67 && drilled.stockOverhang == 81 && drilled.rawStockLength == 106 &&
          drilled.chuckClearance == 14, "tip reaches 5 mm past the full-diameter plane; allow approach clearance in stock");
    input.drill = c::ProfileDrillPoint{10, 118};
    checkNear(c::calculateProfileSetup(input).drillDepth, 65.005, "drill extension is rounded outward");

    input.stockBore = 16;
    const auto open = c::calculateProfileSetup(input);
    check(open.boreEntryDiameter == 16 && open.drillDepth == 0 && open.stockOverhang == 77 && open.clearIn == 12,
          "an existing opening bypasses the axial drilling calculation");
    input.stockBore = 0;
    for (const auto drill : {c::ProfileDrillPoint{10, 0}, c::ProfileDrillPoint{10, 180},
                             c::ProfileDrillPoint{.0009, 90}, c::ProfileDrillPoint{10000.001, 90}})
    {
        input.drill = drill;
        const auto unusable = c::calculateProfileSetup(input);
        check(unusable.boreEntryDiameter == 0 && unusable.drillDepth == 0 && unusable.stockOverhang == 77,
              "invalid drill dimensions leave the preliminary opening unchanged");
    }
    input.drill.reset();
    check(c::calculateProfileSetup(input).drillDepth == 0, "missing tool leaves the preliminary drill depth at zero");
    input.drill = c::ProfileDrillPoint{10, 90};
    for (const bool autoOverhang : {false, true})
        for (const bool autoLength : {false, true})
        {
            input.autoBlankOverhang = autoOverhang;
            input.autoBlankLength = autoLength;
            const auto stock = c::calculateProfileSetup(input);
            const double overhang = autoOverhang ? 81 : 85;
            const double raw = autoLength ? overhang + 25 : 120;
            check(stock.stockOverhang == overhang && stock.rawStockLength == raw && stock.stockLength == raw - 2 &&
                  stock.gripLength == raw - overhang && stock.jawsFrontZ == 2 - overhang,
                  "manual versus automatic overhang and length flags remain independent");
        }
}
