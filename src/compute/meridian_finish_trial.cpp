#include "meridian_finish_trial.h"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <numbers>
#include <utility>

namespace pf::compute
{
namespace
{
using Issue = MeridianFinishTrialIssueCode;

MeridianFinishTrialResult refuse(Issue issue)
{
    return {std::nullopt, issue};
}

std::optional<Point> profileTangent(const MeridianLine& line)
{
    if (line.from.r == line.to.r && line.from.z > line.to.z)
        return Point{-1., 0.};
    if (line.from.z == line.to.z && line.from.r != line.to.r)
        return Point{0., line.to.r > line.from.r ? 1. : -1.};
    return {};
}

Point advance(Point p, Point direction, double distance)
{
    return {std::fma(direction.z, distance, p.z), std::fma(direction.r, distance, p.r)};
}

double signedDistance(Point from, Point to, Point direction)
{
    return direction.z != 0. ? direction.z * (to.z - from.z) : direction.r * (to.r - from.r);
}

Point outward(Point tangent)
{
    // Right-hand normal of the canonical OD traversal; material is on the other side.
    return {tangent.r, -tangent.z};
}

bool positiveFinite(double value)
{
    return std::isfinite(value) && value > 0.;
}

bool roundoffOnly(double actual, double expected)
{
    // No silent zero or missing offset after subtraction at a large datum.
    // The analytic curve validator also tests endpoint fit independently.
    return positiveFinite(actual) && std::abs(actual / expected - 1.) <= 1.e-8;
}

std::optional<double> radiusTowardCenter(Point endpoint, Point center, Point normal)
{
    const bool cardinal = normal.z == 0. ? endpoint.z == center.z : endpoint.r == center.r;
    const auto distance = signedDistance(endpoint, center, normal);
    return cardinal && positiveFinite(distance) ? std::optional<double>{distance} : std::nullopt;
}
} // namespace

MeridianFinishTrialResult trialMeridianFinish(const MeridianProfile& profile, const MeridianFinishTrialRequest& request)
{
    if (profile.capability() != MeridianProfileCapability::CertifiedMonotoneSection)
        return refuse(Issue::UncertifiedProfile);
    if (request.datum != MeridianFinishDatum::CadEndToolCenter)
        return refuse(Issue::UndeclaredToolCenterDatum);
    if (request.traversal != MeridianFinishTraversal::ProfileForward &&
        request.traversal != MeridianFinishTraversal::ProfileBackward)
        return refuse(Issue::InvalidTraversal);
    if (!positiveFinite(request.insertRadiusMm))
        return refuse(Issue::InvalidInsertRadius);
    if (!positiveFinite(request.leadBeforeMm) || !positiveFinite(request.leadAfterMm))
        return refuse(Issue::InvalidLeadLength);

    const auto outer = profile.outer();
    const auto selected = std::ranges::find_if(outer, [&](const MeridianEdge& edge) { return edge.id == request.outerEdgeId; });
    if (selected == outer.end())
        return refuse(Issue::UnknownOuterEdge);
    const auto* arc = std::get_if<MeridianArc>(&selected->curve);
    if (!arc || arc->signedSweepRadians != -std::numbers::pi / 2. || validateMeridianCurve(*arc, 0.))
        return refuse(Issue::UnsupportedFillet);
    if (selected == outer.begin() || std::next(selected) == outer.end())
        return refuse(Issue::MissingStraightNeighbours);
    const auto& before = *std::prev(selected);
    const auto& after = *std::next(selected);
    const auto* previous = std::get_if<MeridianLine>(&before.curve);
    const auto* next = std::get_if<MeridianLine>(&after.curve);
    if (!previous || !next)
        return refuse(Issue::MissingStraightNeighbours);

    const auto into = profileTangent(*previous), out = profileTangent(*next);
    if (!into || !out || (into->z == 0.) == (out->z == 0.) ||
        meridianJoin(before, *selected) != MeridianJoinKind::Tangent ||
        meridianJoin(*selected, after) != MeridianJoinKind::Tangent)
        return refuse(Issue::NotTangentCylinderAndShoulder);
    const Point beforeNormal = outward(*into), afterNormal = outward(*out);
    const auto startRadius = radiusTowardCenter(arc->from, arc->center, beforeNormal);
    const auto endRadius = radiusTowardCenter(arc->to, arc->center, afterNormal);
    if (!startRadius || !endRadius)
        return refuse(Issue::NotTangentCylinderAndShoulder);
    const auto insert = request.insertRadiusMm;
    if (!(insert < std::min(*startRadius, *endRadius)))
        return refuse(Issue::InsertDoesNotFit);

    const auto beforeLength = signedDistance(previous->from, previous->to, *into);
    const auto afterLength = signedDistance(next->from, next->to, *out);
    if (request.leadBeforeMm > beforeLength || request.leadAfterMm > afterLength)
        return refuse(Issue::InsufficientStraightLead);

    // Concavity means the outward normal points towards the same analytic
    // circle center along the fillet. Its center and sense do not change.
    const MeridianArc fillet{advance(arc->from, beforeNormal, insert), advance(arc->to, afterNormal, insert),
                            arc->center, arc->signedSweepRadians};
    const auto beforeLimit = advance(previous->from, beforeNormal, insert);
    const auto afterLimit = advance(next->to, afterNormal, insert);
    const MeridianLine leadIn{request.leadBeforeMm == beforeLength ? beforeLimit
                                                                  : advance(fillet.from, *into, -request.leadBeforeMm),
                              fillet.from};
    const MeridianLine leadOut{fillet.to, request.leadAfterMm == afterLength ? afterLimit
                                                                           : advance(fillet.to, *out, request.leadAfterMm)};
    if (validateMeridianCurve(fillet, 0.) || validateMeridianCurve(leadIn, 0.) || validateMeridianCurve(leadOut, 0.) ||
        !roundoffOnly(signedDistance(arc->from, fillet.from, beforeNormal), insert) ||
        !roundoffOnly(signedDistance(arc->to, fillet.to, afterNormal), insert) ||
        !roundoffOnly(signedDistance(fillet.from, fillet.center, beforeNormal), *startRadius - insert) ||
        !roundoffOnly(signedDistance(fillet.to, fillet.center, afterNormal), *endRadius - insert) ||
        !roundoffOnly(signedDistance(leadIn.from, leadIn.to, *into), request.leadBeforeMm) ||
        !roundoffOnly(signedDistance(leadOut.from, leadOut.to, *out), request.leadAfterMm) ||
        signedDistance(beforeLimit, leadIn.from, *into) < 0. || signedDistance(leadOut.to, afterLimit, *out) < 0.)
        return refuse(Issue::UnrepresentableOffset);

    MeridianFinishTrialTrace trace{selected->id, before.id, after.id, leadIn, fillet, leadOut,
                                   insert, request.datum, request.traversal, profile.role()};
    if (request.traversal == MeridianFinishTraversal::ProfileBackward)
    {
        std::swap(trace.leadInEdgeId, trace.leadOutEdgeId);
        trace.leadIn = {leadOut.to, leadOut.from};
        trace.fillet = std::get<MeridianArc>(reverseMeridianCurve(fillet));
        trace.leadOut = {leadIn.to, leadIn.from};
    }
    return {std::move(trace), std::nullopt};
}
} // namespace pf::compute
