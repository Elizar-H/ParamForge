void profileCutChecks()
{
    using Issue = c::ProfileCutIssueKind;
    const auto land = [](std::string id, double diameter, double length)
    {
        return c::AxialLand{std::move(id), {diameter}, {length}};
    };
    c::ProfilePlanModel model;
    model.geometry.outer = {land("od", 70, 100)};
    model.geometry.inner = {land("bore", 50, 100)};
    model.tools = {{"rough", "Rough bar", true, 7, 2, 36, 60, .4},
                   {"finish", "Finish bar", true, 8, 3, 34, 64, .6}};
    const c::ProfilePlanCut cut{"bore", "010", "rough"};
    model.cuts = {cut};
    const c::ProfileCutCheckInput input{2, 74};
    const c::ProfileSetup stock{.cutLength = 102, .clearIn = 40, .targetLength = 100, .jawsFrontZ = -120,
                                .secondClampEnd = 25};

    const auto front = c::setupProblems(model, cut, input, stock);
    check(front.size() == 1 && front[0].kind == Issue::BoreReach && front[0].required == 102 &&
          front[0].available == 60 && front[0].deficit == 42 && front[0].toolNumber == 7,
          "first-side reach includes trim and carries exact localization inputs");
    auto reverse = cut;
    reverse.setup = "020";
    const auto back = c::setupProblems(model, reverse, input, stock);
    check(back.size() == 2 && back[0].kind == Issue::BoreReach && back[0].required == 100 &&
          back[1].kind == Issue::JawClearance && back[1].available == -25 && back[1].required == 2,
          "reverse checks full depth before the rounded gap to the regrip jaws");

    auto noGrip = stock;
    noGrip.secondClampEnd = 0;
    const auto shown = c::setupProblems(model, reverse, input, noGrip);
    const auto hidden = c::setupProblems(model, reverse, input, noGrip, false);
    check(shown.size() == 2 && shown[0].kind == Issue::BoreReach && shown[1].kind == Issue::MissingSecondGrip &&
          hidden.size() == 1 && hidden[0].kind == Issue::BoreReach,
          "missing rear grip is optional, preserves earlier issues and bypasses jaw calculation");
    auto missing = cut;
    missing.finishTool = "tool not in project";
    const auto missingFinish = c::setupProblems(model, missing, input, stock);
    check(missingFinish.size() == 1 && missingFinish[0].kind == Issue::MissingTool,
          "a missing finish tool replaces the already-calculated primary diagnostics");
    missing.finishPass = false;
    const auto disabledFinish = c::setupProblems(model, missing, input, stock);
    check(disabledFinish.size() == 1 && disabledFinish[0].kind == Issue::BoreReach,
          "disabled finish does not check a saved alternative tool");
    auto distinct = cut;
    distinct.finishTool = "finish";
    const auto both = c::setupProblems(model, distinct, input, stock);
    check(both.size() == 2 && both[0].kind == Issue::BoreReach && both[0].toolNumber == 7 &&
          both[1].kind == Issue::BoreReach && both[1].toolNumber == 8,
          "ordered issue list is primary then finish; it is not pre-deduplicated by kind");
    check(c::setupProblems(model, c::ProfilePlanCut{"front", "010", "missing"}, input, stock).empty(),
          "reachable facing has no land-specific feasibility report");
    const auto badSetup = c::setupProblems(model, c::ProfilePlanCut{"bore", "025", "missing"}, input, stock);
    check(badSetup.size() == 1 && badSetup[0].kind == Issue::ApproachCrossesShoulder,
          "reject a printed setup before tool lookup");

    const auto outside = c::ProfilePlanTool{"outer", "Outer", false};
    auto shortParting = stock;
    shortParting.cutLength = 100.1;
    const c::ProfilePlanCut od{"od", "010", "outer"};
    const auto parting = c::toolSetupProblems(model, od, outside, input, shortParting, true);
    check(parting.size() == 1 && parting[0].kind == Issue::PartingRunout && parting[0].required == .4,
          "outside cut reaching the parting plane uses its nose radius in the diagnostic");
    auto groover = outside;
    groover.grooveWidth = 2;
    const auto demand = c::toolDemand(model, od, groover, input, {});
    check(demand.depth == 2 && demand.grooveWidth == 100,
          "groove demand uses radius difference and rounded axial width");
    model.geometry.inner = {land("bore", 40, 99.8), land("wider", 50, .2)};
    auto shallowJaws = stock;
    shallowJaws.jawsFrontZ = -101;
    const auto runout = c::setupProblems(model, cut, input, shallowJaws);
    check(runout.size() == 3 && runout[0].kind == Issue::BoreRunout && runout[0].required == .4 &&
          runout[1].kind == Issue::BoreReach && runout[2].kind == Issue::JawClearance,
          "boring diagnosis is runout, reach and then jaws");
    if (runout.size() == 3)
    {
        checkNear(runout[0].available, .2, "short wider land is the available runout");
        checkNear(runout[2].available, .8, "round the remaining jaw gap only after compensated depth");
    }
    model.geometry.inner = {land("bore", 50, 100)};

    const auto checkSplit = [&](const c::ProfileBoreSplits& splits, double frontDepth, double backDepth, double overlap)
    {
        const auto bore = splits.find("bore");
        check(bore != splits.end(), "expected a bore split");
        if (bore != splits.end())
        {
            checkNear(bore->second.frontDepth, frontDepth, "working first depth");
            checkNear(bore->second.backDepth, backDepth, "working reverse depth");
            checkNear(bore->second.overlap, overlap, "physical overlap retains both nose radii");
        }
    };
    const auto split = c::splitBores(model, input, stock);
    checkSplit(split, 50.8, 50.8, .8);
    if (split.contains("bore"))
        checkNear(c::toolDemand(model, reverse, model.tools[0], input, split).depth, 50.8,
                  "the bore assignment uses the larger computed split depth, not trim/full depth");
    model.tools[0].reach = 52.8;
    checkSplit(c::splitBores(model, input, stock), 50.8, 50.8, .8);
    model.tools[0].reach = 52.7996;
    check(c::splitBores(model, input, stock).empty(), "a sub-micron change can remove the only posted split endpoint");
    model.tools[0].reach = 110;
    check(c::splitBores(model, input, stock).empty(), "do not split a bore machinable in one setup");
    model.tools[0].reach = 60;

    auto later = distinct;
    later.setup = "020";
    model.cuts = {cut, later};
    checkSplit(c::splitBores(model, input, stock), 51.2, 51.2, 1.2);
    model.tools[1].minBore = 41;
    checkSplit(c::splitBores(model, input, stock), 50.8, 50.8, .8);
    model.cuts = {later};
    check(c::splitBores(model, input, stock).empty(), "a finish bar outside the stock opening blocks the split");
    model.tools[1].minBore = 34;
    model.tools[1].internal = false;
    check(c::splitBores(model, input, stock).empty(), "rough and finish both must be internal for a split bore");
    model.tools[1].internal = true;

    auto shortModel = model;
    shortModel.geometry.outer = {land("od", 70, 10)};
    shortModel.geometry.inner = {land("near wide", 50, 2.6), land("bore", 40, 4.8), land("far wide", 50, 2.6)};
    shortModel.cuts = {cut};
    const c::ProfileSetup shortStock{.cutLength = 12, .clearIn = 40, .targetLength = 10, .jawsFrontZ = -8,
                                     .secondClampEnd = 2};
    checkSplit(c::splitBores(shortModel, input, shortStock), 5.8, 5.8, .8);
    shortModel.geometry.inner[0].length.nominal = 2.65;
    shortModel.geometry.inner[1].length.nominal = 4.7;
    check(c::splitBores(shortModel, input, shortStock).empty(), "do not assign a token length of new stock to either side");

    model.cuts = {cut};
    model.geometry.inner[0].length.nominal = std::numeric_limits<double>::quiet_NaN();
    check(c::splitBores(model, input, noGrip).empty(), "a missing regrip stops the splitter before evaluating geometry");
    checkError(c::ComputeErrorCode::DimensionOutOfRange, [&] { (void)c::splitBores(model, input, stock); },
               "the same malformed length is diagnosed when the candidate reaches the split calculation");
}
