#include "analytic_nc_trial.h"
#include "compute/meridian_finish_trial.h"
#include "compute/nc_circular_candidate.h"
#include "compute/nc_circular_verification.h"
#include "compute/wire_number.h"
#include <array>
#include <cmath>
#include <utility>

namespace pf::ui
{
namespace c = compute;
namespace v = compute::arc_verify;
std::optional<AnalyticNcTrial> makeAnalyticNcTrial(const compute::MeridianProfile& part)
{
    const compute::MeridianEdge* edge = nullptr;
    for (const auto& candidate : part.outer())
        if (std::holds_alternative<c::MeridianArc>(candidate.curve))
        {
            if (edge)
                return {};
            edge = &candidate;
        }
    // Demo is deliberately isolated from any actual setup, unknown insert or
    // servo configuration. No release fallback for an out-of-subset contour.
    if (!edge || part.length() != 60.)
        return {};
    const c::MeridianFinishTrialRequest request{edge->id, .4, 1.5, 2.25, c::MeridianFinishDatum::CadEndToolCenter};
    const auto prepared = c::trialMeridianFinish(part, request);
    if (!prepared.trace)
        return {};
    const auto& trace = *prepared.trace;
    const auto& curve = trace.fillet;
    const auto from = c::exactXzTickPoint(curve.from.z, curve.from.r);
    const auto to = c::exactXzTickPoint(curve.to.z, curve.to.r);
    const auto center = c::exactXzTickPoint(curve.center.z, curve.center.r);
    if (!from || !to || !center || curve.signedSweepRadians >= 0.)
        return {};
    const c::ArcPostEpoch epoch{"010", 1, 2, 1, 1000};
    const c::QualifiedArcPostState state{c::XzArcContract::Axioma67014RelativeIK, epoch, c::ArcPostStart{*from, *from, epoch}};
    const auto posted = c::encodeCandidateCircularBlock(state, {*from, *to, *center, c::ArcSense::Cw,
                                                               c::ArcExtent::Minor, "010.01", .2, 1000});
    const auto* record = std::get_if<c::ArcCandidateBlock>(&posted);
    if (!record)
        return {};
    auto leadWords = "N90 G1 X" + c::number(2. * curve.from.r) + " Z" + c::number(curve.from.z) + " F0.2";
    auto arcWords = "N140 " + record->words;
    const auto independent = [](c::XzTickPoint p) { return v::Point{p.z, p.r}; };
    const v::Epoch proofEpoch{"010", 1, 2, 1, 1000};
    const v::Context context{v::Dialect::Axioma67014RelativeIK, proofEpoch, {true,true,true,true,true,true,true,true,true},
                             {-520000,-400000,380000,520000}, 1200};
    const v::WireLine anchor{leadWords, 1, proofEpoch};
    const std::array blocks{v::WireLine{arcWords, 2, proofEpoch}};
    const std::array intended{v::Reference{independent(*from), independent(*to), independent(*center), v::Sense::Cw,
                                            v::Extent::Minor, 2000, 140, "010.01", proofEpoch}};
    const auto verified = v::verifyCandidateArcs(context, anchor, blocks, intended);
    if (verified.failure || verified.arcs.size() != 1)
        return {};
    const auto& decoded = verified.arcs.front();
    if (std::abs(decoded.signedSweepRadians - curve.signedSweepRadians) > 1.e-12)
        return {};
    const auto physical = [](v::Point p) { return c::Point{double(p.z) / 20000, double(p.r) / 20000}; };
    return AnalyticNcTrial{trace.leadIn, trace.leadOut, {physical(decoded.from), physical(decoded.to),
                           physical(decoded.center), decoded.signedSweepRadians}, "AxiOMA Control",
                           std::move(leadWords), std::move(arcWords), decoded.lengthMm, decoded.cutMinutes,
                           std::make_shared<const c::MeridianProfile>(part)};
}
} // namespace pf::ui
