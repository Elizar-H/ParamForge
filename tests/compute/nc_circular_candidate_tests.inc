// Candidate-only oracles. Literal G18 words come from the reviewed dialects;
// the encoder neither makes the expected tokens nor supplies verifier input.
void ncCircularCandidate()
{
    using Contract = c::XzArcContract;
    using Sense = c::ArcSense;
    using Extent = c::ArcExtent;
    using Error = c::ArcWireError;
    constexpr auto axioma = Contract::Axioma67014RelativeIK;
    constexpr auto siemens = Contract::Siemens840Dsl491RelativeIK;
    const auto pi = std::acos(-1.);

    const c::NcCircularCut quarter{
        {0, 240'000}, {-40'000, 280'000}, {-40'000, 240'000},
        Sense::Ccw, Extent::Minor, "015.03", .2, 500};
    const auto context = [](Contract contract, const c::NcCircularCut& cut)
    {
        const c::ArcPostEpoch active{"015", 17, 7, 2, 500};
        return c::QualifiedArcPostState{contract, active, c::ArcPostStart{cut.from, cut.from, active}};
    };
    const auto oracle = [&](const c::NcCircularCut& cut, std::string_view ax, std::string_view si,
                            std::int64_t radiusSquaredTicks, double angle, double length,
                            std::string_view name)
    {
        for (const auto& pair : {std::pair{axioma, ax}, std::pair{siemens, si}})
        {
            const auto result = c::encodeCandidateCircularBlock(context(pair.first, cut), cut);
            const auto* block = std::get_if<c::ArcCandidateBlock>(&result);
            check(block && block->words == pair.second && block->radiusSquaredTicks == radiusSquaredTicks, name);
            if (!block)
                continue;
            checkNear(block->signedSweepRadians, angle, "candidate branch direction and magnitude");
            checkNear(block->lengthMm, length, "candidate uses circular length, not chord");
            checkNear(block->cutMinutes, length / 100., "explicit F .2 and S500 yield 100 mm/min");
        }
    };
    constexpr std::int64_t r2 = 1'600'000'000; // (2 mm * 20000)^2
    oracle(quarter, "G191 G03 X28 Z-2 I0 K-2 F0.2", "G3 X28 Z-2 I0 K-2 F0.2", r2, pi / 2., pi,
           "literal G18 quarter in both dialects, zero I is present");
    auto major = quarter;
    major.sense = Sense::Cw;
    major.expectedExtent = Extent::Major;
    oracle(major, "G191 G02 X28 Z-2 I0 K-2 F0.2", "G2 X28 Z-2 I0 K-2 F0.2", r2, -3. * pi / 2., 3. * pi,
           "same endpoints and center can designate the opposite major branch");

    auto reversed = quarter;
    std::swap(reversed.from, reversed.to);
    reversed.sense = Sense::Cw;
    oracle(reversed, "G191 G02 X24 Z0 I-2 K0 F0.2", "G2 X24 Z0 I-2 K0 F0.2", r2, -pi / 2., pi,
           "reverse traversal recomputes I/K from new start and includes zero K");
    auto reflected = quarter;
    reflected.from.z = -400'000;
    reflected.to.z = reflected.center.z = -360'000;
    reflected.sense = Sense::Cw;
    oracle(reflected, "G191 G02 X28 Z-18 I0 K2 F0.2", "G2 X28 Z-18 I0 K2 F0.2", r2, -pi / 2., pi,
           "opposite datum reflected in Z reverses direction and axial center offset");
    auto translated = quarter;
    translated.from.z = 200'000;
    translated.to.z = translated.center.z = 160'000;
    oracle(translated, "G191 G03 X28 Z8 I0 K-2 F0.2", "G3 X28 Z8 I0 K-2 F0.2", r2, pi / 2., pi,
           "axial translation changes Z but cannot offset incremental I/K");

    auto diagonal = quarter;
    diagonal.from = {-160'000, 220'000};
    diagonal.to = {-20'000, 240'000};
    diagonal.center = {-100'000, 300'000};
    oracle(diagonal, "G191 G03 X24 Z-1 I4 K3 F0.2", "G3 X24 Z-1 I4 K3 F0.2",
           10'000'000'000, pi / 2., 5. * pi / 2., "I is signed radial delta, never doubled as X is");
    auto fractional = quarter;
    fractional.from = {-4, 40'000};
    fractional.to = {-6, 39'998};
    fractional.center = {-4, 39'998};
    oracle(fractional, "G191 G03 X3.9998 Z-0.0003 I-0.0001 K0 F0.2", "G3 X3.9998 Z-0.0003 I-0.0001 K0 F0.2",
           4, pi / 2., .0001 * pi / 2., "signed fixed precision without negative zero or dropped leading zeros");

    auto halfGrid = quarter;
    halfGrid.from.r = halfGrid.center.r = 100'001;
    halfGrid.to.r = 140'001;
    oracle(halfGrid, "G191 G03 X14.0001 Z-2 I0 K-2 F0.2", "G3 X14.0001 Z-2 I0 K-2 F0.2", r2, pi / 2., pi,
           "odd physical ticks in X do not lose half of diameter precision");
    auto half = quarter;
    half.from.r = half.center.r = 20'000;
    half.to = {-80'000, 20'000};
    half.expectedExtent = Extent::Semicircle;
    oracle(half, "G191 G03 X2 Z-4 I0 K-2 F0.2", "G3 X2 Z-4 I0 K-2 F0.2", r2, pi, 2. * pi,
           "upper semicircle with both endpoints clear of radial zero");
    auto tangent = half;
    tangent.sense = Sense::Cw;
    tangent.from.r = tangent.to.r = tangent.center.r = 40'000;
    oracle(tangent, "G191 G02 X4 Z-4 I0 K-2 F0.2", "G2 X4 Z-4 I0 K-2 F0.2", r2, -pi, 2. * pi,
           "candidate geometry can attain zero without crossing below it");

    check(c::exactXzTickPoint(-.00005, 5.00005) == c::XzTickPoint{-1, 100'001} &&
          c::exactXzTickPoint(-0., 0.) == c::XzTickPoint{0, 0}, "strict q/2 bridge and signed zero");
    check(!c::exactXzTickPoint(.00002, 12.) && !c::exactXzTickPoint(std::nextafter(-2., -1.), 12.) &&
          !c::exactXzTickPoint(0., std::numeric_limits<double>::quiet_NaN()),
          "bridge will not snap whole shifted arcs or tiny upstream deviations");
    check(c::exactXzTickPoint(-50'000., 50'000.) == c::XzTickPoint{-1'000'000'000, 1'000'000'000} &&
          !c::exactXzTickPoint(-50'000.00005, 0.), "arithmetic cap is checked before coordinate conversion");

    auto large = quarter;
    large.from = {1'000'000'000, 0};
    large.to = {0, 1'000'000'000};
    large.center = {-1'000'000'000, -1'000'000'000};
    const auto high = c::encodeCandidateCircularBlock(context(siemens, large), large);
    const auto* highBlock = std::get_if<c::ArcCandidateBlock>(&high);
    check(highBlock && highBlock->radiusSquaredTicks == 5'000'000'000'000'000'000 &&
          highBlock->words == "G3 X100000 Z0 I-50000 K-100000 F0.2",
          "near integer cap retains exact finite squared radius; this is arithmetic, not machine range");

    const auto rejects = [](const c::QualifiedArcPostState& state, const c::NcCircularCut& cut,
                            Error reason, std::string_view name)
    {
        const auto result = c::encodeCandidateCircularBlock(state, cut);
        const auto* error = std::get_if<c::ArcWireFailure>(&result);
        check(error && error->reason == reason, name);
    };
    const auto mutate = [&](auto edit, Error expected, std::string_view why)
    {
        for (const auto contract : {axioma, siemens})
        {
            auto cut = quarter;
            auto state = context(contract, cut);
            edit(cut, state);
            rejects(state, cut, expected, why);
        }
    };
    mutate([](auto&, auto& s) { s.contract = static_cast<Contract>(-17); }, Error::UnsupportedContract,
           "unknown controller/contract fails closed");
    mutate([](auto&, auto& s) { s.epoch.coordinateEpoch = 0; }, Error::UnknownEpoch, "unknown datum epoch fails");
    mutate([](auto&, auto& s) { s.previous.reset(); }, Error::MissingStart, "axial approach alone is not a full XZ start");
    mutate([](auto&, auto& s) { ++s.previous->epoch.corrector; }, Error::StaleStartEpoch, "wrong tool correction");
    mutate([](auto&, auto& s) { s.previous->epoch.setupId = "025"; }, Error::StaleStartEpoch, "wrong setup");
    mutate([](auto&, auto& s) { ++s.previous->epoch.coordinateEpoch; }, Error::StaleStartEpoch, "wrong datum");
    mutate([](auto&, auto& s) { ++s.previous->wireTip.r; }, Error::DiscontinuousStart, "nonmatching actual wire tip");
    mutate([](auto&, auto& s) { --s.previous->plannedTip.z; }, Error::DiscontinuousStart, "nonmatching prior plan end");
    mutate([](auto& cut, auto&) { cut.transitionId.clear(); }, Error::MissingTransition, "arc must belong to a route step");
    mutate([](auto& cut, auto&) { cut.rpm = 499; }, Error::InvalidSpindle, "arc rpm must match proven modal state");
    mutate([](auto& cut, auto&) { cut.feedMmPerTurn = 0.; }, Error::InvalidFeed, "no inherited or zero feed");
    mutate([](auto& cut, auto&) { cut.feedMmPerTurn = .20001; }, Error::InvalidFeed, "reject unrepresentable feed");
    mutate([](auto& cut, auto&) { cut.feedMmPerTurn = std::numeric_limits<double>::infinity(); },
           Error::InvalidFeed, "reject nonfinite feed");
    mutate([](auto& cut, auto&) { cut.sense = Sense::Unknown; }, Error::InvalidSense, "no implicit clockwise default");
    mutate([](auto& cut, auto&) { cut.expectedExtent = Extent::Unknown; }, Error::InvalidExtent, "no inferred intent");
    mutate([](auto& cut, auto&) { cut.expectedExtent = Extent::Major; }, Error::SweepMismatch,
           "direction cannot silently select a different extent");
    mutate([](auto& cut, auto&) { ++cut.to.r; }, Error::RadiusMismatch, "one full X word tick breaks exact closure");
    mutate([](auto& cut, auto&) { ++cut.to.z; }, Error::OffGridEndpoint, "cannot round axial half word tick");
    mutate([](auto& cut, auto&) { cut.center.z = std::numeric_limits<std::int64_t>::min(); },
           Error::CoordinateOutOfRange, "detect int64 minimum before subtracting/squaring");
    mutate([](auto& cut, auto& s) {
        cut.from = {0, 100'001}; cut.to = {-80'000, 100'001}; cut.center = {-40'000, 100'000};
        s.previous->wireTip = s.previous->plannedTip = cut.from;
    }, Error::OffGridCenter, "even an exactly round arc can have unrepresentable half-tick I");
    mutate([](auto& cut, auto&) {
        cut.to = {-2, 240'000}; cut.center = {-1, 220'000};
    }, Error::OffGridCenter, "even an exactly round arc can have unrepresentable half-tick K");
    mutate([](auto& cut, auto&) { cut.to = cut.from; }, Error::CoincidentEndpoints, "no zero/full-circle ambiguity");
    mutate([](auto& cut, auto&) { cut.center = cut.from; }, Error::ZeroRadius, "zero circle radius");
    half.sense = Sense::Cw;
    for (const auto contract : {axioma, siemens})
        rejects(context(contract, half), half, Error::AxisCrossing,
                "same positive endpoints hide the clockwise lower semicircle crossing the axis");
    check(c::arcWireErrorCode(Error::OffGridCenter) == "off-grid-center" &&
          c::arcWireErrorCode(Error::RadiusMismatch) == "radius-mismatch", "stable machine-readable diagnostic names");
}