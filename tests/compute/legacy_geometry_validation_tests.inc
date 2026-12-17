void legacyGeometryValidation()
{
    using Field = c::SleeveGeometryField;
    using Reason = c::SleeveGeometryReason;
    const auto expect = [](const auto& issues, const auto& expected)
    {
        check(issues.size() == expected.size(), "legacy sleeve issue count");
        for (std::size_t i = 0; i < std::min(issues.size(), expected.size()); ++i)
            check(issues[i].reason == expected[i].first && issues[i].field == expected[i].second,
                  "legacy sleeve issue reason, field and ordering");
    };

    c::SleeveStockInput sleeve{};
    sleeve.length = {116., -1., 0.};
    sleeve.boreDiameter = {47.3, 0., 1.};
    sleeve.counterboreDiameter = {75., 0., .74};
    sleeve.flangeDiameter = {120., -.87, 0.};
    sleeve.counterboreDepth = {28., -.18, .18};
    sleeve.bodyDiameter = {100., -.2, 0.};
    sleeve.flangeWidth = {12., -.4, .2};
    check(c::sleeveNominalGeometryIssues(sleeve).empty(), "working sleeve is nominally possible");
    check(c::sleeveToleranceGeometryIssues(sleeve).empty(), "working sleeve fits its tolerance envelope");
    check(c::sleeveFinishingGeometryIssues(sleeve, 39.2).empty(), "working sleeve leaves enough finish and rear clearance");
    check(c::sleeveDrawableGeometry(sleeve), "working sleeve geometry is drawable");

    constexpr std::array nominal{
        std::pair{Reason::FlangeNotShorterThanPart, Field::FlangeWidth},
        std::pair{Reason::CounterboreNotShallowerThanPart, Field::CounterboreDepth},
        std::pair{Reason::BodyNotSmallerThanFlange, Field::BodyDiameter},
        std::pair{Reason::BoreNotSmallerThanCounterbore, Field::CounterboreDiameter},
        std::pair{Reason::BoreNotSmallerThanBody, Field::BoreDiameter},
        std::pair{Reason::CounterboreNotSmallerThanFlange, Field::CounterboreDiameter},
        std::pair{Reason::CounterboreNotSmallerThanBodyPastFlange, Field::CounterboreDiameter},
    };
    auto invalidNominal = sleeve;
    invalidNominal.length = invalidNominal.flangeWidth = invalidNominal.counterboreDepth = {10.};
    invalidNominal.boreDiameter = invalidNominal.counterboreDiameter = invalidNominal.flangeDiameter =
        invalidNominal.bodyDiameter = {30.};
    expect(c::sleeveNominalGeometryIssues(invalidNominal), nominal);

    constexpr std::array toleranced{
        std::pair{Reason::TolerancedFlangeNotShorterThanPart, Field::FlangeWidth},
        std::pair{Reason::TolerancedCounterboreNotShallowerThanPart, Field::CounterboreDepth},
        std::pair{Reason::TolerancedBodyNotSmallerThanFlange, Field::BodyDiameter},
        std::pair{Reason::TolerancedBoreNotSmallerThanCounterbore, Field::CounterboreDiameter},
        std::pair{Reason::BodyWallBelowMinimum, Field::BoreDiameter},
        std::pair{Reason::FlangeWallBelowMinimum, Field::CounterboreDiameter},
        std::pair{Reason::BodyCounterboreWallBelowMinimum, Field::CounterboreDiameter},
    };
    auto invalidTolerance = sleeve;
    invalidTolerance.length = {20., -10., 0.};
    invalidTolerance.flangeWidth = {10., 0., 1.};
    invalidTolerance.counterboreDepth = {9., 0., 2.};
    invalidTolerance.flangeDiameter = {40.};
    invalidTolerance.bodyDiameter = {30., -5., 10.};
    invalidTolerance.boreDiameter = {15., 0., 5.};
    invalidTolerance.counterboreDiameter = {20., 0., 15.};
    check(c::sleeveNominalGeometryIssues(invalidTolerance).empty(), "nominal validity is not tolerance validity");
    expect(c::sleeveToleranceGeometryIssues(invalidTolerance), toleranced);
    check(!c::sleeveDrawableGeometry(invalidTolerance), "invalid size envelope is not drawable");

    constexpr std::array finishing{
        std::pair{Reason::OutsideShoulderLacksFlat, Field::BodyDiameter},
        std::pair{Reason::InsideShoulderLacksFlat, Field::CounterboreDiameter},
        std::pair{Reason::SecondSetupTailTooShort, Field::Length},
        std::pair{Reason::BodyStraightTooShort, Field::FlangeWidth},
        std::pair{Reason::FlangeWidthTooSmallForFillet, Field::FlangeWidth},
        std::pair{Reason::CounterboreTooShallowForFillet, Field::CounterboreDepth},
    };
    auto invalidFinish = sleeve;
    invalidFinish.length = {1.};
    invalidFinish.flangeWidth = invalidFinish.counterboreDepth = {.5};
    invalidFinish.flangeDiameter = {31.001};
    invalidFinish.bodyDiameter = {30.};
    invalidFinish.counterboreDiameter = {20.001};
    invalidFinish.boreDiameter = {19.};
    expect(c::sleeveFinishingGeometryIssues(invalidFinish, 0.), finishing);

    auto edge = sleeve;
    edge.length = {60.};
    edge.flangeDiameter = {60.};
    edge.bodyDiameter = {40.};
    edge.boreDiameter = {34. + 1.5e-8};
    edge.counterboreDiameter = {44.};
    edge.flangeWidth = {10.};
    edge.counterboreDepth = {5.};
    check(c::sleeveToleranceGeometryIssues(edge).empty(), "manufacturing minimum wall uses radial epsilon");
    check(!c::sleeveDrawableGeometry(edge), "drawing threshold keeps its different diametric epsilon");
    edge.boreDiameter = {30.};
    edge.counterboreDiameter = {38.};
    edge.counterboreDepth = {10. - .5e-8};
    check(c::sleeveDrawableGeometry(edge), "depth strictly below flange width still draws");
    expect(c::sleeveToleranceGeometryIssues(edge), std::array{toleranced.back()});
    edge.counterboreDepth = {10.};
    check(!c::sleeveDrawableGeometry(edge), "an exactly aligned counterbore must leave the body wall even in drawing");
    edge.counterboreDiameter = {40.};
    expect(c::sleeveNominalGeometryIssues(edge), std::array{nominal.back()});

    edge.flangeDiameter = {41.002};
    edge.counterboreDiameter = {31.002};
    edge.flangeWidth = edge.counterboreDepth = {.501};
    check(c::sleeveFinishingGeometryIssues(edge, 55.).empty(), "exact 0.001 mm flats and 5 mm tail stay accepted");
    check(c::sleeveDrawableGeometry(edge), "width and depth just above .5 mm still draw");
    edge.flangeWidth = {.5};
    check(!c::sleeveDrawableGeometry(edge), "draw must retain a strict flange-width threshold");
}
