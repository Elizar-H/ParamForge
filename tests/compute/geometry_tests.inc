// Included by compute_tests.cpp after compute/axial_profile.h, inside its anonymous namespace.
void axialProfileGeometry()
{
    const auto verifyContour = [](const c::Outline& actual, const std::vector<c::Point>& points,
                                  const std::vector<std::string>& ids, std::string_view description)
    {
        check(actual.points == points, description);
        check(actual.surfaces == ids, description);
    };

    c::ProfileGeometry part{
        {{"od1", {100.}, {104.}, {}, {}}, {"od2", {120.}, {12.}, {}, {}}},
        {{"id1", {47.3}, {88.}, {}, {}}, {"id2", {75.}, {28.}, {}, {}}},
        false, "id1"};
    const auto outlined = c::profileOutline(part);
    verifyContour(outlined, {{0.,50.},{-104.,50.},{-104.,60.},{-116.,60.},
                            {-116.,37.5},{-88.,37.5},{-88.,23.65},{0.,23.65}},
                  {"od1","od1/shoulder","od2","back","id2","id2/shoulder","id1","front"},
                  "independent STEP sleeve points, oriented inner loop, and physical IDs");
    check(c::sectionProjectionEdges(part) == std::vector<c::Segment>{
        {{0.,23.65},{0.,-23.65}}, {{-88.,23.65},{-88.,-23.65}}, {{-116.,37.5},{-116.,-37.5}}},
          "full axial section projects both openings and the obscured inner shoulder");
    check(!c::isSelectableSurface(false, -104., -104.) && c::isSelectableSurface(true, -116., -116.) &&
          c::isSelectableSurface(false, 0., -104.), "radial shoulders are not the neck; end faces are selectable");
    check(c::isSelectableSurface(false, -104., std::nextafter(-104., 0.)),
          "selectability is exact axial equality, not an approximate window");

    part.outer[0].length = {104., -2., 0.};
    part.inner[1].length = {28., 0., 2.};
    checkNear(c::axialTotal(part), 116., "nominal length is unchanged");
    checkNear(c::axialTotal(part, true), 115., "working target comes from the outer chain");
    check(c::axialSpan(part, "id1") == std::pair{0., 86.} && c::axialSpan(part, "id2") == std::pair{86., 115.},
          "through bore closes remaining target length at the working face");
    check(c::axialSpan(part, "missing") == std::pair{0., 0.}, "missing surface has zero span");
    verifyContour(c::profileOutline(part, true), {{0.,50.},{-103.,50.},{-103.,60.},{-115.,60.},
                                                 {-115.,37.5},{-86.,37.5},{-86.,23.65},{0.,23.65}},
                  {"od1","od1/shoulder","od2","back","id2","id2/shoulder","id1","front"},
                  "aim outline follows altered outer length and the dependent bore");

    auto reversed = part;
    std::reverse(reversed.outer.begin(), reversed.outer.end());
    std::reverse(reversed.inner.begin(), reversed.inner.end());
    reversed.firstEndLeft = true;
    check(c::axialSpan(reversed, "id2") == std::pair{0., 29.} &&
          c::axialSpan(reversed, "id1") == std::pair{29., 115.}, "same physical bore is derived after orientation flip");
    const auto flipped = c::profileOutline(reversed, true);
    verifyContour(flipped, {{0.,60.},{-12.,60.},{-12.,50.},{-115.,50.},
                           {-115.,23.65},{-29.,23.65},{-29.,37.5},{0.,37.5}},
                  {"od2","od1/shoulder","od1","back","id1","id2/shoulder","id2","front"},
                  "reversed outward/inner chains mirror axial positions without swapping IDs");
    reversed.derivedBoreId = "unknown";
    check(c::axialSpan(reversed, "id2") == std::pair{0., 27.} &&
          c::axialSpan(reversed, "id1") == std::pair{27., 115.}, "legacy missing ID uses the left-side rule");
    part.derivedBoreId.clear();
    check(c::axialSpan(part, "id1") == std::pair{0., 88.} && c::axialSpan(part, "id2") == std::pair{88., 115.},
          "legacy right-side fallback derives the final land");

    auto equal = part;
    equal.outer[0].diameter = {100.};
    equal.outer[1].diameter = {100.};
    const auto duplicate = c::profileOutline(equal);
    check(duplicate.points.size() == 8 && duplicate.points[1] == duplicate.points[2] &&
          duplicate.surfaces[0] == "od1" && duplicate.surfaces[1] == "od2/shoulder" &&
          duplicate.surfaces[2] == "od2", "retain duplicate zero-area vertex and both OD pick IDs");
    equal.outer[0].diameter = {60., 0., 1.};
    equal.outer[1].diameter = {61., -1., 0.};
    const auto tiedNominal = c::profileOutline(equal);
    check(tiedNominal.points.size() == 8 && tiedNominal.points[1].r == 30. &&
          tiedNominal.points[2].r == 30.5 && tiedNominal.surfaces[1] == "od2/shoulder",
          "nominal view classifies the shoulder using equal aims, not unequal nominal radii");

    const c::ProfileGeometry chamfer{
        {{"outer", {60.}, {10.}, {1.,.5}, {2.,1.}}},
        {{"inner", {20.}, {10.}, {1.,.5}, {2.,1.}}}, false, {}};
    verifyContour(c::profileOutline(chamfer),
                  {{0.,29.5},{-1.,30.},{-8.,30.},{-10.,29.},{-10.,11.},{-8.,10.},{-1.,10.},{0.,10.5}},
                  {"outer/frontChamfer","outer","outer/backChamfer","back",
                   "inner/backChamfer","inner","inner/frontChamfer","front"},
                  "outer/inner chamfer legs and physical end names have opposite traversal");
    check(c::sectionProjectionEdges(chamfer) == std::vector<c::Segment>{
        {{0.,10.5},{0.,-10.5}},{{-1.,10.},{-1.,-10.}},{{-8.,10.},{-8.,-10.}},{{-10.,11.},{-10.,-11.}}},
          "projection includes both chamfer tangencies and rim depths");
    auto solid = chamfer;
    solid.inner.clear();
    const auto solidOutline = c::profileOutline(solid);
    check(solidOutline.points.size() == 6 && solidOutline.points[4] == c::Point{-10.,0.} &&
          solidOutline.points[5] == c::Point{0.,0.} && c::sectionProjectionEdges(solid).empty(),
          "solid profiles close on the axis and never project a bore");
    check(c::profileOutline(c::ProfileGeometry{}).points.empty(), "invalid empty outer chain yields no profile");

    c::ProfileGeometry nearRing{{}, {{"a",{40.},{10.},{},{}},{"b",{40.+6.e-12},{10.},{},{}}}, false, {}};
    check(c::sectionProjectionEdges(nearRing).size() == 2, "relative fuzzy match suppresses redundant bore ring");
    nearRing.inner[1].diameter.nominal = 40. + 6.e-11;
    check(c::sectionProjectionEdges(nearRing).size() == 3, "larger difference yields an intermediate projected ring");
    nearRing.inner[0].diameter.nominal = 0.;
    nearRing.inner[1].diameter.nominal = 1.e-16;
    const auto nonzeroRing = c::sectionProjectionEdges(nearRing);
    check(nonzeroRing.size() == 2 && nonzeroRing.front().from.z == -10. && nonzeroRing.front().from.r > 0.,
          "a tiny nonzero bore is not relatively equal to zero");

    const c::SleeveGeometry legacy{116.,120.,100.,47.3,75.,12.,28.};
    verifyContour(c::sleeveOutline(legacy),
                  {{0.,60.},{-12.,60.},{-12.,50.},{-116.,50.},{-116.,23.65},{-28.,23.65},{-28.,37.5},{0.,37.5}},
                  {"flangeDiameter","bodyDiameter/shoulder","bodyDiameter","back","boreDiameter",
                   "counterboreDiameter/shoulder","counterboreDiameter","front"},
                  "fixed legacy sleeve has its own winding and established persistent identifiers");
    check(c::sectionProjectionEdges(legacy) == std::vector<c::Segment>{
        {{-116.,23.65},{-116.,-23.65}},{{-28.,23.65},{-28.,-23.65}},{{0.,37.5},{0.,-37.5}}},
          "legacy projection order remains unchanged");
    verifyContour(c::drilledStock(120.,40.,100.,80.,91.),
                  {{0.,60.},{-100.,60.},{-100.,0.},{-91.,0.},{-80.,20.},{0.,20.}},
                  {"","","","drill/tip","drill",""}, "drilled stock separates tip from hole cylinder");
    check(c::drilledStock(120.,40.,100.,80.,80.).points.empty() &&
          c::drilledStock(120.,40.,100.,80.,100.).points.empty() &&
          c::drilledStock(120.,120.,100.,80.,91.).points.empty(), "reject exactly invalid drill boundaries");
}
