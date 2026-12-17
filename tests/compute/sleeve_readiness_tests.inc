void sleeveReadiness()
{
    using namespace pf::compute;
    SleeveStockInput input;
    input.length = {116, -1, 0};
    input.flangeDiameter = {120, -.87, 0};
    input.boreDiameter = {47.3, 0, 1};
    input.counterboreDiameter = {75, 0, .74};
    input.counterboreDepth = {28, -.18, .18};
    input.bodyDiameter = {100, -.3, .3};
    input.flangeWidth = {12, -.2, .2};
    input.cutoffWidth = 3;
    input.trimAllowance = 2;
    input.frontFacingAllowance = 2;
    input.chuckClearance = 10;
    input.gripLength = 25;
    input.stockDiameter = 124;
    input.stockBore = 45;
    input.clearanceX = 2;
    input.blankOverhang = 1;
    input.blankLength = 1;
    input.autoBlankLength = input.autoBlankOverhang = true;
    check(resolveSleeveAxialBlank(input) && input.blankLength == 157.5 && input.blankOverhang == 132.5,
          "default automatic blank 157.5 mm, with 132.5 mm overhang");
    const std::array diameters{44., 46.4, 47.3};
    const std::array faced{.335, .268, .2};
    check(actualMaximumPassDepth(diameters, 40., false) == 2. && actualMaximumPassDepth(faced, .403, true) == .068,
          "cards reuse physical half-diameter depth and full axial depth");
    check(actualMaximumPassDepth({}, -1.5, true) == 0, "no pass depth without a pass");
    const auto stock = calculateSleeveStock(input);
    check(stock.cutLength == 117.5 && stock.clearIn == 41 && stock.gripLength == 25 && stock.chuckClearance == 10,
          "native physical blank geometry uses the raw opening and both axial allowances");
    check(std::abs(minimumSleeveStockDiameter(input.flangeDiameter, .2) - 120.065) < 1.e-12,
          "OD minimum uses machining aim, two finishing allowances and 0.1 mm");
    check(sleeveBoreLimits(input.boreDiameter, 40, 2, .2) == std::pair{44., 47.3},
          "minimum boring-tool clearance and maximum stock opening both exact");
    check(automaticSleeveStockDiameter(input.flangeDiameter, .2) == 124 &&
          automaticSleeveStockBore(input.boreDiameter, 40, 2, .2) == 45,
          "historical automatic OD/ID stock choices");
    check(sleeveManufacturingProblems(input, stock, {.2, 2, 1, 125}, SleeveBoringLimits{40}).empty(),
          "known fixed sleeve is ready for both setups");
    using R = SleeveManufacturingReason;
    auto tight = input;
    tight.stockBore = 47.7;
    tight.stockDiameter = 119;
    auto modified = calculateSleeveStock(tight);
    modified.gripLength = 24.9;
    modified.chuckClearance = 9.9;
    const auto issues = sleeveManufacturingProblems(tight, modified, {.2, .19, 1, 122}, SleeveBoringLimits{44});
    const std::array expected{R::InsufficientOutsideAllowance, R::InsufficientBoreAllowance,
                              R::FinishAllowanceExceedsDepth, R::ToolCannotEnterAfterClearance,
                              R::InsufficientBoringReach, R::FirstGripTooShort, R::ChuckClearanceTooSmall};
    check(issues.size() == expected.size(), "ordered physical issues retain each independent failure");
    for (std::size_t i = 0; i < issues.size() && i < expected.size(); ++i)
        check(issues[i].reason == expected[i], "fixed sleeve manufacturing issue order");
    check(issues.size() >= 2 && issues[1].obstructingOpening == std::pair{48., 47.3},
          "too large tool is not mislabeled as lack of diameter allowance only");
    tight.blankLength = 72;
    tight.length.nominal = std::numeric_limits<double>::quiet_NaN();
    check(!resolveSleeveAxialBlank(tight) && tight.blankLength == 72, "invalid axial input not overwritten");
    tight.boreDiameter.lowerDeviation = std::numeric_limits<double>::infinity();
    check(sleeveAutomaticDiameterUsable(tight, .2) && !sleeveAutomaticBoreUsable(tight, .2),
          "each automatic stock field has its own admissibility gate");
    using NF = NumericFieldProblem;
    check(checkNumericField(10.0001, 0, 10, 3) == NF::OutsideRange, "rule checks allowed range before decimals");
    check(checkNumericField(0.1015, 0, 1, 3) == NF::TooManyDecimals &&
          checkNumericField(0.1015, 0, 1, 4) == NF::None, "fixed schema precision is per field");
    check(checkNumericField(tight.boreDiameter.lowerDeviation, 0, 1, 3) == NF::NonFinite,
          "infinite values are not a range or precision issue");
    using Size = SleeveDimensionProblem;
    check(sleeveDimensionProblems({.1, -.2, -.3}) == std::vector{Size::ReversedLimits, Size::NonPositiveMinimum},
          "negative/reversed tolerance errors retain order");
    check(sleeveDimensionProblems({47.3, .0003, .0004}) == std::vector{Size::NoReachableTarget},
          "a narrow continuous tolerance must contain a 0.001 mm command point");
}
