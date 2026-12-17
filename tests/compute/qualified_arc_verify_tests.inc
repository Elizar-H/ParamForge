// Whole programs written by hand. This test never includes or calls the post.
void qualifiedArcVerify()
{
    namespace q = pf::compute::qualified_job;
    using K = q::MotionKind;
    using P = q::Passage;
    using C = c::XzArcContract;
    const auto pt = [](std::int64_t z, std::int64_t r) { return c::XzTickPoint{z * 20000, r * 20000}; };
    const c::XzTickPoint park1{60000,660000}, pre{-430000,660000}, lead{-430000,408000};
    const c::XzTickPoint s{-460000,408000}, e{-492000,440000}, center{-460000,440000};
    const c::XzTickPoint finish{-492000,460000}, exit{-492000,480000}, retract{-492000,660000};
    const auto park2 = pt(4,22), front2 = pt(0,22), cut2 = pt(0,12), off2 = pt(4,12);
    const q::Setup first{"010","010.01",park1,{-600000,80000,0,800000},2,1,1000,1200,{
        {K::Rapid,P::Park,park1,park1,{},0}, {K::Rapid,P::Air,park1,pre,{},0},
        {K::Rapid,P::Air,pre,lead,{},0}, {K::Line,P::Air,lead,s,{},2000},
        {K::CircularCw,P::Cut,s,e,center,2000}, {K::Line,P::Cut,e,finish,{},1000},
        {K::Line,P::Air,finish,exit,{},2000}, {K::Rapid,P::Air,exit,retract,{},0},
        {K::Rapid,P::Park,retract,park1,{},0}}};
    const q::Setup rear{"020","020.03",park2,{-200000,120000,0,600000},5,2,400,800,{
        {K::Rapid,P::Park,park2,park2,{},0}, {K::Rapid,P::Air,park2,front2,{},0},
        {K::Line,P::Cut,front2,cut2,{},2000}, {K::Rapid,P::Air,cut2,off2,{},0},
        {K::Rapid,P::Park,off2,park2,{},0}}};

    constexpr std::string_view axFront =
        "(OFFLINE QUALIFICATION ONLY - NOT VERIFIED ON A MACHINE)\r\n"
        "(TR 010.01)\r\n"
        "N10 G21 G18 G90 G97 G40 G49 G80 G54\r\n"
        "N20 G10 X1\r\nN30 G94\r\nN40 M9\r\nN50 M5\r\nN60 T2 D1 M66\r\nN70 G43\r\n"
        "N80 G0 Z3\r\nN90 G0 X66 Z3\r\nN100 S1000 M3\r\nN110 G95\r\nN120 M8\r\n"
        "N130 G0 X66 Z-21.5\r\nN140 G0 X40.8 Z-21.5\r\nN150 G1 X40.8 Z-23 F0.2\r\n"
        "N160 G191 G02 X44 Z-24.6 I1.6 K0 F0.2\r\nN170 G1 X46 Z-24.6 F0.1\r\n"
        "N180 G1 X48 Z-24.6 F0.2\r\nN190 G0 X66 Z-24.6\r\nN200 G0 X66 Z3\r\n"
        "N210 G94\r\nN220 M9\r\nN230 M5\r\nN240 M30\r\n";
    constexpr std::string_view axRear =
        "(OFFLINE QUALIFICATION ONLY - NOT VERIFIED ON A MACHINE)\r\n"
        "(TR 020.03)\r\n"
        "N10 G21 G18 G90 G97 G40 G49 G80 G54\r\n"
        "N20 G10 X1\r\nN30 G94\r\nN40 M9\r\nN50 M5\r\nN60 T5 D2 M66\r\nN70 G43\r\n"
        "N80 G0 Z4\r\nN90 G0 X44 Z4\r\nN100 S400 M3\r\nN110 G95\r\nN120 M8\r\n"
        "N130 G0 X44 Z0\r\nN140 G1 X24 Z0 F0.2\r\nN150 G0 X24 Z4\r\nN160 G0 X44 Z4\r\n"
        "N170 G94\r\nN180 M9\r\nN190 M5\r\nN200 M30\r\n";
    constexpr std::string_view siFront =
        "; OFFLINE QUALIFICATION ONLY - NOT VERIFIED ON A MACHINE\r\n"
        "; TR 010.01\r\n"
        "N10 G710 G18 G90 G97 G40 G54\r\n"
        "N20 DIAMON\r\nN30 G94\r\nN40 M9\r\nN50 M5\r\nN60 T2 D1\r\n"
        "N70 G0 Z3\r\nN80 G0 X66 Z3\r\nN90 S1000 M3\r\nN100 G95\r\nN110 M8\r\n"
        "N120 G0 X66 Z-21.5\r\nN130 G0 X40.8 Z-21.5\r\nN140 G1 X40.8 Z-23 F0.2\r\n"
        "N150 G2 X44 Z-24.6 I1.6 K0 F0.2\r\nN160 G1 X46 Z-24.6 F0.1\r\n"
        "N170 G1 X48 Z-24.6 F0.2\r\nN180 G0 X66 Z-24.6\r\nN190 G0 X66 Z3\r\n"
        "N200 G94\r\nN210 M9\r\nN220 M5\r\nN230 M30\r\n";
    constexpr std::string_view siRear =
        "; OFFLINE QUALIFICATION ONLY - NOT VERIFIED ON A MACHINE\r\n"
        "; TR 020.03\r\n"
        "N10 G710 G18 G90 G97 G40 G54\r\n"
        "N20 DIAMON\r\nN30 G94\r\nN40 M9\r\nN50 M5\r\nN60 T5 D2\r\n"
        "N70 G0 Z4\r\nN80 G0 X44 Z4\r\nN90 S400 M3\r\nN100 G95\r\nN110 M8\r\n"
        "N120 G0 X44 Z0\r\nN130 G1 X24 Z0 F0.2\r\nN140 G0 X24 Z4\r\nN150 G0 X44 Z4\r\n"
        "N160 G94\r\nN170 M9\r\nN180 M5\r\nN190 M30\r\n";
    const auto bundle = [](const q::Plan& plan, std::array<std::string_view,2> raw)
    {
        const auto rev = q::revisionFor(plan, raw); // Common digest framing only, not a program producer.
        q::Programs data{rev, {}};
        for (std::size_t n = 0; n != 2; ++n)
        {
            const std::string id = n == 0 ? "010" : "020";
            const std::string label = "PF QARC V1 - NC REV " + rev + " - SETUP " + id;
            if (plan.controller == C::Axioma67014RelativeIK)
                data.text[n] = "% PF_QARC_" + rev + "_" + id + "\r\n(" + label + ")\r\n";
            else
                data.text[n] = "; " + label + "\r\n";
            data.text[n] += raw[n];
        }
        return data;
    };
    const auto changed = [](std::string_view bytes, std::string_view old, std::string_view now)
    {
        std::string edit(bytes);
        const auto at = bytes.find(old);
        if (at == std::string_view::npos)
            throw std::runtime_error("invalid independent qualified NC mutation");
        edit.replace(at, old.size(), now);
        return edit;
    };
    const auto rejected = [](const q::Verification& checked, std::string_view diagnostic)
    {
        check(!checked && checked.moves[0].empty() && checked.moves[1].empty() &&
              checked.cuttingMinutes[0] == 0. && checked.cuttingMinutes[1] == 0. &&
              checked.diagnostic.find(diagnostic) != std::string::npos, diagnostic);
    };

    for (C controller : {C::Axioma67014RelativeIK, C::Siemens840Dsl491RelativeIK})
    {
        const bool axioma = controller == C::Axioma67014RelativeIK;
        const q::Plan plan{controller,std::string(64,'a'),std::string(64,'b'),"qa.manual-v1",{first,rear}};
        const auto front = axioma ? axFront : siFront;
        const auto back = axioma ? axRear : siRear;
        const auto good = bundle(plan, {front,back});
        // Independent .NET SHA-256 over the manually enumerated framed values
        // and the literal CRLF bodies, not production post or revision output.
        check(good.revision == (axioma ? "7952509344773CE9" : "C15D0E8DB084B377"),
              "both locally calculated qualification revisions match the independent exact oracle");
        const auto checkJob = q::verify(plan, good);
        check(checkJob && checkJob.moves[0] == first.moves && checkJob.moves[1] == rear.moves,
              "two independently handwritten full setups match all absolute tool moves");
        checkNear(checkJob.cuttingMinutes[0], (.8 * std::acos(-1.)) / 200. + .01,
                  "first setup: exact R1.6 quarter and radial cut, not the two air feeds");
        checkNear(checkJob.cuttingMinutes[1], .125, "second setup: 10 mm radial cut / F0.2 / 400 rpm");

        const auto badFront = [&](std::string_view a, std::string_view b, std::string_view error)
        {
            const auto body = changed(front,a,b);
            rejected(q::verify(plan,bundle(plan,{body,back})),error);
        };
        const auto badBack = [&](std::string_view a, std::string_view b, std::string_view error)
        {
            const auto body = changed(back,a,b);
            rejected(q::verify(plan,bundle(plan,{front,body})),error);
        };
        badFront("G18","G17","N10: wrong-preparation-unit-plane-datum");
        badFront("G90","G91","N10: wrong-preparation-unit-plane-datum");
        badFront("G97","G96","N10: wrong-preparation-unit-plane-datum");
        badFront("G54","G55","N10: wrong-preparation-unit-plane-datum");
        badFront(axioma ? "G10 X1" : "DIAMON",axioma ? "G10 X0" : "DIAMOF","N20: missing-diameter-mode");
        badFront(axioma ? "T2 D1 M66" : "T2 D1",axioma ? "T2 D1 M6" : "T2 D2",
                 "N60: wrong-tool-corrector-or-toolchange");
        badFront("G0 Z3\r\n","G0 Z2\r\n","missing-axial-park-approach");
        badFront("G0 X66 Z3\r\n","G0 Z3\r\n","wrong-full-park-anchor");
        badFront("S1000 M3","S1001 M3","wrong-fixed-spindle-start");
        badFront("G95","G94","missing-feed-per-turn");
        badFront(" M8\r\n"," M9\r\n","missing-coolant-start");
        badFront("G0 X66 Z-21.5","G0 X65 Z-21.5","rapid-is-not-axis-separated-in-air");
        badFront("G1 X40.8 Z-23 F0.2","G1 X40.82 Z-23 F0.2","motion-does-not-match-independent-route");
        badFront(axioma ? "G191 G02" : "G2 X44",axioma ? "G02" : "G191 G2 X44","wrong-circular-controller-form");
        badFront("I1.6 K0","I3.2 K0",axioma ? "setup 010 line 20 N160: circular-radius-mismatch"
                                             : "setup 010 line 18 N150: circular-radius-mismatch");
        badFront("I1.6 K0","I1.6","invalid-circular-block");
        badFront("X44 Z-24.6","X44.00001 Z-24.6","invalid-circular-block");
        badFront(axioma ? "G191 G02" : "G2 X44",axioma ? "G191 G03" : "G3 X44","circular-toolpath-mismatch");
        badFront("I1.6 K0 F0.2","I1.6 K0 F0.21","circular-toolpath-mismatch");
        badFront("TR 010.01","TR 010.02","wrong-transition");
        badFront("N10 ","N11 ","N11: invalid-numbered-block");
        badFront(axioma ? "N240 M30\r\n" : "N230 M30\r\n",
                 axioma ? "N240 M30\r\nN250 G0 X60 Z3\r\n" : "N230 M30\r\nN240 G0 X60 Z3\r\n",
                 "trailing-content-after-M30");
        badFront("N10 G","\nN10 G","invalid-ASCII-or-CRLF");
        badBack("G1 X24 Z0 F0.2","G1 X24 Z0 F0.19",
                axioma ? "setup 020 line 18 N140: motion-does-not-match-independent-route"
                       : "setup 020 line 16 N130: motion-does-not-match-independent-route");
        badBack(axioma ? "N160 G0 X44 Z4" : "N150 G0 X44 Z4",
                axioma ? "N160 G0 X43 Z4" : "N150 G0 X43 Z4","motion-does-not-match-independent-route");
        badBack(axioma ? "N190 M5" : "N180 M5",axioma ? "N190 M8" : "N180 M8",
                "missing-shutdown-spindle-stop");
        badBack(axioma ? "N200 M30\r\n" : "N190 M30\r\n",axioma ? "N200 M30" : "N190 M30",
                "invalid-ASCII-or-CRLF");

        auto broken = good;
        std::swap(broken.text[0],broken.text[1]);
        rejected(q::verify(plan,broken),axioma ? "wrong-program-name" : "wrong-setup-revision");
        broken = good;
        broken.text[0] = changed(good.text[0],"G1 X40.8 Z-23 F0.2","G1 X40.8 Z-23 F.2");
        rejected(q::verify(plan,broken),"revision-does-not-bind-both-bodies-and-plan");
        auto differentEvidence = plan;
        differentEvidence.evidenceSha256[0] = 'c';
        rejected(q::verify(differentEvidence,good),"revision-does-not-bind-both-bodies-and-plan");
        auto differentBounds = plan;
        ++differentBounds.setups[1].travel.maxZ;
        rejected(q::verify(differentBounds,good),"revision-does-not-bind-both-bodies-and-plan");
        auto lostMetadata = plan;
        lostMetadata.sourceSha256.clear();
        rejected(q::verify(lostMetadata,good),"invalid-controller-or-qualification-identity");
        auto falseReady = plan;
        falseReady.setups[1].moves.back().passage = P::Air;
        rejected(q::verify(falseReady,bundle(falseReady,{front,back})),"misplaced-or-wrong-terminal-park");
    }
}
