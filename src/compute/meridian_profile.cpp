#include "meridian_profile.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace pf::compute
{
namespace
{
using Code = MeridianProfileIssueCode;
using Boundary = MeridianBoundaryRole;
using Capability = MeridianProfileCapability;
constexpr double fullTurn = 2. * std::numbers::pi;
constexpr double arithmeticFloor = 32. * std::numeric_limits<double>::epsilon();

MeridianProfileIssue issue(Code code, std::string_view edge = {}, std::string_view other = {},
                           std::optional<MeridianCurveError> curve = {}, double z = 0., double value = 0.)
{
    return {code, std::string(edge), std::string(other), curve, z, value};
}

MeridianProfileBuild fail(MeridianProfileIssue problem)
{
    return {std::nullopt, {std::move(problem)}};
}

std::pair<Point, Point> ends(const MeridianCurve& curve)
{
    return std::visit([](const auto& value) { return std::pair{value.from, value.to}; }, curve);
}

std::optional<Point> normalized(double z, double r)
{
    const double scale = std::max(std::abs(z), std::abs(r));
    if (!(scale > 0.) || !std::isfinite(scale))
        return std::nullopt;
    z /= scale;
    r /= scale;
    const double norm = std::hypot(z, r);
    return Point{z / norm, r / norm};
}

std::optional<Point> arcDirection(const MeridianArc& arc, double t)
{
    const auto from = normalized(arc.from.z - arc.center.z, arc.from.r - arc.center.r);
    if (!from)
        return std::nullopt;
    const double angle = arc.signedSweepRadians * t;
    const double s = std::sin(angle), c = std::cos(angle);
    return Point{std::fma(from->z, c, -from->r * s), std::fma(from->z, s, from->r * c)};
}

std::optional<Point> unitTangent(const MeridianCurve& curve, bool atEnd)
{
    if (const auto* line = std::get_if<MeridianLine>(&curve))
        return normalized(line->to.z - line->from.z, line->to.r - line->from.r);
    const auto& arc = std::get<MeridianArc>(curve);
    const auto radial = arcDirection(arc, atEnd ? 1. : 0.);
    if (!radial)
        return std::nullopt;
    const double direction = arc.signedSweepRadians > 0. ? 1. : -1.;
    return Point{-direction * radial->r, direction * radial->z};
}

bool interiorDirection(const MeridianArc& arc, Point axis)
{
    const auto start = arcDirection(arc, 0.);
    if (!start)
        return false;
    const double cross = start->z * axis.r - start->r * axis.z;
    const double dot = start->z * axis.z + start->r * axis.r;
    const double directed = std::atan2(arc.signedSweepRadians > 0. ? cross : -cross, dot);
    const double distance = directed < 0. ? fullTurn + directed : directed;
    return distance > 0. && distance < std::abs(arc.signedSweepRadians);
}

bool foldsZ(const MeridianCurve& curve)
{
    const auto [from, to] = ends(curve);
    if (to.z > from.z)
        return true;
    if (const auto* arc = std::get_if<MeridianArc>(&curve))
        return from.z == to.z || interiorDirection(*arc, {-1., 0.}) || interiorDirection(*arc, {1., 0.});
    return false;
}

struct Graph
{
    const MeridianEdge* edge;
    Point from, to;
    const MeridianArc* arc;
    double radius = 0., branch = 0.;
};

std::optional<std::vector<Graph>> graphChain(std::span<const MeridianEdge> chain)
{
    std::vector<Graph> graphs;
    graphs.reserve(chain.size());
    for (const auto& edge : chain)
    {
        const auto [from, to] = ends(edge.curve);
        if (from.z == to.z)
            continue; // An intermediate shoulder is checked by its two radial limits.
        const auto* arc = std::get_if<MeridianArc>(&edge.curve);
        Graph graph{&edge, from, to, arc};
        if (arc)
        {
            const auto midway = arcDirection(*arc, .5);
            if (!midway || midway->r == 0.)
                return std::nullopt;
            graph.radius = std::hypot(from.z - arc->center.z, from.r - arc->center.r);
            graph.branch = midway->r > 0. ? 1. : -1.;
        }
        graphs.push_back(graph);
    }
    return graphs;
}

std::optional<double> radiusForWall(const Graph& graph, double z, bool outside)
{
    if (!graph.arc)
        return std::lerp(graph.from.r, graph.to.r, (z - graph.from.z) / (graph.to.z - graph.from.z));
    double x = std::abs((z - graph.arc->center.z) / graph.radius);
    if (x > 1.)
    {
        // Only a floating point overshoot of the circle argument may be clamped.
        // Endpoint fitting tolerance is not authority to manufacture a missing domain.
        if (x > 1. + arithmeticFloor)
            return std::nullopt;
        x = 1.;
    }
    const double h = std::sqrt((1. - x) * (1. + x));
    double r = std::fma(graph.branch * graph.radius, h, graph.arc->center.r);
    // Check both the ideal circle and the supplied vertex at shared stations.
    const auto conservative = [&](double stored) { return outside ? std::min(r, stored) : std::max(r, stored); };
    if (z == graph.from.z)
        r = conservative(graph.from.r);
    if (z == graph.to.z)
        r = conservative(graph.to.r);
    return std::isfinite(r) ? std::optional<double>(r) : std::nullopt;
}

std::optional<double> stationaryPoint(const Graph& outside, const Graph& inner, double lo, double hi)
{
    if (!outside.arc && !inner.arc)
        return std::nullopt;
    if (outside.arc && inner.arc)
    {
        // The odd normalized slope function is strictly monotone. Equality
        // of both circle slopes therefore reduces to this linear expression.
        const double scale = std::max(outside.radius, inner.radius);
        const double a = outside.branch * (inner.radius / scale);
        const double b = inner.branch * (outside.radius / scale);
        const auto f = [&](double z)
        {
            return std::fma(a, (z - outside.arc->center.z) / scale, -b * ((z - inner.arc->center.z) / scale));
        };
        const double low = f(lo), high = f(hi);
        if ((low < 0. && high > 0.) || (low > 0. && high < 0.))
        {
            const double maxAbs = std::max(std::abs(low), std::abs(high));
            if (std::isfinite(maxAbs))
            {
                const double left = std::abs(low) / maxAbs, right = std::abs(high) / maxAbs;
                return std::lerp(lo, hi, left / (left + right));
            }
        }
        return std::nullopt; // Ends (including constant slope equality) are already checked.
    }
    const auto& arc = outside.arc ? outside : inner;
    const auto& line = outside.arc ? inner : outside;
    const auto direction = normalized(line.to.z - line.from.z, line.to.r - line.from.r);
    if (!direction)
        return std::nullopt;
    const double normalizedSlope = direction->z < 0. ? -direction->r : direction->r;
    const double z = std::fma(-arc.branch * arc.radius, normalizedSlope, arc.arc->center.z);
    return lo < z && z < hi ? std::optional<double>(z) : std::nullopt;
}

struct WallCheck
{
    std::optional<MeridianWallWitness> minimum;
    std::optional<MeridianProfileIssue> problem;
};

WallCheck inspectWall(std::span<const MeridianEdge> outside, std::span<const MeridianEdge> bore, double tolerance)
{
    const auto od = graphChain(outside), id = graphChain(bore);
    if (!od || !id || od->empty() || id->empty())
        return {{}, issue(Code::WallUncertain)};

    WallCheck result;
    const auto witnessAt = [&](const Graph& o, const Graph& i, double z, bool shoulder)
    {
        const auto ro = radiusForWall(o, z, true), ri = radiusForWall(i, z, false);
        if (!ro || !ri)
        {
            if (!result.problem)
                result.problem = issue(Code::WallUncertain, o.edge->id, i.edge->id, {}, z);
            return;
        }
        const double wall = *ro - *ri;
        if (!result.minimum || wall < result.minimum->radialWall ||
            (wall == result.minimum->radialWall && shoulder && !result.minimum->commonShoulder))
            result.minimum = MeridianWallWitness{wall, z, o.edge->id, i.edge->id, shoulder};
    };
    for (std::size_t o = 0, i = 0; o < od->size() && i < id->size();)
    {
        const auto& outer = (*od)[o];
        const auto& inner = (*id)[i];
        const double lo = std::max(outer.to.z, inner.to.z), hi = std::min(outer.from.z, inner.from.z);
        if (lo <= hi)
        {
            witnessAt(outer, inner, lo, lo == hi);
            if (lo < hi)
            {
                witnessAt(outer, inner, hi, false);
                if (const auto at = stationaryPoint(outer, inner, lo, hi))
                    if (lo < *at && *at < hi)
                        witnessAt(outer, inner, *at, false);
            }
        }
        if (outer.to.z == inner.to.z)
        {
            // Moving both iterators would skip the crossed annuli at coincident shoulders.
            // Test previous/outgoing against next/incoming on each side before advancing.
            if (o + 1 < od->size() && i + 1 < id->size())
            {
                const auto& nextOuter = (*od)[o + 1];
                const auto& nextInner = (*id)[i + 1];
                const bool outerShoulder = nextOuter.from.r != outer.to.r;
                const bool innerShoulder = nextInner.from.r != inner.to.r;
                if (nextOuter.from.z == outer.to.z && nextInner.from.z == inner.to.z &&
                    (outerShoulder || innerShoulder))
                {
                    const bool common = outerShoulder && innerShoulder;
                    witnessAt(outer, nextInner, outer.to.z, common);
                    witnessAt(nextOuter, inner, inner.to.z, common);
                }
            }
            ++o;
            ++i;
        }
        else if (outer.to.z > inner.to.z)
            ++o;
        else
            ++i;
    }

    if (result.minimum)
    {
        const auto& w = *result.minimum;
        if (w.radialWall <= 0.)
            result.problem = issue(w.commonShoulder ? Code::ShoulderContact : Code::WallContact,
                                   w.outerEdgeId, w.innerEdgeId, {}, w.z, w.radialWall);
        else if (!result.problem && w.radialWall <= tolerance)
            result.problem = issue(Code::WallUncertain, w.outerEdgeId, w.innerEdgeId, {}, w.z, w.radialWall);
    }
    else if (!result.problem)
        result.problem = issue(Code::WallUncertain);
    return result;
}

struct VertexIndex
{
    std::unordered_map<std::string_view, Point> points;
    std::unordered_set<std::string_view> used;
    std::unordered_set<std::string_view> edges;
};

std::optional<MeridianProfileIssue> checkEdge(const MeridianEdge& edge, Boundary role, VertexIndex& index,
                                              double endpointTolerance)
{
    if (edge.id.empty())
        return issue(Code::InvalidEdge);
    if (!index.edges.insert(edge.id).second)
        return issue(Code::DuplicateEdge, edge.id);
    if (edge.role != role)
        return issue(Code::WrongBoundaryRole, edge.id);
    const auto from = index.points.find(edge.fromVertexId), to = index.points.find(edge.toVertexId);
    if (from == index.points.end() || to == index.points.end())
        return issue(Code::UnknownVertex, edge.id);
    const auto [start, end] = ends(edge.curve);
    if (from->second != start || to->second != end)
        return issue(Code::VertexPointMismatch, edge.id);
    if (const auto why = validateMeridianCurve(edge.curve, endpointTolerance))
        return issue(Code::InvalidEdge, edge.id, {}, why);
    index.used.insert(edge.fromVertexId);
    index.used.insert(edge.toVertexId);
    return std::nullopt;
}

std::optional<MeridianProfileIssue> checkChain(std::span<const MeridianEdge> chain, Boundary role, VertexIndex& index,
                                               double length, double endpointTolerance, double& extent,
                                               std::vector<MeridianProfileIssue>& folds)
{
    const MeridianEdge* previous = nullptr;
    int shoulderDirection = 0;
    for (const auto& edge : chain)
    {
        if (const auto bad = checkEdge(edge, role, index, endpointTolerance))
            return bad;
        if (previous && previous->toVertexId != edge.fromVertexId)
            return issue(Code::DisconnectedChain, previous->id, edge.id);
        const auto [from, to] = ends(edge.curve);
        const auto bounds = meridianBounds(edge.curve);
        // Vertex planes are exact. Allow only arithmetic evaluation noise in
        // the intrinsic arc's Z bound, not a backwards edge beyond a face.
        const double datumRoundoff = arithmeticFloor * std::max({length, std::abs(bounds.minZ), std::abs(bounds.maxZ)});
        if (bounds.minZ < -length - datumRoundoff || bounds.maxZ > datumRoundoff)
            return issue(Code::InvalidDatum, edge.id, {}, {}, bounds.minZ, bounds.maxZ);
        extent = std::max(extent, bounds.maxR);

        if (role == Boundary::Inner && bounds.minR <= 0.)
            return issue(Code::AxisContact, edge.id, {}, {}, 0., bounds.minR);
        if (role == Boundary::Outer)
        {
            const auto touchesMiddle = [=](Point p) { return p.r == 0. && p.z < 0. && p.z > -length; };
            if (touchesMiddle(from) || touchesMiddle(to))
                return issue(Code::AxisContact, edge.id);
            if (const auto* arc = std::get_if<MeridianArc>(&edge.curve))
            {
                const double r = std::hypot(arc->from.z - arc->center.z, arc->from.r - arc->center.r);
                if (arc->center.r == r && interiorDirection(*arc, {0., -1.}))
                    return issue(Code::AxisContact, edge.id, {}, {}, arc->center.z);
            }
            else if (from.r == 0. && to.r == 0.)
                return issue(Code::AxisContact, edge.id);
        }

        if (foldsZ(edge.curve))
            folds.push_back(issue(Code::AxialFold, edge.id));
        if (std::holds_alternative<MeridianLine>(edge.curve) && from.z == to.z)
        {
            if (from.z == 0. || from.z == -length)
                return issue(Code::InvalidClosure, edge.id);
            const int direction = to.r > from.r ? 1 : -1;
            if (shoulderDirection && shoulderDirection != direction)
                return issue(Code::BacktrackingShoulder, previous->id, edge.id, {}, from.z);
            shoulderDirection = direction;
        }
        else
            shoulderDirection = 0;
        previous = &edge;
    }
    if (const auto front = ends(chain.front().curve).first, rear = ends(chain.back().curve).second;
        front.z != 0. || rear.z != -length)
        return issue(Code::InvalidDatum, chain.front().id, chain.back().id);
    return std::nullopt;
}

std::optional<MeridianProfileIssue> checkFace(const std::optional<MeridianEdge>& edge, Boundary role,
                                              std::string_view from, std::string_view to, double z, VertexIndex& index,
                                              double endpointTolerance)
{
    if (!edge)
        return from == to ? std::nullopt : std::optional<MeridianProfileIssue>(issue(Code::MissingClosure, {}, {}, {}, z));
    if (const auto problem = checkEdge(*edge, role, index, endpointTolerance))
        return problem;
    const auto* line = std::get_if<MeridianLine>(&edge->curve);
    if (!line || edge->fromVertexId != from || edge->toVertexId != to ||
        line->from.z != z || line->to.z != z ||
        (role == Boundary::FrontFace ? line->from.r >= line->to.r : line->from.r <= line->to.r))
        return issue(Code::InvalidClosure, edge->id, {}, {}, z);
    return std::nullopt;
}
} // namespace

MeridianProfile::MeridianProfile(MeridianProfileInput input, MeridianProfileCapability capability,
                                 std::optional<MeridianWallWitness> minimum)
    : data(std::move(input)), kind(capability), wall(std::move(minimum))
{
}

MeridianProfileBuild makeMeridianProfile(MeridianProfileInput input, MeridianProfileTolerance tolerance)
{
    if (!(input.length > 0.) || !std::isfinite(input.length))
        return fail(issue(Code::InvalidLength));
    if (!std::isfinite(tolerance.absoluteMm) || tolerance.absoluteMm < 0. ||
        !std::isfinite(tolerance.relative) || tolerance.relative < 0.)
        return fail(issue(Code::InvalidTolerance));
    if (input.outer.empty())
        return fail(issue(Code::MissingOuter));
    if (!input.inner.empty() && input.axis)
        return fail(issue(Code::UnexpectedAxis, input.axis->id));
    if (input.inner.empty() && !input.axis)
        return fail(issue(Code::MissingClosure));

    VertexIndex index;
    index.points.reserve(input.vertices.size());
    double extent = input.length;
    for (const auto& vertex : input.vertices)
    {
        const auto p = vertex.point;
        if (vertex.id.empty() || !std::isfinite(p.z) || !std::isfinite(p.r) || p.r < 0. || p.z < -input.length || p.z > 0.)
            return fail(issue(Code::InvalidVertex, vertex.id, {}, {}, p.z, p.r));
        if (!index.points.emplace(vertex.id, p).second)
            return fail(issue(Code::DuplicateVertex, vertex.id));
        extent = std::max(extent, p.r);
    }
    const double endpointTolerance = std::max(tolerance.absoluteMm, tolerance.relative * extent);
    if (!std::isfinite(endpointTolerance))
        return fail(issue(Code::InvalidTolerance));

    std::vector<MeridianProfileIssue> folds;
    if (const auto problem = checkChain(input.outer, Boundary::Outer, index, input.length, endpointTolerance, extent, folds))
        return fail(*problem);
    const auto& outerFirst = input.outer.front();
    const auto& outerLast = input.outer.back();
    const MeridianEdge* innerFirst = nullptr;
    const MeridianEdge* innerLast = nullptr;
    if (input.inner.empty())
    {
        const auto& axis = *input.axis;
        if (const auto problem = checkEdge(axis, Boundary::Axis, index, endpointTolerance))
            return fail(*problem);
        const auto* line = std::get_if<MeridianLine>(&axis.curve);
        if (!line || line->from != Point{0., 0.} || line->to != Point{-input.length, 0.})
            return fail(issue(Code::InvalidClosure, axis.id));
        innerFirst = innerLast = &axis;
    }
    else
    {
        if (const auto problem = checkChain(input.inner, Boundary::Inner, index, input.length, endpointTolerance, extent, folds))
            return fail(*problem);
        innerFirst = &input.inner.front();
        innerLast = &input.inner.back();
    }

    if (const auto problem = checkFace(input.frontFace, Boundary::FrontFace, innerFirst->fromVertexId,
                                       outerFirst.fromVertexId, 0., index, endpointTolerance))
        return fail(*problem);
    if (const auto problem = checkFace(input.backFace, Boundary::BackFace, outerLast.toVertexId,
                                       innerLast->toVertexId, -input.length, index, endpointTolerance))
        return fail(*problem);
    if (index.used.size() != index.points.size())
        return fail(issue(Code::InvalidVertex));

    if (!folds.empty())
        return {MeridianProfile(std::move(input), Capability::AnalyticPreview, {}), std::move(folds)};

    std::optional<MeridianWallWitness> wall;
    if (!input.inner.empty())
    {
        const double requiredWall = std::max(tolerance.absoluteMm, tolerance.relative * extent);
        if (!std::isfinite(requiredWall))
            return fail(issue(Code::InvalidTolerance));
        auto assessed = inspectWall(input.outer, input.inner, requiredWall);
        if (assessed.problem)
            return fail(std::move(*assessed.problem));
        wall = std::move(assessed.minimum);
    }
    return {MeridianProfile(std::move(input), Capability::CertifiedMonotoneSection, std::move(wall)), {}};
}

MeridianProfileBuild mirrorMeridianProfile(const MeridianProfile& profile, MeridianProfileTolerance tolerance)
{
    auto input = profile.data;
    const auto turnEdge = [&](MeridianEdge& edge)
    {
        edge.curve = reverseMeridianCurve(mirrorMeridianCurve(edge.curve, input.length));
        std::swap(edge.fromVertexId, edge.toVertexId);
    };
    try
    {
        for (auto& vertex : input.vertices)
            vertex.point.z = -input.length - vertex.point.z;
        for (auto* chain : {&input.outer, &input.inner})
        {
            std::reverse(chain->begin(), chain->end());
            for (auto& edge : *chain)
                turnEdge(edge);
        }
        if (input.axis)
            turnEdge(*input.axis);
        std::swap(input.frontFace, input.backFace);
        if (input.frontFace)
        {
            turnEdge(*input.frontFace);
            input.frontFace->role = Boundary::FrontFace;
        }
        if (input.backFace)
        {
            turnEdge(*input.backFace);
            input.backFace->role = Boundary::BackFace;
        }
    }
    catch (const std::overflow_error&)
    {
        return fail(issue(Code::InvalidEdge, {}, {}, MeridianCurveError::NonFinite));
    }
    return makeMeridianProfile(std::move(input), tolerance);
}

MeridianJoinKind meridianJoin(const MeridianEdge& first, const MeridianEdge& second, double angularTolerance)
{
    if (first.toVertexId.empty() || first.toVertexId != second.fromVertexId ||
        ends(first.curve).second != ends(second.curve).first)
        return MeridianJoinKind::Disconnected;
    if (!std::isfinite(angularTolerance) || angularTolerance < 0.)
        throw std::invalid_argument("Meridian tangent tolerance must be finite and nonnegative.");
    const auto a = unitTangent(first.curve, true), b = unitTangent(second.curve, false);
    if (!a || !b)
        return MeridianJoinKind::Corner;
    const double cross = std::fma(a->z, b->r, -a->r * b->z), dot = std::fma(a->z, b->z, a->r * b->r);
    return std::abs(cross) <= angularTolerance && dot > 0. ? MeridianJoinKind::Tangent : MeridianJoinKind::Corner;
}

namespace
{
constexpr long double integralErrorScale = 96.L * std::numeric_limits<long double>::epsilon();

long double square(long double value)
{
    return value * value;
}

long double orientedIntegral(const MeridianCurve& curve)
{
    if (const auto* line = std::get_if<MeridianLine>(&curve))
    {
        const long double dz = static_cast<long double>(line->to.z) - line->from.z;
        if (dz == 0.)
            return 0.;
        const long double a = line->from.r, b = line->to.r;
        return dz * (a * a + a * b + b * b) / 3.L;
    }
    const auto& arc = std::get<MeridianArc>(curve);
    const long double z = static_cast<long double>(arc.from.z) - arc.center.z;
    const long double r = static_cast<long double>(arc.from.r) - arc.center.r;
    const long double radius = std::hypot(z, r), c = arc.center.r;
    const long double begin = std::atan2(r, z), delta = arc.signedSweepRadians;
    const long double end = begin + delta, half = delta / 2.L, mid = begin + half;
    const long double midSin = std::sin(mid), sinHalf = std::sin(half), sinDelta = std::sin(delta);
    // Analytic integrals of sin, sin² and sin³ in the unwrapped sweep.
    // Difference identities avoid subtracting almost equal antiderivatives.
    const long double j1 = 2.L * midSin * sinHalf;
    const long double delta2 = delta * delta;
    const long double deltaMinusSin = std::abs(delta) < .001L
        ? delta * delta2 * (1.L / 6.L - delta2 * (1.L / 120.L - delta2 / 5040.L))
        : delta - sinDelta;
    const long double j2 = deltaMinusSin / 2.L + square(midSin) * sinDelta;
    const long double j3 = j1 * (square(std::sin(begin)) + square(std::sin(end)) + square(midSin) + square(sinHalf)) / 3.L;
    const long double a = c * c * j1, b = 2.L * c * radius * j2, d = radius * radius * j3;
    const long double sum = (a + b) + d, magnitude = std::abs(a) + std::abs(b) + std::abs(d);
    if (!std::isfinite(sum) || !std::isfinite(magnitude) || !(sum > integralErrorScale * magnitude))
        throw std::range_error("Meridian arc volume is not resolved at numerical precision.");
    return -radius * sum;
}
} // namespace

double meridianVolume(const MeridianProfile& profile)
{
    if (profile.capability() != MeridianProfileCapability::CertifiedMonotoneSection)
        throw std::invalid_argument("An analytic preview does not have a certified volume.");
    long double integral = 0., compensation = 0., absolute = 0.;
    const auto add = [&](long double term)
    {
        absolute += std::abs(term);
        const long double corrected = term - compensation;
        const long double next = integral + corrected;
        compensation = (next - integral) - corrected;
        integral = next;
    };
    for (const auto& edge : profile.outer())
        add(orientedIntegral(edge.curve));
    for (const auto& edge : profile.inner())
        add(-orientedIntegral(edge.curve));
    // The faces have dZ=0 and the solid's axis has r=0.
    const long double value = -integral * std::numbers::pi_v<long double>;
    if (!std::isfinite(value) || !std::isfinite(absolute) || !(-integral > integralErrorScale * absolute) ||
        value > std::numeric_limits<double>::max())
        throw std::range_error("Meridian volume is not resolved at numerical precision.");
    const auto result = static_cast<double>(value);
    if (!(result > 0.))
        throw std::range_error("Meridian volume is outside the result range.");
    return result;
}
} // namespace pf::compute
