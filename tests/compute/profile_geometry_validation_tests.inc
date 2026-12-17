void profileGeometryValidation()
{
    using Reason = c::GeometryIssueReason;
    using Side = c::GeometryEdge;
    const auto chamfers = [](const c::ProfileGeometry& profile, bool calculated = false)
    {
        std::vector<c::GeometryIssue> result;
        c::visitProfileChamferIssues(profile, calculated, [&](const auto& issue) { result.push_back(issue); });
        return result;
    };
    const auto tolerances = [](const c::ProfileGeometry& profile, bool prior = false)
    {
        std::vector<c::GeometryIssue> result;
        c::visitProfileToleranceIssues(profile, prior, [&](const auto& issue) { result.push_back(issue); });
        return result;
    };

    c::ProfileGeometry solid{{{"a", {40.}, {10., -1., -1.}, {5., 1.}, {4., 1.}}}, {}, false, {}};
    check(chamfers(solid).empty(), "both chamfers fit the nominal land");
    const auto aim = chamfers(solid, true);
    check(aim.size() == 1 && aim[0].reason == Reason::ChamferConsumesLand && aim[0].surfaceId == "a" &&
              aim[0].edge == Side::Both && aim[0].length == 9.,
          "the same chamfers consume the aim length exactly, on both edges");
    auto malformed = solid;
    malformed.outer[0].frontChamfer = {0., 1.};
    malformed.outer[0].backChamfer = {-1., -1.};
    const auto malformedIssues = chamfers(malformed);
    check(malformedIssues.size() == 1 && malformedIssues[0].reason == Reason::InvalidChamferLegs &&
              malformedIssues[0].edge == Side::Front,
          "one diagnostic at the front when both leg pairs are invalid");

    auto solidAxis = solid;
    solidAxis.outer[0].diameter = {40., -1., -1.};
    solidAxis.outer[0].frontChamfer = {2., 19.75};
    solidAxis.outer[0].backChamfer = {};
    check(chamfers(solidAxis).empty(), "nominal chamfer does not touch the axis");
    const auto axis = tolerances(solidAxis);
    check(axis.size() == 1 && axis[0].reason == Reason::TolerancedChamferAtAxis,
          "minimum solid radius does reach the axis under tolerance");
    solidAxis.outer[0].frontChamfer.radial = 20.;
    const auto noFlat = chamfers(solidAxis);
    check(noFlat.size() == 1 && noFlat[0].reason == Reason::ChamferLeavesNoFlat && noFlat[0].edge == Side::Front,
          "the nominal chamfer must leave a flat at the end");

    c::ProfileGeometry clash{{{"od", {40.}, {10.}, {1., .6}, {}}},
                              {{"id", {39.}, {10.}, {1., .5}, {}}}, false, {}};
    const auto bothSlopes = chamfers(clash);
    check(bothSlopes.size() == 1 && bothSlopes[0].reason == Reason::ChamferIntersectsWall &&
              bothSlopes[0].surfaceId == "id" && bothSlopes[0].edge == Side::Front,
          "first contour intersection is assigned to the inner chamfer when both are active");
    if (!bothSlopes.empty())
        checkNear(bothSlopes[0].radialWall, -.6, "at the entry outer radius 19.4 meets bore radius 20");
    clash.inner[0].frontChamfer = {};
    const auto oneSlope = chamfers(clash);
    check(oneSlope.size() == 1 && oneSlope[0].reason == Reason::ChamferIntersectsWall &&
              oneSlope[0].surfaceId == "od" && oneSlope[0].edge == Side::Front,
          "without an inner chamfer assign the collision to the outer slope");

    c::ProfileGeometry lostWall{{{"od", {40., -.4, 0.}, {10.}, {2., .4}, {}}},
                                 {{"id", {38., 0., .4}, {10.}, {2., .3}, {}}}, false, {}};
    check(chamfers(lostWall).empty(), "nominal front slopes leave .3 mm wall");
    const auto toleranceLoss = tolerances(lostWall);
    check(toleranceLoss.size() == 1 && toleranceLoss[0].reason == Reason::TolerancedChamferIntersectsWall &&
              toleranceLoss[0].surfaceId == "id" && toleranceLoss[0].edge == Side::Front,
          "the largest permitted bore and smallest outside radius lose their front wall");
    if (!toleranceLoss.empty())
    {
        checkNear(toleranceLoss[0].radialWall, .6, "diametric limits leave .6 mm radial wall");
        checkNear(toleranceLoss[0].radialLoss, .7, "two chamfer legs remove .7 mm radial wall");
    }
    check(tolerances(lostWall, true).empty(), "prior errors suppress tentative chamfer tolerance diagnostics");

    c::ProfileGeometry joint{{{"od1", {60.}, {40.}, {}, {}}, {"od2", {80.}, {60.}, {}, {}}},
                              {{"id1", {50.}, {40.}, {}, {}}, {"id2", {62.}, {60.}, {}, {}}}, false, {}};
    for (const bool flip : {false, true})
    {
        auto setup = joint;
        if (flip)
        {
            std::reverse(setup.outer.begin(), setup.outer.end());
            std::reverse(setup.inner.begin(), setup.inner.end());
            setup.firstEndLeft = true;
        }
        const auto noBridge = tolerances(setup, true);
        check(noBridge.size() == 1 && noBridge[0].reason == Reason::TolerancedShoulderWithoutWall &&
                  noBridge[0].surfaceId == "id2" && noBridge[0].radialWall == -1.,
              "shared shoulder fails in both orientations even when prior issues exist");
        (flip ? setup.inner.front() : setup.inner.back()).diameter.nominal = 59.999;
        check(tolerances(setup).empty(), "a positive half-micron bridge remains valid");
    }

    c::ProfileGeometry decimal{{{"o", {60., -.019, .019}, {50.}, {}, {}}},
                                {{"i", {59.980, -.001, .001}, {50.}, {}, {}}}, false, {}};
    const auto exactWall = tolerances(decimal);
    check(exactWall.size() == 1 && exactWall[0].reason == Reason::TolerancedBoreIntersectsOutside &&
              exactWall[0].radialWall == 0.,
          "decimal diameters exactly 59.981 mm cannot yield a roundoff wall");
    decimal.inner[0].diameter.nominal = 59.979;
    check(tolerances(decimal).empty(), "genuinely positive decimal wall stays accepted");

    c::ProfileGeometry closure{{{"od", {40.}, {100., -5., 0.}, {}, {}}},
                                {{"deep", {42.}, {90., 0., 5.}, {}, {}}, {"end", {20.}, {10.}, {}, {}}},
                                false, "not present"};
    const auto closing = tolerances(closure);
    check(closing.size() == 2 && closing[0].reason == Reason::ClosingBoreConsumesLength &&
              closing[0].surfaceId == "end" && closing[0].minimumLength == 95. &&
              closing[0].maximumDepth == 95. && closing[0].length == 0. &&
              closing[1].reason == Reason::TolerancedBoreIntersectsOutside,
          "missing closing ID falls back to far land, positive remaining length required before wall issues");

    auto duplicate = closure;
    duplicate.outer[0].diameter = {70.};
    duplicate.derivedBoreId = "deep";
    duplicate.inner[1].id = "deep";
    duplicate.inner[1].length = {120.};
    check(tolerances(duplicate).empty(), "legacy duplicate closing IDs are both excluded from independent depths");

    auto lateFailure = joint;
    lateFailure.inner[0].diameter = {62.};
    lateFailure.outer[1].diameter = {100001.};
    std::vector<c::GeometryIssue> emitted;
    bool failed = false;
    try
    {
        c::visitProfileToleranceIssues(lateFailure, false, [&](const auto& issue) { emitted.push_back(issue); });
    }
    catch (const std::invalid_argument&)
    {
        failed = true;
    }
    check(failed && !emitted.empty() && emitted.front().reason == Reason::TolerancedBoreIntersectsOutside,
          "a later out-of-range tolerance does not drop an already emitted diagnostic");
}
