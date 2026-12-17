// Independent analytic fixtures; included by compute_tests.cpp after meridian_curve.h.
// Axis order is (Z,R), positive sweep is counter-clockwise, R is physical radius.
void meridianCurves()
{
    using Arc = c::MeridianArc;
    using Line = c::MeridianLine;
    using Error = c::MeridianCurveError;
    constexpr double tol = 1.e-8;
    const double pi = std::acos(-1.);
    const double q5 = 5. / std::sqrt(2.);
    const double q10 = 10. / std::sqrt(2.);
    const double q2 = 2. / std::sqrt(2.);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();

    const auto nearPoint = [](c::Point p, c::Point expected, std::string_view what)
    {
        checkNear(p.z, expected.z, what);
        checkNear(p.r, expected.r, what);
    };
    const auto nearBounds = [](const c::MeridianCurve& curve, c::MeridianBounds expected,
                               std::string_view what)
    {
        const auto got = c::meridianBounds(curve);
        checkNear(got.minZ, expected.minZ, what);
        checkNear(got.maxZ, expected.maxZ, what);
        checkNear(got.minR, expected.minR, what);
        checkNear(got.maxR, expected.maxR, what);
    };
    const auto expectError = [](const c::MeridianCurve& curve, Error expected, double tolerance,
                                std::string_view what)
    {
        check(c::validateMeridianCurve(curve, tolerance) == expected, what);
    };

    const Line approach{{-5., 6.}, {-5., 10.}};
    const Line follow{{-10., 15.}, {-18., 15.}};
    const Arc quarter{{-5., 10.}, {-10., 15.}, {-10., 10.}, pi / 2.};
    check(!c::validateMeridianCurve(approach) && !c::validateMeridianCurve(follow) &&
          !c::validateMeridianCurve(quarter), "line-arc-line fixture is valid geometry");
    nearPoint(c::pointAt(approach, 0.25), {-5., 7.}, "line fraction, not diameter");
    nearBounds(approach, {-5., -5., 6., 10.}, "line axial and radial box");
    check(c::pointAt(quarter, 0.) == quarter.from && c::pointAt(quarter, 1.) == quarter.to,
          "stored arc endpoints are returned exactly");
    nearPoint(c::pointAt(quarter, 0.5), {-10. + q5, 10. + q5}, "quarter arc midpoint");
    nearBounds(quarter, {-10., -5., 10., 15.}, "quarter excludes other three quadrants");

    const Arc major{quarter.from, quarter.to, quarter.center, -3. * pi / 2.};
    check(!c::validateMeridianCurve(major), "same endpoint pair permits clockwise major sweep");
    nearPoint(c::pointAt(major, 0.5), {-10. - q5, 10. - q5}, "major arc not shorter opposite branch");
    nearBounds(major, {-15., -5., 5., 15.}, "clockwise major sweep includes interior min Z and R");

    const Arc wrap{{-20. + q10, 20. - q10}, {-20. + q10, 20. + q10},
                   {-20., 20.}, pi / 2.};
    check(!c::validateMeridianCurve(wrap), "sweep wraps through +Z even when end angle is smaller");
    nearPoint(c::pointAt(wrap, 0.5), {-10., 20.}, "wrap midpoint on positive Z cardinal");
    nearBounds(wrap, {-20. + q10, -10., 20. - q10, 20. + q10},
               "interior maximum Z, not endpoint-only rectangle");
    const Arc reverseWrap{wrap.to, wrap.from, wrap.center, -pi / 2.};
    check(!c::validateMeridianCurve(reverseWrap), "negative short sweep can wrap through +Z");
    nearBounds(reverseWrap, {-20. + q10, -10., 20. - q10, 20. + q10},
               "reverse wrap has the same analytic bounds");
    const Arc negativeZ{{-10. - q5, 10. + q5}, {-10. - q5, 10. - q5},
                        {-10., 10.}, pi / 2.};
    nearBounds(negativeZ, {-15., -10. - q5, 10. - q5, 10. + q5},
               "interior minimum Z does not add the nontraversed min/max R cardinals");

    // A bounding box may include a critical angle only on the represented sweep.
    // These ends differ by 0.0002 rad; their radii are equally below the maximum.
    const double cap = 1.e-4;
    const Arc missesTop{quarter.from, {-10. + 5. * std::sin(cap), 10. + 5. * std::cos(cap)},
                        quarter.center, pi / 2. - cap};
    const Arc passesTop{quarter.from, {-10. - 5. * std::sin(cap), 10. + 5. * std::cos(cap)},
                        quarter.center, pi / 2. + cap};
    check(!c::validateMeridianCurve(missesTop) && !c::validateMeridianCurve(passesTop),
          "two close endpoint fits can straddle an extremum");
    nearBounds(missesTop, {-10. + 5. * std::sin(cap), -5., 10., 10. + 5. * std::cos(cap)},
               "arc ending before cardinal must not include it");
    nearBounds(passesTop, {-10. - 5. * std::sin(cap), -5., 10., 15.},
               "arc ending after cardinal must include interior maximum");
    check(!c::validateMeridianCurve(Line{{0.,0.}, {-40.,0.}}),
          "the axial closing segment on R zero is legal for a solid contour");

    const Arc above{{-6., 1.}, {-10., 1.}, {-8., 1.}, pi};
    const Arc crossing{above.from, above.to, above.center, -pi};
    check(!c::validateMeridianCurve(above), "upper semicircle stays above the axis");
    expectError(crossing, Error::AxisCrossing, tol, "two positive endpoints hide an axis crossing");
    nearBounds(above, {-10., -6., 1., 3.}, "upper semicircle contains interior max R");

    const Arc tangent{{-6., 2.}, {-10., 2.}, {-8., 2.}, -pi};
    check(!c::validateMeridianCurve(tangent), "interior touch at R zero is not a crossing");
    nearPoint(c::pointAt(tangent, 0.5), {-8., 0.}, "touching axis at middle of valid sweep");
    nearBounds(tangent, {-10., -6., 0., 2.}, "axis touch attained at analytic radial minimum");
    auto raised = tangent;
    auto lowered = tangent;
    raised.from.r += 4. * tol; raised.to.r += 4. * tol; raised.center.r += 4. * tol;
    lowered.from.r -= 4. * tol; lowered.to.r -= 4. * tol; lowered.center.r -= 4. * tol;
    check(!c::validateMeridianCurve(raised, tol), "the near-axis sweep stays on its positive side");
    expectError(lowered, Error::AxisCrossing, tol, "the near-axis sweep crosses on its negative side");

    const double lastPositiveCenter = std::nextafter(2., 0.);
    const Arc lastBitBelow{{-6., lastPositiveCenter}, {-10., lastPositiveCenter},
                           {-8., lastPositiveCenter}, -pi};
    expectError(lastBitBelow, Error::AxisCrossing, tol,
                "endpoint tolerance cannot excuse even the smallest represented R-axis crossing");

    const Arc centerBelow{{-8. + q2, -1. + q2}, {-8. - q2, -1. + q2}, {-8., -1.}, pi / 2.};
    check(!c::validateMeridianCurve(centerBelow), "circle center below R=0 alone is not a crossing");
    nearBounds(centerBelow, {-8. - q2, -8. + q2, -1. + q2, 1.},
               "subarc remains above zero even though full circle crosses the axis");

    for (const double sign : {-1., 1.})
    {
        auto near = quarter;
        near.to.r += sign * (tol / 4.);
        check(!c::validateMeridianCurve(near, tol), "radial discrepancy lies within declared mm tolerance");
        check(c::pointAt(near, 1.) == near.to, "accepted near-fit retains authoritative stored endpoint");
        auto far = quarter;
        far.to.r += sign * (4. * tol);
        expectError(far, Error::RadiusMismatch, tol, "radial discrepancy outside tolerance is not snapped");

        // Both locations are exactly on the intended circle, but only one is near enough to the
        // end of the directed quarter sweep. A radius-only test passes both incorrectly.
        const double a = pi / 2. + sign * tol / 20.;
        const double b = pi / 2. + sign * (4. * tol) / 5.;
        auto nearAngle = quarter;
        nearAngle.to = {-10. + 5. * std::cos(a), 10. + 5. * std::sin(a)};
        check(!c::validateMeridianCurve(nearAngle, tol), "same-radius near endpoint fits axial and radial closure");
        auto farAngle = quarter;
        farAngle.to = {-10. + 5. * std::cos(b), 10. + 5. * std::sin(b)};
        expectError(farAngle, Error::EndpointMismatch, tol,
                    "equal radius cannot conceal the wrong end of a signed sweep");
    }

    // A tolerated stored endpoint and the limit of the represented arc can differ.
    // The box must include the actual interior approaching its end, as well as
    // the reported endpoint at t=1. Neither is necessarily a cardinal in Z.
    auto insetEnd = quarter;
    insetEnd.to.z += tol / 4.;
    check(!c::validateMeridianCurve(insetEnd, tol), "near-fit endpoint is valid before taking bounds");
    nearBounds(insetEnd, {-10., -5., 10., 15.}, "bbox encloses analytic endpoint limit of a near-fit arc");
    const auto justInside = c::pointAt(insetEnd, 1. - 1.e-10);
    check(justInside.z >= c::meridianBounds(insetEnd).minZ,
          "valid near-fit interior point may not lie beyond its own box");
    auto outsetEnd = quarter;
    outsetEnd.to.z -= tol / 4.;
    check(!c::validateMeridianCurve(outsetEnd, tol), "equally close protruding endpoint is also valid");
    nearBounds(outsetEnd, {-10. - tol / 4., -5., 10., 15.},
               "bbox includes the exact stored endpoint even beyond the analytic limit");

    expectError(Line{{-3., 2.}, {-3., 2.}}, Error::DegenerateLine, tol, "line must not collapse");
    expectError(Line{{-3., 2.}, {-1., -2.}}, Error::AxisCrossing, tol, "line cannot cross the axis");
    expectError(Line{{0., 1.}, {inf, 1.}}, Error::NonFinite, tol, "non-finite line endpoint");
    expectError(Arc{quarter.from, quarter.to, {nan, 10.}, pi / 2.},
                Error::NonFinite, tol, "non-finite arc center");
    expectError(Arc{quarter.from, quarter.to, quarter.center, inf},
                Error::NonFinite, tol, "non-finite arc sweep");
    expectError(Arc{quarter.from, quarter.to, quarter.from, pi / 2.},
                Error::ZeroRadius, tol, "positive sweep cannot manufacture a radius at its start");
    expectError(Arc{quarter.from, quarter.to, quarter.center, 0.},
                Error::InvalidSweep, tol, "zero sweep is not a circular arc");
    expectError(Arc{quarter.from, quarter.to, quarter.center, 2. * pi},
                Error::InvalidSweep, tol, "full turn outside single directed span");
    expectError(Arc{quarter.from, quarter.to, quarter.center, -3. * pi},
                Error::InvalidSweep, tol, "multi-turn long sweep is not normalized silently");
    check(c::validateMeridianCurve(Arc{quarter.from, quarter.from, quarter.center, pi / 2.}).has_value(),
          "a distinct-endpoint circular span cannot be silently closed on itself");
    expectError(quarter, Error::InvalidTolerance, -tol, "negative tolerance is rejected explicitly");
    expectError(quarter, Error::InvalidTolerance, nan, "NaN tolerance cannot bypass a consistency check");

    const auto reversed = c::reverseMeridianCurve(quarter);
    const auto mirror = c::mirrorMeridianCurve(quarter, 20.);
    const auto reflectedAndReversed = c::reverseMeridianCurve(mirror);
    const auto* reverseArc = std::get_if<Arc>(&reversed);
    const auto* mirrorArc = std::get_if<Arc>(&mirror);
    const auto* combinedArc = std::get_if<Arc>(&reflectedAndReversed);
    check(reverseArc && mirrorArc && combinedArc, "orientation transforms preserve true arcs");
    if (reverseArc && mirrorArc && combinedArc)
    {
        check(reverseArc->from == quarter.to && reverseArc->to == quarter.from &&
              reverseArc->center == quarter.center && reverseArc->signedSweepRadians == -pi / 2.,
              "path reversal swaps endpoints, not centers");
        check(mirrorArc->from == c::Point{-15., 10.} && mirrorArc->to == c::Point{-10., 15.} &&
              mirrorArc->center == c::Point{-10., 10.} && mirrorArc->signedSweepRadians == -pi / 2.,
              "working-datum reflection maps both endpoints and retains their order");
        check(combinedArc->from == mirrorArc->to && combinedArc->to == mirrorArc->from &&
              combinedArc->signedSweepRadians == pi / 2.,
              "reflection plus traversal reversal changes sweep sign twice");
        check(!c::validateMeridianCurve(reversed) && !c::validateMeridianCurve(mirror) &&
              !c::validateMeridianCurve(reflectedAndReversed), "all orientation witnesses remain valid");
        nearBounds(reversed, {-10., -5., 10., 15.}, "reversal retains bounds");
        nearBounds(mirror, {-15., -10., 10., 15.}, "reflected box swaps Z extrema, not R");
        nearPoint(c::pointAt(reversed, 0.25), c::pointAt(quarter, 0.75),
                  "traversal parameter complements under reversal");
        nearPoint(c::pointAt(mirror, 0.5), {-10. - q5, 10. + q5},
                  "reflection mirrors the interior, not only endpoints");
        nearPoint(c::pointAt(c::mirrorMeridianCurve(quarter, 22.), 0.5), {-12. - q5, 10. + q5},
                  "physical datum reflection translates a nonsymmetric center");
    }

    // This is analytic tangency of adjoining primitives, not an assertion of a chain validator.
    // Actual chain capability and any machining admission must be tested at their own boundary.
    const auto begin = c::pointAt(quarter, 1.e-6);
    const auto end = c::pointAt(quarter, 1. - 1.e-6);
    check(approach.to == quarter.from && quarter.to == follow.from &&
          begin.r > quarter.from.r && std::abs(begin.z - quarter.from.z) < 1.e-10 &&
          end.z > quarter.to.z && std::abs(end.r - quarter.to.r) < 1.e-10,
          "known tangent line-arc-line joins follow +R then -Z without a gap");
    const Line opposite{{-5., 12.}, quarter.from};
    check(opposite.to == approach.to && opposite.from.r > opposite.to.r &&
          begin.r > opposite.to.r, "continuous but oppositely directed join is not the tangent path");
}
