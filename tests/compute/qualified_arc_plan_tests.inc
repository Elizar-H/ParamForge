// This unit covers typed planning only. STEP provenance and raw NC/body
// verification are deliberately separate harnesses, with independent data.
void qualifiedArcPlanning()
{
    namespace q = pf::compute::qualified_job;
    using Role = c::MeridianBoundaryRole;
    using Motion = q::MotionKind;
    using Passage = q::Passage;
    using Error = q::ArcPlanningIssueCode;
    using Datum = q::ArcSetupDatum;
    using Sector = q::ArcNoseSector;
    const auto aim = [](double radius, c::MeridianProfileRole role = c::MeridianProfileRole::Aim)
    {
        c::MeridianProfileInput input;
        input.length = 70.;
        input.role = role;
        const c::Point frontAxis{0., 0.}, backAxis{-70., 0.}, front{0., 18.}, back{-70., 27.};
        const c::Point start{-34. + radius, 18.}, end{-34., 18. + radius}, center{start.z, end.r}, shoulder{-34., 27.};
        input.vertices = {{"a0", frontAxis}, {"a1", backAxis}, {"o0", front}, {"o1", start}, {"o2", end},
                          {"o3", shoulder}, {"o4", back}};
        input.outer = {{"od-front", "front", "o0", "o1", c::MeridianLine{front, start}},
                       {"fillet", "blend", "o1", "o2", c::MeridianArc{start, end, center, -std::acos(-1.) / 2.}},
                       {"shoulder", "shoulder", "o2", "o3", c::MeridianLine{end, shoulder}},
                       {"od-back", "back", "o3", "o4", c::MeridianLine{shoulder, back}}};
        input.frontFace = c::MeridianEdge{"front", "front-face", "a0", "o0", c::MeridianLine{frontAxis, front}, Role::FrontFace};
        input.backFace = c::MeridianEdge{"back", "back-face", "o4", "a1", c::MeridianLine{back, backAxis}, Role::BackFace};
        input.axis = c::MeridianEdge{"axis", "axis", "a0", "a1", c::MeridianLine{frontAxis, backAxis}, Role::Axis};
        return c::makeMeridianProfile(std::move(input));
    };
    const auto specimen = aim(1.5);
    check(specimen.profile && specimen.profile->capability() == c::MeridianProfileCapability::CertifiedMonotoneSection,
          "offline four-edge reference is an explicit certified aim");
    if (!specimen.profile)
        return;
    const auto ticks = [](double mm) { return static_cast<std::int64_t>(std::llround(mm * 20000.)); };
    const auto p = [&](double z, double r) { return c::XzTickPoint{ticks(z), ticks(r)}; };
    const auto bounds = [&](double z0, double z1, double r0, double r1)
    {
        return q::Bounds{ticks(z0), ticks(z1), ticks(r0), ticks(r1)};
    };
    q::ArcPlanningInput input;
    input.controller = c::XzArcContract::Axioma67014RelativeIK;
    input.sourceSha256 = std::string(64, 'a'); // syntactic identity for this independent direct-API unit
    input.evidenceSha256 = std::string(64, 'b');
    input.qualificationId = "offline-r15-unit";
    input.outerEdgeId = "fillet";
    input.leadBefore = ticks(1.);
    input.leadAfter = ticks(2.);
    input.stock = {q::ArcStockPreparation::LocalizedNormalShellAndRearTail, q::ArcHandling::ManualPartAndTurnOverWithRearTail,
                   ticks(.1), ticks(.5), ticks(1.5), ticks(.2)};
    const auto setup = [&](bool front)
    {
        q::ArcSetupEvidence s;
        s.datum = front ? Datum::FrontAimAtZZero : Datum::ReflectedRearAimAtZZero;
        s.park = p(5., 40.);
        s.knownStart = s.park;
        s.travel = bounds(-75., 10., 0., 45.);
        s.clearEnvelope = bounds(-75., 10., front ? 0. : -1., 45.);
        s.jawFrontZ = ticks(front ? -44.5 : -45.);
        s.gripLength = s.minimumGrip = ticks(25.);
        s.gripRadius = ticks(front ? 27. : 18.);
        s.clearance = ticks(.15);
        s.tool = {front ? "t2-od-unit" : "t4-facing-unit", front ? 2 : 4, 1, front ? 1000 : 800, 1500,
                  front ? 2000 : 1500, 2500, ticks(.3), ticks(.5),
                  front ? Sector::OdSouthWest210Degrees : Sector::FacingNegativeZHalf, p(-.5, front ? -.5 : 0.),
                  bounds(1., 3., 1., 3.)};
        return s;
    };
    input.front = setup(true);
    input.rear = setup(false);

    const std::vector<q::Intent> expected010{
        {Motion::Rapid, Passage::Park, p(5., 40.), p(5., 40.), {}, 0},
        {Motion::Rapid, Passage::Air, p(5., 40.), p(-32., 40.), {}, 0},
        {Motion::Line, Passage::Air, p(-32., 40.), p(-32., 18.), {}, 2000},
        {Motion::Line, Passage::Cut, p(-32., 18.), p(-33., 18.), {}, 2000},
        {Motion::CircularCw, Passage::Cut, p(-33., 18.), p(-34., 19.), p(-33., 19.), 2000},
        {Motion::Line, Passage::Cut, p(-34., 19.), p(-34., 21.), {}, 2000},
        {Motion::Line, Passage::Air, p(-34., 21.), p(-32., 21.), {}, 2000},
        {Motion::Rapid, Passage::Air, p(-32., 21.), p(-32., 40.), {}, 0},
        {Motion::Rapid, Passage::Park, p(-32., 40.), p(5., 40.), {}, 0}};
    const std::vector<q::Intent> expected020{
        {Motion::Rapid, Passage::Park, p(5., 40.), p(5., 40.), {}, 0},
        {Motion::Rapid, Passage::Air, p(5., 40.), p(0., 40.), {}, 0},
        {Motion::Line, Passage::Cut, p(0., 40.), p(0., 0.), {}, 1500},
        {Motion::Line, Passage::Air, p(0., 0.), p(5., 0.), {}, 1500},
        {Motion::Rapid, Passage::Park, p(5., 0.), p(5., 40.), {}, 0}};
    for (auto contract : {c::XzArcContract::Axioma67014RelativeIK, c::XzArcContract::Siemens840Dsl491RelativeIK})
    {
        auto candidate = input;
        candidate.controller = contract;
        const auto built = q::planOfflineQualifiedArc(*specimen.profile, candidate);
        check(built.plan && !built.issue, "both independently selected contracts accept the exact physical qualification");
        if (!built.plan)
            continue;
        const auto& result = *built.plan;
        check(result.controller == contract && result.sourceSha256 == input.sourceSha256 &&
              result.evidenceSha256 == input.evidenceSha256 && result.qualificationId == input.qualificationId,
              "two-setup plan keeps the qualified controller and subject identities");
        check(result.setups[0].id == "010" && result.setups[1].id == "020" &&
              result.setups[0].transition == "010.01" && result.setups[1].transition == "020.01",
              "physical and stable transition associations are ordered");
        check(result.setups[0].moves == expected010, "front park, swept approach, exact CW G40 center and air channels");
        check(result.setups[1].moves == expected020 && result.setups[1].tool == 4 && result.setups[1].rpm == 800,
              "independent reflected fixture produces complete straight facing to the axis");
    }

    const auto verifyRefusal = [&](q::ArcPlanningInput request, auto change, Error reason, std::string_view setupId, std::string_view label)
    {
        change(request);
        const auto rejected = q::planOfflineQualifiedArc(*specimen.profile, request);
        check(!rejected.plan && rejected.issue && rejected.issue->code == reason && rejected.issue->setup == setupId, label);
    };
    verifyRefusal(input, [](auto& v) { v.controller = c::XzArcContract::Unknown; }, Error::UnsupportedController, "", "no fallback controller");
    verifyRefusal(input, [](auto& v) { v.evidenceSha256.clear(); }, Error::MissingQualificationIdentity, "", "no untied plan");
    verifyRefusal(input, [](auto& v) { v.stock.handling = q::ArcHandling::Undeclared; }, Error::MissingStockOrTransfer, "", "manual reclamp isn't presumed");
    verifyRefusal(input, [](auto& v) { v.stock.coatedAfter = 0; }, Error::MissingStockOrTransfer, "", "preturned stock fields cannot be zero defaults");
    verifyRefusal(input, [](auto& v) { v.rear.datum = Datum::FrontAimAtZZero; }, Error::InvalidDatum, "020", "stale front datum is not a rear witness");
    verifyRefusal(input, [](auto& v) { v.rear.gripLength -= 1; }, Error::InsufficientGrip, "020", "second setup's grip invalidates both");
    verifyRefusal(input, [&](auto& v) { v.front.jawFrontZ = ticks(-33.); }, Error::InsufficientGrip, "010", "jaw must stay on the qualified cylinder");
    verifyRefusal(input, [](auto& v) { v.front.tool.centerToCommanded.reset(); }, Error::UnsupportedTool, "010", "virtual reference must be explicit");
    verifyRefusal(input, [&](auto& v) { v.rear.tool.centerToCommanded = p(-.5, -.5); }, Error::UnsupportedTool, "020", "front tool offset cannot reach rear physical axis");
    verifyRefusal(input, [](auto& v) { v.front.tool.cuttingSector = Sector::Undeclared; }, Error::UnsupportedTool, "010", "inactive nose must have a certified bound");
    verifyRefusal(input, [](auto& v) { v.front.tool.feedQTicks = 2600; }, Error::UnsupportedTool, "010", "feed exceeds calibrated material/tool cap");
    verifyRefusal(input, [&](auto& v) { v.stock.normalAllowance = ticks(.25); }, Error::UnprovedNoseSector, "010", "positive but too-thick layer hits inactive sector");
    verifyRefusal(input, [&](auto& v) { v.stock.coatedAfter = ticks(2.1); }, Error::InsufficientLeads, "010", "on-path finish does not cover excessive shoulder cap");
    verifyRefusal(input, [](auto& v) { v.front.knownStart.reset(); }, Error::InvalidStartOrTravel, "010", "park is not magically established");
    verifyRefusal(input, [&](auto& v) { v.front.park = v.front.knownStart = p(5., 27.1); }, Error::UnprovedClearance, "010", "axis-separated rapid also needs radial clearance");
    verifyRefusal(input, [](auto& v) { v.rear.clearEnvelope->minR = 0; }, Error::UnprovedClearance, "020", "nose at physical axis requires signed workspace proof");
    verifyRefusal(input, [](auto& v) { v.rear.travel.minR = 1; }, Error::OffGridOrOutOfTravel, "020", "on-axis face travel must be actually allowed");
    verifyRefusal(input, [](auto& v) { ++v.front.tool.centerToCommanded->z; }, Error::OffGridOrOutOfTravel, "010", "off-grid G40 reference cannot be rounded to finish");

    auto alternative = input;
    alternative.evidenceSha256 = std::string(64, 'c');
    alternative.front.tool.centerToCommanded = p(-.5, -.75);
    const auto changed = q::planOfflineQualifiedArc(*specimen.profile, alternative);
    check(changed.plan && changed.plan->setups[0].moves[4].from == p(-33., 17.75) &&
          changed.plan->setups[0].moves[4].center == p(-33., 18.75), "declared calibration changes reference but not physical arc");
    const auto larger = aim(1.75);
    check(larger.profile.has_value(), "alternative independent R1.75 aim");
    if (larger.profile)
    {
        alternative = input;
        alternative.sourceSha256 = std::string(64, 'd');
        const auto moved = q::planOfflineQualifiedArc(*larger.profile, alternative);
        check(moved.plan && moved.plan->setups[0].moves[4].center == p(-32.75, 19.25), "new aim changes the computed analytic wire points");
    }
    const auto nominal = aim(1.5, c::MeridianProfileRole::Nominal);
    check(nominal.profile.has_value(), "qualified geometry still distinguishes nominal and aim");
    if (nominal.profile)
    {
        const auto noAim = q::planOfflineQualifiedArc(*nominal.profile, input);
        check(!noAim.plan && noAim.issue && noAim.issue->code == Error::UnsupportedAim, "exact CAD nominal shape alone does not qualify CAM");
    }
}
