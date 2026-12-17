#include "step_analytic_profile.h"
#include "step_analytic_preview.h"
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Ax1.hxx>
#include <gp_Circ.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>
#include <gp_Torus.hxx>
#include <gp_Vec.hxx>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace pf_step
{
namespace
{
constexpr double mm = 1.e-5, rad = 1.e-7;
constexpr double pi = std::numbers::pi;
constexpr std::size_t none = std::numeric_limits<std::size_t>::max();
constexpr std::size_t maximumFaces = 256;
using ShapeMap = NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher>;

bool close(double a, double b, double tolerance = mm)
{
    return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= tolerance;
}

bool coaxial(const gp_Ax1& a, const gp_Ax1& b)
{
    return a.Direction().IsParallel(b.Direction(), rad) && gp_Lin(a).Distance(b.Location()) <= mm;
}

struct Ring
{
    TopoDS_Edge edge;
    double z, r;
    std::array<std::size_t, 2> faces{none, none};
    bool pinZ = false, pinR = false;
};

enum class FaceKind { cylinder, annulus, disc, fillet };
struct Face
{
    FaceKind kind{};
    // Plane station or cylinder radius; for a fillet this is its axial center.
    double value = 0;
    std::array<std::size_t, 2> rings{none, none};
    std::optional<FilletDetail> detail;
    double axialSign = 0;
};

bool addRing(std::vector<Ring>& rings, const Ring& ring, std::size_t& target, std::size_t face)
{
    for (std::size_t i = 0; i < rings.size(); ++i)
        if (rings[i].edge.IsSame(ring.edge))
        {
            auto& shared = rings[i];
            if (shared.faces[1] != none || shared.faces[0] == face ||
                !close(shared.z, ring.z) || !close(shared.r, ring.r))
                return false;
            shared.faces[1] = face;
            target = i;
            return true;
        }
    target = rings.size();
    rings.push_back(ring);
    rings.back().faces[0] = face;
    return true;
}

bool undividedPlaneRims(const TopoDS_Face& face, const std::array<Ring, 2>& rims, std::size_t n)
{
    std::array<bool, 2> found{};
    std::size_t seen = 0;
    for (TopExp_Explorer wires(face, TopAbs_WIRE); wires.More(); wires.Next())
    {
        ShapeMap edges;
        TopExp::MapShapes(wires.Current(), TopAbs_EDGE, edges);
        if (++seen > n || edges.Extent() != 1)
            return false;
        bool foundRim = false;
        for (std::size_t i = 0; i < n; ++i)
            if (!found[i] && rims[i].edge.IsSame(edges(1)))
            {
                foundRim = found[i] = true;
                break;
            }
        if (!foundRim)
            return false;
    }
    return seen == n;
}

bool matchesArea(const TopoDS_Face& face, double expected)
{
    GProp_GProps props;
    BRepGProp::SurfaceProperties(face, props);
    return expected > 0 && close(expected, props.Mass(), std::max(mm, expected * rad));
}
} // namespace

std::optional<AnalyticProfile> recognizeAnalyticProfile(const TopoDS_Shape& solid, const gp_Ax1& axis)
{
    if (solid.IsNull() || solid.ShapeType() != TopAbs_SOLID)
        return {};
    const auto project = [&](const gp_Pnt& point) { return gp_Vec(axis.Location(), point).Dot(gp_Vec(axis.Direction())); };
    std::vector<Ring> rings;
    std::vector<Face> faces;
    std::vector<std::size_t> ends;
    auto fillet = none;
    for (TopExp_Explorer all(solid, TopAbs_FACE); all.More(); all.Next())
    {
        if (faces.size() >= maximumFaces)
            return {};
        const auto face = TopoDS::Face(all.Current());
        const BRepAdaptor_Surface surface(face);
        const auto type = surface.GetType();
        if (type != GeomAbs_Plane && type != GeomAbs_Cylinder && type != GeomAbs_Torus)
            return {};
        ShapeMap edges;
        TopExp::MapShapes(face, TopAbs_EDGE, edges);
        if (edges.Extent() < 1 || edges.Extent() > 3)
            return {};
        std::array<Ring, 2> rims{};
        std::size_t n = 0;
        int seams = 0;
        for (int i = 1; i <= edges.Extent(); ++i)
        {
            const auto edge = TopoDS::Edge(edges(i));
            if (BRep_Tool::Degenerated(edge))
                return {};
            const BRepAdaptor_Curve curve(edge);
            if (BRep_Tool::IsClosed(edge, face))
            {
                if (++seams > 1 || type == GeomAbs_Plane ||
                    (type == GeomAbs_Cylinder && (curve.GetType() != GeomAbs_Line ||
                    !curve.Line().Direction().IsParallel(axis.Direction(), rad))))
                    return {};
                continue;
            }
            if (n >= rims.size() || curve.GetType() != GeomAbs_Circle ||
                !close(curve.LastParameter() - curve.FirstParameter(), 2 * pi, rad))
                return {};
            const auto circle = curve.Circle();
            if (!coaxial(circle.Axis(), axis) || !(circle.Radius() > mm) || !std::isfinite(circle.Radius()))
                return {};
            const auto z = project(circle.Location());
            if (!std::isfinite(z))
                return {};
            rims[n++] = {edge, z, circle.Radius()};
        }
        Face record;
        if (type == GeomAbs_Plane)
        {
            const auto plane = surface.Plane();
            const auto z = project(plane.Location());
            if (n == 0 || seams != 0 || !plane.Axis().Direction().IsParallel(axis.Direction(), rad) ||
                !undividedPlaneRims(face, rims, n) || !close(z, rims[0].z) || (n == 2 && !close(z, rims[1].z)))
                return {};
            const auto inner = n == 1 ? 0. : std::min(rims[0].r, rims[1].r);
            const auto outer = n == 1 ? rims[0].r : std::max(rims[0].r, rims[1].r);
            if (!(outer - inner > mm) || !matchesArea(face, pi * (outer - inner) * (outer + inner)))
                return {};
            record.kind = n == 1 ? FaceKind::disc : FaceKind::annulus;
            record.value = z;
            if (n == 1)
            {
                if (ends.size() == 2)
                    return {};
                ends.push_back(faces.size());
            }
        }
        else if (type == GeomAbs_Cylinder)
        {
            const auto cylinder = surface.Cylinder();
            const auto height = std::abs(rims[0].z - rims[1].z);
            if (n != 2 || seams != 1 || !coaxial(cylinder.Axis(), axis) || !(height > mm) ||
                !close(surface.LastUParameter() - surface.FirstUParameter(), 2 * pi, rad) ||
                !close(cylinder.Radius(), rims[0].r) || !close(cylinder.Radius(), rims[1].r) ||
                !matchesArea(face, 2 * pi * cylinder.Radius() * height))
                return {};
            record.kind = FaceKind::cylinder;
            record.value = cylinder.Radius();
        }
        else
        {
            if (n != 2 || seams != 1 || fillet != none)
                return {};
            record.detail = recognizeFilletDetail(solid, face, axis);
            if (!record.detail)
                return {};
            const auto& detail = *record.detail;
            if (!close(rims[0].r, detail.from[1]))
                std::swap(rims[0], rims[1]);
            const auto minor = -detail.center[0];
            record.kind = FaceKind::fillet;
            record.value = project(surface.Torus().Location());
            if (!close(rims[0].r, detail.from[1]) || !close(std::abs(rims[0].z - record.value), minor) ||
                !close(rims[1].r, detail.to[1]) || !close(rims[1].z, record.value))
                return {};
            record.axialSign = std::copysign(1., rims[0].z - record.value);
            fillet = faces.size();
        }
        for (std::size_t i = 0; i < n; ++i)
            if (!addRing(rings, rims[i], record.rings[i], faces.size()))
                return {};
        faces.push_back(std::move(record));
    }
    if (ends.size() != 2 || fillet == none || !std::ranges::all_of(rings, [](const Ring& r) { return r.faces[1] != none; }))
        return {};

    // Every actual B-rep ring is a common vertex of its two faces. Preserve
    // exact analytic torus endpoints and make adjacent lines use those same
    // vertices, only within the CAD tolerance already checked above.
    const auto& curved = faces[fillet];
    const auto& detail = *curved.detail;
    const auto minor = -detail.center[0];
    auto& planeRim = rings[curved.rings[0]];
    auto& cylinderRim = rings[curved.rings[1]];
    planeRim.z = curved.value + curved.axialSign * minor;
    planeRim.r = detail.from[1];
    cylinderRim.z = curved.value;
    cylinderRim.r = detail.to[1];
    planeRim.pinZ = cylinderRim.pinZ = planeRim.pinR = cylinderRim.pinR = true;
    for (const auto& face : faces)
    {
        if (face.kind == FaceKind::fillet)
            continue;
        const auto a = face.rings[0], b = face.rings[1];
        const bool axial = face.kind == FaceKind::cylinder;
        const auto pinned = [&](std::size_t i) { return axial ? rings[i].pinR : rings[i].pinZ; };
        const auto coord = [&](std::size_t i) -> double& { return axial ? rings[i].r : rings[i].z; };
        const auto value = pinned(a) ? coord(a) : (b != none && pinned(b) ? coord(b) : face.value);
        for (auto i : face.rings)
            if (i != none)
            {
                if (!close(coord(i), value) || !close(face.value, value))
                    return {};
                coord(i) = value;
            }
    }

    auto front = ends[0], back = ends[1];
    if (rings[faces[front].rings[0]].r > rings[faces[back].rings[0]].r)
        std::swap(front, back);
    const auto startRing = faces[front].rings[0], endRing = faces[back].rings[0];
    if (!(rings[endRing].r - rings[startRing].r > mm))
        return {}; // Equal end radii do not prove a unique CAD orientation for this narrow subset.
    const auto datum = rings[startRing].z;
    const auto direction = datum > rings[endRing].z ? 1. : -1.;
    const auto localZ = [&](double z) { return (z - datum) * direction; };
    const auto point = [&](std::size_t i) -> std::array<double, 2>
    {
        return {i == startRing ? 0. : localZ(rings[i].z), rings[i].r};
    };
    const auto length = -localZ(rings[endRing].z);
    if (!(length > mm) || !std::isfinite(length))
        return {};

    AnalyticProfile result{length, 0., {}};
    result.outline.reserve(faces.size() + 1);
    std::vector<bool> visited(faces.size());
    visited[front] = true;
    std::size_t former = front, ring = startRing, cylinderNumber = 0, shoulderNumber = 0;
    long double sweptVolume = 0.;
    while (true)
    {
        const auto& rec = rings[ring];
        if (rec.faces[0] != former && rec.faces[1] != former)
            return {};
        const auto next = rec.faces[rec.faces[0] == former ? 1 : 0];
        if (visited[next])
            return {};
        visited[next] = true;
        if (next == back)
        {
            if (ring != endRing)
                return {};
            break;
        }
        const auto& face = faces[next];
        if (face.kind == FaceKind::disc || (face.rings[0] != ring && face.rings[1] != ring))
            return {};
        const auto a = face.rings[0], b = face.rings[1];
        const auto other = a == ring ? b : a;
        const auto from = point(ring), to = point(other);
        const auto depth = from[0] - to[0];
        if (from[1] <= mm || to[1] <= mm || to[0] < -length || from[0] > 0 ||
            (face.kind == FaceKind::annulus ? (depth != 0. || close(from[1], to[1])) : !(depth > mm)))
            return {};
        using Surface = MeridianSurface;
        if (face.kind == FaceKind::cylinder)
        {
            result.outline.push_back({"cad.od." + std::to_string(++cylinderNumber), Surface::outerCylinder, from, to, {}});
            sweptVolume += std::numbers::pi_v<long double> * from[1] * from[1] * depth;
        }
        else if (face.kind == FaceKind::annulus)
        {
            if (result.outline.empty() || result.outline.back().surface == Surface::outerShoulder)
                return {};
            result.outline.push_back({"cad.shoulder." + std::to_string(++shoulderNumber), Surface::outerShoulder, from, to, {}});
        }
        else
        {
            const auto sweep = detail.sweepRadians * curved.axialSign * direction * (ring == a ? 1. : -1.);
            const MeridianSweep arc{{localZ(curved.value), detail.center[1]}, sweep};
            result.outline.push_back({"cad.fillet.1", Surface::outerFillet, from, to, arc});
            // For this quarter, r(u) = cR +/- sqrt(a*a-u*u), 0 <= u <= a.
            // Closed-form integral of pi*r(u)^2, independent of traversal signs.
            const auto sign = std::copysign(1., detail.to[1] - detail.center[1]);
            const long double aR = minor, cR = detail.center[1], p = std::numbers::pi_v<long double>;
            sweptVolume += p * aR * (cR * cR + sign * p / 2 * cR * aR + 2 * aR * aR / 3);
        }
        former = next;
        ring = other;
    }
    if (result.outline.empty() || result.outline.front().surface != MeridianSurface::outerCylinder ||
        result.outline.back().surface != MeridianSurface::outerCylinder ||
        !std::ranges::all_of(visited, [](bool used) { return used; }))
        return {};
    using Surface = MeridianSurface;
    result.outline.push_back({"cad.end.back", Surface::backEnd, point(endRing), {-length, 0.}, {}});
    result.outline.push_back({"cad.axis", Surface::solidAxis, {-length, 0.}, {0., 0.}, {}});
    result.outline.push_back({"cad.end.front", Surface::frontEnd, {0., 0.}, point(startRing), {}});

    GProp_GProps properties;
    BRepGProp::VolumeProperties(solid, properties);
    result.volumeMm3 = static_cast<double>(sweptVolume);
    if (!(result.volumeMm3 > 0.) ||
        !close(result.volumeMm3, properties.Mass(), std::max(mm, result.volumeMm3 * rad)))
        return {};
    return result;
}
} // namespace pf_step
