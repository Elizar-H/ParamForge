// Complete offline-program byte oracles, independent of post/verify helpers.
// Hashes calculated from literal program blocks/CRLF and exact fixture DTO by
// Python hashlib. These synthetic coordinates are not a qualified machine job.
void qualifiedArcPost()
{
    namespace q = pf::compute::qualified_job;
    using K = q::MotionKind;
    using P = q::Passage;
    constexpr auto axioma = c::XzArcContract::Axioma67014RelativeIK;
    constexpr auto siemens = c::XzArcContract::Siemens840Dsl491RelativeIK;
    const auto pt = [](int z, int r) { return c::XzTickPoint{z * 20'000LL, r * 20'000LL}; };
    const auto fixture = [&](c::XzArcContract controller)
    {
        const auto firstPark = pt(4, 40), secondPark = pt(3, 37);
        q::Plan plan;
        plan.controller = controller;
        plan.sourceSha256 = std::string(64, '1');
        plan.evidenceSha256 = std::string(64, 'a');
        plan.qualificationId = "offline-wire-oracle-v1";
        plan.setups[0] = {"010", "010.01", firstPark, {-900'000, 80'000, 0, 800'000}, 2, 1, 1000, 1200, {
            {K::Rapid, P::Park, firstPark, firstPark},
            {K::Rapid, P::Air, firstPark, pt(-32, 40)},
            {K::Rapid, P::Air, pt(-32, 40), pt(-32, 20)},
            {K::Line, P::Cut, pt(-32, 20), pt(-32, 18), {}, 2000},
            {K::Line, P::Cut, pt(-32, 18), pt(-33, 18), {}, 2000},
            {K::CircularCw, P::Cut, pt(-33, 18), pt(-34, 19), pt(-33, 19), 2000},
            {K::Line, P::Cut, pt(-34, 19), pt(-34, 22), {}, 2000},
            {K::Rapid, P::Air, pt(-34, 22), pt(-34, 40)},
            {K::Rapid, P::Park, pt(-34, 40), firstPark},
        }};
        plan.setups[1] = {"020", "020.01", secondPark, {-100'000, 60'000, 0, 740'000}, 3, 2, 800, 1000, {
            {K::Rapid, P::Park, secondPark, secondPark},
            {K::Rapid, P::Air, secondPark, pt(0, 37)},
            {K::Line, P::Cut, pt(0, 37), pt(0, 0), {}, 1250},
            {K::Line, P::Air, pt(0, 0), pt(3, 0), {}, 1250},
            {K::Rapid, P::Park, pt(3, 0), secondPark},
        }};
        return plan;
    };
    struct Oracle
    {
        c::XzArcContract contract;
        std::string_view revision, firstSha, secondSha;
        std::string_view linearOracle, arcOracle, secondParkAndEnd;
    };
    constexpr Oracle golden[] = {
        {axioma, "DE1FFCDB9A0847FC",
         "FE6406E1AD2FD588F18375C8CBA9363CB925C774A4AA7BABA7D0F93E2A29DF3F",
         "53C70C76CE1E8128A5F539D19964738CD878CB0A10161DF07FAB8EF9B0C56DD5",
         "N160 G1 X36 Z-33 F0.2\r\n", "N170 G191 G02 X38 Z-34 I1 K0 F0.2\r\n",
         "N160 G0 X74 Z3\r\nN170 G94\r\nN180 M9\r\nN190 M5\r\nN200 M30\r\n"},
        {siemens, "087F8B56C6A61C92",
         "3B3B8A6D08845F3FDFDA8FF4BAAC6320BF34F2475291102C1563128BF475C940",
         "4D07A562E3861698EAE8FDDC4A2655A6CB64F3BDF516BEAF1F23467C7CCD362B",
         "N150 G1 X36 Z-33 F0.2\r\n", "N160 G2 X38 Z-34 I1 K0 F0.2\r\n",
         "N150 G0 X74 Z3\r\nN160 G94\r\nN170 M9\r\nN180 M5\r\nN190 M30\r\n"},
    };
    for (const auto& reference : golden)
    {
        const auto plan = fixture(reference.contract);
        const auto output = q::post(plan);
        const auto digest = [](std::string_view body) { return c::sha256Hex(c::sha256(body)); };
        check(output.revision == reference.revision && digest(output.text[0]) == reference.firstSha &&
              digest(output.text[1]) == reference.secondSha, "both complete controller program bytes and revision");
        check(output.text[0].find(std::string(reference.linearOracle) + std::string(reference.arcOracle)) !=
              std::string::npos, "raw line -> controller-specific exact radius arc, endpoint diameter and I");
        check(output.text[1].ends_with(reference.secondParkAndEnd) &&
              output.text[1].find(" I") == std::string::npos && output.text[1].find("WORKPIECE") == std::string::npos,
              "second setup returns to its own park then stops; no fake cylinder or arc");

        auto reflected = plan;
        auto& setup = reflected.setups[0];
        const auto mirror = [](c::XzTickPoint p) { return c::XzTickPoint{-1'360'000 - p.z, p.r}; };
        setup.park = mirror(setup.park);
        setup.travel.minZ = -1'440'000;
        setup.travel.maxZ = -460'000;
        for (auto& motion : setup.moves)
        {
            motion.from = mirror(motion.from);
            motion.to = mirror(motion.to);
            if (motion.kind == K::CircularCw)
            {
                motion.center = mirror(motion.center);
                motion.kind = K::CircularCcw;
            }
        }
        const auto mirrored = q::post(reflected);
        check(mirrored.revision != output.revision &&
              mirrored.text[0].find(reference.contract == axioma ? "G191 G03 X38 Z-34 I1 K0 F0.2"
                                                                : "G3 X38 Z-34 I1 K0 F0.2") != std::string::npos,
              "mirrored exact quarter chooses G03/G3 while same paired identity changes");
        check(mirrored.text[1] != output.text[1] &&
              mirrored.text[1].substr(mirrored.text[1].find("OFFLINE")) ==
                  output.text[1].substr(output.text[1].find("OFFLINE")),
              "unchanged second body still shares the revised pair header");

        auto evidence = plan;
        evidence.evidenceSha256.front() = 'b';
        const auto recommitted = q::post(evidence);
        check(recommitted.revision != output.revision, "identical wire geometry binds changed qualification evidence");
        const auto reject = [&](auto edit, std::string_view label)
        {
            auto bad = plan;
            edit(bad);
            auto retained = output;
            bool failed = false;
            try { retained = q::post(bad); }
            catch (const std::invalid_argument&) { failed = true; }
            check(failed && retained.revision == output.revision && retained.text == output.text, label);
        };
        reject([](auto& bad) { bad.sourceSha256[5] = 'Z'; }, "malformed source identity cannot generate bodies");
        reject([](auto& bad) { bad.controller = static_cast<c::XzArcContract>(-1); },
               "unknown dialect has no compatibility fallback");
        reject([](auto& bad) { std::swap(bad.setups[0], bad.setups[1]); }, "ordered distinct setups required");
        reject([](auto& bad) { bad.setups[1].transition = "020.01\nG3"; },
               "route text cannot insert wire records");
        reject([](auto& bad) { bad.setups[1].moves.pop_back(); },
               "missing second park cannot expose the first program or stale results");
        reject([](auto& bad) { bad.setups[1].moves[1].from.r -= 1; }, "first full wire position not borrowed from prior job");
        reject([](auto& bad) { bad.setups[1].moves[0].feedQTicks = 1; }, "park G0 cannot carry working feed");
        reject([](auto& bad) { bad.setups[1].moves[2].center.z = 2; }, "legacy G1 rejects stale circular metadata");
        reject([](auto& bad) { bad.setups[1].moves[2].kind = K::CircularCw; }, "qualified 020 admits no arc");
        reject([](auto& bad) { bad.setups[1].rpm = 1001; }, "second spindle calibration independently bounded");
        reject([](auto& bad) { bad.setups[0].moves[1].to.r -= 2; }, "simultaneous two-axis rapid is not emitted");
        reject([](auto& bad) { bad.setups[0].moves[5].kind = K::CircularCcw; },
               "wrong directed major branch not normalized to quarter");
        reject([](auto& bad) { ++bad.setups[0].moves[5].to.z; }, "off-grid axial arc endpoint not snapped");
        reject([](auto& bad) { bad.setups[0].moves[5].center.r += 2; }, "radius data not silently adjusted");
    }
}