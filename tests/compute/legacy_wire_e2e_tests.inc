// Included by compute_tests.cpp after the planner, post, verifier, SHA and wire
// headers. Frozen default fixture only; no OS/Qt/API/simulator/machine dependency.
void legacyWireEndToEnd()
{
    // Values pinned from src/resources/schema.json's default fixed sleeve.
    const c::SleeveStockInput stockInput{
        .length = {116., -1., 0.}, .boreDiameter = {47.3, 0., 1.},
        .counterboreDiameter = {75., 0., .74}, .flangeDiameter = {120., -.87, 0.},
        .counterboreDepth = {28., -.18, .18}, .bodyDiameter = {100., -.3, .3},
        .flangeWidth = {12., -.2, .2}, .cutoffWidth = 3., .trimAllowance = 2.,
        .frontFacingAllowance = 2., .chuckClearance = 10., .gripLength = 25.,
        .stockDiameter = 124., .stockBore = 45., .clearanceX = 2.,
        .blankOverhang = 132.5, .blankLength = 157.5, .autoBlankOverhang = true, .autoBlankLength = true};
    const auto stock = c::calculateSleeveStock(stockInput);
    const auto front = c::firstSleeveFixture({stockInput.stockDiameter, stock.stockLength,
                                              stock.gripLength, stock.jawsFrontZ});
    const auto rear = c::secondSleeveFixture({stockInput.trimAllowance, stock.targetLength,
                                             stock.secondClampEnd, stock.targetBodyDiameter});
    const auto setup = [](const char* id, const c::SetupFixture& f)
    {
        return c::NcSetup{id, f.flipped, f.stockFrontZ, f.jawsFrontZ, f.gripLength, f.gripDiameter, f.rearZ};
    };
    const c::LegacySleeveInput input{
        .stock = stock, .first = setup("010", front), .second = setup("020", rear),
        .outer = {1, 1}, .boring = {2, 1}, .body = {3, 1},
        .stockDiameter = stockInput.stockDiameter, .stockBore = stockInput.stockBore,
        .trimAllowance = stockInput.trimAllowance, .clearanceX = stockInput.clearanceX, .clearanceZ = 3.,
        .finishAllowance = .2, .feedRough = .2, .feedFinish = .1, .cuttingSpeed = 80., .rpmMax = 1200.,
        .depthOutside = 2., .depthInside = 1., .simulationBlank = false,
        .boringNote = {"a32t", "A32T-SCLCR 12", 32., 40., 125., 128.}};
    const std::array<c::NcPlan, 2> plans{c::planFirstSleeveSetup(input).nc, c::planSecondSleeveSetup(input).nc};
    const c::NcDisplayTargets targets{0., stock.targetFlangeDiameter, stock.targetBoreDiameter,
                                     stock.targetCounterboreDiameter, stock.targetLength, stock.targetCounterboreDepth};

    // Legacy headings are literal bytes from the original stage2b word-axioma and
    // word-default exports, checked against baseline-proof/nc-golden.txt full hashes.
    // No recreation of Qt's JSON/project-ID normalization in this proof.
    struct WireFixture
    {
        c::Controller controller;
        std::string_view heading, revision;
        std::array<std::string_view, 2> fullHash, bodyHash;
        std::array<int, 2> firstPhysical, lastPhysical, firstN, lastN;
    };
    constexpr WireFixture wire[] = {
        {c::Controller::AxiomaControl, "PARAMFORGE 4.0.0 - V-4F8127B65B6CF9DD", "3B45E4B2BC39261C",
         {"5B3A5E85F4E30DAA66D2157A4A9B5B890ECFB8D5A268043262EF78E4368FB07D",
          "7DE37F2EED160063B651632A8CA93523C6272B1BBAA15DFC8F8FF78BAB470218"},
         {"B5E88C379159977B939E2BA52D0BEFE09AE6E4D5D4182649A9698546CEF17222",
          "8AB9B3EF608995B05B3D460BB225755368B68FCB26D500DCAA4FB265CA86D3F5"},
         {19, 20}, {209, 32}, {120, 120}, {1950, 230}},
        {c::Controller::Sinumerik840Dsl, "PARAMFORGE 4.0.0 - V-7C110F4E930564EA", "FB701EC505DB3EB8",
         {"E487585D7C05229858A0A94A1FC0CD5CB17A632E00C7DC6817F58EF23B5C8FE4",
          "694CCAAC5100E14F4BFC5C1971A256265D1F234CA03BA6A794349B320D5E14D7"},
         {"B04E0DF4AC7FC1F41AF54783E10178A02AF019B8DA67D66427A512A95A06E87D",
          "44A3A3AB4013A88A8D5C959EB6C0700815571E8F9A53169CDDCF993180AB4538"},
         {17, 18}, {204, 30}, {110, 110}, {1910, 220}}};
    constexpr std::array<std::string_view, 2> semanticHash{
        "C8358841117CD172EA22F3BDE72363AA97C1EF0D32ED08127D092DFE07A87A6C",
        "3A0BBE817659A81F896A4808F589A4458D119D7B42A577B5599A3EE976DE376D"};
    constexpr auto expectedMoves = std::array<std::size_t, 2>{149, 10};
    constexpr auto expectedMinutes = std::array<double, 2>{34.657108433580, 1.777559055118};
    constexpr std::array<c::NcToolSetting, 3> tools{{{1, 1}, {3, 1}, {2, 1}}};
    constexpr std::array<int, 4> frontOrder{1, 3, 1, 2};
    constexpr std::array<int, 1> rearOrder{1};
    const auto hex = [](std::string_view bytes) { return c::sha256Hex(c::sha256(bytes)); };

    for (const auto& row : wire)
    {
        const auto posted = c::postprocess(row.controller, row.heading, plans, targets);
        check(posted.revision == row.revision && posted.programs.size() == plans.size(),
              "headless sleeve: original shared revision and both setups");
        if (posted.programs.size() != plans.size())
            continue;
        const bool siemens = row.controller == c::Controller::Sinumerik840Dsl;
        for (std::size_t i = 0; i < plans.size(); ++i)
        {
            const auto& program = posted.programs[i];
            const auto& plan = plans[i];
            const auto label = std::string(row.heading) + " - NC REV " + std::string(row.revision);
            const auto header = siemens ? "; " + label + "\r\n"
                                 : "% PF_" + std::string(row.revision) + "_" + plan.setup.id + "\r\n(" + label + ")\r\n";
            const std::string_view text = program.text;
            check(hex(text) == row.fullHash[i], "headless sleeve: full wire bytes match the frozen Qt program");
            check(text.starts_with(header) && hex(text.substr(header.size())) == row.bodyHash[i],
                  "headless sleeve: exact old heading and independently extracted body digest");

            // Promote ASCII bytes to UTF-16 for the public verifier. No normalization, no
            // emitter move metadata passed to the verifier, no trust in returned N labels.
            const bool ascii = std::ranges::all_of(text, [](char value) { return static_cast<unsigned char>(value) <= 127; });
            check(ascii, "headless sleeve: generated program body is ASCII");
            if (!ascii)
                continue;
            const std::u16string wireText(text.begin(), text.end());
            c::NcVerifyContext context;
            context.controller = row.controller;
            context.setup = plan.setup;
            context.maxX = i == 0 ? stockInput.stockDiameter + 2 * input.clearanceX
                                  : stock.targetBodyDiameter + 2 * input.clearanceX;
            context.minZ = i == 0 ? -stock.cutLength : 0.;
            context.maxZ = input.clearanceZ + plan.setup.stockFrontZ;
            context.rpmMax = input.rpmMax;
            context.configuredTools = i == 0 ? std::span<const c::NcToolSetting>(tools)
                                             : std::span<const c::NcToolSetting>(tools).first(1);
            context.expectedCuttingTools = i == 0 ? std::span<const int>(frontOrder) : std::span<const int>(rearOrder);
            context.expectedInstructions = plan.instructions;
            const auto verified = c::verifyNc(wireText, context);
            check(verified.ok && verified.errors.empty(), "headless sleeve: independent verification accepts original");
            check(verified.moves.size() == expectedMoves[i], "headless sleeve: exact 149/10 parsed moves");
            checkNear(verified.cutMinutes, expectedMinutes[i], "headless sleeve: frozen cutting time in minutes");
            if (!verified.moves.empty())
            {
                const auto& first = verified.moves.front();
                const auto& last = verified.moves.back();
                check(first.physicalLine == row.firstPhysical[i] && last.physicalLine == row.lastPhysical[i] &&
                      first.line == row.firstN[i] && last.line == row.lastN[i],
                      "headless sleeve: independently found physical/logical first and last motion lines");
            }
            std::string semantic;
            bool metadataAvailable = true;
            for (const auto& move : verified.moves)
            {
                const bool linear = move.mode == c::MotionMode::Linear;
                semantic += std::string(linear ? "G1 " : "G0 ") + std::to_string(move.tool) + ' ' +
                            c::fixedNumber(move.x, 3) + ' ' + c::fixedNumber(move.z, 3);
                if (linear)
                {
                    if (!move.feed || !move.rpm)
                    {
                        metadataAvailable = false;
                        break;
                    }
                    semantic += ' ' + c::fixedNumber(*move.feed, 4) + ' ' + c::fixedNumber(*move.rpm, 0);
                }
                semantic += '\n';
            }
            check(metadataAvailable && hex(semantic) == semanticHash[i],
                  "headless sleeve: independently parsed mode/tool/X/Z/F/S match frozen semantic digest");

            auto altered = wireText;
            const auto firstCut = altered.find(u" G1 X");
            const auto feed = firstCut == std::u16string::npos ? firstCut : altered.find(u" F0.2\r\n", firstCut);
            const bool changed = feed != std::u16string::npos;
            check(changed, "headless sleeve: first cutting feed found in original text");
            if (changed)
            {
                altered.replace(feed, 5, u" F0.21");
                const auto rejected = c::verifyNc(altered, context);
                check(!rejected.ok && std::ranges::any_of(rejected.errors, [](const auto& e)
                      { return e.find("отличается от расчёта") != std::string::npos; }),
                      "headless sleeve: plausible altered feed fails independent plan parity");
            }
        }
    }
}
