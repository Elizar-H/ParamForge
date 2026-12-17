// Included by compute_tests.cpp after profile_prepare.h and the frozen STEP fixtures.
// Only the captured model/route and parameter choices go in: auto stock is recomputed.
void rawProfilePreparation()
{
    const std::array fixtures{pf::fixture::sleeve28(), pf::fixture::shaft148Left()};
    const auto rawInput = [](const c::ProfilePlanInput& captured)
    {
        return c::RawProfileTurning{
            .model = captured.model,
            .blank = {
                .stockDiameter = 1., .stockBore = captured.stockBore, // Keep the actual solid blank.
                .trimAllowance = captured.trimAllowance, .cutoffWidth = captured.stock.cutoffWidth,
                .frontFacingAllowance = captured.frontFacingAllowance,
                .clearanceX = captured.clearanceX, .clearanceZ = captured.clearanceZ,
                .chuckClearance = 10., .gripLength = 25., // Documented defaults in schema.json.
                .blankOverhang = 3., .blankLength = 13., // Deliberately not the normalized dimensions.
                .autoStockDiameter = true, .autoStockBore = false,
                .autoBlankOverhang = true, .autoBlankLength = true,
            },
            .outerGrades = {}, .innerGrades = {},
            .firstSetupId = captured.firstSetupId, .secondSetupId = captured.secondSetupId,
            .rpmMax = captured.rpmMax, .finishAllowance = captured.finishAllowance,
            .simulationBlank = captured.simulationBlank,
        };
    };
    const auto bitsEqual = [](double a, double b)
    {
        return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
    };
    const auto sameSize = [&](const c::SizeSpec& a, const c::SizeSpec& b)
    {
        return bitsEqual(a.nominal, b.nominal) && bitsEqual(a.lower, b.lower) && bitsEqual(a.upper, b.upper);
    };
    const auto sameChamfer = [&](const c::ChamferSpec& a, const c::ChamferSpec& b)
    {
        return bitsEqual(a.axial, b.axial) && bitsEqual(a.radial, b.radial);
    };
    const auto sameLands = [&](const auto& a, const auto& b)
    {
        return std::ranges::equal(a, b, [&](const c::AxialLand& x, const c::AxialLand& y)
        {
            return x.id == y.id && sameSize(x.diameter, y.diameter) && sameSize(x.length, y.length) &&
                   sameChamfer(x.frontChamfer, y.frontChamfer) && sameChamfer(x.backChamfer, y.backChamfer);
        });
    };
    const auto sameGeometry = [&](const c::ProfileGeometry& a, const c::ProfileGeometry& b)
    {
        return a.firstEndLeft == b.firstEndLeft && a.derivedBoreId == b.derivedBoreId &&
               sameLands(a.outer, b.outer) && sameLands(a.inner, b.inner);
    };
    const auto sameStock = [&](const c::ProfileSetup& a, const c::ProfileSetup& b)
    {
        using S = c::ProfileSetup;
        constexpr auto fields = std::array{
            &S::stockLength, &S::cutLength, &S::clearOut, &S::clearIn, &S::boreEntryDiameter, &S::drillDepth,
            &S::targetBoreDiameter, &S::targetFlangeDiameter, &S::targetLength, &S::cutoffWidth, &S::partingFrontZ,
            &S::partingBackZ, &S::jawsFrontZ, &S::rawStockLength, &S::stockOverhang, &S::gripLength, &S::chuckClearance,
            &S::secondClampStart, &S::secondClampEnd, &S::availableSecondGrip, &S::softJawPocketDiameter,
            &S::softJawPocketDepth, &S::targetBodyDiameter};
        return a.firstGripLand == b.firstGripLand && a.lastGripLand == b.lastGripLand &&
               std::ranges::all_of(fields, [&](auto member) { return bitsEqual(a.*member, b.*member); });
    };
    const auto sha = [](std::string_view bytes) { return c::sha256Hex(c::sha256(bytes)); };
    const auto checkRelease = [&](const c::RawProfileGeneration& result, const pf::fixture::ExpectedProfileWire& oracle)
    {
        check(result.ok() && result.preparation.issues.empty() && result.generation.errors.empty(),
              "raw profile: normalized, planned, posted and independently verified");
        if (!result.generation.release)
            return;
        const auto& release = *result.generation.release;
        check(release.revision == oracle.revision && release.operations.size() == oracle.setups.size(),
              "raw profile: preserve frozen shared revision and both programs");
        for (std::size_t i = 0; i < std::min(release.operations.size(), oracle.setups.size()); ++i)
        {
            const auto& op = release.operations[i];
            const auto& old = oracle.setups[i];
            check(op.posted.setupId == old.setupId && sha(op.posted.text) == old.ncSha256,
                  "raw profile: old complete NC bytes match without a prepared stock input");
            check(pf::fixture::profilePreWireSha256(op.planned) == old.preWireSha256,
                  "raw profile: old full CNC plan and working fixture metadata match");
            check(op.verification.ok && op.verification.moves.size() == old.moveCount,
                  "raw profile: original parsed move count retained");
        }
    };
    const auto hasReason = [](const c::RawProfileGeneration& result, c::ProfileProcessReason reason)
    {
        return std::ranges::any_of(result.preparation.issues, [&](const auto& issue)
        {
            const auto* process = std::get_if<c::ProfileProcessIssue>(&issue);
            return process && process->reason == reason;
        });
    };
    const auto blocked = [](const c::RawProfileGeneration& result)
    {
        return !result.ok() && !result.preparation.recipe && !result.generation.release && !result.preparation.issues.empty();
    };
    const auto hasGradeFault = [](const c::RawProfileGeneration& result)
    {
        return std::ranges::any_of(result.preparation.issues, [](const auto& issue)
        {
            const auto* fault = std::get_if<c::ProfilePreparationFault>(&issue);
            return fault && fault->kind == c::ProfilePreparationFaultKind::Profile &&
                   fault->detail.find("Недопустимое обозначение допуска") != std::string::npos;
        });
    };
    using Reason = c::ProfileProcessReason;
    for (std::size_t which = 0; which < fixtures.size(); ++which)
    {
        const auto& fixture = fixtures[which];
        const auto& captured = fixture.input;
        auto raw = rawInput(captured);
        check(raw.blank.stockDiameter != captured.stockDiameter && raw.blank.blankLength != captured.stock.rawStockLength &&
              raw.blank.blankOverhang != captured.stock.stockOverhang && raw.blank.stockBore == 0.,
              "raw profile fixture starts from real geometry but not the frozen prepared stock");
        check(captured.split.empty() && raw.model.geometry.firstEndLeft == (which == 1) &&
              (which == 0 ? raw.model.tools.back().drill.has_value() : raw.model.geometry.inner.empty()),
              "raw model input is the original unexpanded route and genuine working datum");

        for (const auto& oracle : fixture.expected)
        {
            raw.controller = oracle.controller == c::Controller::AxiomaControl ? "axioma" : "sinumerik840dsl";
            const auto result = c::generateProfile(raw, std::string(oracle.heading));
            checkRelease(result, oracle);
            check(result.preparation.controller == oracle.controller, "raw profile parser selects the real requested dialect");
            check(result.preparation.normalized.has_value() && result.preparation.recipe.has_value(),
                  "raw profile records normalized shape, stock and recipe");
            if (result.preparation.normalized && result.preparation.recipe)
            {
                const auto& n = *result.preparation.normalized;
                const auto& recipe = *result.preparation.recipe;
                check(sameGeometry(n.model.geometry, captured.model.geometry) &&
                      sameGeometry(recipe.model.geometry, captured.model.geometry) && recipe.split.empty(),
                      "raw profile retains exact nominal/deviations, chamfers, closing bore and original datum");
                check(sameStock(n.stock, captured.stock) && sameStock(recipe.stock, captured.stock),
                      "raw profile recomputes exact old clearance, drilling and both grip fixtures");
                check(bitsEqual(n.blank.stockDiameter, captured.stockDiameter) &&
                      bitsEqual(n.blank.stockBore, captured.stockBore) &&
                      bitsEqual(n.blank.blankLength, captured.stock.rawStockLength) &&
                      bitsEqual(n.blank.blankOverhang, captured.stock.stockOverhang) &&
                      n.blank.autoStockDiameter && !n.blank.autoStockBore &&
                      n.blank.autoBlankOverhang && n.blank.autoBlankLength,
                      "automatic OD and axial blank override raw entries without opening the solid stock bore");
            }
        }

        raw.controller = "axioma";
        const auto heading = std::string(fixture.expected.front().heading);
        auto invalid = raw;
        invalid.blank.autoBlankLength = false;
        invalid.blank.blankLength = captured.stock.stockOverhang + 20.;
        const auto shortGrip = c::generateProfile(invalid, heading);
        check(blocked(shortGrip) && hasReason(shortGrip, Reason::FirstGripTooShort),
              "a short manually entered blank cannot release its initial setup or only one program");

        invalid = raw;
        invalid.blank.autoStockDiameter = false;
        const auto shortDiameter = c::generateProfile(invalid, heading);
        check(blocked(shortDiameter) && hasReason(shortDiameter, Reason::OutsideAllowance),
              "disabling automatic OD rejects the explicitly undersized raw blank");

        invalid = raw;
        invalid.controller = "unknown-controller";
        const auto wrongController = c::generateProfile(invalid, heading);
        check(blocked(wrongController) && hasReason(wrongController, Reason::UnknownController),
              "raw profile cannot default to another controller");

        invalid = raw;
        invalid.rpmMax = 1200.5;
        const auto fractionalRpm = c::generateProfile(invalid, heading);
        check(blocked(fractionalRpm) && hasReason(fractionalRpm, Reason::FractionalRpmLimit),
              "independent raw readiness refuses fractional maximum RPM before planning");
        invalid = raw;
        for (auto& cut : invalid.model.cuts)
            if (cut.surface == "back")
                cut.setup = "015";
        const auto unknownSetup = c::generateProfile(invalid, heading);
        check(blocked(unknownSetup) && hasReason(unknownSetup, Reason::FacingOrSetupOrder),
              "unrecognized setup on the back face is rejected rather than omitted from the programs");
        invalid = raw;
        invalid.model.geometry.outer.resize(257);
        const auto oversized = c::generateProfile(invalid, heading);
        const auto* dimensional = !oversized.preparation.issues.empty() ?
            std::get_if<c::ProfilePreparationFault>(&oversized.preparation.issues.front()) : nullptr;
        check(!oversized.preparation.normalized && !oversized.generation.release && dimensional &&
              dimensional->detail == "Повреждён список профиля outer",
              "raw typed inputs use the same bounded physical chain size as the Qt decoder");

        if (which == 0)
        {
            const auto closing = c::closingBoreIndex(raw.model.geometry);
            check(closing.has_value(), "sleeve has one derived closing bore length");
            if (closing)
            {
                auto lazy = raw;
                lazy.innerGrades.resize(lazy.model.geometry.inner.size());
                lazy.innerGrades[*closing][1].malformed = true;
                lazy.model.geometry.inner[*closing].length = {1., -.1, .1}; // Stored value of a derived field is ignored.
                const auto ignored = c::generateProfile(lazy, heading);
                checkRelease(ignored, fixture.expected.front());
                check(ignored.preparation.normalized &&
                      sameGeometry(ignored.preparation.normalized->model.geometry, captured.model.geometry),
                      "ignored closing length/grade are recomputed, not treated as independent dimensions");

                lazy.innerGrades[*closing][0].malformed = true; // Same land, but the diameter is active.
                const auto active = c::generateProfile(lazy, heading);
                check(blocked(active) && hasGradeFault(active), "the active diameter's malformed grade blocks release");
            }

            invalid = raw;
            invalid.model.drilling.tool = "outside";
            const auto wrongTool = c::generateProfile(invalid, heading);
            check(blocked(wrongTool) && hasReason(wrongTool, Reason::MissingDrill),
                  "a turning cutter cannot stand in for the sleeve's required drill");

            invalid = raw;
            invalid.model.tools.back().internal = true;
            const auto wrongDrillKind = c::generateProfile(invalid, heading);
            check(blocked(wrongDrillKind) && hasReason(wrongDrillKind, Reason::DrillToolType),
                  "an invalid typed drill combination cannot reach the NC release stage");
        }
        else
        {
            invalid = raw;
            invalid.blank.stockBore = .5;
            const auto hollowStock = c::generateProfile(invalid, heading);
            check(blocked(hollowStock) && hasReason(hollowStock, Reason::SolidPartWithBoredStock),
                  "solid shaft rejects already drilled stock without substituting an automatic bore");
        }
    }
}
