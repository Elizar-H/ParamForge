void profileRoute()
{
    const auto land = [](std::string id, double diameter)
    {
        return c::AxialLand{std::move(id), {diameter}, {20}};
    };
    const auto cut = [](std::string id, std::string setup, std::string tool)
    {
        return c::ProfilePlanCut{std::move(id), std::move(setup), std::move(tool)};
    };

    c::ProfileGeometry profile;
    profile.outer = {land("entry", 30), land("recess", 20), land("crest", 40), land("tail", 25)};
    profile.inner = {land("opening", 30), land("through", 15)};
    check(c::externalGroove(profile, "recess") && !c::externalGroove(profile, "crest") &&
          !c::externalGroove(profile, "entry") && !c::externalGroove(profile, "tail"),
          "only a recessed interior exterior land is an external groove");
    check(c::canApproach(profile, "recess", "010") && !c::canApproach(profile, "recess", "020"),
          "an external groove remains in 010 regardless of neighbor diameters");
    check(c::canApproach(profile, "front", "010") && !c::canApproach(profile, "front", "020") &&
          c::canApproach(profile, "back", "020") && !c::canApproach(profile, "back", "010"),
          "fixed face logic follows logical setups, not printed operations");
    check(c::canApproach(profile, "crest", "010") && c::canApproach(profile, "crest", "020") &&
          c::accessibleSetup(profile, "crest") == "010" && c::accessibleSetup(profile, "tail") == "020",
          "an outer shoulder can block a smaller land; prefer 010 when both are accessible");
    check(c::canApproach(profile, "opening", "010") && !c::canApproach(profile, "opening", "020") &&
          c::canApproach(profile, "through", "010") && c::canApproach(profile, "through", "020"),
          "an inner opening is blocked by narrower preceding cylinders, the reverse of OD");
    check(!c::canApproach(profile, "entry", "035") && c::accessibleSetup(profile, "unknown").empty(),
          "printed and unknown logical setups do not enable an unknown surface");

    c::ProfilePlanModel route;
    route.geometry.outer = {land("first", 40), land("last", 40)};
    route.geometry.inner = {land("bore", 18)};
    // Qt compares UTF-16: U+10000 starts with D800, before BMP U+E000.
    // A plain UTF-8 byte comparison would put EE 80 80 before F0 90 80 80.
    const std::string supplementary = "\xf0\x90\x80\x80";
    const std::string bmp = "\xee\x80\x80";
    route.cuts = {cut("first", "020", "R1"), cut(bmp, "010", "BMP"), cut("front", "010", "face"),
                  cut("last", "020", "R2"), cut(supplementary, "010", "S1"), cut("bore", "010", "ID"),
                  cut("last", "invalid", "F2"), cut("first", "010", "F1"), cut(supplementary, "010", "S2")};
    c::orderProfileCuts(route);
    const std::array<std::string_view, 9> expected{
        "face", "F1", "F2", "ID", "S1", "S2", "BMP", "R2", "R1",
    };
    for (std::size_t i = 0; i < expected.size(); ++i)
        check(route.cuts[i].tool == expected[i], "faces, fixed envelopes, reverse datum, UTF-16 and stable tie order");
    check(route.cuts[2].setup == "010", "a known cylinder in an invalid setup is rerouted to its accessible side");

    route.cuts = {cut("unknown", bmp, "BMP setup"), cut("unknown", supplementary, "supplementary setup")};
    c::orderProfileCuts(route);
    check(route.cuts.front().tool == "supplementary setup" && route.cuts.front().setup == supplementary,
          "unrecognized setup strings neither reroute unknown cuts nor lose Qt ordering");

    c::ProfilePlanModel duplicates;
    duplicates.geometry.outer = {land("duplicate", 15), land("outer", 15)};
    duplicates.geometry.inner = {land("narrow", 4), land("duplicate", 8)};
    duplicates.cuts = {cut("duplicate", "010", "first duplicate"), cut("outer", "010", "outer"),
                       cut("duplicate", "010", "second duplicate")};
    c::orderProfileCuts(duplicates);
    check(duplicates.cuts[0].tool == "outer" && duplicates.cuts[1].setup == "010" &&
          duplicates.cuts[1].tool == "first duplicate" && duplicates.cuts[2].tool == "second duplicate",
          "first duplicate ID controls geometry access, last rank wins and exact rank ties stay stable");
    profile.outer = {land("head", 50), land("repeat", 20), land("middle", 50), land("repeat", 60), land("end", 50)};
    check(c::externalGroove(profile, "repeat"), "the first matching interior duplicate defines external groove status");

    c::ProfilePlanModel extension;
    extension.geometry.outer = {land("seat", 40), land("tail", 30)};
    extension.cuts = {cut("seat", "010", "OD"), cut("tail", "020", "OD")};
    check(extension.continuesToPartingPlane(extension.cuts.front()),
          "an outer cylinder can traverse only an accessible next land assigned to reverse work");
    check(!extension.continuesToPartingPlane(extension.cuts.back()), "reverse setup does not use the first parting plane");
    extension.geometry.outer.back().diameter.nominal = 45;
    check(!extension.continuesToPartingPlane(extension.cuts.front()), "larger stock on the next land blocks extension");
    extension.geometry.outer.back().diameter.nominal = 30;
    extension.cuts.back().setup = "010";
    check(!extension.continuesToPartingPlane(extension.cuts.front()) &&
          extension.continuesToPartingPlane(extension.cuts.back()),
          "a 010 successor blocks extension from the preceding land; the final land uses the plane directly");

    const double invalid = std::numeric_limits<double>::quiet_NaN();
    c::ProfileGeometry lazy;
    lazy.outer = {land("front", 50), land("bad", invalid), land("back", 50)};
    check(c::canApproach(lazy, "front", "010") && !c::canApproach(lazy, "bad", "anything else"),
          "front special case and invalid setup do not ask for a malformed neighboring or candidate diameter");
    checkError(c::ComputeErrorCode::DimensionOutOfRange, [&] { (void)c::canApproach(lazy, "bad", "010"); },
               "an interior candidate actually examined still reports malformed dimensions");
    lazy.outer = {land("unmeasured", invalid), land("tail", 50)};
    check(c::canApproach(lazy, "unmeasured", "010"), "an empty access prefix does not evaluate the candidate diameter");
    c::ProfilePlanModel malformed;
    malformed.geometry = lazy;
    checkError(c::ComputeErrorCode::DimensionOutOfRange, [&] { c::orderProfileCuts(malformed); },
               "ranking still evaluates every land diameter even if there are no cuts to sort");
    malformed.geometry.outer.back().diameter.nominal = invalid;
    const auto finalCut = cut("tail", "010", "OD");
    check(malformed.continuesToPartingPlane(finalCut),
          "last physical land identification precedes any diameter access computation");
}
