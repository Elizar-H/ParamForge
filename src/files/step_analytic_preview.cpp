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
#include <numbers>

namespace pf_step
{
namespace
{
constexpr double distanceTolerance = 1.e-5; // mm; same scale as the linear worker.
constexpr double angularTolerance = 1.e-7; // rad
constexpr double pi = std::numbers::pi;

bool close(double a, double b, double tolerance = distanceTolerance)
{
    return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= tolerance;
}

struct Ring
{
    TopoDS_Edge edge;
    double z = 0;
    double radius = 0;
};

bool coaxial(const gp_Ax1& shaft, const gp_Ax1& other)
{
    return other.Direction().IsParallel(shaft.Direction(), angularTolerance) &&
           gp_Lin(shaft).Distance(other.Location()) <= distanceTolerance;
}

bool fullCircleCurve(const BRepAdaptor_Curve& curve)
{
    return curve.GetType() == GeomAbs_Circle &&
           close(curve.LastParameter() - curve.FirstParameter(), 2 * pi, angularTolerance);
}

bool ringHasSingleNeighbor(const TopoDS_Shape& solid, const TopoDS_Face& torus, const Ring& ring,
                           GeomAbs_SurfaceType expected)
{
    int matches = 0;
    for (TopExp_Explorer faces(solid, TopAbs_FACE); faces.More(); faces.Next())
    {
        const auto other = TopoDS::Face(faces.Current());
        if (other.IsSame(torus))
            continue;
        for (TopExp_Explorer edges(other, TopAbs_EDGE); edges.More(); edges.Next())
            if (edges.Current().IsSame(ring.edge))
            {
                const BRepAdaptor_Surface surface(other);
                if (surface.GetType() != expected || ++matches > 1)
                    return false;
                if (expected == GeomAbs_Cylinder && !close(surface.Cylinder().Radius(), ring.radius))
                    return false;
                break;
            }
    }
    return matches == 1;
}
} // namespace

std::optional<FilletDetail> recognizeFilletDetail(const TopoDS_Shape& solid, const TopoDS_Face& face,
                                                const gp_Ax1& axis)
{
    const BRepAdaptor_Surface surface(face);
    if (surface.GetType() != GeomAbs_Torus)
        return {};
    const auto torus = surface.Torus();
    const double major = torus.MajorRadius(), minor = torus.MinorRadius();
    if (!coaxial(axis, torus.Axis()) || !(minor > distanceTolerance) || !(major - minor > distanceTolerance))
        return {};

    const double u0 = surface.FirstUParameter(), u1 = surface.LastUParameter();
    const double v0 = surface.FirstVParameter(), v1 = surface.LastVParameter();
    if (!close(u1 - u0, 2 * pi, angularTolerance) || !close(v1 - v0, pi / 2, angularTolerance))
        return {}; // No partial revolutions, meridian extensions, or split torus patches yet.

    // Do not upgrade an off-axis feature, cut-out or freeform part just
    // because its first unsupported face happens to be a torus.
    int count = 0;
    for (TopExp_Explorer faces(solid, TopAbs_FACE); faces.More(); faces.Next())
    {
        if (++count > 256)
            return {};
        const auto other = TopoDS::Face(faces.Current());
        if (other.IsSame(face))
            continue;
        const BRepAdaptor_Surface s(other);
        if (s.GetType() == GeomAbs_Plane)
        {
            if (!s.Plane().Axis().Direction().IsParallel(axis.Direction(), angularTolerance))
                return {};
        }
        else if (s.GetType() == GeomAbs_Cylinder)
        {
            if (!coaxial(axis, s.Cylinder().Axis()) ||
                !close(s.LastUParameter() - s.FirstUParameter(), 2 * pi, angularTolerance))
                return {};
        }
        else
            return {};
    }

    const auto project = [&](const gp_Pnt& pt) { return gp_Vec(axis.Location(), pt).Dot(gp_Vec(axis.Direction())); };
    const double axialCenter = project(torus.Location());
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
    TopExp::MapShapes(face, TopAbs_EDGE, edges);
    if (edges.Extent() != 3)
        return {}; // Exactly two rim circles and one periodic seam.
    std::array<Ring, 2> rings;
    std::size_t ringCount = 0;
    int seams = 0;
    for (int i = 1; i <= edges.Extent(); ++i)
    {
        const auto edge = TopoDS::Edge(edges(i));
        if (BRep_Tool::Degenerated(edge))
            return {};
        if (BRep_Tool::IsClosed(edge, face))
        {
            ++seams;
            continue;
        }
        const BRepAdaptor_Curve curve(edge);
        if (ringCount == rings.size() || !fullCircleCurve(curve))
            return {};
        const auto ring = curve.Circle();
        if (!coaxial(axis, ring.Axis()))
            return {};
        rings[ringCount++] = {edge, project(ring.Location()), ring.Radius()};
    }
    if (ringCount != rings.size() || seams != 1)
        return {};

    const auto* plane = &rings.front();
    const auto* cylinder = &rings.back();
    if (!close(plane->radius, major))
        std::swap(plane, cylinder);
    if (!close(plane->radius, major) || !close(std::abs(plane->z - axialCenter), minor) ||
        !close(std::abs(cylinder->radius - major), minor) || !close(cylinder->z, axialCenter) ||
        !ringHasSingleNeighbor(solid, face, *plane, GeomAbs_Plane) ||
        !ringHasSingleNeighbor(solid, face, *cylinder, GeomAbs_Cylinder))
        return {};

    // Use the true CAD parameter midpoint to confirm the sign and which
    // quarter of the circle was actually kept by the trimmed torus.
    const double radialSign = std::copysign(1., cylinder->radius - major);
    const double axialSign = std::copysign(1., plane->z - axialCenter);
    const auto mid = surface.Value((u0 + u1) / 2, (v0 + v1) / 2);
    const double midZ = axialSign * (project(mid) - axialCenter);
    const double midR = gp_Lin(axis).Distance(mid) - major;
    if (!close(std::hypot(midZ, midR), minor))
        return {};
    const auto halfAngle = std::atan2(midR, midZ);
    if (!close(halfAngle, radialSign * pi / 4, angularTolerance))
        return {};

    // Full rotational area of the meridian quarter, not the untrimmed torus.
    // Together with the rim/seam topology this rejects torus patches with cut-outs.
    const double expectedArea = 2 * pi * minor * (major * pi / 2 + radialSign * minor);
    GProp_GProps measured;
    BRepGProp::SurfaceProperties(face, measured);
    if (!close(expectedArea, measured.Mass(), std::max(.00001, expectedArea * 1.e-7)))
        return {};

    return FilletDetail{{0., major}, {-minor, major + radialSign * minor}, {-minor, major},
                        std::copysign(pi / 2, halfAngle)};
}
} // namespace pf_step
