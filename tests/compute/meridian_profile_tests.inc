// Independent physical meridians, not produced by the STEP importer, planner or tessellator.
// Included after compute/meridian_profile.h in the ordinary standalone test driver.
void meridianProfiles()
{
    using Arc = c::MeridianArc;
    using Line = c::MeridianLine;
    using Curve = c::MeridianCurve;
    using Role = c::MeridianBoundaryRole;
    using ProfileRole = c::MeridianProfileRole;
    using Capability = c::MeridianProfileCapability;
    using Issue = c::MeridianProfileIssueCode;
    using Join = c::MeridianJoinKind;
    const double pi = std::acos(-1.);
    const auto line = [](double z0, double r0, double z1, double r1) -> Curve
    {
        return Line{{z0, r0}, {z1, r1}};
    };
    const auto extent = [](const Curve& curve, bool from)
    {
        return std::visit([=](const auto& typed) { return from ? typed.from : typed.to; }, curve);
    };
    const auto circularBranch = [](double cz, double cr, double radius, double za,
                                   double zb, double radialSign) -> Curve
    {
        const double a = za - cz, b = zb - cz;
        const double ra = radialSign * std::sqrt(radius * radius - a * a);
        const double rb = radialSign * std::sqrt(radius * radius - b * b);
        return Arc{{za, cr + ra}, {zb, cr + rb}, {cz, cr},
                   std::atan2(rb, b) - std::atan2(ra, a)};
    };

    // The test side defines authoritative vertices and oriented closures explicitly.
    // It does not repair input curves or infer a legacy cylinder model.
    const auto section = [&](double length, const std::vector<Curve>& outer,
                             const std::vector<Curve>& inner = {},
                             ProfileRole role = ProfileRole::Nominal)
    {
        c::MeridianProfileInput input;
        input.length = length;
        input.role = role;
        const auto append = [&](const std::vector<Curve>& curves, const std::string& prefix,
                                Role boundary, std::vector<c::MeridianEdge>& edges)
        {
            input.vertices.push_back({prefix + "0", extent(curves.front(), true)});
            for (std::size_t n = 0; n < curves.size(); ++n)
            {
                const auto from = prefix + std::to_string(n), to = prefix + std::to_string(n + 1);
                input.vertices.push_back({to, extent(curves[n], false)});
                edges.push_back({prefix + "edge" + std::to_string(n), prefix + "feature",
                                 from, to, curves[n], boundary});
            }
        };
        append(outer, "o", Role::Outer, input.outer);
        c::Point frontI{0., 0.}, backI{-length, 0.};
        std::string backInnerId = "i1";
        if (!inner.empty())
        {
            append(inner, "i", Role::Inner, input.inner);
            frontI = extent(inner.front(), true);
            backI = extent(inner.back(), false);
            backInnerId = input.inner.back().toVertexId;
        }
        else
        {
            input.vertices.push_back({"i0", frontI});
            input.vertices.push_back({"i1", backI});
            input.axis = c::MeridianEdge{"axis", "axis", "i0", "i1",
                                         Line{frontI, backI}, Role::Axis};
        }
        input.frontFace = c::MeridianEdge{"front", "face-front", "i0", input.outer.front().fromVertexId,
                                        Line{frontI, extent(outer.front(), true)}, Role::FrontFace};
        input.backFace = c::MeridianEdge{"back", "face-back", input.outer.back().toVertexId, backInnerId,
                                       Line{extent(outer.back(), false), backI}, Role::BackFace};
        return input;
    };
    const auto issue = [](const c::MeridianProfileBuild& result, Issue kind)
    {
        return std::ranges::any_of(result.issues, [=](const auto& item) { return item.code == kind; });
    };
    const auto certified = [](const c::MeridianProfileBuild& result)
    {
        return result.profile && result.profile->capability() == Capability::CertifiedMonotoneSection;
    };
    const auto nearWall = [&](const c::MeridianProfileBuild& result, double radialGap, double z,
                              bool atShoulder, std::string_view what)
    {
        check(certified(result) && result.profile->minimumWall().has_value(), what);
        if (!result.profile || !result.profile->minimumWall())
            return;
        const auto& wall = *result.profile->minimumWall();
        checkNear(wall.radialWall, radialGap, what);
        checkNear(wall.z, z, what);
        check(wall.commonShoulder == atShoulder && !wall.outerEdgeId.empty() && !wall.innerEdgeId.empty(), what);
    };

    const auto solidInput = section(40., {line(0., 10., -40., 10.)});
    const auto solid = c::makeMeridianProfile(solidInput);
    check(certified(solid) && solid.issues.empty(), "finite cylinder closes against explicit axis");
    if (solid.profile)
    {
        check(solid.profile->inner().empty() && solid.profile->axis().has_value(),
              "solid has axis closure, not an artificial bore");
        checkNear(c::meridianVolume(*solid.profile), 4000. * pi, "analytic cylinder volume in mm cubed");
    }
    const auto hollowInput = section(40., {line(0., 10., -40., 10.)},
                                        {line(0., 5., -40., 5.)});
    const auto hollow = c::makeMeridianProfile(hollowInput);
    check(certified(hollow) && hollow.profile->inner().size() == 1 && !hollow.profile->axis(),
          "through bore has an explicit nonzero inner boundary and no axis segment");
    if (hollow.profile)
        checkNear(c::meridianVolume(*hollow.profile), 3000. * pi, "annular cylinder volume");

    auto bad = solidInput;
    bad.axis.reset();
    const auto noAxis = c::makeMeridianProfile(bad);
    check(!noAxis.profile && issue(noAxis, Issue::MissingClosure), "empty inner alone must not invent an axis");
    bad = hollowInput;
    bad.axis = solidInput.axis;
    const auto extraAxis = c::makeMeridianProfile(bad);
    check(!extraAxis.profile && issue(extraAxis, Issue::UnexpectedAxis), "bore and explicit axis are ambiguous");
    bad = solidInput;
    bad.frontFace.reset();
    const auto openFront = c::makeMeridianProfile(bad);
    check(!openFront.profile && issue(openFront, Issue::MissingClosure), "separate front vertices need a real face");
    bad = solidInput;
    bad.frontFace->curve = Line{{0., 10.}, {0., 0.}};
    std::swap(bad.frontFace->fromVertexId, bad.frontFace->toVertexId);
    const auto backwardsFace = c::makeMeridianProfile(bad);
    check(!backwardsFace.profile && issue(backwardsFace, Issue::InvalidClosure),
          "front face direction is from inside to outside");
    bad = solidInput;
    bad.length = 41.; // keep vertices inside span; stress a mismatched rear datum
    const auto badDatum = c::makeMeridianProfile(bad);
    check(!badDatum.profile && issue(badDatum, Issue::InvalidDatum), "reported length must match rear datum");
    bad = solidInput;
    bad.outer.clear();
    const auto missing = c::makeMeridianProfile(bad);
    check(!missing.profile && issue(missing, Issue::MissingOuter), "outer boundary is required");
    check(issue(c::makeMeridianProfile(solidInput, {-1., 1.e-12}), Issue::InvalidTolerance),
          "negative absolute tolerance is an error, not disabled validation");

    const auto splitInput = section(4., {line(0., 10., -2., 10.), line(-2., 10., -4., 10.)});
    const auto split = c::makeMeridianProfile(splitInput);
    check(certified(split) && split.profile->outer().size() == 2 &&
          split.profile->outer()[0].featureId == split.profile->outer()[1].featureId &&
          split.profile->outer()[0].id != split.profile->outer()[1].id,
          "one physical feature may have distinct edges and keep both identities");
    bad = splitInput;
    bad.vertices.push_back(bad.vertices.front());
    const auto duplicateVertex = c::makeMeridianProfile(bad);
    check(!duplicateVertex.profile && issue(duplicateVertex, Issue::DuplicateVertex),
          "same vertex ID cannot be declared twice even when the coordinates agree");
    bad = splitInput;
    bad.outer[1].id = bad.outer[0].id;
    const auto duplicateEdge = c::makeMeridianProfile(bad);
    check(!duplicateEdge.profile && issue(duplicateEdge, Issue::DuplicateEdge), "edge identity is distinct from feature identity");
    bad = splitInput;
    bad.outer[1].fromVertexId = "nonexistent";
    const auto unknown = c::makeMeridianProfile(bad);
    check(!unknown.profile && issue(unknown, Issue::UnknownVertex), "unknown edge endpoint cannot be inferred");
    bad = splitInput;
    bad.vertices[1].point.r += .01;
    const auto mismatch = c::makeMeridianProfile(bad);
    check(!mismatch.profile && issue(mismatch, Issue::VertexPointMismatch), "edge coordinates cannot replace named vertex");
    bad = splitInput;
    bad.vertices.push_back({"different-coincident", {-2., 10.}});
    bad.outer[1].fromVertexId = "different-coincident";
    const auto disconnected = c::makeMeridianProfile(bad);
    check(!disconnected.profile && issue(disconnected, Issue::DisconnectedChain),
          "coincident coordinates with different IDs are not an implicit join");
    bad = splitInput;
    bad.vertices.push_back({"gap", {-2.01, 10.}});
    bad.outer[1].fromVertexId = "gap";
    bad.outer[1].curve = line(-2.01, 10., -4., 10.);
    const auto physicalGap = c::makeMeridianProfile(bad);
    check(!physicalGap.profile && issue(physicalGap, Issue::DisconnectedChain), "an actual axial gap is not healed");
    bad = splitInput;
    bad.outer.front().role = Role::Inner;
    const auto roleMismatch = c::makeMeridianProfile(bad);
    check(!roleMismatch.profile && issue(roleMismatch, Issue::WrongBoundaryRole), "typed boundary roles cannot be interchanged");

    auto cone = section(10., {line(0., 0., -10., 10.)});
    cone.frontFace.reset();
    cone.axis->fromVertexId = cone.outer.front().fromVertexId;
    std::erase_if(cone.vertices, [](const auto& vertex) { return vertex.id == "i0"; });
    const auto sharedPole = c::makeMeridianProfile(cone);
    check(certified(sharedPole) && !sharedPole.profile->frontFace(),
          "a single exact shared pole may omit a zero-length front face");
    if (sharedPole.profile)
        checkNear(c::meridianVolume(*sharedPole.profile), 1000. * pi / 3., "conical volume with real pole");

    const Arc r2{{0., 8.}, {-2., 10.}, {-2., 8.}, pi / 2.};
    const std::vector<Curve> rounded{r2, line(-2., 10., -40., 10.)};
    const auto roundSolid = c::makeMeridianProfile(section(40., rounded, {}, ProfileRole::Source));
    const auto roundBore = c::makeMeridianProfile(section(40., rounded, {line(0., 5., -40., 5.)},
                                                         ProfileRole::Aim));
    const double solidVolume = 11800. * pi / 3. + 16. * pi * pi;
    check(certified(roundSolid) && roundSolid.profile->role() == ProfileRole::Source &&
          certified(roundBore) && roundBore.profile->role() == ProfileRole::Aim &&
          hollow.profile && hollow.profile->role() == ProfileRole::Nominal,
          "source, nominal and working goal preserve their separate roles");
    if (roundSolid.profile)
        checkNear(c::meridianVolume(*roundSolid.profile), solidVolume, "exact quarter fillet swept volume");
    if (roundBore.profile)
    {
        const double ringVolume = solidVolume - 1000. * pi;
        checkNear(c::meridianVolume(*roundBore.profile), ringVolume, "quarter fillet volume minus exact through bore");
        nearWall(roundBore, 3., 0., false, "smallest annular wall at front tangent plane");
        const auto flipped = c::mirrorMeridianProfile(*roundBore.profile);
        check(certified(flipped) && flipped.profile->outer().size() == 2 && flipped.profile->frontFace() &&
              flipped.profile->backFace() && flipped.profile->frontFace()->id == "back" &&
              flipped.profile->backFace()->id == "front" && flipped.profile->role() == ProfileRole::Aim,
              "reflection swaps front/rear identity but no source/working role");
        if (flipped.profile)
        {
            const auto& edge = flipped.profile->outer().back();
            const auto* arc = std::get_if<Arc>(&edge.curve);
            check(arc && edge.id == "oedge0" && edge.featureId == "ofeature" &&
                  arc->from == c::Point{-38.,10.} && arc->to == c::Point{-40.,8.} &&
                  arc->center == c::Point{-38.,8.} && arc->signedSweepRadians == pi / 2.,
                  "reflection plus reorder preserves physical edge ID and transforms exact circle");
            nearWall(flipped, 3., -40., false, "nonconstant minimum wall moves to rear datum");
            checkNear(c::meridianVolume(*flipped.profile), ringVolume, "mirror leaves analytic volume invariant");
            const auto again = c::mirrorMeridianProfile(*flipped.profile);
            check(certified(again) && again.profile->outer().front().curve == Curve{r2} &&
                  again.profile->outer().front().id == "oedge0" &&
                  again.profile->outer().front().fromVertexId == roundBore.profile->outer().front().fromVertexId,
                  "double datum transfer restores curve, axis and physical vertex identity");
        }
    }

    const c::MeridianEdge before{"before", "round", "a", "b", Line{{0.,5.},{0.,8.}}, Role::Outer};
    const c::MeridianEdge cornerArc{"quarter", "round", "b", "c", r2, Role::Outer};
    const c::MeridianEdge after{"after", "round", "c", "d", Line{{-2.,10.},{-4.,10.}}, Role::Outer};
    check(c::meridianJoin(before, cornerArc) == Join::Tangent && c::meridianJoin(cornerArc, after) == Join::Tangent,
          "known directed line-arc-line tangents");
    auto opposite = before;
    opposite.curve = Line{{0.,12.},{0.,8.}};
    check(c::meridianJoin(opposite, cornerArc) == Join::Corner, "antiparallel derivatives are not tangent");
    auto falseJoin = after;
    falseJoin.fromVertexId = "another";
    check(c::meridianJoin(cornerArc, falseJoin) == Join::Disconnected, "position alone does not establish a join");
    const c::MeridianEdge counterArc{"counter", "round", "c", "s",
                                    Arc{{-2.,10.},{-5.,13.},{-2.,13.},-pi / 2.}, Role::Outer};
    check(c::meridianJoin(cornerArc, counterArc) == Join::Tangent, "opposite curvature can share the same tangent");

    // Bounded major or wrapped minor edges can be shown accurately, but are
    // not single-valued radial walls. A sharp line shoulder is not such a fold.
    const auto foldMajor = c::makeMeridianProfile(section(20., {line(0.,9.,-5.,9.),
        Arc{{-5.,9.},{-8.,12.},{-8.,9.},-3. * pi / 2.}, line(-8.,12.,-20.,12.)}));
    const double q = 3. / std::sqrt(2.);
    const auto foldMinor = c::makeMeridianProfile(section(20., {line(0.,10. - q,-8. + q,10. - q),
        Arc{{-8. + q,10. - q},{-8. + q,10. + q},{-8.,10.},pi / 2.},
        line(-8. + q,10. + q,-20.,10. + q)}));
    for (const auto* folded : {&foldMajor, &foldMinor})
    {
        check(folded->profile && folded->profile->capability() == Capability::AnalyticPreview &&
              !folded->profile->minimumWall() && issue(*folded, Issue::AxialFold),
              "axial fold preserved only as preview, even for a short arc");
        if (folded->profile)
        {
            bool refused = false;
            try { (void)c::meridianVolume(*folded->profile); }
            catch (const std::exception&) { refused = true; }
            check(refused, "preview path does not acquire a misleading analytic volume certificate");
        }
    }
    const auto half = c::makeMeridianProfile(section(20., {line(0.,10.,-7.,10.),
        Arc{{-7.,10.},{-13.,10.},{-10.,10.},pi}, line(-13.,10.,-20.,10.)}));
    check(certified(half), "upper semicircle is monotone despite exact vertical end tangents and sharp joins");

    const std::vector<Curve> shoulderOD{line(0.,10.,-2.,10.), line(-2.,10.,-2.,20.), line(-2.,20.,-4.,20.)};
    const auto shoulder = [&](double rearBore)
    {
        return c::makeMeridianProfile(section(4., shoulderOD, {line(0.,4.,-2.,4.),
                                      line(-2.,4.,-2.,rearBore), line(-2.,rearBore,-4.,rearBore)}));
    };
    nearWall(shoulder(9.), 1., -2., true, "shared shoulder uses min OD and max bore, not left/right alone");
    const auto shouldersTouch = shoulder(10.);
    const auto shouldersCross = shoulder(10.05);
    check(!shouldersTouch.profile && issue(shouldersTouch, Issue::ShoulderContact) &&
          !shouldersCross.profile && issue(shouldersCross, Issue::ShoulderContact),
          "common shoulder contact and interference block a physical profile although both open bands have wall");
    const auto backtrack = c::makeMeridianProfile(section(4., {line(0.,10.,-2.,10.), line(-2.,10.,-2.,12.),
        line(-2.,12.,-2.,11.), line(-2.,11.,-4.,11.)}));
    check(!backtrack.profile && issue(backtrack, Issue::BacktrackingShoulder), "a doubled-back shoulder is not accepted");

    // All three families have a larger gap at both ends. Test each certificate
    // with an independent, explicitly known minimizing station.
    const auto assertWallExtremum = [&](double length, const Curve& od, const auto& idAtOffset, double expectedZ)
    {
        constexpr double delta = 5.e-5;
        const auto clear = c::makeMeridianProfile(section(length, {od}, {idAtOffset(-delta)}));
        nearWall(clear, delta, expectedZ, false, "exact stationary wall clearance, not endpoint-only sampling");
        if (clear.profile && clear.profile->minimumWall())
        {
            const auto& witness = *clear.profile->minimumWall();
            check(witness.outerEdgeId == "oedge0" && witness.innerEdgeId == "iedge0",
                  "independent wall witness names both actual edges");
        }
        const auto justTouch = c::makeMeridianProfile(section(length, {od}, {idAtOffset(0.)}));
        check(!justTouch.profile && (issue(justTouch, Issue::WallContact) || issue(justTouch, Issue::WallUncertain)),
              "zero interior radial gap must not pass even at last-bit arithmetic boundary");
        const auto crosses = c::makeMeridianProfile(section(length, {od}, {idAtOffset(delta)}));
        check(!crosses.profile && issue(crosses, Issue::WallContact),
              "small genuine interior interference is found despite both end gaps");
    };
    assertWallExtremum(4., line(0.,16.25,-4.,13.25),
        [&](double fit) { return circularBranch(0., 10. + fit, 5., 0., -4., 1.); }, -3.);
    assertWallExtremum(2., circularBranch(-2., 10., 5., 0., -2., 1.),
        [&](double fit) { return circularBranch(-1., 10. + 2. * std::sqrt(2.) + fit, 2., 0., -2., 1.); }, -1. / 3.);
    assertWallExtremum(2., circularBranch(-2., 20., 5., 0., -2., -1.),
        [&](double fit) { return circularBranch(-1., 20. - 4. * std::sqrt(3.) + fit, 2., 0., -2., 1.); }, -9. / 7.);
    const auto parallel = c::makeMeridianProfile(section(2., {circularBranch(-1., 12., 5., 0., -2., 1.)},
                                                              {circularBranch(-1., 11.5, 5., 0., -2., 1.)}));
    check(certified(parallel) && parallel.profile->minimumWall().has_value(),
          "identical circle abscissae and radii avoid an undefined stationary division");
    if (parallel.profile && parallel.profile->minimumWall())
        checkNear(parallel.profile->minimumWall()->radialWall, .5, "parallel branch clearance is constant");
}
