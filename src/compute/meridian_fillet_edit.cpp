#include "meridian_fillet_edit.h"
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <numbers>
#include <utility>

namespace pf::compute
{
namespace
{
using Code = MeridianFilletEditIssueCode;
constexpr double arithmeticFloor = 32. * std::numeric_limits<double>::epsilon();

MeridianFilletEditResult fail(Code code, double limit = 0.)
{
    return {std::nullopt, code, limit, {}};
}

std::optional<Point> cardinalDirection(const MeridianLine& line)
{
    if (line.from.r == line.to.r && line.from.z != line.to.z)
        return Point{line.to.z > line.from.z ? 1. : -1., 0.};
    if (line.from.z == line.to.z && line.from.r != line.to.r)
        return Point{0., line.to.r > line.from.r ? 1. : -1.};
    return std::nullopt;
}

double directedDistance(Point from, Point to, Point direction)
{
    return direction.z != 0. ? direction.z * (to.z - from.z) : direction.r * (to.r - from.r);
}

struct OrthogonalCorner
{
    Point corner, incoming, outgoing;

    MeridianArc atRadius(double radius) const
    {
        const auto start = Point{std::fma(-incoming.z, radius, corner.z), std::fma(-incoming.r, radius, corner.r)};
        const auto end = Point{std::fma(outgoing.z, radius, corner.z), std::fma(outgoing.r, radius, corner.r)};
        const auto center = Point{std::fma(outgoing.z - incoming.z, radius, corner.z),
                                  std::fma(outgoing.r - incoming.r, radius, corner.r)};
        const double turn = incoming.z * outgoing.r - incoming.r * outgoing.z;
        return {start, end, center, std::copysign(std::numbers::pi / 2., turn)};
    }
};

bool samePoint(Point actual, Point expected, double radius)
{
    const auto close = [=](double a, double b)
    {
        return std::abs(a - b) <= arithmeticFloor * std::max({std::abs(a), std::abs(b), radius});
    };
    return close(actual.z, expected.z) && close(actual.r, expected.r);
}

std::size_t usesVertex(const MeridianProfile& profile, std::string_view id)
{
    std::size_t count = 0;
    const auto countEdge = [&](const MeridianEdge& edge)
    {
        if (edge.fromVertexId == id)
            ++count;
        if (edge.toVertexId == id)
            ++count;
    };
    for (const auto& edge : profile.outer())
        countEdge(edge);
    for (const auto& edge : profile.inner())
        countEdge(edge);
    for (const auto* edge : {&profile.frontFace(), &profile.backFace(), &profile.axis()})
        if (*edge)
            countEdge(**edge);
    return count;
}
} // namespace

MeridianFilletEditResult trialMeridianFilletRadius(const MeridianProfile& profile, std::string_view edgeId, double radius,
                                                  MeridianProfileTolerance tolerance)
{
    if (profile.capability() != MeridianProfileCapability::CertifiedMonotoneSection)
        return fail(Code::UncertifiedProfile);
    if (profile.role() != MeridianProfileRole::Nominal)
        return fail(Code::NonNominalProfile);
    if (!(radius > 0.) || !std::isfinite(radius))
        return fail(Code::InvalidRadius);

    const auto outer = profile.outer();
    const auto found = std::find_if(outer.begin(), outer.end(), [&](const MeridianEdge& edge) { return edge.id == edgeId; });
    if (found == outer.end())
        return fail(Code::UnknownOuterEdge);
    const auto* old = std::get_if<MeridianArc>(&found->curve);
    if (!old)
        return fail(Code::NotCircularFillet);
    if (found == outer.begin() || std::next(found) == outer.end())
        return fail(Code::MissingStraightNeighbours);
    const auto& before = *std::prev(found);
    const auto& after = *std::next(found);
    const auto* previous = std::get_if<MeridianLine>(&before.curve);
    const auto* next = std::get_if<MeridianLine>(&after.curve);
    if (!previous || !next)
        return fail(Code::MissingStraightNeighbours);

    const auto into = cardinalDirection(*previous), out = cardinalDirection(*next);
    if (!into || !out || (into->z == 0.) == (out->z == 0.))
        return fail(Code::NonOrthogonalCorner);
    const auto& axial = into->z != 0. ? *previous : *next;
    const auto& radial = into->z == 0. ? *previous : *next;
    const OrthogonalCorner corner{{radial.from.z, axial.from.r}, *into, *out};

    const double originalRadius = std::hypot(old->from.z - old->center.z, old->from.r - old->center.r);
    const auto exactOld = corner.atRadius(originalRadius);
    if (std::abs(old->signedSweepRadians - exactOld.signedSweepRadians) > arithmeticFloor)
        return fail(Code::NonQuarterTurn);
    if (!samePoint(old->from, exactOld.from, originalRadius) || !samePoint(old->to, exactOld.to, originalRadius) ||
        !samePoint(old->center, exactOld.center, originalRadius) ||
        meridianJoin(before, *found, arithmeticFloor) != MeridianJoinKind::Tangent ||
        meridianJoin(*found, after, arithmeticFloor) != MeridianJoinKind::Tangent)
        return fail(Code::NotExactTangentFillet);
    if (usesVertex(profile, found->fromVertexId) != 2 || usesVertex(profile, found->toVertexId) != 2)
        return fail(Code::SharedJoinVertex);

    const double availableBefore = directedDistance(previous->from, corner.corner, *into);
    const double availableAfter = directedDistance(corner.corner, next->to, *out);
    const double maximum = std::min(availableBefore, availableAfter);
    if (!(maximum > 0.) || !std::isfinite(maximum) || !(originalRadius < maximum))
        return fail(Code::NotExactTangentFillet);
    if (!(radius < maximum))
        return fail(Code::ConsumesStraight, maximum);

    // Same-radius trials retain the exact authored arc, while still applying
    // the requested shape validation policy to the resulting copy.
    const bool unchanged = radius == originalRadius;
    const auto revised = unchanged ? *old : corner.atRadius(radius);
    const auto realizesRadius = [&](Point end)
    {
        const double actual = std::hypot(end.z - revised.center.z, end.r - revised.center.r);
        // Absolute endpoint fitting tolerance would allow unrelated radii after
        // a tiny requested edit at very large coordinates. Refuse that case.
        return std::abs(actual / radius - 1.) <= 1.e-8;
    };
    if (revised.from == corner.corner || revised.to == corner.corner || revised.from == revised.to ||
        (!unchanged && (!realizesRadius(revised.from) || !realizesRadius(revised.to))))
        return fail(Code::UnrepresentableRadius, maximum);
    if (!(directedDistance(previous->from, revised.from, *into) > 0.) ||
        !(directedDistance(revised.to, next->to, *out) > 0.))
        return fail(Code::ConsumesStraight, maximum);

    MeridianProfileInput candidate;
    candidate.length = profile.length();
    candidate.role = profile.role();
    const auto vertices = profile.vertices();
    candidate.vertices.assign(vertices.begin(), vertices.end());
    candidate.outer.assign(outer.begin(), outer.end());
    const auto inner = profile.inner();
    candidate.inner.assign(inner.begin(), inner.end());
    candidate.frontFace = profile.frontFace();
    candidate.backFace = profile.backFace();
    candidate.axis = profile.axis();
    const auto index = static_cast<std::size_t>(found - outer.begin());
    std::get<MeridianLine>(candidate.outer[index - 1].curve).to = revised.from;
    candidate.outer[index].curve = revised;
    std::get<MeridianLine>(candidate.outer[index + 1].curve).from = revised.to;
    for (auto& vertex : candidate.vertices)
    {
        if (vertex.id == found->fromVertexId)
            vertex.point = revised.from;
        else if (vertex.id == found->toVertexId)
            vertex.point = revised.to;
    }

    auto rebuilt = makeMeridianProfile(std::move(candidate), tolerance);
    if (!rebuilt.profile || rebuilt.profile->capability() != MeridianProfileCapability::CertifiedMonotoneSection)
        return {std::nullopt, Code::InvalidRebuiltProfile, maximum, std::move(rebuilt.issues)};
    return {std::move(rebuilt.profile), std::nullopt, maximum, {}};
}
} // namespace pf::compute
