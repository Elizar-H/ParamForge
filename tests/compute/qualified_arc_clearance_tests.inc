// Independent literal virtual-tip intents; never use the planner to construct these.
void qualifiedArcClearance()
{
    namespace qac = pf::compute::qualified_job;
    using M = qac::MotionKind;
    using P = qac::Passage;
    using E = qac::ArcClearanceError;
    constexpr std::int64_t m = c::ArcPhysicalTicksPerMillimetre;
    const auto p = [=](std::int64_t z, std::int64_t r) { return c::XzTickPoint{z * m, r * m}; };
    const auto park = p(5, 40);
    const qac::Bounds travel{-75 * m, 10 * m, 0, 45 * m};
    std::array<qac::Setup, 2> plans{{
        {"010", "010.01", park, travel, 2, 1, 1000, 1200, {
            {M::Rapid, P::Park, park, park, {}, 0},
            {M::Rapid, P::Air, park, p(-32, 40), {}, 0},
            {M::Line, P::Air, p(-32, 40), p(-32, 18), {}, 2000},
            {M::Line, P::Cut, p(-32, 18), p(-33, 18), {}, 2000},
            {M::CircularCw, P::Cut, p(-33, 18), p(-34, 19), p(-33, 19), 2000},
            {M::Line, P::Cut, p(-34, 19), p(-34, 21), {}, 2000},
            {M::Line, P::Air, p(-34, 21), p(-32, 21), {}, 2000},
            {M::Rapid, P::Air, p(-32, 21), p(-32, 40), {}, 0},
            {M::Rapid, P::Park, p(-32, 40), park, {}, 0},
        }},
        {"020", "020.01", park, travel, 4, 1, 800, 1200, {
            {M::Rapid, P::Park, park, park, {}, 0},
            {M::Rapid, P::Air, park, p(0, 40), {}, 0},
            {M::Line, P::Cut, p(0, 40), p(0, 0), {}, 1500},
            {M::Line, P::Air, p(0, 0), p(5, 0), {}, 1500},
            {M::Rapid, P::Park, p(5, 0), park, {}, 0},
        }},
    }};
    const auto fixture = qac::fixedOfflineArcClearanceFixture();
    const auto checked = qac::verifyOfflineArcClearance(plans, fixture);
    check(static_cast<bool>(checked), "independent whole virtual-tip fixture proves continuous offline clearance");
    if (checked)
    {
        check(checked.sweptNose[0] == qac::Bounds{-34 * m, 6 * m, 18 * m, 41 * m} &&
                  checked.sweptNose[1] == qac::Bounds{0, 6 * m, -m / 2, 81 * m / 2},
              "actual physical insert envelopes use each calibration and include signed rear nose");
        check(checked.minimumJawGap == std::array<std::int64_t, 2>{21 * m / 2, 45 * m},
              "whole path preserves 10.5 mm front and 45 mm opposite clearance to jaw half-planes");
        check(checked.sweptHolder[0].minR == 192 * m / 10 && checked.sweptHolder[0].maxZ == 85 * m / 10,
              "stable noncutting body witnesses use the declared positive offsets");
    }
    const auto fails = [&](const auto& motion, const auto& evidence, E why, std::size_t setup, std::string_view label)
    {
        const auto checked = qac::verifyOfflineArcClearance(motion, evidence);
        check(!checked && checked.failure && checked.failure->reason == why && checked.failure->setup == setup,
              label);
    };

    auto changedSpec = fixture;
    changedSpec.evidence[1].clearEnvelope->minR = 0;
    fails(plans, changedSpec, E::EnvelopeExceeded, 1, "facing nose over axis needs an explicitly signed physical envelope");
    changedSpec = fixture;
    changedSpec.evidence[1].tool.centerToCommanded->r = -m / 2;
    fails(plans, changedSpec, E::MissingCalibration, 1, "reusing radial offsets from OD tool cannot face all the way to axis");
    changedSpec = fixture;
    changedSpec.evidence[0].tool.cuttingSector = qac::ArcNoseSector::Undeclared;
    fails(plans, changedSpec, E::MissingCalibration, 0, "unknown inactive sector is not clear by assumption");
    changedSpec = fixture;
    changedSpec.evidence[0].tool.holderFromCenter = qac::Bounds{0, 3 * m, 0, 3 * m};
    fails(plans, changedSpec, E::HolderInterference, 0,
          "a wider body collides in the swept corner even though the programmed point path is identical");
    changedSpec = fixture;
    changedSpec.evidence[0].tool.holderFromCenter.reset();
    fails(plans, changedSpec, E::MissingCalibration, 0, "no holder specification is not a safe default");
    changedSpec = fixture;
    changedSpec.evidence[0].jawFrontZ = -46 * m;
    fails(plans, changedSpec, E::InvalidGrip, 0, "a farther jaw can leave insufficient proven gripping length");
    changedSpec = fixture;
    changedSpec.evidence[0].clearance = 12 * m;
    fails(plans, changedSpec, E::JawOverlap, 0, "strict positive required jaw clearance applies to the entire tool sweep");
    changedSpec = fixture;
    changedSpec.stock.coatedAfter = 75 * m / 10;
    fails(plans, changedSpec, E::UnsupportedFixture, 0,
          "a protruding whole shoulder is not the bounded cap, and cannot authorize the short radial finish");
    changedSpec = fixture;
    changedSpec.stock.handling = qac::ArcHandling::Undeclared;
    fails(plans, changedSpec, E::UnsupportedFixture, 0, "the physical transfer to the opposite work datum must be declared");

    auto corrupt = plans;
    corrupt[0].moves[4].kind = M::CircularCcw;
    fails(corrupt, fixture, E::UnexpectedPassage, 0, "arc sense cannot be swapped even with the same programmed endpoints");
    corrupt = plans;
    --corrupt[0].moves[4].center.r;
    fails(corrupt, fixture, E::UnexpectedPassage, 0, "even one radial lattice tick of center change is not a verified orbit");
    corrupt = plans;
    corrupt[0].moves[5].to.r -= m / 2;
    corrupt[0].moves[6].from = corrupt[0].moves[5].to;
    fails(corrupt, fixture, E::UnexpectedPassage, 0, "shortened radial pass does not establish the later +Z air lift");
    corrupt = plans;
    corrupt[1].moves[2].to.r = m / 2;
    corrupt[1].moves[3].from = corrupt[1].moves[2].to;
    fails(corrupt, fixture, E::UnexpectedPassage, 1, "facing must not stop at positive physical radius");
    corrupt = plans;
    corrupt[1].moves[1].from.z += m;
    fails(corrupt, fixture, E::InvalidMotion, 1, "known-park continuity is checked independently of NC syntax");
}
