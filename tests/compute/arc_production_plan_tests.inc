// Distinct parameter-derived shapes and explicit, independent installations.
// No STEP hashes or machine data are assumed by this native test; the Files
// integration binds a real CAD source and the actual effective Aim separately.
void arcProductionPlanning()
{
    namespace q = pf::compute::qualified_job;
    using Role = c::MeridianBoundaryRole;
    using ProfileRole = c::MeridianProfileRole;
    using Motion = q::MotionKind;
    using Passage = q::Passage;
    using PlanningError = q::ArcPlanningIssueCode;
    using ClearanceError = q::ArcClearanceError;

    struct Specimen
    {
        double length, shoulderDepth, smallR, largeR, filletR;
        const char* arcId;
        double allowance, windowBefore, windowAfter, tail, leadBefore, leadAfter;
        double frontJaw, frontGrip, frontMinimumGrip, frontNose, frontParkZ, frontParkR, frontShiftZ, frontShiftR;
        double rearJaw, rearGrip, rearMinimumGrip, rearNose, rearParkZ, rearParkR, rearShiftZ;
        char digestTag;
        c::XzTickPoint expectedFrom, expectedTo, expectedCenter;
    };
    const auto ticks = [](double mm) { return static_cast<std::int64_t>(std::llround(mm * c::ArcPhysicalTicksPerMillimetre)); };
    const auto p = [&](double z, double r) { return c::XzTickPoint{ticks(z), ticks(r)}; };
    const auto box = [&](double z0, double z1, double r0, double r1)
    {
        return q::Bounds{ticks(z0), ticks(z1), ticks(r0), ticks(r1)};
    };
    const double quarter = -std::acos(-1.) / 2.;
    const std::array<Specimen, 2> specimens{{
        {60., 25., 20., 30., 2., "model.arc-a",
         .1, .35, 1.4, .2, .9, 2.2,
         -35., 23., 20., .5, 7., 37., -.4, -.25,
         -38., 20., 16., .55, 6., 36.5, -.55, 'a',
         p(-23.4, 20.25), p(-24.9, 21.75), p(-23.4, 21.75)},
        {84., 36., 17., 32.5, 2.75, "custom.fillet-b",
         .12, .4, .95, .24, 1.25, 2.1,
         -46., 32., 26., .6, 8., 44., -.7, -.35,
         -51., 26., 24., .45, 7., 41., -.6, 'b',
         p(-33.95, 17.25), p(-36.1, 19.4), p(-33.95, 19.4)}
    }};
    const auto make = [&](const Specimen& s, ProfileRole role, bool splitLarge = false, double rearAxisOffset = 0.)
    {
        c::MeridianProfileInput spec;
        spec.length = s.length;
        spec.role = role;
        const c::Point front{0., s.smallR}, back{-s.length, s.largeR};
        const c::Point axisFront{0., 0.}, axisBack{-s.length, 0.};
        const c::Point a{-s.shoulderDepth + s.filletR, s.smallR}, b{-s.shoulderDepth, s.smallR + s.filletR};
        const c::Point center{a.z, b.r}, shoulder{b.z, s.largeR};
        spec.vertices = {{"f", front}, {"a", a}, {"b", b}, {"s", shoulder}, {"e", back}, {"fa", axisFront}, {"ba", axisBack}};
        spec.outer = {{"small", "front-land", "f", "a", c::MeridianLine{front, a}},
                      {s.arcId, "fillet", "a", "b", c::MeridianArc{a, b, center, quarter}},
                      {"shoulder", "radial-shoulder", "b", "s", c::MeridianLine{b, shoulder}},
                      {"large", "rear-land", "s", "e", c::MeridianLine{shoulder, back}}};
        if (splitLarge)
        {
            const c::Point m{(shoulder.z + back.z) / 2., s.largeR};
            spec.vertices.push_back({"m", m});
            spec.outer.back().toVertexId = "m";
            spec.outer.back().curve = c::MeridianLine{shoulder, m};
            spec.outer.push_back({"large-tail", "rear-land-tail", "m", "e", c::MeridianLine{m, back}});
        }
        spec.frontFace = c::MeridianEdge{"front", "face-010", "fa", "f", c::MeridianLine{axisFront, front}, Role::FrontFace};
        spec.backFace = c::MeridianEdge{"back", "face-020", "e", "ba", c::MeridianLine{back, {-s.length, rearAxisOffset}}, Role::BackFace};
        spec.axis = c::MeridianEdge{"axis", "axis", "fa", "ba", c::MeridianLine{axisFront, axisBack}, Role::Axis};
        return c::makeMeridianProfile(std::move(spec));
    };

    for (const auto& s : specimens)
    {
        const auto aim = make(s, ProfileRole::Aim);
        const auto nominal = make(s, ProfileRole::Nominal);
        check(aim.profile && nominal.profile, "both independently declared profiles are certifiable");
        if (!aim.profile || !nominal.profile)
            continue;
        const auto identified = q::productionArcEdgeId(*nominal.profile);
        const auto shape = q::resolveProductionArcAim(*aim.profile, s.arcId);
        check(identified == s.arcId && shape && shape->length == ticks(s.length) &&
              shape->shoulderZ == ticks(-s.shoulderDepth) && shape->smallRadius == ticks(s.smallR) &&
              shape->largeRadius == ticks(s.largeR) && shape->filletRadius == ticks(s.filletR),
              "discovery uses the actual nominal edge ID; exact geometry comes from independent Aim");
        check(!q::resolveProductionArcAim(*nominal.profile, s.arcId), "nominal is not a manufacturing Aim");
        const auto outside = make(s, ProfileRole::Aim, true);
        check(outside.profile && !q::productionArcEdgeId(*outside.profile), "extra lands are not silently generalized");
        const auto openEdge = make(s, ProfileRole::Aim, false, 1.e-9);

        check(!openEdge.profile && !openEdge.issues.empty() &&
              openEdge.issues.front().code == c::MeridianProfileIssueCode::VertexPointMismatch,
              "native profile creation refuses even a tiny mismatch of the rear face and the axis");

        q::ArcPlanningInput input;
        input.sourceSha256 = std::string(64, s.digestTag);
        input.evidenceSha256 = std::string(64, 'c');
        input.qualificationId = "part-" + input.sourceSha256.substr(0, 16);
        input.outerEdgeId = s.arcId;
        input.leadBefore = ticks(s.leadBefore);
        input.leadAfter = ticks(s.leadAfter);
        input.stock = {q::ArcStockPreparation::LocalizedNormalShellAndRearTail, q::ArcHandling::ManualPartAndTurnOverWithRearTail,
                       ticks(s.allowance), ticks(s.windowBefore), ticks(s.windowAfter), ticks(s.tail)};
        const auto setup = [&](bool front)
        {
            q::ArcSetupEvidence e;
            e.datum = front ? q::ArcSetupDatum::FrontAimAtZZero : q::ArcSetupDatum::ReflectedRearAimAtZZero;
            e.park = e.knownStart = front ? p(s.frontParkZ, s.frontParkR) : p(s.rearParkZ, s.rearParkR);
            e.travel = box(-s.length - 4., 13., 0., 51.);
            e.clearEnvelope = box(-s.length - 2., 12., front ? 0. : -1., 50.);
            e.jawFrontZ = ticks(front ? s.frontJaw : s.rearJaw);
            e.gripLength = ticks(front ? s.frontGrip : s.rearGrip);
            e.minimumGrip = ticks(front ? s.frontMinimumGrip : s.rearMinimumGrip);
            e.gripRadius = ticks(front ? s.largeR : s.smallR);
            e.clearance = ticks(.15);
            e.tool = {front ? "declared-od" : "declared-face", front ? 7 : 12, front ? 2 : 3, front ? 900 : 700, 1500,
                      front ? 1700 : 1250, 2400, ticks(.4), ticks(front ? s.frontNose : s.rearNose),
                      front ? q::ArcNoseSector::OdSouthWest210Degrees : q::ArcNoseSector::FacingNegativeZHalf,
                      front ? p(s.frontShiftZ, s.frontShiftR) : p(s.rearShiftZ, 0.), box(.95, 2.5, .8, 2.8)};
            return e;
        };
        input.front = setup(true);
        input.rear = setup(false);

        for (const auto controller : {c::XzArcContract::Axioma67014RelativeIK, c::XzArcContract::Siemens840Dsl491RelativeIK})
        {
            input.controller = controller;
            const auto planned = q::planProductionArc(*aim.profile, input);
            check(planned.plan && !planned.issue, "the preparation supports each dimension/installation and controller");
            if (!planned.plan)
            {
                if (planned.issue)
                    std::cerr << "  planning diagnostic " << static_cast<int>(planned.issue->code)
                              << " for " << s.arcId << ' ' << planned.issue->setup << '\n';
                continue;
            }

            const auto posted = q::postProject(*planned.plan);
            const auto replay = q::verifyProject(*planned.plan, posted);
            check(replay && replay.moves[0].size() == 9 && replay.moves[1].size() == 5,
                  "both complete written programs independently replay for the parametrized candidate");
            if (!replay || replay.moves[0].size() != 9 || replay.moves[1].size() != 5)
                continue;
            const auto& arc = replay.moves[0][4];
            const auto& face = replay.moves[1][2];
            check(arc.kind == Motion::CircularCw && arc.passage == Passage::Cut && arc.from == s.expectedFrom &&
                  arc.to == s.expectedTo && arc.center == s.expectedCenter, "independent exact expected G40 circle points");
            check(face.kind == Motion::Line && face.passage == Passage::Cut &&
                  face.to == p(s.rearNose + s.rearShiftZ, 0.), "020 reaches physical axis after independent calibration");
            checkNear(replay.cuttingMinutes[0], (s.leadBefore + s.leadAfter +
                        (s.filletR - s.frontNose) * -quarter) / (.17 * 900.), "010 timed contour includes exact arc length");
            checkNear(replay.cuttingMinutes[1], s.rearParkR / (.125 * 700.), "020 G1 time includes its feed approach");

            auto decoded = planned.plan->setups;
            for (std::size_t i = 0; i < decoded.size(); ++i)
                decoded[i].moves = replay.moves[i];
            const auto verified = q::verifyProductionArcClearance(*aim.profile, input, decoded);
            check(verified && verified.minimumJawGap[0] == ticks(-s.shoulderDepth - s.frontJaw) &&
                  verified.minimumJawGap[1] == ticks(-s.rearJaw) && verified.sweptNose[1].minR == -ticks(s.rearNose),
                  "independent continuous witness covers full trajectories and signed physical rear nose");
            if (!verified && verified.failure)
                std::cerr << "  clearance diagnostic " << static_cast<int>(verified.failure->reason)
                          << " for " << s.arcId << ' ' << verified.failure->setup << ' ' << verified.failure->move << '\n';

            auto damaged = decoded;
            damaged[0].moves[4].center.r++;
            const auto unverified = q::verifyProductionArcClearance(*aim.profile, input, damaged);
            check(!unverified && unverified.failure->reason == ClearanceError::UnexpectedPassage &&
                  unverified.failure->setup == 0, "one radial tick of decoded center change is refused");

            auto unsafe = input;
            unsafe.front.tool.holderFromCenter = box(0., 2.5, 0., 2.8);
            const auto badHolder = q::verifyProductionArcClearance(*aim.profile, unsafe, decoded);
            check(!badHolder && badHolder.failure->reason == ClearanceError::HolderInterference &&
                  badHolder.failure->setup == 0, "verified wire cannot compensate for a wider holder");
            unsafe = input;
            unsafe.rear.clearEnvelope->minR = 0;
            const auto badRear = q::verifyProductionArcClearance(*aim.profile, unsafe, decoded);
            check(!badRear && badRear.failure->reason == ClearanceError::EnvelopeExceeded &&
                  badRear.failure->setup == 1 && badRear.sweptNose[0] == q::Bounds{} &&
                  badRear.minimumJawGap == std::array<std::int64_t, 2>{},
                  "opposite axis approach needs its own envelope; no partial swept result on refusal");

            const auto refused = [&](q::ArcPlanningInput changed, auto mutate, PlanningError reason, std::string_view label)
            {
                mutate(changed);
                const auto result = q::planProductionArc(*aim.profile, changed);
                check(!result.plan && result.issue && result.issue->code == reason, label);
            };
            refused(input, [](auto& v) { v.qualificationId = "offline-not-a-project"; },
                    PlanningError::MissingQualificationIdentity, "synthetic offline identity cannot unlock the project");
            refused(input, [](auto& v) { v.outerEdgeId = "nonexistent-fillet"; },
                    PlanningError::UnsupportedAim, "preselected identity must name the actual analytic fillet");
            refused(input, [](auto& v) { v.stock.preparation = q::ArcStockPreparation::Undeclared; },
                    PlanningError::MissingStockOrTransfer, "untagged stock cannot imply a preturned blank");
            refused(input, [](auto& v) { v.stock.handling = q::ArcHandling::Undeclared; },
                    PlanningError::MissingStockOrTransfer, "the application does not assume manual parting and turnover");
            refused(input, [](auto& v) { v.rear.gripLength = v.rear.minimumGrip - 1; },
                    PlanningError::InsufficientGrip, "a short 020 grip invalidates both setups");
            refused(input, [&](auto& v) { v.rear.jawFrontZ = ticks(-s.length + s.shoulderDepth); },
                    PlanningError::InsufficientGrip, "fixture cannot grip a toroidal rather than cylindrical location");
            refused(input, [](auto& v) { v.rear.tool.station = v.front.tool.station; },
                    PlanningError::UnsupportedTool, "different D does not install two tools in one station");
            refused(input, [](auto& v) { v.front.knownStart.reset(); },
                    PlanningError::InvalidStartOrTravel, "a declared park is not a proven start");
            refused(input, [](auto& v) { ++v.front.tool.centerToCommanded->z; },
                    PlanningError::OffGridOrOutOfTravel, "a half wire tick is not rounded");
            refused(input, [](auto& v) { v.stock.coatedAfter = v.leadAfter; },
                    PlanningError::InsufficientLeads, "missing runout invalidates the machining recipe");
            refused(input, [&](auto& v) { v.stock.normalAllowance = ticks(.3); },
                    PlanningError::UnprovedNoseSector, "a thick layer obstructs an inactive insert sector");

            refused(input, [](auto& v) { v.traversal = static_cast<q::ArcTraversal>(999); },
                    PlanningError::UnsupportedTraversal, "an unknown traversal cannot default to clockwise");
            refused(input, [](auto& v) { v.traversal = q::ArcTraversal::ShoulderToCylinder; },
                    PlanningError::UnsupportedTraversal, "reverse cutting is not inferred from nose-sector geometry");

            auto reversed = input;
            reversed.traversal = q::ArcTraversal::ShoulderToCylinder;
            reversed.front.tool.bidirectionalFeed = true;
            reversed.evidenceSha256 = std::string(64, 'd'); // Independent project-adapter input identity.
            const auto stillOffline = q::planOfflineQualifiedArc(*aim.profile, reversed);
            check(!stillOffline.plan && stillOffline.issue && stillOffline.issue->code == PlanningError::UnsupportedTraversal,
                  "explicit reverse consent does not change the fixed offline physical recipe");
            const auto reversePlan = q::planProductionArc(*aim.profile, reversed);
            check(reversePlan.plan && reversePlan.plan->setups[1] == planned.plan->setups[1],
                  "confirmed reverse is a different 010 route, not a reversed rear facing setup");
            if (!reversePlan.plan)
                continue;
            const auto reversePrograms = q::postProject(*reversePlan.plan);
            const auto reverseReplay = q::verifyProject(*reversePlan.plan, reversePrograms);
            check(reverseReplay && reverseReplay.moves[0].size() == 9 &&
                  reverseReplay.moves[1] == replay.moves[1] && reversePrograms.revision != posted.revision,
                  "reversed written pair replays with the same rear trajectory and a new pair revision");
            if (!reverseReplay || reverseReplay.moves[0].size() != 9)
                continue;

            const auto& g3 = reverseReplay.moves[0][5];
            const auto& frames = reverseReplay.frames[0];
            const auto& shoulderApproach = reverseReplay.moves[0][3];
            const auto& shoulderLead = reverseReplay.moves[0][4];
            const auto& cylinderLead = reverseReplay.moves[0][6];
            const auto& cylinderWithdrawal = reverseReplay.moves[0][7];
            check(g3.kind == Motion::CircularCcw && g3.from == s.expectedTo && g3.to == s.expectedFrom &&
                  g3.center == s.expectedCenter && frames.size() == 9 && frames[5].signedSweepRadians == -quarter,
                  "G3 rides the same exact circle backwards and independently reports positive sweep");
            check(shoulderApproach.kind == Motion::Line && shoulderApproach.passage == Passage::Air &&
                  shoulderApproach.from.z > shoulderApproach.to.z && shoulderApproach.from.r == shoulderApproach.to.r &&
                  shoulderLead.passage == Passage::Cut && shoulderLead.from.r > shoulderLead.to.r && shoulderLead.to == g3.from &&
                  cylinderLead.passage == Passage::Cut && cylinderLead.from == g3.to && cylinderLead.from.z < cylinderLead.to.z &&
                  cylinderWithdrawal.kind == Motion::Line && cylinderWithdrawal.passage == Passage::Air &&
                  cylinderWithdrawal.from.r < cylinderWithdrawal.to.r && cylinderWithdrawal.from.z == cylinderWithdrawal.to.z,
                  "reverse the complete shoulder/arc/cylinder sequence, including both low air feeds");
            const bool ax = controller == c::XzArcContract::Axioma67014RelativeIK;
            const std::string words = (ax ? "G191 G03 " : "G3 ") + std::string(s.digestTag == 'a' ?
                                     "X40.5 Z-23.4 I0 K1.5 F0.17" : "X34.5 Z-33.95 I0 K2.15 F0.17");
            check(reversePrograms.text[0].find(words + "\r\n") != std::string::npos,
                  "I and K are relative to the new G3 start in the two controller dialects");
            checkNear(reverseReplay.cuttingMinutes[0], replay.cuttingMinutes[0], "same analytic G1/G3 cut length under reversal");
            checkNear(reverseReplay.cuttingMinutes[1], replay.cuttingMinutes[1], "reversal cannot change the rear time");

            auto reverseDecoded = reversePlan.plan->setups;
            for (std::size_t i = 0; i < reverseDecoded.size(); ++i)
                reverseDecoded[i].moves = reverseReplay.moves[i];
            const auto reverseVerified = q::verifyProductionArcClearance(*aim.profile, reversed, reverseDecoded);
            check(reverseVerified && reverseVerified.sweptNose == verified.sweptNose &&
                  reverseVerified.sweptHolder == verified.sweptHolder && reverseVerified.minimumJawGap == verified.minimumJawGap,
                  "the verifier independently reconciles complete reversed motion and continuous swept envelopes");

            auto noPermission = reversed;
            noPermission.front.tool.bidirectionalFeed = false;
            const auto notDeclared = q::verifyProductionArcClearance(*aim.profile, noPermission, reverseDecoded);
            check(!notDeclared && notDeclared.failure->reason == ClearanceError::UnsupportedTraversal,
                  "even a syntactically valid reverse program does not imply installed cutting permission");

            auto stockChanges = reversed;
            stockChanges.stock.coatedAfter = reversed.leadAfter;
            const auto wrongCap = q::verifyProductionArcClearance(*aim.profile, stockChanges, reverseDecoded);
            check(!wrongCap && wrongCap.failure->reason == ClearanceError::UnprovedAir && wrongCap.failure->move == 3,
                  "before the first G3 cut, the shoulder approach is checked against the uncut cap");

            auto wrongOrder = reverseDecoded;
            wrongOrder[0].moves = replay.moves[0];
            const auto misplaced = q::verifyProductionArcClearance(*aim.profile, reversed, wrongOrder);
            check(!misplaced && misplaced.failure->reason == ClearanceError::UnexpectedPassage &&
                  misplaced.failure->setup == 0 && misplaced.sweptNose[1] == q::Bounds{},
                  "forward 010 plus valid 020 cannot be masqueraded as a reversed pair");

            auto wrongDirection = reverseDecoded;
            wrongDirection[0].moves[5].kind = Motion::CircularCw;
            const auto turned = q::verifyProductionArcClearance(*aim.profile, reversed, wrongDirection);
            check(!turned && turned.failure->reason == ClearanceError::UnexpectedPassage && turned.failure->move == 5,
                  "an arc with correct endpoints but opposite direction is refused");
        }
    }
}
