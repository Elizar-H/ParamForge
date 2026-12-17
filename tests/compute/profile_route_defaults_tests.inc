void profileRouteDefaults()
{
    const c::ProfileRouteDefaults defaults{2, 2.5, 1.25, .3, .07, 120};
    const auto land = [](std::string id, double diameter, double length)
    {
        return c::AxialLand{std::move(id), {diameter}, {length}};
    };
    const auto cut = [](const c::ProfilePlanModel& model, std::string_view id) -> const c::ProfilePlanCut*
    {
        for (const auto& item : model.cuts)
            if (item.surface == id)
                return &item;
        return nullptr;
    };

    c::ProfilePlanModel draft;
    draft.geometry.outer = {land("head", 65, 30), land("groove", 50, 5), land("tail", 65, 115)};
    draft.geometry.inner = {land("opening", 55, 40), land("core", 44, 110)};
    draft.geometry.derivedBoreId = "core";
    draft.drilling = {"previous drill", .2, 471, 15};
    c::proposeProfileRoute(draft, defaults);
    check(draft.tools.size() == 3 && draft.tools[0].id == "outside" && draft.tools[0].number == 1 &&
          draft.tools[0].name == "Наружный проходной резец" && draft.tools[1].id == "boring" &&
          draft.tools[1].number == 2 && draft.tools[1].minBore == 40 && draft.tools[1].reach == 125 &&
          draft.tools[2].id == "grooving" && draft.tools[2].number == 4 && draft.tools[2].corrector == 1 &&
          draft.tools[2].reach == 12 && draft.tools[2].noseRadius == .2 && draft.tools[2].grooveWidth == 3,
          "default tool catalog preserves each role, physical geometry and numeric positions");
    check(draft.cuts.size() == 7 && draft.cuts.front().surface == "front" && draft.cuts.front().setup == "010" &&
          cut(draft, "back") && cut(draft, "back")->setup == "020" &&
          cut(draft, "groove") && cut(draft, "groove")->tool == "grooving" && cut(draft, "groove")->setup == "010",
          "default prepared route keeps both physical faces and assigns the groove to the original first setup");
    const auto* core = cut(draft, "core");
    check(core && core->setup == "020" && core->tool == "boring" && core->depth == 1.25 && core->finishPass &&
          core->feed == .3 && core->finishFeed == .07 && core->speed == 120 && core->fixedRpm == 0,
          "use reverse boring only when first reach/runout fails and the reverse side fits");
    check(draft.drilling.tool == "previous drill" && draft.drilling.rpm == 471 && draft.drilling.speed == 15,
          "proposing route does not rewrite existing drilling choices");

    c::ProfilePlanModel flip;
    flip.geometry.outer = {land("head", 65, 30), land("tail", 52, 70)};
    flip.geometry.outer.front().frontChamfer = {1, .5};
    flip.geometry.outer.back().backChamfer = {2, 1};
    flip.geometry.inner = {land("mouth", 50, 22), land("core", 45, 78)};
    flip.geometry.derivedBoreId = "core";
    flip.tools = {{"manual a", "Manual A", false, 7, 3, 0, 0, .25},
                  {"manual b", "Manual B", false, 8, 4, 0, 0, .3},
                  {"legacy bit", "Saved drill", false, 9, 2, 0, 160, .4, 0, c::ProfileDrillPoint{18, 118}}};
    flip.drilling = {"legacy bit", .18, 789, 100};
    flip.cuts = {{"front", "010", "manual a", false, 6, .11, .12, 133, "manual b", 752},
                 {"head", "010", "manual b", true, 5, .21, .22, 144, "manual a", 345},
                 {"back", "020", "manual b", false, 4, .31, .32, 155, "manual a", 987},
                 {"back", "020", "ignored duplicate", true, 1, .01, .02, 100, {}, 200}};
    bool calledAfterFlip = false;
    c::changeProfileFirstEnd(flip, defaults, [&](c::ProfileGeometry& geometry)
    {
        calledAfterFlip = geometry.firstEndLeft && geometry.outer.front().id == "tail" &&
                          geometry.outer.front().frontChamfer.axial == 2 && geometry.inner.front().id == "core";
        c::resolveProfileDimensions(geometry);
    });
    check(calledAfterFlip && flip.geometry.derivedBoreId == "core" && flip.geometry.inner.front().length.nominal == 78 &&
          flip.geometry.outer.back().backChamfer.axial == 1,
          "flip reverses both chains and chamfers before the optional typed grade/closure callback");
    check(flip.tools.size() == 3 && flip.tools[0].id == "manual a" && flip.tools[0].number == 7 &&
          flip.tools[1].corrector == 4 && flip.tools[2].drill && flip.tools[2].drill->diameter == 18 &&
          flip.drilling.tool == "legacy bit" && flip.drilling.rpm == 789 && flip.drilling.feed == .18,
          "flip restores custom tool geometry and drilling instead of replacing them with proposed defaults");
    const auto* front = cut(flip, "front");
    const auto* back = cut(flip, "back");
    const auto* head = cut(flip, "head");
    check(front && back && head && front->setup == "010" && front->tool == "manual b" &&
          front->fixedRpm == 987 && front->finishTool == "manual a" && !front->finishPass && front->depth == 4 &&
          front->feed == .31 && front->finishFeed == .32 && front->speed == 155 && back->setup == "020" &&
          back->tool == "manual a" && back->fixedRpm == 752 && head->tool == "manual b" && head->fixedRpm == 345,
          "face settings follow the original physical face, first matching duplicate and all dormant numeric choices");
    check(cut(flip, "tail") && cut(flip, "tail")->tool == "outside" && cut(flip, "tail")->depth == defaults.depthOutside,
          "a previously missing cut keeps the default assignment without replacing saved tools");

    const auto oldDatum = flip.geometry.firstEndLeft;
    c::reverseProfileGeometry(flip.geometry);
    check(flip.geometry.firstEndLeft == oldDatum && flip.geometry.outer.front().id == "head" &&
          flip.geometry.outer.front().frontChamfer.axial == 1 && flip.geometry.inner.back().id == "core",
          "physical-only reversal leaves a caller-selected datum flag unchanged");
    const auto stock = c::initialProfileStock(flip.geometry);
    const auto solid = c::initialProfileStock({});
    check(stock.autoStockDiameter && !stock.autoStockBore && stock.stockBore == 0 &&
          solid.autoStockDiameter && solid.autoStockBore && solid.stockBore == 0,
          "fresh import chooses a solid blank and only enables automatic bore for a solid finished profile");
    check(!c::largestStandardProfileDrill(5.999) && c::largestStandardProfileDrill(6) == 6 &&
          c::largestStandardProfileDrill(27.999) == 25 && c::largestStandardProfileDrill(28) == 28 &&
          c::largestStandardProfileDrill(100) == 45, "select the largest catalog drill not exceeding the opening");
    const auto initial = c::profileInitialDrill(flip.geometry);
    check(initial && initial->tool.drill && initial->tool.drill->diameter == 40 && initial->tool.drill->angle == 118 &&
          initial->tool.number == 3 && initial->tool.reach == 150 && initial->tool.name.empty() &&
          initial->drilling.tool == "axial" && initial->drilling.feed == .12 && initial->drilling.rpm == 340 &&
          !c::profileInitialDrill({}), "default drill leaves boring allowance and its display name to the boundary");
}
