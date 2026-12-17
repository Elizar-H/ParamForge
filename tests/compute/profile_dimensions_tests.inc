void profileDimensions()
{
    using Chain = c::ProfileLandChain;
    using Slot = c::ProfileSizeSlot;
    using Source = c::ProfileSizeSource;
    using Position = c::TolerancePosition;
    const c::ProfileGeometry sleeve{
        {{"body", {100., -4., 4.}, {104.}, {}, {}}, {"flange", {120., -.2, .5}, {12.}, {}, {}}},
        {{"small", {47.3}, {88., -.5, .5}, {}, {}}, {"large", {75.}, {7., -1., 2.}, {}, {}}},
        false, {}};
    auto normalized = sleeve;
    bool requestedClosingGrade = false;
    const c::ProfileGradeLookup lookup = [&](Chain chain, std::size_t i, Slot slot) -> std::optional<c::ProfileGrade>
    {
        if (chain == Chain::Outer && i == 0)
            return slot == Slot::Diameter ? c::ProfileGrade{Position::Shaft, 7} : c::ProfileGrade{Position::Standard, 11};
        if (chain == Chain::Inner && slot == Slot::Diameter)
            return i == 0 ? c::ProfileGrade{Position::Hole, 7} : c::ProfileGrade{Position::SymmetricHole, 7};
        if (chain == Chain::Inner && i == 1 && slot == Slot::Length)
            requestedClosingGrade = true;
        return {};
    };
    std::vector<c::ProfileSizeChange> changes;
    c::resolveProfileDimensions(normalized, lookup, [&](const auto& change) { changes.push_back(change); });
    check(!requestedClosingGrade && c::closingBoreIndex(normalized) == 1, "legacy far-face closure skips saved length grade");
    check(normalized.derivedBoreId.empty(), "inferring the closing bore does not write its identity to the file model");
    check(normalized.outer[0].diameter.lower == -.035 && normalized.outer[0].diameter.upper == 0.,
          "OD h7 replaces only the deviations for the 100 mm body");
    check(normalized.outer[0].length.lower == -.110 && normalized.outer[0].length.upper == .110,
          "IT11 gives symmetric length deviations without a diameter grade");
    check(normalized.outer[1].diameter.lower == -.2 && normalized.outer[1].diameter.upper == .5,
          "an absent grade preserves signed manual deviations");
    check(normalized.inner[0].diameter.lower == 0. && normalized.inner[0].diameter.upper == .025 &&
              normalized.inner[0].length.lower == -.5 && normalized.inner[0].length.upper == .5,
          "H7 updates the bore diameter without overwriting an independent manual depth");
    check(normalized.inner[1].diameter.lower == -.015 && normalized.inner[1].diameter.upper == .015,
          "JS7 is accepted symmetrically on the bore");
    check(normalized.inner[1].length.nominal == 28. && normalized.inner[1].length.lower == 0. &&
              normalized.inner[1].length.upper == 0.,
          "closing bore is recomputed at 116 minus 88 and has no depth tolerance");
    check(changes.size() == 5 && changes.front().chain == Chain::Outer && changes.front().slot == Slot::Diameter &&
              changes.back().source == Source::ClosingBore && changes.back().index == 1,
          "adapter is notified in the legacy mutation order");
    checkNear(c::largestOuterLimit(normalized), 120.5, "stock bounds use largest nominal plus upper, not the aim");
    checkNear(c::smallestBoreTarget(normalized), 47.313, "opening stock uses smallest aim including a half-tick tie");
    check(c::largestOuterLimit({}) == 0. && c::smallestBoreTarget({}) == 0., "empty chains keep their old stock sentinels");

    auto flipped = sleeve;
    std::reverse(flipped.outer.begin(), flipped.outer.end());
    std::reverse(flipped.inner.begin(), flipped.inner.end());
    flipped.firstEndLeft = true;
    flipped.derivedBoreId = "missing";
    c::resolveProfileDimensions(flipped);
    check(c::closingBoreIndex(flipped) == 0 && flipped.inner[0].id == "large" &&
              flipped.inner[0].length.nominal == 28. && flipped.derivedBoreId == "missing",
          "flipping keeps the physical-right closing identity and preserves a missing explicit key");
    flipped.derivedBoreId = "small";
    flipped.inner[0].length.nominal = 29.25;
    c::resolveProfileDimensions(flipped);
    check(c::closingBoreIndex(flipped) == 1 && flipped.inner[1].length.nominal == 86.75,
          "an explicit closing ID overrides the physical-face fallback");

    auto duplicate = sleeve;
    duplicate.derivedBoreId = "small";
    duplicate.inner[1].id = "small";
    duplicate.inner.push_back({"independent", {30.}, {30.}, {}, {}});
    int skippedUses = 0;
    c::resolveProfileDimensions(duplicate, [&](Chain chain, std::size_t index, Slot slot) -> std::optional<c::ProfileGrade>
    {
        if (chain == Chain::Inner && slot == Slot::Length && index < 2)
            ++skippedUses;
        return {};
    });
    check(skippedUses == 0 && c::closingBoreIndex(duplicate) == 0 && duplicate.inner[0].length.nominal == 86. &&
              duplicate.inner[1].length.nominal == 7. && duplicate.inner[1].length.lower == -1.,
          "duplicate closing IDs skip independent grade/depth, but only the selected occurrence is rewritten");

    auto rounded = sleeve;
    rounded.outer[0].length.nominal = 1.0625;
    rounded.outer[1].length.nominal = 1.;
    rounded.inner[0].length.nominal = 1.0004;
    c::resolveProfileDimensions(rounded);
    checkNear(rounded.inner[1].length.nominal, 1.063, "round total before subtracting depth and rounding remainder");

    constexpr std::string_view designationError = "Недопустимое обозначение допуска для выбранного размера.";
    constexpr std::string_view tableError = "Стандартный допуск: размер 0…250 мм, квалитет IT6…IT16.";
    const auto failsWith = [](auto&& call, std::string_view message)
    {
        try
        {
            call();
        }
        catch (const std::invalid_argument& error)
        {
            return std::string_view(error.what()) == message;
        }
        return false;
    };
    check(failsWith([&] { (void)c::profileGradeDeviations(500., Chain::Inner, Slot::Diameter, {Position::Shaft, 7}); },
                    designationError),
          "wrong side grade is rejected before checking size against the numerical table");
    check(failsWith([&] { (void)c::profileGradeDeviations(30., Chain::Outer, Slot::Diameter, {Position::Standard, 5}); },
                    designationError),
          "invalid class or grade is not a table lookup");
    check(failsWith([&] { (void)c::profileGradeDeviations(500., Chain::Inner, Slot::Diameter, {Position::Hole, 7}); },
                    tableError),
          "a valid bore designation on an unsupported size gets the original table error");
    auto interrupted = sleeve;
    changes.clear();
    check(failsWith([&]
    {
        c::resolveProfileDimensions(interrupted, [](Chain, std::size_t, Slot slot) -> std::optional<c::ProfileGrade>
        {
            return slot == Slot::Diameter ? c::ProfileGrade{Position::Shaft, 7} : c::ProfileGrade{Position::Hole, 7};
        }, [&](const auto& change) { changes.push_back(change); });
    }, designationError) && changes.size() == 1 && interrupted.outer[0].diameter.lower == -.035 &&
          interrupted.inner[1].length.nominal == 7.,
          "an invalid later grade preserves already-reported writes and prevents closure recalculation");

    const double infinity = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    check(c::profileSizeWithinRange({.001}) && c::profileSizeWithinRange({10000.}),
          "the actual size range includes both limits");
    check(!c::profileSizeWithinRange({std::nextafter(.001, 0.)}) &&
              !c::profileSizeWithinRange({std::nextafter(10000., infinity)}),
          "the adjacent representable values are outside the size range");
    check(!c::profileSizeWithinRange({10., -.1, -.2}) && !c::profileSizeWithinRange({10., -10., 0.}),
          "crossed deviations and a nonpositive minimum reject before calculation");
    check(!c::profileSizeWithinRange({10., .0001, .0002}),
          "a tolerance interval with no machinable .001 mm target is not valid");
    check(c::profileTotalWithinRange(.001) && c::profileTotalWithinRange(9900.) &&
              !c::profileTotalWithinRange(std::nextafter(9900., infinity)) && !c::profileTotalWithinRange(nan),
          "total limits are separate from individual size limits");
    check(c::profileSpanHasPositiveLength({3., 3.001}) && !c::profileSpanHasPositiveLength({0., .00001}),
          "the span of a land must exceed the original epsilon");
    auto badLand = sleeve;
    badLand.outer[0].diameter = {.0009};
    badLand.outer[0].length = {.0004};
    using LandIssue = c::ProfileLandSizeIssue;
    std::vector<LandIssue> issues;
    c::visitProfileLandSizeIssues(badLand, Chain::Outer, 0, [&](LandIssue issue) { issues.push_back(issue); });
    check(issues == std::vector{LandIssue::InvalidDiameter, LandIssue::InvalidLength, LandIssue::NonPositiveSpan},
          "the same land reports invalid diameter, invalid length and zero-length span in that order");
    badLand.outer[0].length = {104., nan, 0.};
    issues.clear();
    bool badOffset = false;
    try
    {
        c::visitProfileLandSizeIssues(badLand, Chain::Outer, 0, [&](LandIssue issue) { issues.push_back(issue); });
    }
    catch (const std::invalid_argument&)
    {
        badOffset = true;
    }
    check(badOffset && issues == std::vector{LandIssue::InvalidDiameter},
          "an invalid offset throws without losing the preceding diameter finding");

    c::ProfileGeometry joint{
        {{"od1", {60., -1., 0.}, {40.}, {}, {}}, {"od2", {80.}, {60.}, {}, {}}},
        {{"id1", {50.}, {40.}, {}, {}}, {"id2", {60., 0., 1.}, {60.}, {}, {}}}, false, {}};
    check(!c::editorAllowsNominalProfile(joint), "editor rejects zero wall at a shared shoulder");
    std::reverse(joint.outer.begin(), joint.outer.end());
    std::reverse(joint.inner.begin(), joint.inner.end());
    joint.firstEndLeft = true;
    check(!c::editorAllowsNominalProfile(joint), "same zero-wall rejection in the opposite orientation");
    joint.inner.front().diameter.nominal = 59.999;
    check(c::editorAllowsNominalProfile(joint), "editor checks only nominal geometry, not tolerance wall");
    joint.inner.front().length.nominal = .0009;
    check(!c::editorAllowsNominalProfile(joint), "editor rejects a land shorter than 0.001 mm");
}
