void profileProcessReadiness()
{
    using Reason = c::ProfileProcessReason;
    using Field = c::ProfileProcessParameter;
    const c::ProfileProcessInput input{
        .blank = {.stockDiameter = 84, .stockBore = 40, .trimAllowance = 2, .cutoffWidth = 3,
                  .frontFacingAllowance = 2, .clearanceX = 2, .clearanceZ = 4, .chuckClearance = 10,
                  .gripLength = 25, .blankOverhang = 132, .blankLength = 157},
        .controller = "axioma", .rpmMax = 1000, .finishAllowance = .4,
    };
    std::vector<c::ProfileProcessIssue> issues;
    const auto take = [&](const c::ProfileProcessIssue& issue) { issues.push_back(issue); };
    const auto sequence = [&](std::initializer_list<Reason> expected, std::string_view label)
    {
        check(issues.size() == expected.size() &&
              std::ranges::equal(issues, expected, {}, &c::ProfileProcessIssue::reason), label);
    };
    c::ProfilePlanModel profile;
    c::visitProfileParameterIssues(profile, input, take);
    check(issues.empty(), "standard process input parameter ranges are accepted");
    auto invalid = input;
    invalid.controller = "unknown";
    invalid.blank.blankOverhang = 0;
    invalid.blank.clearanceZ = 0;
    invalid.blank.stockBore = invalid.blank.stockDiameter;
    invalid.rpmMax = 300.5;
    c::visitProfileParameterIssues(profile, invalid, take);
    sequence({Reason::UnknownController, Reason::PositiveParameterRange, Reason::PositiveParameterRange,
              Reason::InvalidStockOpening}, "parameter order before application metadata tests");
    check(issues.size() == 4 && issues[1].parameter == Field::BlankOverhang &&
          issues[2].parameter == Field::ClearanceZ, "parameter field IDs come from the legacy check order");
    issues.clear();
    c::visitProfileSpeedLimitIssues(invalid, take);
    sequence({Reason::FractionalRpmLimit}, "integer RPM requirement is a separate pre-fixture stage");

    profile.geometry.outer = {{"od", {80}, {100}}};
    profile.geometry.inner = {{"bore", {50}, {100}}};
    profile.tools = {{"outer", "OD", false, 1, 1, 0, 120, .4},
                     {"rough", "Rough bar", true, 2, 1, 55, 150, .4},
                     {"finish", "Finish bar", true, 3, 1, 57, 150, .6},
                     {"drill", "Drill", false, 4, 1, 0, 110, .4, 0, c::ProfileDrillPoint{52, 118}}};
    profile.drilling.tool = "drill";
    auto solid = input;
    solid.blank.stockBore = 0;
    solid.blank.stockDiameter = 80;
    c::ProfileSetup cStock{.clearIn = 48, .boreEntryDiameter = 52, .drillDepth = 128, .targetLength = 100,
                            .jawsFrontZ = -125, .rawStockLength = 150, .stockOverhang = 126, .gripLength = 24,
                            .chuckClearance = 9};
    issues.clear();
    c::visitProfileStockIssues(profile, solid, cStock, take);
    sequence({Reason::FirstGripTooShort, Reason::ChuckClearance, Reason::NoSecondGrip, Reason::OutsideAllowance,
              Reason::NoBoringAllowanceAfterDrill, Reason::InsufficientDrillReach, Reason::DrillOverhang,
              Reason::DrillFeed, Reason::DrillSpeed}, "physical stock and solid-drill diagnostics stay in legacy order");
    check(issues.size() == 9 && issues[0].required == 151 && issues[0].available == 150 && issues[1].auxiliary == 127 &&
          issues[3].outerLand == 0 && issues[4].tool == 3 && issues[5].deficit == 18 && issues[6].required == 134,
          "geometry references, needed raw length, machining allowance and drill reserve payloads");
    auto malformed = profile;
    malformed.geometry.outer[0].diameter.nominal = std::numeric_limits<double>::quiet_NaN();
    issues.clear();
    checkError(c::ComputeErrorCode::DimensionOutOfRange,
        [&] { c::visitProfileStockIssues(malformed, solid, cStock, take); },
        "unmeasured diameter is rejected after the stock fixture issues");
    sequence({Reason::FirstGripTooShort, Reason::ChuckClearance, Reason::NoSecondGrip},
             "visitor already emitted workholding issues before a later geometry exception");

    auto invalidTools = profile;
    invalidTools.tools = {{"same", "First", false, 5, 1},
                          {"same", "Second", true, 5, 6, 0, 0, 0, 120, c::ProfileDrillPoint{0, 180}},
                          {"third", "Third", false, 5, 1}};
    issues.clear();
    c::visitProfileToolIssues(invalidTools, input, take, [](std::size_t i) { return i == 1; });
    sequence({Reason::DuplicateToolId, Reason::ToolName, Reason::DuplicateToolNumber, Reason::Corrector,
              Reason::DrillToolType, Reason::DrillDiameter, Reason::DrillAngle, Reason::DrillReach,
              Reason::BoringMinimumOpening, Reason::BoringReach, Reason::InternalGrooveTool,
              Reason::GrooveWidth, Reason::GrooveReach, Reason::DuplicateToolNumber},
             "tool inspection retains metadata slot, drilling and independent internal/groove diagnoses");
    check(issues.size() == 14 && issues[2].previousTool == 0 && issues[3].available == 4 &&
          issues[13].previousTool == 1 && issues[13].tool == 2,
          "duplicate T reports the most recent title and selected controller D limit");

    auto step = c::ProfilePlanCut{"bore", "010", "rough"};
    step.finishTool = "finish";
    step.fixedRpm = 1001;
    profile.cuts = {{"front", "010", "outer"}, {"od", "010", "outer"}, step, {"back", "020", "outer"},
                    {"bore", "020", "rough"}};
    cStock = {.cutLength = 102, .clearIn = 36, .boreEntryDiameter = 40, .targetLength = 100,
              .jawsFrontZ = -130, .gripLength = 25, .chuckClearance = 25, .secondClampEnd = 25};
    issues.clear();
    const auto split = c::visitProfileRouteIssues(profile, input, cStock, take);
    check(split.empty(), "inaccessible opening cannot be repaired by splitting the bore");
    sequence({Reason::FixedRpmLimit, Reason::DuplicateOrUnknownCut, Reason::BlockedBoreTool, Reason::BlockedBoreTool},
             "blocked opening is gathered before RPM refusal and rendered after all cut diagnostics");
    check(issues.size() == 4 && issues[2].tool == 1 && issues[3].tool == 2 && issues[2].required == 59 &&
          issues[3].required == 61 && issues[2].available == 40 && issues[2].deficit == 19 &&
          issues[2].affectedSurfaces == std::vector<std::string>{"bore"} &&
          issues[2].affectedCuts == std::vector<std::size_t>{2, 4},
          "rough/finish groups include the shared opening and every matching row for labels");

    auto plain = profile;
    plain.geometry.inner.clear();
    plain.cuts = {{"front", "010", "outer"}, {"od", "010", "outer"}, {"back", "020", "outer"}};
    auto& cut = plain.cuts[1];
    const auto validate = [&]
    {
        issues.clear();
        (void)c::visitProfileRouteIssues(plain, input, cStock, take);
    };
    cut.finishPass = false;
    cut.finishFeed = 0;
    validate();
    sequence({}, "a saved zero finishing feed is dormant on a rough-only cut");
    cut.feed = 0;
    validate();
    sequence({Reason::CuttingConditions}, "a rough-only cut still needs a working feed");
    cut.feed = .2;
    cut.fixedRpm = 500;
    cut.speed = 0;
    validate();
    sequence({}, "fixed RPM does not require the inactive cutting speed");
    cut.fixedRpm = 0;
    validate();
    sequence({Reason::CuttingConditions}, "automatic RPM still requires cutting speed");
    cut.speed = 100;
    auto noStock = input;
    noStock.finishAllowance = 0;
    for (auto& surface : plain.cuts)
        surface.finishPass = false;
    issues.clear();
    c::visitProfileParameterIssues(plain, noStock, take);
    sequence({}, "no finishing allowance is required without finishing passes");
    cut.finishPass = true;
    issues.clear();
    c::visitProfileParameterIssues(plain, noStock, take);
    sequence({Reason::PositiveParameterRange}, "one finishing pass makes the allowance mandatory again");
    check(issues.size() == 1 && issues.front().parameter == Field::FinishAllowance, "finish allowance diagnostic");
    for (double value : {0., .0009, 10.001})
    {
        cut.finishFeed = value;
        validate();
        sequence({Reason::FinishFeed}, "enabling a finish validates the saved feed again");
        check(issues.size() == 1 && issues.front().cut == 1, "the feed error belongs to the enabled surface");
    }
    for (double value : {.001, 10.})
    {
        cut.finishFeed = value;
        validate();
        sequence({}, "the finishing feed limits are inclusive");
    }

    profile.cuts = {{"od", "010", "outer"}, {"bore", "020", "not set"}};
    issues.clear();
    (void)c::visitProfileRouteIssues(profile, input, cStock, take);
    sequence({Reason::FacingOrSetupOrder, Reason::FacingOrSetupOrder, Reason::MissingCutTool, Reason::IncompleteRoute},
             "both setup starts are checked before tool/route completion errors");
}
