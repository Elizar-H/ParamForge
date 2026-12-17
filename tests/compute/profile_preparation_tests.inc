void profilePreparation()
{
    const auto land = [](std::string id, double diameter, double length)
    {
        return c::AxialLand{std::move(id), {diameter}, {length}};
    };
    const auto setup = [](const c::ProfilePlanModel& model, std::string_view surface) -> std::string_view
    {
        for (const auto& cut : model.cuts)
            if (cut.surface == surface)
                return cut.setup;
        return {};
    };
    const c::ProfileBlankInput manual{
        .stockDiameter = 90, .stockBore = 40, .trimAllowance = 2, .cutoffWidth = 3, .frontFacingAllowance = 2,
        .clearanceX = 2, .clearanceZ = 12, .chuckClearance = 10, .gripLength = 25,
        .blankOverhang = 123, .blankLength = 155,
    };
    c::ProfilePlanModel draft;
    draft.geometry.outer = {land("seat", 80, 100)};
    draft.geometry.outer[0].diameter = {80, -.2, .34};
    draft.geometry.inner = {land("opening", 60, 60), land("bore", 50, 40)};
    draft.geometry.inner[1].diameter = {50, -.2, 0};
    draft.tools = {{"od", "OD", false, 1, 1, 0, 120, .4},
                   {"id", "Boring", true, 2, 1, 34, 45, .4},
                   {"short", "Short finish", true, 3, 1, 34, 30, .4}};
    draft.cuts = {{"seat", "010", "od"}, {"bore", "010", "id"}};
    const auto queried = c::profileSetupFor(draft, manual);
    check(queried.targetLength == 100 && queried.secondClampStart == 0 && queried.secondClampEnd == 25 &&
          queried.cutoffWidth == 3 && queried.boreEntryDiameter == 40 && queried.clearIn == 36,
          "prepared fixture uses supplied bore/opening and the current seats, not automatic policy");
    check(queried.stockOverhang == 123 && queried.rawStockLength == 155 && queried.jawsFrontZ == -121,
          "fixture receives manual axial fields unchanged");

    const auto unchanged = c::resolveProfileBlank(draft, manual);
    check(unchanged.blank.stockDiameter == 90 && unchanged.blank.stockBore == 40 &&
          unchanged.blank.blankLength == 155 && unchanged.blank.blankOverhang == 123,
          "native resolver does not replace manual raw dimensions");
    check(setup(unchanged.model, "seat") == "010" && setup(unchanged.model, "bore") == "020" &&
          setup(draft, "bore") == "010", "resolve a repairable depth by trial without mutating input");
    auto finishing = draft;
    finishing.cuts[1].finishTool = "short";
    c::assignProfileSetups(finishing, manual);
    check(setup(finishing, "bore") == "010", "the selected shorter finishing bar vetoes a trial that roughing alone could do");

    auto automatic = manual;
    automatic.autoStockDiameter = automatic.autoStockBore = automatic.autoBlankOverhang = automatic.autoBlankLength = true;
    const auto resolved = c::resolveProfileBlank(draft, automatic);
    check(resolved.blank.stockDiameter == 85 && resolved.blank.stockBore == 47 &&
          resolved.blank.blankOverhang == 117 && resolved.blank.blankLength == 142,
          "automatic OD uses outward maximum, bore uses smallest target, then raw length/overhang are normalized");
    check(resolved.stock.targetBoreDiameter == 49.9 && resolved.stock.boreEntryDiameter == 47 &&
          resolved.stock.gripLength == 25 && resolved.stock.chuckClearance == 10 && !resolved.stock.drillDepth,
          "automatic stock does not choose a fresh drill and preserves clearance/grip math");
    const auto queriedAuto = c::profileSetupFor(draft, automatic);
    check(queriedAuto.clearOut == 94 && queriedAuto.boreEntryDiameter == 40,
          "automatic OD/ID is applied only by resolve, not by a fixture query");

    c::ProfilePlanModel coupled;
    coupled.geometry.outer = {land("seat", 60, 26), land("middle", 80, 39), land("tail", 80, 35)};
    coupled.tools = {{"od", "OD", false, 1, 1, 0, 120, .4}};
    coupled.cuts = {{"seat", "010", "od"}, {"middle", "010", "od"}, {"tail", "010", "od"}};
    auto shortOverhang = manual;
    shortOverhang.blankOverhang = 103;
    shortOverhang.blankLength = 128;
    auto forced = coupled;
    forced.cuts[2].setup = "020";
    const auto trial = c::profileSetupFor(forced, shortOverhang);
    check(c::setupProblems(forced, forced.cuts[2], {2, 90}, trial).empty() &&
          !c::setupProblems(forced, forced.cuts[1], {2, 90}, trial).empty(),
          "trial tail itself fits, but moving it extends the prior OD to the first parting plane and makes it fail");
    c::assignProfileSetups(coupled, shortOverhang);
    check(setup(coupled, "tail") == "010", "a trial introducing a different failed surface is rolled back");

    auto solid = automatic;
    solid.autoStockBore = false;
    solid.stockBore = 0;
    auto drilled = draft;
    drilled.tools.push_back({"bit", "Drill", false, 4, 1, 0, 130, .4, 0, c::ProfileDrillPoint{20, 90}});
    drilled.drilling = {"bit", .12, 340, 0};
    const auto solidResult = c::resolveProfileBlank(drilled, solid);
    check(solidResult.blank.stockBore == 0 && solidResult.stock.boreEntryDiameter == 20 &&
          solidResult.stock.drillDepth == 112 && solidResult.blank.blankOverhang == 126 &&
          solidResult.blank.blankLength == 151 && solidResult.model.drilling.tool == "bit" &&
          solidResult.model.drilling.rpm == 340,
          "solid blank keeps zero stock bore and uses only the provided drill for its axial allowance");

    auto splittable = draft;
    std::swap(splittable.cuts[0], splittable.cuts[1]);
    splittable.cuts[0].finishTool = "short";
    c::expandBoreSplits(splittable, {});
    check(splittable.cuts[0].surface == "bore", "empty split map never reorders the existing cuts");
    c::expandBoreSplits(splittable, {{"bore", {50.8, 50.8, .8}}});
    check(splittable.cuts.size() == 3 && splittable.cuts[0].surface == "seat" &&
          splittable.cuts[1].surface == "bore" && splittable.cuts[1].setup == "010" &&
          splittable.cuts[2].surface == "bore" && splittable.cuts[2].setup == "020" &&
          splittable.cuts[2].finishTool == "short",
          "nonempty split map clones only original assignments and sorts the complete route");

    const auto empty = c::resolveProfileBlank({}, automatic);
    check(empty.model.cuts.empty() && empty.blank.stockDiameter == automatic.stockDiameter &&
          empty.blank.stockBore == automatic.stockBore && empty.blank.blankLength == automatic.blankLength &&
          empty.blank.blankOverhang == automatic.blankOverhang && empty.stock.cutoffWidth == 3,
          "empty profile keeps the supplied blank values and default fixture result");
}
