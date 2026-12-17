// Included after generation.h and the std-only frozen STEP fixture/oracle headers.
void profilePreparedEndToEnd()
{
    using Controller = c::Controller;
    using Mode = c::MotionMode;
    using Kind = c::NcInstructionKind;
    const std::array fixtures{pf::fixture::sleeve28(), pf::fixture::shaft148Left()};

    // Extracted independently from stage2f/plan-old/plan.json captured with the
    // frozen Qt path. These are not obtained by running the code under test.
    // Each row also fixes the precise line/index/type/tool/X/Z/feed/rpm sequence
    // and complete transition-ID->logical-line mapping.
    struct PostedOracle
    {
        int firstN, lastN, firstPhysical, lastPhysical;
        std::size_t strokes, blocks;
        std::uint64_t cutTimeBits;
        std::string_view blocksSha, parsedSha;
    };
    constexpr std::array<PostedOracle, 8> old{{
        {100,1140,16,129,13,70,0x403E7447EAFAA558ull,
         "7E3CB7CEC9AE0F1BB9B91E74B99D86B1037585750328B1F177D93AD461E7C8FC",
         "501AE6A8A5F2D4FB794AD0E96D09CF193AF83B77E8014766A1DD12D034CFD7CC"},
        {100,1320,18,144,18,106,0x4026815937B4CD20ull,
         "1EDC3DCC5B0F305CA459EE56CE126183A598240B3DEBED42B89E364219E2E6A8",
         "526FA2A65F70CA72F1A9B049483AD9E17ECF0C1525307D874E1ACEE3B8869162"},
        {90,1110,14,125,13,70,0x403E7447EAFAA558ull,
         "C1D0CAE8BC62B458D45537FC4B338FA09C2894FB99793196AD50D429B14542E3",
         "763A4F93A28AB09C28AF2C50AC91088D2D848D40D2606F9B6A97CC3933272D96"},
        {90,1300,16,141,18,106,0x4026815937B4CD20ull,
         "3209CC4DCFBF1D4272F81247D5D592828790088B64862263E14E544107D94A63",
         "A6DB9449F5DC5C8929D55E931606994D63A927D1BB4CDDF05E21A36D357A3C33"},
        {100,920,16,106,13,66,0x401CD753C596AA20ull,
         "FC0E3BFBC840723C413ACD1B85D3AB4C428DE2517C3F17E03DBC2C480D98341F",
         "23D2751F435E54DA8F89590C49F56E70B753110EDB2BFDF415BBD45C69DA1A78"},
        {100,1030,18,119,14,77,0x401747A118077F7Full,
         "FB7DE936A4B0DED8829492B3B198F6DE6F0B3F35F96D9CE5BBA1137BCE821109",
         "D2621E65ADF2CA36A8D018EFA3A3DA293A4D83F4B2891A0A35C5811BB81DC0B3"},
        {90,910,14,104,13,66,0x401CD753C596AA20ull,
         "471B02AA7A985697A0F91494363B4D2025EEC7654D66C2EDDCCE700BE2D0FC1B",
         "A8A28A5D56F1938CAE94168B27AD1F119019E5D5D117D5AD7BA699A0DB102187"},
        {90,1020,16,117,14,77,0x401747A118077F7Full,
         "4A10EB138734436355EDE80ED53143FCBB30E7EEBB7F9916F63C5BBA18CD2B97",
         "C897FB7891776C142C71FB11961163DC6CA60580E739E6FE8F50855386DC852E"}
    }};
    constexpr std::array<std::uint64_t, 2> totalCutTimeBits{0x4044DA7A436A85F4ull, 0x402A0F7A6ECF14D0ull};
    constexpr std::array<int, 3> sleeve010{1, 3, 2};
    constexpr std::array<int, 2> sleeve020{1, 2};
    constexpr std::array<int, 1> shaftCuts{1};
    const auto sha = [](std::string_view bytes) { return c::sha256Hex(c::sha256(bytes)); };
    const auto bits = [](double number)
    {
        constexpr std::string_view hex = "0123456789ABCDEF";
        auto word = std::bit_cast<std::uint64_t>(number);
        std::string result(16, '0');
        for (auto it = result.rbegin(); it != result.rend(); ++it, word >>= 4)
            *it = hex[static_cast<std::size_t>(word & 0xfU)];
        return result;
    };
    const auto parsedSha = [&](const std::vector<c::NcParsedMotion>& moves)
    {
        std::string wire;
        for (const auto& m : moves)
        {
            wire += m.mode == Mode::Linear ? "G1," : "G0,";
            wire += std::to_string(m.line) + "," + std::to_string(m.physicalLine) + "," + std::to_string(m.tool) + ",";
            wire += bits(m.x) + "," + bits(m.z) + "," + (m.feed ? bits(*m.feed) : "-") + "," +
                    (m.rpm ? bits(*m.rpm) : "-") + "\n";
        }
        return sha(wire);
    };
    const auto hasError = [](const c::PreparedGeneration& volume, std::string_view wanted)
    {
        return std::ranges::any_of(volume.errors, [&](const auto& message) { return message.find(wanted) != std::string::npos; });
    };

    check(fixtures[0].sourceByteCount == 16929 && !fixtures[0].input.model.geometry.firstEndLeft &&
          fixtures[0].input.stock.drillDepth > fixtures[0].input.stock.cutLength,
          "prepared path covers the old hollow STEP bushing and a drill point past the parting face");
    check(fixtures[1].sourceByteCount == 21994 && fixtures[1].input.model.geometry.firstEndLeft &&
          fixtures[1].input.model.geometry.inner.empty(),
          "prepared path separately covers the old solid stepped shaft from its opposite face");

    for (std::size_t which = 0; which < fixtures.size(); ++which)
    {
        const auto& fixture = fixtures[which];
        const auto& input = fixture.input;
        std::vector<c::NcToolSetting> configured;
        for (const auto& tool : input.model.tools)
            configured.push_back({static_cast<double>(tool.number), static_cast<double>(tool.corrector)});
        for (std::size_t controller = 0; controller < fixture.expected.size(); ++controller)
        {
            const auto& rows = fixture.expected[controller];
            check(rows.controller == (controller == 0 ? Controller::AxiomaControl : Controller::Sinumerik840Dsl),
                  "data rows exercise the two real dialects rather than duplicate one setting");
            const c::PreparedGenerationInput request{rows.controller, std::string(rows.heading), input};
            const auto generated = c::generatePrepared(request);
            check(generated.ok() && generated.errors.empty(), "genuine prepared STEP data verifies through the standard pipeline");
            if (!generated.release)
                continue;
            const auto& release = *generated.release;
            check(release.revision == rows.revision && release.operations.size() == rows.setups.size(),
                  "same published revision and both operation IDs");
            check(std::bit_cast<std::uint64_t>(release.cutMinutes) == totalCutTimeBits[which],
                  "total independently decoded cut time is bit exact");
            for (std::size_t setup = 0; setup < std::min(release.operations.size(), rows.setups.size()); ++setup)
            {
                const auto& expected = rows.setups[setup];
                const auto& oracle = old[which * 4 + controller * 2 + setup];
                const auto& current = release.operations[setup];
                const auto& plan = current.planned;
                const auto& posted = current.posted;
                check(plan.nc.setup.id == expected.setupId && posted.setupId == expected.setupId &&
                      plan.nc.setup.flipped == (setup == 1), "operation identity follows the selected face");
                check(plan.nc.instructions.size() == expected.instructionCount &&
                      plan.transitions.size() == expected.transitionCount && posted.moves.size() == expected.moveCount,
                      "instruction/transition/posted motion counts match the earlier Qt plan");
                check(pf::fixture::profilePreWireSha256(plan) == expected.preWireSha256,
                      "full old plan fingerprint including stock/setup, operations, cut metadata, strokes and motion");
                check(sha(posted.text) == expected.ncSha256, "full NC is byte-identical, including exact heading/line endings");

                std::size_t strokes = 0, boundBlocks = 0;
                std::string mapping;
                check(posted.transitionBlocks.size() == plan.transitions.size() &&
                      plan.nc.transitionIds.size() == plan.transitions.size(), "every transition retains its N block list");
                for (std::size_t i = 0; i < std::min(posted.transitionBlocks.size(), plan.transitions.size()); ++i)
                {
                    const auto& transition = plan.transitions[i];
                    const auto& numbers = posted.transitionBlocks[i];
                    std::vector<int> decodedIndex;
                    for (const auto& move : posted.moves)
                        if (move.motion.transition == transition.id)
                            decodedIndex.push_back(move.line);
                    check(numbers == decodedIndex && i < plan.nc.transitionIds.size() &&
                          plan.nc.transitionIds[i] == transition.id, "every indexed N belongs to the correct stable transition");
                    std::size_t cutStrokes = 0;
                    for (const auto& stroke : transition.strokes)
                        cutStrokes += static_cast<std::size_t>(stroke.moveCount);
                    check(cutStrokes == numbers.size(), "stroke counts cover all mapped NC movements");
                    strokes += transition.strokes.size();
                    boundBlocks += numbers.size();
                    mapping += transition.id + ":";
                    for (std::size_t j = 0; j < numbers.size(); ++j)
                    {
                        if (j != 0)
                            mapping += ',';
                        mapping += std::to_string(numbers[j]);
                    }
                    mapping += '\n';
                }
                check(strokes == oracle.strokes && boundBlocks == oracle.blocks && sha(mapping) == oracle.blocksSha,
                      "all original strokes and N block assignments retained");

                if (!std::ranges::all_of(posted.text, [](char b){return static_cast<unsigned char>(b) <= 127;}))
                {
                    check(false, "posted fixture is ASCII, no normalization allowed");
                    continue;
                }
                // Independent public entry point: build the context from captured
                // input and approved typed plan, not the emitter's posted move list.
                c::NcVerifyContext context;
                context.controller = rows.controller;
                context.setup = plan.nc.setup;
                context.profiled = true;
                if (input.simulationBlank)
                    context.blank = c::NcBlank{context.setup.stockFrontZ, -input.stock.stockLength, input.stock.jawsFrontZ,
                                              input.stockDiameter, input.stockBore};
                if (setup == 0 && input.stock.drillDepth > 0)
                    if (const auto* drill = input.model.tool(input.model.drilling.tool))
                        context.drill = c::NcDrillLimit{drill->number, input.stock.drillDepth};
                context.maxX = input.stockDiameter + 2 * input.clearanceX;
                context.minZ = setup == 0 ? -input.stock.cutLength : context.setup.jawsFrontZ + 2.;
                context.maxZ = input.clearanceZ + context.setup.stockFrontZ;
                context.rpmMax = input.rpmMax;
                context.configuredTools = configured;
                context.expectedCuttingTools = which == 1 ? std::span<const int>(shaftCuts) :
                    setup == 0 ? std::span<const int>(sleeve010) : std::span<const int>(sleeve020);
                context.expectedInstructions = plan.nc.instructions;
                const std::u16string wire(posted.text.begin(), posted.text.end());
                const auto verification = c::verifyNc(wire, context);
                check(verification.ok && verification.errors.empty() && current.verification.ok &&
                      current.verification.errors.empty() && verification.moves.size() == expected.moveCount &&
                      current.verification.moves.size() == expected.moveCount,
                      "both independent verifier entry points reconstruct accepted motions");
                check(std::bit_cast<std::uint64_t>(verification.cutMinutes) == oracle.cutTimeBits &&
                      std::bit_cast<std::uint64_t>(current.verification.cutMinutes) == oracle.cutTimeBits &&
                      parsedSha(verification.moves) == oracle.parsedSha && parsedSha(current.verification.moves) == oracle.parsedSha,
                      "all parsed moves, line IDs, tools, feed/rpm and cut time equal the original exact snapshot");
                if (!verification.moves.empty())
                    check(verification.moves.front().line == oracle.firstN && verification.moves.back().line == oracle.lastN &&
                          verification.moves.front().physicalLine == oracle.firstPhysical &&
                          verification.moves.back().physicalLine == oracle.lastPhysical,
                          "logical N and physical screen positions are both retained");

                if (which == 0 && controller == 0 && setup == 0)
                {
                    auto tampered = wire;
                    const auto cut = tampered.find(u" G1 X");
                    const auto end = cut == std::u16string::npos ? cut : tampered.find(u"\r\n", cut);
                    const auto feed = cut == std::u16string::npos ? cut : tampered.find(u" F", cut);
                    check(feed != std::u16string::npos && end != std::u16string::npos && feed < end,
                          "an actual G1 line has a modifiable explicit feed");
                    if (feed != std::u16string::npos && end != std::u16string::npos && feed < end)
                    {
                        tampered.replace(feed, end - feed, u" F0.031");
                        const auto rejected = c::verifyNc(tampered, context);
                        check(!rejected.ok && std::ranges::any_of(rejected.errors, [](const auto& e)
                                  { return e.find("отличается от расчёта") != std::string::npos; }),
                              "native verifier rejects a plausible modified feed against unchanged approved instructions");
                    }
                }
            }
        }
    }

    const auto& fixture = fixtures.front();
    const auto& input = fixture.input;
    const c::PreparedGenerationInput request{fixture.expected[0].controller,
                                             std::string(fixture.expected[0].heading), input};
    const auto approved = c::planProfile(input);
    check(approved.size() == 2 && !approved.front().transitions.empty(), "prepared failure witnesses have two genuine setups");
    if (approved.size() != 2 || approved.front().transitions.empty())
        return;
    auto bad = approved;
    bad[1].nc.setup.id = bad[0].nc.setup.id;
    const auto duplicate = c::completePrepared(request, bad);
    check(!duplicate.ok() && !duplicate.release && hasError(duplicate, "повторяющимся номером"),
          "duplicate setup cannot return a partial verified release");

    const auto incomplete = c::completePrepared(request, {approved.front()});
    check(!incomplete.ok() && !incomplete.release && !incomplete.errors.empty(),
          "a previously validated first setup cannot be released without its second setup");
    bad = approved;
    std::swap(bad[0], bad[1]);
    const auto wrongOrder = c::completePrepared(request, bad);
    check(!wrongOrder.ok() && !wrongOrder.release && !wrongOrder.errors.empty(),
          "retained setup order must still agree with the requested working face and route");
    bad = approved;
    bad[1].nc.setup.id = "999";
    const auto foreignSetup = c::completePrepared(request, bad);
    check(!foreignSetup.ok() && !foreignSetup.release && !foreignSetup.errors.empty(),
          "different yet syntactically safe setup ID cannot be substituted");
    bad = approved;
    bad[1].nc.setup.flipped = false;
    const auto wrongFace = c::completePrepared(request, bad);
    check(!wrongFace.ok() && !wrongFace.release && !wrongFace.errors.empty(),
          "second setup must be from the correct opposite face");

    bad = approved;
    bad[0].transitions[0].cutMinutes += .25;
    const auto stale = c::completePrepared(request, bad);
    check(!stale.ok() && !stale.release && hasError(stale, "Время G1 плана и УП различается."),
          "stale transition/cut-minute metadata is not accepted simply because the wire text is good");

    bad = approved;
    const auto first = std::ranges::find_if(bad.front().nc.instructions,
                                          [](const auto& item) { return item.kind == Kind::Motion; });
    check(first != bad.front().nc.instructions.end(), "failure witness contains a resolved first move");
    if (first != bad.front().nc.instructions.end())
    {
        first->motion.x = input.stockDiameter + 2 * input.clearanceX + 1.;
        const auto outside = c::completePrepared(request, std::move(bad));
        check(!outside.ok() && !outside.release && hasError(outside, "Координаты выходят за границы установа."),
              "a matching posted plan still cannot override the independent setup envelope");
    }
}
