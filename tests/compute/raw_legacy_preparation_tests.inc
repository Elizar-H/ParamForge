void rawLegacyPreparation()
{
    using Key = c::LegacyNumericKey;
    using Result = c::LegacyPreparationFault;
    const c::RawLegacySleeve raw;
    check(c::legacyNumericRules().size() == 52 && raw.numeric.get(Key::length) == 116 &&
          raw.numeric.get(Key::boreDiameter) == 47.3 && raw.numeric.get(Key::boringOverhang) == 125,
          "standalone fixed-sleeve numerical defaults use the actual archived schema");
    for (const auto& test : {std::array<std::string_view, 4>{
             "axioma", "PARAMFORGE 4.0.0 - V-4F8127B65B6CF9DD",
             "5B3A5E85F4E30DAA66D2157A4A9B5B890ECFB8D5A268043262EF78E4368FB07D",
             "7DE37F2EED160063B651632A8CA93523C6272B1BBAA15DFC8F8FF78BAB470218"},
         std::array<std::string_view, 4>{
             "sinumerik840dsl", "PARAMFORGE 4.0.0 - V-7C110F4E930564EA",
             "E487585D7C05229858A0A94A1FC0CD5CB17A632E00C7DC6817F58EF23B5C8FE4",
             "694CCAAC5100E14F4BFC5C1971A256265D1F234CA03BA6A794349B320D5E14D7"}})
    {
        auto p = raw;
        p.controller = test[0];
        const auto result = c::generateLegacy(p, std::string(test[1]));
        check(result.ok() && result.generation.release && result.generation.release->operations.size() == 2,
              "genuine fixed-sleeve raw defaults generate both independently verified operations");
        if (!result.ok() || result.generation.release->operations.size() != 2)
            continue;
        const auto& release = *result.generation.release;
        for (std::size_t i = 0; i < release.operations.size(); ++i)
        {
            check(release.operations[i].verification.ok &&
                  c::sha256Hex(c::sha256(release.operations[i].posted.text)) == test[i + 2],
                  "raw fixed-sleeve generation exactly preserves a previously accepted file");
        }
        check(std::abs(release.cutMinutes - (34.657108433580 + 1.777559055118)) <= 1.e-12,
              "native raw planned and independently parsed minutes agree");
    }
    auto p = raw;
    p.autoStockDiameter = p.autoStockBore = true;
    p.numeric.set(Key::stockDiameter, 111);
    p.numeric.set(Key::stockBore, 17);
    p.numeric.set(Key::blankLength, 100);
    p.tolerance[5].mode = c::LegacyToleranceMode::Medium;
    const auto normalized = c::prepareLegacy(p);
    check(normalized.ok() && normalized.normalized.get(Key::stockDiameter) == 124 &&
          normalized.normalized.get(Key::stockBore) == 45 && normalized.normalized.get(Key::blankLength) == 157.5 &&
          normalized.normalized.get(Key::bodyLowerDeviation) == -.3,
          "typed raw normalization combines old m tolerance and independent automatic stock/blank flags");
    p.tolerance[1] = {c::LegacyToleranceMode::Standard, c::TolerancePosition::Hole, 7};
    const auto badGrade = c::generateLegacy(p, "TEST LEGACY ID");
    const auto grade = !badGrade.preparation.issues.empty() ?
        std::get_if<c::LegacyPreparationIssue>(&badGrade.preparation.issues.front()) : nullptr;
    check(!badGrade.ok() && !badGrade.generation.release && grade && grade->reason == Result::Tolerance,
          "native raw profile refuses a valid grade designation on the wrong type of surface");
    p = raw;
    p.controller = "future";
    p.simulationBlank.reset();
    auto wrong = c::generateLegacy(p, "TEST LEGACY ID");
    const auto& independent = wrong.preparation.independentIssues;
    check(!wrong.ok() && !wrong.generation.release && independent.size() == 2 &&
          std::get<c::LegacyPreparationIssue>(independent[0]).reason == Result::UnknownController &&
          std::get<c::LegacyPreparationIssue>(independent[1]).reason == Result::InvalidSimulationBlank,
          "unknown controller and absent fixture flag are independent typed refusals");
    p = raw;
    p.numeric.set(Key::boringOverhang, 100.);
    const auto shortTool = c::generateLegacy(p, "TEST LEGACY ID");
    check(!shortTool.ok() && !shortTool.generation.release &&
          std::ranges::any_of(shortTool.preparation.issues, [](const auto& issue) {
              const auto* value = std::get_if<c::SleeveManufacturingIssue>(&issue);
              return value && value->reason == c::SleeveManufacturingReason::InsufficientBoringReach;
          }), "valid raw boring-holder values still refuse an unreachable shape");
}
