void shoulderFillet()
{
    const c::ProfileGeometry shaft{{{"od1", {36.}, {34.}, {}, {}, 1.5},
                                    {"od2", {54.}, {36.}, {}, {}, 0.}}, {}, false, {}};
    const auto exact = c::filletedShaftMeridian(shaft);
    check(exact && exact->outer().size() == 4, "two cylinders, one arc and one shoulder");
    if (!exact)
        return;
    const auto& quarter = std::get<c::MeridianArc>(exact->outer()[1].curve);
    check(quarter.from == c::Point{-32.5, 18.} && quarter.to == c::Point{-34., 19.5} &&
          quarter.center == c::Point{-32.5, 19.5}, "shoulder is dimensioned to its theoretical plane");
    const auto decoded = c::filletedShaftGeometry(*exact);
    check(decoded && decoded->outer.size() == 2 && decoded->outer[0].length.nominal == 34. &&
          decoded->outer[0].shoulderRadius == 1.5 && c::axialTotal(*decoded) == 70., "exact round trip");
    // A decimal size on the drawing can lie on the exact controller grid
    // even when a floating-point sum of the two operands does not.
    for (double radius : {2.01, 2.135, 8.995, 8.999})
    {
        auto decimal = shaft;
        decimal.outer[0].shoulderRadius = radius;
        const auto shape = c::filletedShaftMeridian(decimal);
        check(bool(shape), "decimal radius does not move a tangent off the grid");
        if (!shape)
            continue;
        const auto& arc = std::get<c::MeridianArc>(shape->outer()[1].curve);
        check(arc.center.z == c::roundTo(-34. + radius) && arc.center.r == c::roundTo(18. + radius),
              "decimal tangent center");
        const auto roundTrip = c::filletedShaftGeometry(*shape);
        check(roundTrip && roundTrip->outer.front().shoulderRadius == radius, "decimal profile round trip");
    }
    auto flipped = shaft;
    std::swap(flipped.outer[0], flipped.outer[1]);
    flipped.firstEndLeft = true;
    const auto reversed = c::filletedShaftMeridian(flipped);
    check(reversed && c::meridianVolume(*reversed) == c::meridianVolume(*exact), "volume independent of clamping end");
    for (const auto& p : {shaft, flipped})
    {
        const auto drawing = c::profileOutline(p);
        int count = 0;
        for (std::size_t j = 0; j < drawing.points.size(); ++j)
        {
            if (drawing.surfaces[j] != "od1/shoulderRadius")
                continue;
            const auto v = drawing.points[j];
            const double z = p.firstEndLeft ? -70. - v.z : v.z;
            checkNear(std::hypot(z + 32.5, v.r - 19.5), 1.5, "display vertices lie on the true quadrant");
            ++count;
        }
        check(count >= 8, "fillet remains a distinct selectable curve from either end");
    }
    const auto rejects = [](const c::ProfileGeometry& p)
    {
        bool invalid = false;
        c::visitProfileChamferIssues(p, false, [&](const auto& issue)
        {
            if (issue.reason == c::GeometryIssueReason::InvalidShoulderFillet)
                invalid = true;
        });
        return invalid;
    };
    check(!rejects(shaft) && !rejects(flipped), "valid in both orientations");
    auto bad = shaft;
    bad.outer[0].shoulderRadius = 9.;
    check(rejects(bad) && !c::filletedShaftMeridian(bad), "shoulder must retain a straight wall");
    bad.outer[0].shoulderRadius = 8.95;
    bad.outer[1].diameter.lower = -.11;
    check(rejects(bad), "worst-case tolerance consumes the wall");
    bad = shaft;
    bad.outer[0].length.lower = -32.5;
    check(rejects(bad), "worst-case tolerance consumes the seat");
    bad = shaft;
    bad.outer[1].frontChamfer = {1., 1.};
    check(rejects(bad) && !c::filletedShaftMeridian(bad), "a chamfer cannot be dropped during reconstruction");
    bad = shaft;
    bad.outer[1].diameter.nominal = 60.;
    bad.outer[0].shoulderRadius = 10.001;
    check(rejects(bad) && !c::filletedShaftMeridian(bad), "enforce the same radius bound on edited parts");

    // Independent check in physical mm. The centre of the insert is displaced
    // from its programmed virtual corner by one nose radius along both axes.
    for (const auto radius : {.401, .6, 1.5, 2., 4.875, 8.9})
        for (const auto allowance : {0., .1, .2, .5, 1.})
        {
            const double stageX = 36. + 2 * allowance;
            const auto pass = c::shoulderPass(36., -34., radius, .4, stageX, -34. + allowance);
            const double q = radius - .4 - allowance;
            checkNear(pass.radius, std::max(q, 0.), "only positive compensated arcs");
            if (pass.radius > 0)
            {
                checkNear(pass.tangentZ + .4, -34. + radius, "tangent position for actual nose centre");
                checkNear(pass.shoulderX / 2 + .4, 18. + radius, "wall position for actual nose centre");
            }
            else
                checkNear(pass.tangentZ, -34. + allowance, "large stock leaves a square rough corner");
            for (int k = 0; k <= 150; ++k)
            {
                const double x = stageX + k * .125;
                const double stop = pass.stopAt(x);
                const double rise = std::max(0., 18. + radius - (x / 2 + .4));
                const double run = std::max(0., -34. + radius - (stop + .4));
                check(stop >= -34. + allowance - 1.e-9, "no stroke past offset shoulder");
                check(q <= 0 || std::hypot(run, rise) <= q + 1.e-8, "no intermediate stroke cuts through the fillet");
                if (q > 0)
                {
                    const double limit = -34. + radius - .4 - std::sqrt(std::max(0., q * q - rise * rise));
                    check(stop - limit < .00101, "round to the first safe micron");
                }
            }
        }
    for (const double nose : {-.1, 0., .4001, 1.5, 1.6})
    {
        bool refused = false;
        try { (void)c::shoulderPass(36., -34., 1.5, nose, 36., -34.); }
        catch (const std::domain_error&) { refused = true; }
        check(refused, "reject oversized or unrepresentable tool noses");
    }
    const std::array<c::ProfileGripLand, 2> seats{{
        {.begin = 0., .end = 26., .diameter = {36.}, .turnedInFirstSetup = true, .shoulderRadius = 1.5},
        {.begin = 26., .end = 63., .diameter = {54.}, .turnedInFirstSetup = true}}};
    const auto setup = c::calculateProfileSetup({.targetLength = 63., .outer = seats});
    check(setup.firstGripLand == 1 && setup.secondClampStart == 26. && setup.secondClampEnd == 51.,
          "24.5 mm of straight seat cannot take a 25 mm grip");
}
