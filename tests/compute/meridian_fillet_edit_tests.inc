// Independent literal from the genuine stepped R2 STEP: 4 OD edges + 2 faces + axis.
void meridianFilletEdit()
{
    using Boundary = c::MeridianBoundaryRole;
    using Role = c::MeridianProfileRole;
    using Code = c::MeridianFilletEditIssueCode;
    const double pi = std::acos(-1.);
    const auto line = [](const char* id, const char* feature, const char* fromId, const char* toId,
                         c::Point from, c::Point to, Boundary role) -> c::MeridianEdge
    {
        return {id, feature, fromId, toId, c::MeridianLine{from, to}, role};
    };
    const auto makeBlank = [&](double shoulderZ = -25., Role role = Role::Nominal)
    {
        c::MeridianProfileInput input;
        input.length = 60.;
        input.role = role;
        const double arcStart = shoulderZ + 2.;
        input.vertices = {
            {"front-center", {0., 0.}}, {"front-od", {0., 20.}}, {"arc-from", {arcStart, 20.}},
            {"arc-to", {shoulderZ, 22.}}, {"shoulder-od", {shoulderZ, 30.}},
            {"rear-od", {-60., 30.}}, {"rear-center", {-60., 0.}},
        };
        input.outer = {
            line("small", "small-cylinder", "front-od", "arc-from", {0., 20.}, {arcStart, 20.}, Boundary::Outer),
            {"r2-edge", "fillet-feature", "arc-from", "arc-to",
             c::MeridianArc{{arcStart, 20.}, {shoulderZ, 22.}, {arcStart, 22.}, -pi / 2.}, Boundary::Outer},
            line("shoulder", "radial-face", "arc-to", "shoulder-od", {shoulderZ, 22.}, {shoulderZ, 30.}, Boundary::Outer),
            line("large", "large-cylinder", "shoulder-od", "rear-od", {shoulderZ, 30.}, {-60., 30.}, Boundary::Outer),
        };
        input.frontFace = line("front", "right-face", "front-center", "front-od",
                               {0., 0.}, {0., 20.}, Boundary::FrontFace);
        input.backFace = line("back", "left-face", "rear-od", "rear-center",
                              {-60., 30.}, {-60., 0.}, Boundary::BackFace);
        input.axis = line("axis", "", "front-center", "rear-center", {0., 0.}, {-60., 0.}, Boundary::Axis);
        return input;
    };
    // Integrate the lower quarter explicitly, between two constant-radius lands.
    const auto expectedVolume = [=](double r)
    {
        const double centerR = 20. + r;
        const double blend = r * centerR * centerR + 2. * r * r * r / 3. - pi * centerR * r * r / 2.;
        return pi * ((25. - r) * 400. + blend + 35. * 900.);
    };
    const auto original = c::makeMeridianProfile(makeBlank());
    check(original.profile.has_value(), "genuine seven-edge stepped R2 can be built");
    if (!original.profile)
        return;
    const auto& base = *original.profile;
    checkNear(c::meridianVolume(base), expectedVolume(2.), "genuine R2 volume matches independent integral");

    const auto r3 = c::trialMeridianFilletRadius(base, "r2-edge", 3.);
    check(r3.profile.has_value() && !r3.issue && r3.maximumExclusiveRadius == 10.,
          "R3 uses exact sharp corner and reports radial shoulder as the exclusive limit");
    if (r3.profile)
    {
        const auto& edited = *r3.profile;
        const auto before = base.outer(), after = edited.outer();
        check(after.size() == before.size(), "R3 keeps the exact number of outer edges");
        if (after.size() == 4)
        {
            for (std::size_t i = 0; i < after.size(); ++i)
                check(after[i].id == before[i].id && after[i].featureId == before[i].featureId &&
                          after[i].fromVertexId == before[i].fromVertexId && after[i].toVertexId == before[i].toVertexId,
                      "R3 preserves each stable edge, feature and incidence ID");
            const auto* arc = std::get_if<c::MeridianArc>(&after[1].curve);
            check(arc && arc->from == c::Point{-22., 20.} && arc->to == c::Point{-25., 23.} &&
                      arc->center == c::Point{-22., 23.} && arc->signedSweepRadians == -pi / 2.,
                  "R3 uses analytically reconstructed contacts, center, and direction");
            check(after[0].curve == c::MeridianCurve(c::MeridianLine{{0., 20.}, {-22., 20.}}) &&
                      after[2].curve == c::MeridianCurve(c::MeridianLine{{-25., 23.}, {-25., 30.}}) &&
                      after[3].curve == before[3].curve,
                  "only the touching ends of the adjacent straights move");
            check(c::meridianJoin(after[0], after[1]) == c::MeridianJoinKind::Tangent &&
                      c::meridianJoin(after[1], after[2]) == c::MeridianJoinKind::Tangent,
                  "R3 keeps both directed tangencies");
        }
        check(edited.frontFace()->curve == base.frontFace()->curve &&
                  edited.backFace()->curve == base.backFace()->curve && edited.axis()->curve == base.axis()->curve,
              "R3 preserves the original planes and full axis closure");
        checkNear(c::meridianVolume(edited), expectedVolume(3.), "R3 volume is analytic after moving both tangencies");
    }

    const auto small = c::trialMeridianFilletRadius(base, "r2-edge", .6);
    check(small.profile.has_value() && !small.issue, "smaller R0.6 does not collapse either straight");
    if (small.profile)
    {
        const auto* arc = std::get_if<c::MeridianArc>(&small.profile->outer()[1].curve);
        check(arc != nullptr, "R0.6 remains a circular arc");
        if (arc)
        {
            checkNear(arc->from.z, -24.4, "R0.6 incoming contact");
            checkNear(arc->from.r, 20., "R0.6 incoming land unchanged");
            checkNear(arc->to.z, -25., "R0.6 shoulder station unchanged");
            checkNear(arc->to.r, 20.6, "R0.6 radial contact");
            checkNear(arc->center.z, -24.4, "R0.6 center Z");
            checkNear(arc->center.r, 20.6, "R0.6 center R");
        }
        checkNear(c::meridianVolume(*small.profile), expectedVolume(.6), "R0.6 volume against independent integral");
    }
    const auto same = c::trialMeridianFilletRadius(base, "r2-edge", 2.);
    check(same.profile && same.profile->outer()[1].curve == base.outer()[1].curve,
          "requesting unchanged R2 keeps the stored curve exactly");

    const auto mirrored = c::mirrorMeridianProfile(base);
    check(mirrored.profile.has_value(), "mirrored literal part remains a valid complete part");
    if (mirrored.profile)
    {
        const auto mr3 = c::trialMeridianFilletRadius(*mirrored.profile, "r2-edge", 3.);
        check(mr3.profile && mr3.maximumExclusiveRadius == 10., "radial-to-axial order shares the same radius contract");
        if (mr3.profile)
        {
            const auto chain = mr3.profile->outer();
            const auto* arc = std::get_if<c::MeridianArc>(&chain[2].curve);
            check(chain[2].id == "r2-edge" && chain[2].featureId == "fillet-feature" &&
                      chain[2].fromVertexId == "arc-to" && chain[2].toVertexId == "arc-from" &&
                      arc && arc->from == c::Point{-35., 23.} && arc->to == c::Point{-38., 20.} &&
                      arc->center == c::Point{-38., 23.} && arc->signedSweepRadians == -pi / 2.,
                  "same R3 in opposite datum: opposite traversal, stable identities and true signed quarter");
            checkNear(c::meridianVolume(*mr3.profile), expectedVolume(3.), "pivoted R3 has the same physical volume");
        }
    }

    for (const double radius : {0., -1., std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()})
    {
        const auto refusal = c::trialMeridianFilletRadius(base, "r2-edge", radius);
        check(!refusal.profile && refusal.issue == Code::InvalidRadius, "zero, negative and nonfinite radius do not edit");
    }
    for (const double radius : {10., 10.001, 25.})
    {
        const auto refusal = c::trialMeridianFilletRadius(base, "r2-edge", radius);
        check(!refusal.profile && refusal.issue == Code::ConsumesStraight && refusal.maximumExclusiveRadius == 10.,
              "radius at or beyond the shoulder limit must not consume/overrun the straight");
    }
    check(c::trialMeridianFilletRadius(base, "r2-edge", 9.999).profile.has_value(),
          "a positive .001 mm straight before the exclusive limit is retained");
    check(c::trialMeridianFilletRadius(base, "r2-edge", std::numeric_limits<double>::min()).issue ==
              Code::UnrepresentableRadius, "a positive mathematically requested radius can still be unrepresentable");
    check(c::trialMeridianFilletRadius(base, "small", 3.).issue == Code::NotCircularFillet &&
              c::trialMeridianFilletRadius(base, "not-found", 3.).issue == Code::UnknownOuterEdge,
          "selection does not silently reinterpret lines or unknown IDs");
    check(std::get<c::MeridianArc>(base.outer()[1].curve) ==
              c::MeridianArc{{-23., 20.}, {-25., 22.}, {-23., 22.}, -pi / 2.},
          "multiple successful and refused trials never mutate the original curve");
    checkNear(c::meridianVolume(base), expectedVolume(2.), "all trials preserve original volume");

    const auto axialLimit = c::makeMeridianProfile(makeBlank(-5.));
    check(axialLimit.profile.has_value(), "axial-limited R2 control builds");
    if (axialLimit.profile)
    {
        const auto refusal = c::trialMeridianFilletRadius(*axialLimit.profile, "r2-edge", 5.);
        check(!refusal.profile && refusal.issue == Code::ConsumesStraight && refusal.maximumExclusiveRadius == 5.,
              "short incoming axial land can limit radius instead of the radial shoulder");
    }

    const auto sourced = c::makeMeridianProfile(makeBlank(-25., Role::Source));
    check(sourced.profile.has_value(), "source provenance control builds");
    if (sourced.profile)
        check(c::trialMeridianFilletRadius(*sourced.profile, "r2-edge", 3.).issue == Code::NonNominalProfile,
              "the original Source role is not editable in a nominal trial");

    auto sleeved = makeBlank();
    sleeved.axis.reset();
    sleeved.vertices.erase(sleeved.vertices.end() - 1);
    sleeved.vertices.erase(sleeved.vertices.begin());
    sleeved.vertices.insert(sleeved.vertices.end(),
        {{"bore-front", {0., 19.}}, {"bore-step-before", {-24., 19.}},
         {"bore-step-after", {-24., 20.1}}, {"bore-back", {-60., 20.1}}});
    sleeved.inner = {
        line("id1", "", "bore-front", "bore-step-before", {0., 19.}, {-24., 19.}, Boundary::Inner),
        line("id-shoulder", "", "bore-step-before", "bore-step-after", {-24., 19.}, {-24., 20.1}, Boundary::Inner),
        line("id2", "", "bore-step-after", "bore-back", {-24., 20.1}, {-60., 20.1}, Boundary::Inner),
    };
    sleeved.frontFace = line("front", "", "bore-front", "front-od", {0., 19.}, {0., 20.}, Boundary::FrontFace);
    sleeved.backFace = line("back", "", "rear-od", "bore-back", {-60., 30.}, {-60., 20.1}, Boundary::BackFace);
    const auto clearance = c::makeMeridianProfile(sleeved);
    check(clearance.profile.has_value(), "R2 clears an independently dimensioned nearby bore shoulder");
    if (clearance.profile)
    {
        const auto refusal = c::trialMeridianFilletRadius(*clearance.profile, "r2-edge", .6);
        check(!refusal.profile && refusal.issue == Code::InvalidRebuiltProfile &&
                  !refusal.validationIssues.empty() &&
                  refusal.validationIssues[0].code == c::MeridianProfileIssueCode::WallContact,
              "an otherwise legal R0.6 is refused after exact clearance revalidation");
    }
}
