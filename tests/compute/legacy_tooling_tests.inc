void legacyTooling()
{
    using Key = c::LegacyNumericKey;
    using Issue = c::LegacyToolIssueKind;
    c::LegacyNumericInputs numeric;
    for (const auto& [key, value] : {
             std::pair{Key::outerToolNumber, 1.}, std::pair{Key::outerCorrector, 1.},
             std::pair{Key::bodyToolNumber, 3.}, std::pair{Key::bodyCorrector, 2.},
             std::pair{Key::boringToolNumber, 2.}, std::pair{Key::boringCorrector, 4.},
             std::pair{Key::boringOverhang, 125.}, std::pair{Key::boringClamp, 128.},
             std::pair{Key::customBoringDiameter, 32.}, std::pair{Key::customBoringMinBore, 40.},
             std::pair{Key::customBoringOffset, 22.}, std::pair{Key::customBoringLength, 300.},
             std::pair{Key::customBoringMaxOverhang, 128.}})
        numeric.set(key, value);
    const c::LegacyToolInput input{"axioma", c::LegacyOuterToolId, c::LegacyBodyToolId, "a32t",
                                   {false, false, false, false}};
    const auto catalog = c::legacyBoringCatalog();
    check(catalog.size() == 2 && catalog[0].holder == c::LegacyBoringHolder::A32T &&
          catalog[0].id == "a32t" && catalog[0].catalogName == "A32T-SCLCR 12" && catalog[0].diameter == 32 &&
          catalog[0].minBore == 40 && catalog[0].offset == 22 && catalog[0].length == 300 &&
          catalog[0].minOverhang == 48 && catalog[0].maxOverhang == 128,
          "exact A32T catalog dimensions, identifier and display name");
    const auto big = c::resolveLegacyBoringTool("a40t", numeric);
    check(big && big->holder == c::LegacyBoringHolder::A40T && big->catalogName == "A40T-SCLCR 12" &&
          big->diameter == 40 && big->minBore == 50 && big->offset == 27 && big->length == 300 &&
          big->minOverhang == 60 && big->maxOverhang == 160, "exact A40T catalog dimensions and identity");
    check(c::validateLegacyToolSetup(input, numeric).issues.empty(), "built-ins ignore all custom name flags");

    auto edited = input;
    edited.boringTool = "missing";
    edited.outerTool = edited.bodyTool = "also missing";
    const auto unknown = c::validateLegacyToolSetup(edited, {});
    check(!unknown.boringTool && unknown.issues.size() == 1 && unknown.issues[0].kind == Issue::UnknownBoringTool,
          "unknown boring selection masks all other tooling errors");

    auto changed = numeric;
    changed.set(Key::boringCorrector, 5);
    const auto axioma = c::validateLegacyToolSetup(input, changed);
    check(axioma.issues.size() == 1 && axioma.issues[0].kind == Issue::CorrectorNumberRange &&
          axioma.issues[0].field == Key::boringCorrector && axioma.issues[0].maximum == 4,
          "only AxiOMA restricts a corrector to D1–D4");
    edited = input;
    edited.controller = "sinumerik840dsl";
    changed.set(Key::boringCorrector, 99);
    check(c::validateLegacyToolSetup(edited, changed).issues.empty(), "SINUMERIK accepts D99");
    edited.controller = "AXIOMA";
    check(c::validateLegacyToolSetup(edited, changed).issues.empty(), "unknown controller spelling keeps legacy D99 test");
    changed.set(Key::boringCorrector, 100);
    const auto oversized = c::validateLegacyToolSetup(edited, changed);
    check(oversized.issues.size() == 1 && oversized.issues[0].maximum == 99,
          "non-AxiOMA still rejects a corrector above the fixed upper limit");

    changed = numeric;
    changed.set(Key::customBoringOffset, 0);
    changed.set(Key::boringOverhang, 190);
    const auto dormant = c::validateLegacyToolSetup(input, changed);
    check(dormant.issues.size() == 1 && dormant.issues[0].kind == Issue::ToolDimensionRange &&
          dormant.issues[0].field == Key::customBoringOffset,
          "even inactive custom dimensions are checked before physical overhang");
    changed = numeric;
    for (const auto key : {Key::outerToolNumber, Key::bodyToolNumber, Key::boringToolNumber})
        changed.set(key, 0);
    edited = input;
    edited.outerTool = edited.bodyTool = c::LegacyCustomToolId;
    const auto early = c::validateLegacyToolSetup(edited, changed);
    check(early.issues.size() == 7 && early.issues[0].kind == Issue::CustomOuterName &&
          early.issues[1].kind == Issue::CustomBodyName && early.issues[2].field == Key::outerToolNumber &&
          early.issues[3].field == Key::bodyToolNumber && early.issues[4].field == Key::boringToolNumber &&
          early.issues[5].kind == Issue::OuterBoringNumberCollision && early.issues[6].kind == Issue::BodyNumberCollision,
          "outer names, numbered positions and duplicate invalid T findings preserve legacy order");

    edited = input;
    edited.boringTool = c::LegacyCustomToolId;
    changed = numeric;
    changed.set(Key::customBoringDiameter, 35);
    changed.set(Key::customBoringMinBore, 32);
    changed.set(Key::customBoringOffset, 18.5);
    changed.set(Key::customBoringLength, 230);
    changed.set(Key::customBoringMaxOverhang, 110);
    changed.set(Key::boringOverhang, 115);
    changed.set(Key::boringClamp, 130);
    const auto late = c::validateLegacyToolSetup(edited, changed);
    check(late.boringTool && late.boringTool->holder == c::LegacyBoringHolder::Custom &&
          late.boringTool->catalogName.empty() && late.boringTool->minOverhang == 1 &&
          late.boringTool->diameter == 35 && late.boringTool->maxOverhang == 110,
          "custom numeric body is selected before acceptance and does not own display text");
    check(late.issues.size() == 7 && late.issues[0].kind == Issue::CustomBoringNameLength &&
          late.issues[1].kind == Issue::CustomBoringNamePrintable && late.issues[2].kind == Issue::CustomBoringMinimumOpening &&
          late.issues[3].kind == Issue::CustomBoringOffset && late.issues[3].minimum == 17.5 &&
          late.issues[3].maximum == 14.5 && late.issues[3].actual == 18.5 &&
          late.issues[4].kind == Issue::BoringOverhang && late.issues[5].kind == Issue::BoringClamp &&
          late.issues[5].minimum == 140 && late.issues[6].kind == Issue::BoringCombinedLength,
          "independent custom name checks precede physical offset, overhang, clamp and overall length");
    edited.names = {};
    changed = numeric;
    changed.set(Key::customBoringOffset, 24);
    changed.set(Key::customBoringLength, 260);
    changed.set(Key::boringOverhang, 128);
    changed.set(Key::boringClamp, 132.000000005);
    check(c::validateLegacyToolSetup(edited, changed).issues.empty(), "at upper offset and within combined-length epsilon");
    changed.set(Key::boringClamp, 132.000000020);
    const auto tooLong = c::validateLegacyToolSetup(edited, changed);
    check(tooLong.issues.size() == 1 && tooLong.issues[0].kind == Issue::BoringCombinedLength &&
          tooLong.issues[0].maximum == 260,
          "beyond the combined-length epsilon the selected holder length is reported");
}
