// Independent, physical radius coordinates, not rounded/tessellated wire output.
void meridianFinishTrial()
{
    using Arc = c::MeridianArc;
    using Line = c::MeridianLine;
    using Curve = c::MeridianCurve;
    using Point = c::Point;
    using Role = c::MeridianBoundaryRole;
    using Datum = c::MeridianFinishDatum;
    using Traversal = c::MeridianFinishTraversal;
    using Issue = c::MeridianFinishTrialIssueCode;
    const auto pi = std::acos(-1.);
    const auto point = [](const Curve& curve, bool from)
    {
        return std::visit([=](const auto& typed) { return from ? typed.from : typed.to; }, curve);
    };
    const auto section = [&](const std::vector<Curve>& outline)
    {
        c::MeridianProfileInput input;
        const auto start = point(outline.front(), true), end = point(outline.back(), false);
        const Point frontAxis{0., 0.}, backAxis{end.z, 0.};
        input.length = -end.z;
        input.vertices = {{"front-axis", frontAxis}, {"back-axis", backAxis}, {"v0", start}};
        for (std::size_t n = 0; n < outline.size(); ++n)
        {
            const auto vFrom = "v" + std::to_string(n), vTo = "v" + std::to_string(n + 1);
            const auto id = "outer/" + std::to_string(n + 1);
            input.vertices.push_back({vTo, point(outline[n], false)});
            input.outer.push_back({id, id, vFrom, vTo, outline[n], Role::Outer});
        }
        input.frontFace = c::MeridianEdge{"front", "front", "front-axis", "v0", Line{frontAxis, start}, Role::FrontFace};
        input.backFace = c::MeridianEdge{"back", "back", input.outer.back().toVertexId, "back-axis", Line{end, backAxis}, Role::BackFace};
        input.axis = c::MeridianEdge{"axis", "axis", "front-axis", "back-axis", Line{frontAxis, backAxis}, Role::Axis};
        return c::makeMeridianProfile(std::move(input));
    };
    const auto certified = [](const c::MeridianProfileBuild& result)
    {
        return result.profile && result.profile->capability() == c::MeridianProfileCapability::CertifiedMonotoneSection;
    };
    const auto nearPoint = [](Point actual, Point expected, std::string_view what)
    {
        checkNear(actual.z, expected.z, what);
        checkNear(actual.r, expected.r, what);
    };
    const auto refused = [](const c::MeridianProfile& profile, const c::MeridianFinishTrialRequest& request,
                            Issue issue, std::string_view what)
    {
        const auto rejected = c::trialMeridianFinish(profile, request);
        check(!rejected.trace && rejected.issue == issue, what);
    };

    const auto r2 = Arc{{-23., 20.}, {-25., 22.}, {-23., 22.}, -pi / 2.};
    const auto built = section({Line{{0., 20.}, r2.from}, r2, Line{r2.to, {-25., 30.}}, Line{{-25., 30.}, {-60., 30.}}});
    check(certified(built), "independent R2 shaft has certified physical meridian");
    if (!certified(built))
        return;
    const auto& profile = *built.profile;
    const c::MeridianFinishTrialRequest request{"outer/2", .4, 1.5, 2.25, Datum::CadEndToolCenter};
    const auto trial = c::trialMeridianFinish(profile, request);
    check(trial.trace.has_value() && !trial.issue, "R2 with centered .4 insert admits exact local preview");
    if (!trial.trace)
        return;
    const auto& trace = *trial.trace;
    check(trace.edgeId == "outer/2" && trace.leadInEdgeId == "outer/1" && trace.leadOutEdgeId == "outer/3" &&
          trace.datum == Datum::CadEndToolCenter && trace.profileRole == profile.role(), "identities and declared frame retained");
    nearPoint(trace.fillet.from, {-23., 20.4}, "trial starts on radius 20.4, not diameter 20.4");
    nearPoint(trace.fillet.to, {-24.6, 22.}, "trial ends on shifted shoulder");
    check(trace.fillet.center == r2.center && trace.fillet.signedSweepRadians == r2.signedSweepRadians,
          "true R1.6 trial preserves R2 arc center and signed sweep");
    const auto d = 1.6 / std::sqrt(2.);
    nearPoint(c::pointAt(trace.fillet, .5), {-23. - d, 22. - d}, "midpoint follows the analytic circle, not a chord");
    check(trace.leadIn.to == trace.fillet.from && trace.leadOut.from == trace.fillet.to,
          "both leads join without dimensional gaps or linking chords");
    nearPoint(trace.leadIn.from, {-21.5, 20.4}, "finite incoming offset cylinder lead");
    nearPoint(trace.leadOut.to, {-24.6, 24.25}, "finite outgoing offset shoulder lead");

    auto other = request;
    other.insertRadiusMm = .625;
    const auto larger = c::trialMeridianFinish(profile, other);
    check(larger.trace && larger.trace->fillet.from == Point{-23., 20.625} && larger.trace->fillet.to == Point{-24.375, 22.},
          "different explicit insert recalculates offset from same certified geometry");
    other = request;
    other.traversal = Traversal::ProfileBackward;
    const auto reversed = c::trialMeridianFinish(profile, other);
    check(reversed.trace && reversed.trace->leadInEdgeId == trace.leadOutEdgeId && reversed.trace->leadOutEdgeId == trace.leadInEdgeId &&
          reversed.trace->leadIn == Line{trace.leadOut.to, trace.leadOut.from} &&
          reversed.trace->leadOut == Line{trace.leadIn.to, trace.leadIn.from} &&
          reversed.trace->fillet == Arc{trace.fillet.to, trace.fillet.from, trace.fillet.center, pi / 2.},
          "reversal changes traversal and arc sense without moving to the material side");
    const auto mirroredProfile = c::mirrorMeridianProfile(profile);
    check(certified(mirroredProfile), "mirrored physical meridian is separately certified");
    if (certified(mirroredProfile))
    {
        other = request;
        std::swap(other.leadBeforeMm, other.leadAfterMm);
        const auto mirrorTrial = c::trialMeridianFinish(*mirroredProfile.profile, other);
        check(mirrorTrial.trace && mirrorTrial.trace->leadInEdgeId == "outer/3" && mirrorTrial.trace->leadOutEdgeId == "outer/1" &&
              mirrorTrial.trace->fillet.signedSweepRadians == -pi / 2., "mirrored canonical chain keeps physical concavity and IDs");
        if (mirrorTrial.trace)
        {
            nearPoint(mirrorTrial.trace->fillet.from, {-35.4, 22.}, "mirrored shoulder offset");
            nearPoint(mirrorTrial.trace->fillet.to, {-37., 20.4}, "mirrored cylinder offset");
            nearPoint(mirrorTrial.trace->fillet.center, {-37., 22.}, "mirrored tool-center arc center");
        }
    }

    other = request;
    other.datum = Datum::Undeclared;
    refused(profile, other, Issue::UndeclaredToolCenterDatum, "CAD-end tool center declaration cannot be inferred");
    other = request;
    other.outerEdgeId = "front";
    refused(profile, other, Issue::UnknownOuterEdge, "face outside the selected outer scope");
    other.outerEdgeId = "outer/1";
    refused(profile, other, Issue::UnsupportedFillet, "straight edge cannot be posted as a circular trace");
    for (double size : {0., -1., std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()})
    {
        other = request;
        other.insertRadiusMm = size;
        refused(profile, other, Issue::InvalidInsertRadius, "insert radius must be positive finite");
    }
    for (double size : {2., 2.1})
    {
        other = request;
        other.insertRadiusMm = size;
        refused(profile, other, Issue::InsertDoesNotFit, "concavity cannot accept equal or larger insert radius");
    }
    other.insertRadiusMm = std::nextafter(2., 0.);
    refused(profile, other, Issue::UnrepresentableOffset, "roundoff must not silently collapse an almost-zero offset circle");
    other = request;
    other.leadBeforeMm = 0.;
    refused(profile, other, Issue::InvalidLeadLength, "lead must have explicit positive travel");
    other.leadBeforeMm = 23.;
    other.leadAfterMm = 8.;
    const auto wholeLeads = c::trialMeridianFinish(profile, other);
    check(wholeLeads.trace && wholeLeads.trace->leadIn.from == Point{0., 20.4} && wholeLeads.trace->leadOut.to == Point{-24.6, 30.},
          "lead equal to finite support ends on its real boundary");
    other.leadAfterMm = std::nextafter(8., 9.);
    refused(profile, other, Issue::InsufficientStraightLead, "shoulder lead may not continue beyond supported finite segment");
    other = request;
    other.leadBeforeMm = std::numeric_limits<double>::denorm_min();
    refused(profile, other, Issue::UnrepresentableOffset, "unrepresentable lead is not rounded into zero travel");

    const auto sloped = section({Line{{0., 20.}, r2.from}, r2, Line{r2.to, {-26., 30.}}, Line{{-26., 30.}, {-60., 30.}}});
    check(certified(sloped), "certifying a slope does not imply it is a tangent companion");
    if (certified(sloped))
        refused(*sloped.profile, request, Issue::NotTangentCylinderAndShoulder, "sloped neighbour cannot be extrapolated into shoulder");
    const Arc convex{{-23., 20.}, {-25., 18.}, {-23., 18.}, pi / 2.};
    const auto oppositeSense = section({Line{{0., 20.}, convex.from}, convex, Line{convex.to, {-25., 12.}}, Line{{-25., 12.}, {-60., 12.}}});
    check(certified(oppositeSense), "convex quarter-circle is valid geometry outside this trial scope");
    if (certified(oppositeSense))
        refused(*oppositeSense.profile, request, Issue::UnsupportedFillet, "valid convex fillet cannot use a concave offset policy");
    const Arc folded{{-5., 9.}, {-8., 12.}, {-8., 9.}, -3. * pi / 2.};
    const auto previewOnly = section({Line{{0., 9.}, folded.from}, folded, Line{folded.to, {-20., 12.}}});
    check(previewOnly.profile && !certified(previewOnly), "folded section remains only an exact preview");
    if (previewOnly.profile)
        refused(*previewOnly.profile, request, Issue::UncertifiedProfile, "preview does not become a tool-center trace");
    check(std::get<Arc>(profile.outer()[1].curve) == r2, "trial never modifies original certified geometry");
}
