// The mandatory controls below are handwritten wire text plus independent physical
// coordinates. The optional writer cross-check is last and is not their oracle.
void ncCircularVerification()
{
    namespace v = pf::compute::arc_verify;
    using E = v::Error;
    using D = v::Dialect;
    using S = v::Sense;
    using X = v::Extent;
    constexpr std::int64_t tick = 20000;
    const auto p = [](std::int64_t z, std::int64_t r) { return v::Point{z * tick, r * tick}; };
    const double pi = std::acos(-1.);
    const v::Epoch epoch{"010", 7, 2, 1, 100};
    const v::Modes safeModes{true, true, true, true, true, true, true, true, true};
    const v::Envelope roomy{-20 * tick, 4 * tick, 0, 50 * tick};
    const auto input = [&](D dialect) { return v::Context{dialect, epoch, safeModes, roomy, 1200}; };
    const auto one = [](const v::Context& ctx, std::string_view first, std::string_view text,
                        const v::Reference& plan)
    {
        const std::array lines{v::WireLine{text, 15, ctx.active}};
        const std::array expected{plan};
        return v::verifyCandidateArcs(ctx, {first, 14, ctx.active}, lines, expected);
    };
    const auto rejected = [](const v::Result& out, E reason, std::size_t physical,
                             std::optional<int> logical, std::string_view what)
    {
        check(out.failure && out.failure->reason == reason && out.failure->physicalLine == physical &&
              out.failure->logicalN == logical && out.arcs.empty() && out.cutMinutes == 0., what);
    };
    const auto accepted = [&](const v::Result& out, const v::Reference& ref, double expectedAngle,
                              double expectedRadius, std::string_view what)
    {
        check(!out.failure && out.arcs.size() == 1, what);
        if (out.arcs.size() != 1)
            return;
        const auto& a = out.arcs.front();
        check(a.physicalLine == 15 && a.logicalN == ref.logicalN && a.from == ref.from &&
              a.to == ref.to && a.center == ref.center && a.sense == ref.sense && a.extent == ref.extent &&
              a.feedQTicks == ref.feedQTicks && a.tool == ref.epoch.tool && a.corrector == ref.epoch.corrector &&
              a.rpm == ref.epoch.rpm && a.coordinateEpoch == ref.epoch.coordinateEpoch &&
              a.setupId == ref.epoch.setupId && a.transition == ref.transition, what);
        checkNear(a.signedSweepRadians, expectedAngle, what);
        checkNear(a.lengthMm, std::abs(expectedAngle) * expectedRadius, what);
        checkNear(a.cutMinutes, std::abs(expectedAngle) * expectedRadius /
                  (static_cast<double>(ref.feedQTicks) / 10000. * ref.epoch.rpm), what);
        checkNear(out.cutMinutes, a.cutMinutes, what);
    };

    for (D dialect : {D::Axioma67014RelativeIK, D::Siemens840Dsl491RelativeIK})
    {
        const bool axioma = dialect == D::Axioma67014RelativeIK;
        const auto ctx = input(dialect);
        const auto cw = [=](std::string_view suffix)
        {
            return std::string(axioma ? "N140 G191 G02 " : "N140 G2 ") + std::string(suffix);
        };
        const auto ccw = [=](std::string_view suffix)
        {
            return std::string(axioma ? "N140 G191 G03 " : "N140 G3 ") + std::string(suffix);
        };
        constexpr std::string_view prior = "N90 G0 X24 Z0";
        const v::Reference quarter{p(0,12),p(-2,14),p(-2,12),S::Ccw,X::Minor,2000,140,"010.01",epoch};
        const auto quarterWords = ccw("X28 Z-2 I0 K-2 F0.2");
        const auto q = one(ctx, prior, quarterWords, quarter);
        accepted(q, quarter, pi / 2., 2., "manual CCW quarter, zero I and radial center increments");
        if (!q.arcs.empty())
            check(q.arcs.front().radiusSquaredTicks == 1'600'000'000LL,
                  "exact squared radius for 2 mm on the half grid");

        auto major = quarter;
        major.sense = S::Cw;
        major.extent = X::Major;
        const auto majorWords = cw("X28 Z-2 I0 K-2 F0.2");
        accepted(one(ctx, prior, majorWords, major), major, -3. * pi / 2., 2.,
                 "same endpoints and center with opposite direction yield the major arc");
        rejected(one(ctx, prior, majorWords, quarter), E::DifferentToolPath, 15, 140,
                 "same coordinates do not authorize a different sense or extent");
        auto tight = ctx;
        tight.envelope.minR = 11 * tick;
        rejected(one(tight, prior, majorWords, major), E::EnvelopeExceeded, 15, 140,
                 "major arc hits R10 between valid R12 and R14 endpoints");
        accepted(one(tight, prior, quarterWords, quarter), quarter, pi / 2., 2.,
                 "selected shorter branch stays inside identical limits");
        tight = ctx;
        tight.envelope.minZ = -4 * tick + 1;
        rejected(one(tight, prior, majorWords, major), E::EnvelopeExceeded, 15, 140,
                 "major arc also hits the lower Z cardinal between endpoints");

        const v::Reference otherQuarter{p(-2,12),p(0,14),p(-2,14),S::Ccw,X::Minor,2000,140,"010.02",epoch};
        accepted(one(ctx, "N90 G1 X24 Z-2 F.125", ccw("K0 F0.2 I+2 Z0 X28"), otherQuarter),
                 otherQuarter, pi / 2., 2., "mandatory K0, radial positive I, full preceding G1 position");
        const v::Reference diagonal{p(-8,11),p(-1,12),p(-5,15),S::Ccw,X::Minor,2000,140,"010.03",epoch};
        accepted(one(ctx, "N90 G0 X22 Z-8", ccw("X24 Z-1 I4 K3 F0.2"), diagonal),
                 diagonal, pi / 2., 5., "3-4-5 radial and axial center convention");
        const v::Reference reflected{p(-20,12),p(-18,14),p(-18,12),S::Cw,X::Minor,2000,140,"010.04",epoch};
        accepted(one(ctx, "N90 G0 X24 Z-20", cw("X28 Z-18 I0 K2 F.2"), reflected),
                 reflected, -pi / 2., 2., "datum mirror changes centre increment and handedness separately");

        const v::Reference halfUp{p(0,12),p(-4,12),p(-2,12),S::Ccw,X::Semicircle,2000,140,"010.05",epoch};
        auto halfDown = halfUp;
        halfDown.sense = S::Cw;
        accepted(one(ctx, prior, ccw("X24 Z-4 I0 K-2 F0.2"), halfUp), halfUp, pi, 2., "upper exact half turn");
        accepted(one(ctx, prior, cw("X24 Z-4 I0 K-2 F0.2"), halfDown), halfDown, -pi, 2., "lower exact half turn");
        tight = ctx;
        tight.envelope.maxR = 13 * tick;
        rejected(one(tight, prior, ccw("X24 Z-4 I0 K-2 F0.2"), halfUp), E::EnvelopeExceeded, 15, 140,
                 "upper half radius excursion cannot be inferred from its ends");
        accepted(one(tight, prior, cw("X24 Z-4 I0 K-2 F0.2"), halfDown),
                 halfDown, -pi, 2., "same endpoints and length, different swept side");
        const v::Reference lowHalf{p(0,1),p(-4,1),p(-2,1),S::Cw,X::Semicircle,2000,140,"010.06",epoch};
        rejected(one(ctx, "N90 G0 X2 Z0", cw("X2 Z-4 I0 K-2 F.2"), lowHalf),
                 E::AxisCrossing, 15, 140, "negative interior R cannot hide behind positive endpoints");
        const v::Reference touches{p(0,2),p(-4,2),p(-2,2),S::Cw,X::Semicircle,2000,140,"010.07",epoch};
        accepted(one(ctx, "N90 G0 X4 Z0", cw("X4 Z-4 I0 K-2 F.2"), touches),
                 touches, -pi, 2., "exact axis tangency at closed envelope's explicit floor");
        const v::Reference harmlessCenter{p(-1,0),p(-3,0),p(-2,-1),S::Ccw,X::Minor,2000,140,"010.08",epoch};
        accepted(one(ctx, "N90 G0 X0 Z-1", ccw("X0 Z-3 I-1 K-1 F.2"), harmlessCenter),
                 harmlessCenter, pi / 2., std::sqrt(2.), "negative circle center does not imply a negative swept tip");

        const v::Reference exactBound{p(0,5),p(-2,5),p(-1,4),S::Ccw,X::Minor,2000,140,"010.09",epoch};
        const auto diagonalWords = ccw("X10 Z-2 I-1 K-1 F.2");
        tight = ctx;
        tight.envelope.maxR = 108284; // floor(20000 * (4 + sqrt(2))): endpoints at 100000 still fit.
        rejected(one(tight, "N90 G0 X10 Z0", diagonalWords, exactBound), E::EnvelopeExceeded, 15, 140,
                 "outward irrational cardinal cannot be clamped to the inward grid radius");
        ++tight.envelope.maxR;
        accepted(one(tight, "N90 G0 X10 Z0", diagonalWords, exactBound), exactBound, pi / 2., std::sqrt(2.),
                 "next grid radius physically contains the full analytic sweep");
        const v::Reference wrap{p(-7,16),p(-7,24),p(-10,20),S::Ccw,X::Minor,2000,140,"010.10",epoch};
        tight = ctx;
        tight.envelope.maxZ = -5 * tick - 1;
        const auto wraps = ccw("X48 Z-7 I4 K-3 F.2");
        rejected(one(tight, "N90 G0 X32 Z-7", wraps, wrap), E::EnvelopeExceeded, 15, 140,
                 "rightmost Z cardinal may be inside the directed minor arc");
        ++tight.envelope.maxZ;
        accepted(one(tight, "N90 G0 X32 Z-7", wraps, wrap),
                 wrap, 2. * std::atan2(4., 3.), 5., "exact included Z cardinal equality passes");

        const v::Reference halfGrid{{0,100001},{-40000,140001},{-40000,100001},
            S::Ccw,X::Minor,2000,140,"010.11",epoch};
        accepted(one(ctx, "N90 G0 X10.0001 Z0", ccw("X14.0001 Z-2 I0 K-2 F.2"), halfGrid),
                 halfGrid, pi / 2., 2., "odd physical radial ticks represented by exact diameter words");
        rejected(one(ctx, "N90 G0 X10.0001 Z0", ccw("X14.0002 Z-2 I0 K-2 F.2"), halfGrid),
                 E::InconsistentRadius, 15, 140, "one X tick alteration cannot be made into a new circle");
        rejected(one(ctx, "N90 G0 X10.0001 Z0", ccw("X14.0001 Z-2 I-.00005 K-2 F.2"), halfGrid),
                 E::InvalidDecimal, 15, 140, "unsupported half-grid radial I is not rounded");
        rejected(one(ctx, prior, ccw("X28 Z-2 I0 K-2.00005 F.2"), quarter),
                 E::InvalidDecimal, 15, 140, "unsupported half-grid axial K is not rounded");

        const std::array badScalar{
            std::pair{"X28 Z-2 K-2 F0.2", E::InvalidBlock},
            std::pair{"X28 Z-2 I0 F0.2", E::InvalidBlock},
            std::pair{"X28 Z-2 I0 I0 K-2 F0.2", E::InvalidBlock},
            std::pair{"X28 Z-2 R2 I0 K-2 F0.2", E::InvalidBlock},
            std::pair{"X28 Z-2 CR2 I0 K-2 F0.2", E::InvalidBlock},
            std::pair{"X28 Z-2 I0 K-2 F0.2 M3", E::InvalidBlock},
            std::pair{"X28 Z-2 I=AC(12) K-2 F0.2", E::InvalidDecimal},
            std::pair{"X28.00000 Z-2 I0 K-2 F0.2", E::InvalidDecimal},
            std::pair{"X28 Z-2 I0 K-2 F2e-1", E::InvalidDecimal},
            std::pair{"X28 Z-2 I0 K-2 F0,2", E::InvalidDecimal},
            std::pair{"X28 Z-2 I0 K-2 F0", E::UnexpectedFeed},
            std::pair{"X28 Z-2 I0 K-2 F0.21", E::DifferentToolPath},
            std::pair{"X24 Z0 I0 K-2 F.2", E::CoincidentEndpoints},
            std::pair{"X28 Z-2 I0 K0 F.2", E::ZeroRadius},
            std::pair{"X100000.0001 Z-2 I0 K-2 F.2", E::CoordinateOutOfRange}};
        for (const auto& [suffix, reason] : badScalar)
            rejected(one(ctx, prior, ccw(suffix), quarter), reason, 15, 140,
                     "exact malformed/unsupported/radius diagnostic retains line and number");
        rejected(one(ctx, prior, axioma ? "N140 G03 X28 Z-2 I0 K-2 F.2"
                                       : "N140 G191 G3 X28 Z-2 I0 K-2 F.2", quarter),
                 E::WrongControllerForm, 15, 140, "required relative AxiOMA mode is not accepted on Siemens");
        rejected(one(ctx, prior, axioma ? "N140 G191 G3 X28 Z-2 I0 K-2 F.2"
                                       : "N140 G03 X28 Z-2 I0 K-2 F.2", quarter),
                 E::WrongControllerForm, 15, 140, "lookalike spelling from the other contract is not silently aliased");
        rejected(one(ctx, prior, axioma ? "N140 G190 G03 X28 Z-2 I0 K-2 F.2"
                                       : "N140 G91 G3 X28 Z-2 I0 K-2 F.2", quarter),
                 E::WrongControllerForm, 15, 140, "candidate cannot change the declared coordinate or center mode");
        rejected(one(ctx, "N90 G0 Z0", quarterWords, quarter),
                 E::InvalidBlock, 14, 90, "Z-only approach is not a full prior position");
        rejected(one(ctx, "N90 G0 X24 Z-1", quarterWords, quarter),
                 E::InconsistentRadius, 15, 140, "independent verifier uses prior serialized point, not planned start");

        auto high = ctx;
        high.envelope = {-1'000'000'000LL, 1'000'000'000LL, 0, 1'000'000'000LL};
        rejected(one(high, "N90 G0 X100000 Z50000", ccw("X100000 Z-50000 I-100000 K-100000 F.2"), quarter),
                 E::InconsistentRadius, 15, 140, "integer products remain exact at 8e18 radius squared");

        auto missingMode = ctx;
        missingMode.modes.g18 = false;
        rejected(one(missingMode, prior, quarterWords, quarter), E::UnqualifiedModes, 14, 90,
                 "G18 is independently required");
        missingMode = ctx;
        missingMode.modes.g90 = false;
        rejected(one(missingMode, prior, quarterWords, quarter), E::UnqualifiedModes, 14, 90,
                 "relative-motion G91 cannot inherit the candidate");
        missingMode = ctx;
        missingMode.modes.diameterX = false;
        rejected(one(missingMode, prior, quarterWords, quarter), E::UnqualifiedModes, 14, 90,
                 "unknown diameter mode must never reuse the X parser");
        missingMode = ctx;
        missingMode.modes.g95 = false;
        rejected(one(missingMode, prior, quarterWords, quarter), E::UnqualifiedModes, 14, 90,
                 "per-minute mode is not treated as feed per turn");
        missingMode = ctx;
        missingMode.modes.m3 = false;
        rejected(one(missingMode, prior, quarterWords, quarter), E::UnqualifiedModes, 14, 90,
                 "no commanded arc can be timed with a stopped spindle");
        auto lowRpm = ctx;
        lowRpm.maxRpm = 99;
        rejected(one(lowRpm, prior, quarterWords, quarter), E::InvalidSpindle, 14, 90,
                 "exact declared spindle speed cannot exceed independent limit");

        const std::string later = axioma ? "N150 G191 G03 X24 Z-4 I-2 K0 F0.25"
                                         : "N150 G3 X24 Z-4 I-2 K0 F0.25";
        const v::Reference second{p(-2,14),p(-4,12),p(-2,12),S::Ccw,X::Minor,2500,150,"010.12",epoch};
        const std::array plans{quarter, second};
        std::array pair{v::WireLine{quarterWords,15,epoch},v::WireLine{later,16,epoch}};
        const auto joined = v::verifyCandidateArcs(ctx, {prior,14,epoch}, pair, plans);
        check(!joined.failure && joined.arcs.size() == 2 && joined.arcs[0].to == joined.arcs[1].from &&
              joined.arcs[1].physicalLine == 16 && joined.arcs[1].logicalN == 150 &&
              joined.arcs[1].transition == "010.12", "second arc starts at actually decoded previous endpoint");
        checkNear(joined.cutMinutes, pi / 20. + pi / 25., "independent sum of adjacent timed arcs");
        pair[1].observed.coordinateEpoch = 8;
        rejected(v::verifyCandidateArcs(ctx, {prior,14,epoch}, pair, plans),
                 E::StaleEpoch, 16, 150, "stale second offset epoch returns no partial first arc or time");
        pair[1].observed = epoch;
        pair[1].observed.corrector = 2;
        rejected(v::verifyCandidateArcs(ctx, {prior,14,epoch}, pair, plans),
                 E::StaleEpoch, 16, 150, "matching coordinate numbers do not bypass stale corrector");
        pair[1].observed = epoch;
        pair[1].observed.tool = 3;
        rejected(v::verifyCandidateArcs(ctx, {prior,14,epoch}, pair, plans),
                 E::StaleEpoch, 16, 150, "new tool epoch cannot borrow the previous tip");
        pair[1].observed = epoch;
        pair[1].physicalLine = 17;
        rejected(v::verifyCandidateArcs(ctx, {prior,14,epoch}, pair, plans),
                 E::InvalidPhysicalLine, 17, 150, "cannot skip unverified physical rows in the arc sequence");
        pair[1].physicalLine = 16;
        pair[1].raw = quarterWords;
        rejected(v::verifyCandidateArcs(ctx, {prior,14,epoch}, pair, plans),
                 E::InvalidLogicalNumber, 16, 140, "duplicate logical N in a new physical position");
        const std::string broken = axioma ? "N150 G191 G03 X24 Z-4 I-2 F.25" : "N150 G3 X24 Z-4 I-2 F.25";
        pair[1].raw = broken;
        rejected(v::verifyCandidateArcs(ctx, {prior,14,epoch}, pair, plans),
                 E::InvalidBlock, 16, 150, "lost K on the second arc cannot publish the first");
        const std::string giantN = axioma ? "N2147483648 G191 G03 X28 Z-2 I0 K-2 F.2"
                                          : "N2147483648 G3 X28 Z-2 I0 K-2 F.2";
        rejected(one(ctx, prior, giantN, quarter), E::InvalidLogicalNumber, 15, {},
                 "logical number overflow is rejected without adopting an invalid N");
    }

    // Only this final cross-check touches the separate candidate writer. The
    // expected authentic R2/nose-0.4 geometry and wire spelling are fixed here.
    constexpr v::Point toolStart{-460000,408000}, toolEnd{-492000,440000}, toolCenter{-460000,440000};
    const v::Epoch toolEpoch{"010", 9, 2, 1, 1000};
    const v::Reference r2tool{toolStart,toolEnd,toolCenter,S::Cw,X::Minor,2000,140,"010.13",toolEpoch};
    for (D dialect : {D::Axioma67014RelativeIK, D::Siemens840Dsl491RelativeIK})
    {
        const bool axioma = dialect == D::Axioma67014RelativeIK;
        auto ctx = input(dialect);
        ctx.active = toolEpoch;
        ctx.envelope = {-30 * tick, 0, 0, 40 * tick};
        const std::string_view r2Literal = axioma ? "N140 G191 G02 X44 Z-24.6 I1.6 K0 F0.2"
                                                  : "N140 G2 X44 Z-24.6 I1.6 K0 F0.2";
        constexpr std::string_view prior = "N90 G0 X40.8 Z-23";
        accepted(one(ctx, prior, r2Literal, r2tool), r2tool, -pi / 2., 1.6,
                 "handwritten authentic concave R2 tool-centre path, not the drawing radius");
        const c::ArcPostEpoch postedEpoch{"010",9,2,1,1000};
        const c::XzTickPoint a{-460000,408000}, b{-492000,440000}, o{-460000,440000};
        const c::QualifiedArcPostState state{
            axioma ? c::XzArcContract::Axioma67014RelativeIK : c::XzArcContract::Siemens840Dsl491RelativeIK,
            postedEpoch, c::ArcPostStart{a,a,postedEpoch}};
        const c::NcCircularCut cut{a,b,o,c::ArcSense::Cw,c::ArcExtent::Minor,"010.13",.2,1000};
        const auto encoded = c::encodeCandidateCircularBlock(state, cut);
        const auto* candidate = std::get_if<c::ArcCandidateBlock>(&encoded);
        check(candidate != nullptr, "separate candidate writer accepts this exact physical lattice witness");
        if (candidate)
        {
            const std::string actual = "N140 " + candidate->words;
            check(actual == r2Literal, "candidate text equals independent manually authored R2 oracle");
            accepted(one(ctx, prior, actual, r2tool), r2tool, -pi / 2., 1.6,
                     "separate raw reader re-verifies candidate text against independent intent");
        }
    }
}
