// Manually constructed controller programs and radial points. Wire proof only:
// fixture coordinates do not claim installed tooling or a swept-stock proof.
void arcProductionNc()
{
    namespace q = pf::compute::qualified_job;
    using K = q::MotionKind;
    using P = q::Passage;
    using C = c::XzArcContract;
    constexpr auto ax = C::Axioma67014RelativeIK;
    constexpr auto si = C::Siemens840Dsl491RelativeIK;
    const auto pt = [](int z, int r) { return c::XzTickPoint{z * 20'000LL, r * 20'000LL}; };
    const auto park = pt(4,40), outer = pt(-31,40), lead = pt(-31,18), start = pt(-33,18);
    const auto end = pt(-34,19), center = pt(-33,19), face = pt(-34,22), out = pt(-34,40);
    const auto parkRear = pt(3,37), rawRear = pt(0,37), axis = pt(0,0), exitRear = pt(3,0);
    const q::Setup front{"010", "010.01", park, {-900'000,80'000,0,800'000}, 2,1,1000,1200, {
        {K::Rapid,P::Park,park,park}, {K::Rapid,P::Air,park,outer}, {K::Rapid,P::Air,outer,lead},
        {K::Line,P::Air,lead,start,{},2000}, {K::CircularCw,P::Cut,start,end,center,2000},
        {K::Line,P::Cut,end,face,{},2000}, {K::Rapid,P::Air,face,out}, {K::Rapid,P::Park,out,park}
    }};
    const q::Setup rear{"020", "020.01", parkRear, {-100'000,60'000,0,740'000}, 3,2,800,1000, {
        {K::Rapid,P::Park,parkRear,parkRear}, {K::Rapid,P::Air,parkRear,rawRear},
        {K::Line,P::Cut,rawRear,axis,{},1250}, {K::Line,P::Air,axis,exitRear,{},1250},
        {K::Rapid,P::Park,exitRear,parkRear}
    }};
    constexpr std::string_view axFront =
        "(NOT VERIFIED ON A MACHINE)\r\n(TR 010.01)\r\n"
        "N10 G21 G18 G90 G97 G40 G49 G80 G54\r\n"
        "N20 G10 X1\r\nN30 G94\r\nN40 M9\r\nN50 M5\r\nN60 T2 D1 M66\r\nN70 G43\r\n"
        "N80 G0 Z4\r\nN90 G0 X80 Z4\r\nN100 S1000 M3\r\nN110 G95\r\nN120 M8\r\n"
        "N130 G0 X80 Z-31\r\nN140 G0 X36 Z-31\r\nN150 G1 X36 Z-33 F0.2\r\n"
        "N160 G191 G02 X38 Z-34 I1 K0 F0.2\r\nN170 G1 X44 Z-34 F0.2\r\nN180 G0 X80 Z-34\r\nN190 G0 X80 Z4\r\n"
        "N200 G94\r\nN210 M9\r\nN220 M5\r\nN230 M30\r\n";
    constexpr std::string_view axRear =
        "(NOT VERIFIED ON A MACHINE)\r\n(TR 020.01)\r\n"
        "N10 G21 G18 G90 G97 G40 G49 G80 G54\r\n"
        "N20 G10 X1\r\nN30 G94\r\nN40 M9\r\nN50 M5\r\nN60 T3 D2 M66\r\nN70 G43\r\n"
        "N80 G0 Z3\r\nN90 G0 X74 Z3\r\nN100 S800 M3\r\nN110 G95\r\nN120 M8\r\n"
        "N130 G0 X74 Z0\r\nN140 G1 X0 Z0 F0.125\r\nN150 G1 X0 Z3 F0.125\r\nN160 G0 X74 Z3\r\n"
        "N170 G94\r\nN180 M9\r\nN190 M5\r\nN200 M30\r\n";
    constexpr std::string_view siFront =
        "; NOT VERIFIED ON A MACHINE\r\n; TR 010.01\r\n"
        "N10 G710 G18 G90 G97 G40 G54\r\n"
        "N20 DIAMON\r\nN30 G94\r\nN40 M9\r\nN50 M5\r\nN60 T2 D1\r\n"
        "N70 G0 Z4\r\nN80 G0 X80 Z4\r\nN90 S1000 M3\r\nN100 G95\r\nN110 M8\r\n"
        "N120 G0 X80 Z-31\r\nN130 G0 X36 Z-31\r\nN140 G1 X36 Z-33 F0.2\r\n"
        "N150 G2 X38 Z-34 I1 K0 F0.2\r\nN160 G1 X44 Z-34 F0.2\r\nN170 G0 X80 Z-34\r\nN180 G0 X80 Z4\r\n"
        "N190 G94\r\nN200 M9\r\nN210 M5\r\nN220 M30\r\n";
    constexpr std::string_view siRear =
        "; NOT VERIFIED ON A MACHINE\r\n; TR 020.01\r\n"
        "N10 G710 G18 G90 G97 G40 G54\r\n"
        "N20 DIAMON\r\nN30 G94\r\nN40 M9\r\nN50 M5\r\nN60 T3 D2\r\n"
        "N70 G0 Z3\r\nN80 G0 X74 Z3\r\nN90 S800 M3\r\nN100 G95\r\nN110 M8\r\n"
        "N120 G0 X74 Z0\r\nN130 G1 X0 Z0 F0.125\r\nN140 G1 X0 Z3 F0.125\r\nN150 G0 X74 Z3\r\n"
        "N160 G94\r\nN170 M9\r\nN180 M5\r\nN190 M30\r\n";
    constexpr std::string_view axReverse =
        "(NOT VERIFIED ON A MACHINE)\r\n(TR 010.01)\r\n"
        "N10 G21 G18 G90 G97 G40 G49 G80 G54\r\n"
        "N20 G10 X1\r\nN30 G94\r\nN40 M9\r\nN50 M5\r\nN60 T2 D1 M66\r\nN70 G43\r\n"
        "N80 G0 Z4\r\nN90 G0 X80 Z4\r\nN100 S1000 M3\r\nN110 G95\r\nN120 M8\r\n"
        "N130 G0 X80 Z-34\r\nN140 G0 X44 Z-34\r\nN150 G1 X38 Z-34 F0.2\r\n"
        "N160 G191 G03 X36 Z-33 I0 K1 F0.2\r\nN170 G1 X36 Z-31 F0.2\r\nN180 G0 X80 Z-31\r\nN190 G0 X80 Z4\r\n"
        "N200 G94\r\nN210 M9\r\nN220 M5\r\nN230 M30\r\n";
    constexpr std::string_view siReverse =
        "; NOT VERIFIED ON A MACHINE\r\n; TR 010.01\r\n"
        "N10 G710 G18 G90 G97 G40 G54\r\n"
        "N20 DIAMON\r\nN30 G94\r\nN40 M9\r\nN50 M5\r\nN60 T2 D1\r\n"
        "N70 G0 Z4\r\nN80 G0 X80 Z4\r\nN90 S1000 M3\r\nN100 G95\r\nN110 M8\r\n"
        "N120 G0 X80 Z-34\r\nN130 G0 X44 Z-34\r\nN140 G1 X38 Z-34 F0.2\r\n"
        "N150 G3 X36 Z-33 I0 K1 F0.2\r\nN160 G1 X36 Z-31 F0.2\r\nN170 G0 X80 Z-31\r\nN180 G0 X80 Z4\r\n"
        "N190 G94\r\nN200 M9\r\nN210 M5\r\nN220 M30\r\n";
    const auto bundle = [&](const q::Plan& plan, std::array<std::string_view, 2> body)
    {
        const auto revision = q::projectRevisionFor(plan, body);
        const bool axioma = plan.controller == ax;
        q::Programs output{revision, {}};
        for (std::size_t n = 0; n < output.text.size(); ++n)
        {
            const auto& id = plan.setups[n].id;
            const auto label = "PF ARC V1 - NC REV " + revision + " - SETUP " + id;
            output.text[n] = axioma ? "% PF_" + revision + "_" + id + "\r\n(" + label + ")\r\n"
                                    : "; " + label + "\r\n";
            output.text[n] += body[n];
        }
        return output;
    };
    const auto edit = [](std::string_view source, std::string_view old, std::string_view value)
    {
        auto text = std::string(source);
        const auto at = text.find(old);
        if (at == std::string::npos)
            throw std::runtime_error("invalid project arc wire test mutation");
        text.replace(at, old.size(), value);
        return text;
    };
    const auto rejected = [](const q::Verification& result, std::string_view reason)
    {
        check(!result && result.moves[0].empty() && result.moves[1].empty() &&
              result.frames[0].empty() && result.frames[1].empty() &&
              result.cuttingMinutes == std::array<double, 2>{} &&
              result.diagnostic.find(reason) != std::string::npos, reason);
    };
    const auto rejectPost = [](const q::Plan& plan, std::string_view reason)
    {
        bool rejected = false;
        try { (void)q::postProject(plan); }
        catch (const std::invalid_argument& error) { rejected = std::string_view(error.what()).find(reason) != std::string_view::npos; }
        check(rejected, reason);
    };

    for (const C controller : {ax, si})
    {
        const bool axioma = controller == ax;
        const auto raw = axioma ? std::array{axFront, axRear} : std::array{siFront, siRear};
        const q::Plan plan{controller, std::string(64, 'a'), std::string(64, 'b'), "part-aaaaaaaaaaaaaaaa", {front,rear}};
        const auto expected = bundle(plan, raw);
        // Independently framed and hashed with Python hashlib, not the C++ post or verifier.
        check(expected.revision == (axioma ? "ED3AFFD8F88956D1" : "801307F8B9590F7E"),
              "both project bodies and metadata are bound under the project digest domain");
        const auto programs = q::postProject(plan);
        check(programs.revision == expected.revision && programs.text == expected.text,
              "exact AxiOMA/SINUMERIK text including diameter X, radial I, axial K, and project status");
        const auto replay = q::verifyProject(plan, expected);
        check(replay && replay.moves[0] == front.moves && replay.moves[1] == rear.moves &&
              replay.frames[0].size() == front.moves.size() && replay.frames[1].size() == rear.moves.size(),
              "decoded data and frame mappings cover the complete motion of both setups");
        if (replay.frames[0].size() == front.moves.size() && replay.frames[1].size() == rear.moves.size())
        {
            for (std::size_t setup = 0; setup < replay.frames.size(); ++setup)
            {
                for (std::size_t i = 0; i < replay.frames[setup].size(); ++i)
                {
                    // Four heading/comment lines on AxiOMA, three on Siemens.
                    // Spindle, feed-mode and coolant rows follow the first park.
                    const auto n = (axioma ? 90 : 80) + static_cast<int>(i == 0 ? 0 : (i + 3) * 10);
                    const auto& frame = replay.frames[setup][i];
                    check(frame.blockNumber == n && frame.physicalLine == n / 10 + (axioma ? 4 : 3),
                          "physical and numbered line mapping comes from each decoded block");
                    if (setup == 0 && i == 4)
                        checkNear(frame.signedSweepRadians, -std::acos(-1.) / 2., "mapped G2 frame carries the signed quarter");
                    else
                        check(frame.signedSweepRadians == 0., "linear frames carry no circular sweep");
                }
            }
        }
        checkNear(replay.cuttingMinutes[0], (std::acos(-1.) / 2. + 3.) / 200., "front actual arc length, not chord");
        checkNear(replay.cuttingMinutes[1], .37, "rear time computed from its own T/D/S/F and diameter");

        rejected(q::verifyProject(plan, q::post(plan)), axioma ? "wrong-program-name" : "wrong-setup-revision");
        rejected(q::verify(plan, programs), axioma ? "wrong-program-name" : "wrong-setup-revision");
        auto notBound = plan;
        notBound.qualificationId.back() = 'b';
        rejectPost(notBound, "missing-project-identity");
        rejected(q::verifyProject(notBound, expected), "invalid-controller-or-project-identity");
        notBound = plan;
        notBound.evidenceSha256.front() = 'c';
        rejected(q::verifyProject(notBound, expected), "revision-does-not-bind-both-bodies-and-plan");
        auto wrongOffset = plan;
        wrongOffset.setups[0].corrector = axioma ? 5 : 100;
        rejectPost(wrongOffset, "invalid-tool-or-spindle");
        const auto wrongToolBody = edit(raw[0], "T2 D1", axioma ? "T2 D5" : "T2 D100");
        rejected(q::verifyProject(wrongOffset, bundle(wrongOffset, {wrongToolBody,raw[1]})), "invalid-independent-setup");
        auto incomplete = programs;
        incomplete.text[1].clear();
        rejected(q::verifyProject(plan, incomplete), "setup 020 line 1: invalid-ASCII-or-CRLF");
        auto swapped = programs;
        std::swap(swapped.text[0], swapped.text[1]);
        rejected(q::verifyProject(plan, swapped), axioma ? "wrong-program-name" : "wrong-setup-revision");

        const auto badFront = [&](std::string_view a, std::string_view b, std::string_view issue)
        {
            const auto text = edit(raw[0], a, b);
            // Reframe the revised body; these must fail before comparing digests.
            rejected(q::verifyProject(plan, bundle(plan, {text, raw[1]})), issue);
        };
        badFront("G18","G17","wrong-preparation-unit-plane-datum");
        badFront("G54","G55","wrong-preparation-unit-plane-datum");
        badFront("G40","G41","wrong-preparation-unit-plane-datum");
        badFront("T2 D1","T2 D2","wrong-tool-corrector-or-toolchange");
        badFront("G95","G94","missing-feed-per-turn");
        badFront("I1 K0","I2 K0","circular-radius-mismatch");
        badFront(axioma ? "G191 G02 X38" : "G2 X38", axioma ? "G191 G03 X38" : "G3 X38",
                 "circular-toolpath-mismatch");
        badFront(axioma ? "G191 G02 X38" : "G2 X38", axioma ? "G02 X38" : "G191 G2 X38",
                 "wrong-circular-controller-form");
        const auto illegalRear = edit(raw[1], "G1 X0 Z0 F0.125", "G2 X0 Z0 I-37 K0 F0.125");
        rejected(q::verifyProject(plan, bundle(plan, {raw[0], illegalRear})), "setup 020");

        // Same physical nose orbit between reversed ends, not a reflected part
        // or a G2/G3 spelling change while the old start remains active.
        auto reversed = plan;
        reversed.evidenceSha256.assign(64, 'c');
        reversed.setups[0].moves = {
            {K::Rapid,P::Park,park,park}, {K::Rapid,P::Air,park,out}, {K::Rapid,P::Air,out,face},
            {K::Line,P::Cut,face,end,{},2000}, {K::CircularCcw,P::Cut,end,start,center,2000},
            {K::Line,P::Air,start,lead,{},2000}, {K::Rapid,P::Air,lead,outer}, {K::Rapid,P::Park,outer,park}
        };
        const auto reverseBody = axioma ? axReverse : siReverse;
        const auto reverseOracle = bundle(reversed, {reverseBody, raw[1]});
        check(reverseOracle.revision == (axioma ? "A87278B3BAF0745C" : "BFBE6E8B2525B9C1") &&
              reverseOracle.revision != expected.revision,
              "both directions have independent, distinct full paired revision oracles");
        const auto reversePost = q::postProject(reversed);
        check(reversePost.revision == reverseOracle.revision && reversePost.text == reverseOracle.text,
              "reversed lead, positive axial K, physical I0, and unchanged second body");
        const auto reverseReplay = q::verifyProject(reversed, reverseOracle);
        check(reverseReplay && reverseReplay.moves[0] == reversed.setups[0].moves && reverseReplay.moves[1] == rear.moves &&
              reverseReplay.frames[0].size() == reversed.setups[0].moves.size(),
              "independent replay recovers G3 and the distinct approach, cut, return and rear program");
        if (reverseReplay.frames[0].size() == reversed.setups[0].moves.size())
        {
            const auto& arc = reverseReplay.frames[0][4];
            check(arc.blockNumber == (axioma ? 160 : 150) && arc.physicalLine == (axioma ? 20 : 18),
                  "reversed circular block uses the original physical line and N");
            checkNear(arc.signedSweepRadians, std::acos(-1.) / 2., "G3 is the same quarter with positive sweep");
        }
        checkNear(reverseReplay.cuttingMinutes[0], replay.cuttingMinutes[0], "same verified cutting length and time");
        const auto otherSense = edit(reverseBody, axioma ? "G191 G03 X36" : "G3 X36",
                                                  axioma ? "G191 G02 X36" : "G2 X36");
        rejected(q::verifyProject(reversed, bundle(reversed, {otherSense,raw[1]})), "circular-toolpath-mismatch");
        rejected(q::verifyProject(plan, bundle(plan, {reverseBody,raw[1]})), "motion-does-not-match-independent-route");

        auto outside = plan;
        auto& bounded = outside.setups[0];
        // End points R26/R27 and center R30 fit, but the CW quarter reaches R25.
        bounded.travel.minR = pt(0,26).r;
        const auto p1 = pt(-29,40), p2 = pt(-29,28), a = pt(-29,26);
        const auto b = pt(-36,27), mid = pt(-32,30), p3 = pt(-36,31), p4 = pt(-36,40);
        bounded.moves = {
            {K::Rapid,P::Park,park,park}, {K::Rapid,P::Air,park,p1}, {K::Rapid,P::Air,p1,p2},
            {K::Line,P::Air,p2,a,{},2000}, {K::CircularCw,P::Cut,a,b,mid,2000},
            {K::Line,P::Cut,b,p3,{},2000}, {K::Rapid,P::Air,p3,p4}, {K::Rapid,P::Park,p4,park}
        };
        rejected(q::verifyProject(outside, q::postProject(outside)), "circular-sweep-outside-envelope");
    }
}
