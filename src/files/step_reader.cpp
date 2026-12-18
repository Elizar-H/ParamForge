#include "step_analytic_preview.h"
#include "step_analytic_profile.h"
#include "step_analytic_writer.h"
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <NCollection_IndexedMap.hxx>
#include <STEPControl_Reader.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Iterator.hxx>
#include <algorithm>
#include <cmath>
#include <gp_Circ.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>
#include <gp_Sphere.hxx>
#include <gp_Torus.hxx>
#include <iomanip>
#include <iostream>
#include <limits>
#include <nlohmann/json.hpp>
#include <numbers>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace
{
constexpr double tolerance = 1.e-5;

// Keep sub-micron STEP features legible even when the posted grid rounds them to zero.
std::string diagnosticLength(double mm)
{
    if (mm > 0 && mm < 1.e-9)
        return "менее 0,000000001";
    std::ostringstream stream;
    stream << std::fixed << std::setprecision(9) << mm;
    auto text = stream.str();
    text.erase(text.find_last_not_of('0') + 1);
    if (text.back() == '.')
        text.pop_back();
    std::replace(text.begin(), text.end(), '.', ',');
    return text;
}

// A circular generator may be a torus or a trimmed surface of revolution.
// Only a single-valued branch over Z can be reduced to the turning profile.
struct CircleSection
{
    double z, r, radius;
    int branch;

    double offset(double at) const
    {
        const double u = at - z;
        if (std::abs(std::abs(u) - radius) < 1.e-9)
            return std::copysign(radius, u);
        return std::clamp(u, -radius, radius);
    }
    double height(double u) const { return std::sqrt(std::max(0., radius * radius - u * u)); }
    double value(double at) const { return r + branch * height(offset(at)); }

    // Integrate the actual circle, including an extremum between the end planes.
    double volumeTo(double at) const
    {
        const double u = offset(at);
        return std::numbers::pi * ((r * r + radius * radius) * u - u * u * u / 3 +
            branch * r * (u * height(u) + radius * radius * std::asin(u / radius)));
    }
    double areaTo(double at) const
    {
        const double u = offset(at);
        return 2 * std::numbers::pi * radius * (r * std::asin(u / radius) + branch * u);
    }
};

struct Surface
{
    double lo, hi, r0, r1, area;
    TopoDS_Face face;
    std::optional<CircleSection> circle = {};
    double radius(double z) const { return circle ? circle->value(z) : r0 + (r1 - r0) * (z - lo) / (hi - lo); }
};
struct Side
{
    double start = 0, end = 0;
    TopoDS_Face face;
    const CircleSection* circle = nullptr;
    double middle() const { return (start + end) / 2; }
};

CircleSection sectionOf(const BRepAdaptor_Surface& s, const gp_Ax1& axis, double lo, double hi, double r0, double r1)
{
    const auto project = [&](const gp_Pnt& p) { return gp_Vec(axis.Location(), p).Dot(gp_Vec(axis.Direction())); };
    const gp_Lin line(axis);
    CircleSection c{};
    if (s.GetType() == GeomAbs_Torus)
    {
        const auto t = s.Torus();
        c = {project(t.Location()), t.MajorRadius(), t.MinorRadius(), 0};
    }
    else if (s.GetType() == GeomAbs_Sphere)
        c = {project(s.Sphere().Location()), 0., s.Sphere().Radius(), 0};
    else
    {
        const auto curve = s.BasisCurve();
        if (curve->GetType() != GeomAbs_Circle)
            throw std::runtime_error("Образующая внутренней поверхности должна быть дугой окружности.");
        const auto a = curve->Circle();
        const auto center = a.Location();
        const auto normal = a.Axis().Direction();
        if (!normal.IsNormal(axis.Direction(), 1.e-7) ||
            std::abs(gp_Vec(axis.Location(), center).Dot(gp_Vec(normal))) > tolerance)
            throw std::runtime_error("Образующая не лежит в осевом сечении.");
        c = {project(center), line.Distance(center), a.Radius(), 0};
    }
    const auto mid = s.Value((s.FirstUParameter() + s.LastUParameter()) / 2,
                             (s.FirstVParameter() + s.LastVParameter()) / 2);
    const double midRadius = line.Distance(mid);
    // Distance to the axis loses the sign of a generator's center. Recover
    // it on the occupied side of the meridian, then check both ends below.
    if (s.GetType() == GeomAbs_SurfaceOfRevolution &&
        std::abs(midRadius + c.r - c.height(c.offset(project(mid)))) <= tolerance)
        c.r = -c.r;
    c.branch = midRadius > c.r ? 1 : -1;
    const double sweep = std::asin(c.offset(hi) / c.radius) - std::asin(c.offset(lo) / c.radius);
    if (c.radius <= tolerance || hi - lo <= tolerance ||
        std::abs(s.LastUParameter() - s.FirstUParameter() - 2 * std::numbers::pi) > 1.e-7 ||
        std::abs(s.LastVParameter() - s.FirstVParameter() - sweep) > 1.e-7 ||
        lo < c.z - c.radius - tolerance || hi > c.z + c.radius + tolerance ||
        std::abs(c.value(lo) - r0) > tolerance || std::abs(c.value(hi) - r1) > tolerance ||
        std::abs(c.value(project(mid)) - midRadius) > tolerance)
        throw std::runtime_error("Для дуги нужен непрерывный участок вращения с однозначным радиусом на каждом Z.");
    return c;
}
struct Band
{
    double length;
    Side outer, inner;
};

// The tip may span several axial bands split by features on the outside.
// Verify the whole opening before removing the conical tip from the land list.
nlohmann::json blindBottom(std::vector<Band>& bands, TopoDS_Face& suspect)
{
    size_t closed = 0;
    while (closed < bands.size() && !bands[closed].inner.face.IsNull())
        ++closed;
    if (!closed || std::any_of(bands.begin() + closed, bands.end(), [](const Band& b) { return !b.inner.face.IsNull(); }))
        throw std::runtime_error("Для глухого отверстия нужен один открытый торец. Встречные отверстия и полости не поддерживаются.");
    const auto& last = bands[closed - 1].inner;
    suspect = last.face;
    if (last.end > tolerance || BRepAdaptor_Surface(last.face).GetType() != GeomAbs_Cone)
        throw std::runtime_error("Для глухого отверстия нужен конический след сверла. Плоское дно пока не поддерживается.");
    auto first = closed;
    double height = 0;
    while (first && bands[first - 1].inner.face.IsSame(last.face))
        height += bands[--first].length;
    const double r = bands[first].inner.start;
    if (!first || r < tolerance || bands[first - 1].inner.circle ||
        std::abs(bands[first - 1].inner.start - bands[first - 1].inner.end) > tolerance ||
        bands[first - 1].inner.end - r < tolerance)
        throw std::runtime_error("У дна нужен цилиндрический участок расточки с уступом под сверло меньшего диаметра.");
    const double diameter = std::round(2 * r * 1000.) / 1000.;
    const double angle = std::atan2(r, height) * 360. / std::numbers::pi;
    const double degrees = std::round(angle * 100.) / 100.;
    if (std::abs(2 * r - diameter) > tolerance || std::abs(degrees - angle) > tolerance)
        throw std::runtime_error("Нельзя точно передать диаметр и угол сверла по конусу дна.");
    bands.resize(first);
    suspect.Nullify();
    return {{"diameter", diameter}, {"angle", degrees}};
}

nlohmann::json landChain(const std::vector<Band>& bands, bool inside, TopoDS_Face& suspect)
{
    struct Piece
    {
        Side side;
        double length;
        double slope() const { return (side.end - side.start) / length; }
        bool cylinder() const { return !side.circle && std::abs(side.end - side.start) < tolerance; }
    };
    std::vector<Piece> pieces;
    for (const auto& band : bands)
    {
        const Piece part{inside ? band.inner : band.outer, band.length};
        if (part.side.face.IsNull())
            continue;
        if (!pieces.empty() && std::abs(pieces.back().side.end - part.side.start) < tolerance &&
            (part.side.circle ? pieces.back().side.circle == part.side.circle :
             !pieces.back().side.circle && pieces.back().cylinder() == part.cylinder() &&
                 std::abs(pieces.back().slope() - part.slope()) < 1.e-7))
        {
            pieces.back().length += part.length;
            pieces.back().side.end = part.side.end;
        }
        else
            pieces.push_back(part);
    }
    const auto clearsShoulder = [inside](double trimmed, double other) {
        return inside ? other - trimmed > tolerance : trimmed - other > tolerance;
    };
    std::vector<nlohmann::json> lands(pieces.size());
    for (size_t i = 0; i < pieces.size(); ++i)
        if (pieces[i].cylinder())
            lands[i] = {{"diameter", 2 * pieces[i].side.middle()}, {"length", pieces[i].length}};
    for (size_t i = 0; i < pieces.size(); ++i)
    {
        const auto& cut = pieces[i];
        if (cut.cylinder())
            continue;
        suspect = cut.side.face;
        if (const auto* circle = cut.side.circle)
        {
            if (i == 0 || i + 1 == pieces.size() || !pieces[i - 1].cylinder() || !pieces[i + 1].cylinder())
                throw std::runtime_error("По обе стороны дуги нужны цилиндрические участки.");
            const auto& before = pieces[i - 1].side;
            const auto& after = pieces[i + 1].side;
            auto& owner = lands[i - 1];
            if (std::abs(before.end - cut.side.start) > tolerance)
                throw std::runtime_error("Проверьте начало дуги со стороны входного цилиндра.");
            if (inside)
            {
                if (circle->branch != 1 || cut.side.start <= cut.side.end + tolerance ||
                    std::abs(after.start - cut.side.end) > tolerance || owner.contains("boreArc"))
                    throw std::runtime_error("Нужна внутренняя дуга между входом и отверстием меньшего диаметра.");
                owner["boreArc"] = {{"radius", circle->radius}, {"axial", cut.length}};
            }
            else
            {
                if (circle->branch != -1 || std::abs(cut.length - circle->radius) > tolerance ||
                    std::abs(cut.side.end - cut.side.start - circle->radius) > tolerance ||
                    after.start <= cut.side.end + tolerance || owner.contains("shoulderRadius"))
                    throw std::runtime_error("На наружном уступе нужна вогнутая галтель с касанием цилиндра и стенки.");
                owner["shoulderRadius"] = circle->radius;
            }
            owner["length"] = owner["length"].get<double>() + cut.length;
            continue;
        }
        // A chamfer removes a convex corner of an adjacent cylinder. At the
        // trimmed end there must be a radial shoulder or a face of the part.
        const bool front = inside ? cut.side.start > cut.side.end : cut.side.start < cut.side.end;
        const double cylinderRadius = front ? cut.side.end : cut.side.start;
        const auto neighbor = front ? i + 1 : (i ? i - 1 : pieces.size());
        const bool shoulder = front ? i == 0 || clearsShoulder(cut.side.start, pieces[i - 1].side.end)
                                    : i + 1 == pieces.size() || clearsShoulder(cut.side.end, pieces[i + 1].side.start);
        if (!shoulder || neighbor >= pieces.size() || !pieces[neighbor].cylinder() ||
            std::abs(pieces[neighbor].side.middle() - cylinderRadius) > tolerance)
            throw std::runtime_error("Конический участок не является фаской цилиндрической кромки: "
                                     "нужен переход от цилиндра к торцу или плоскому уступу.");
        auto& land = lands[neighbor];
        land[front ? "frontChamfer" : "backChamfer"] =
            {{"axial", cut.length}, {"radial", std::abs(cut.side.end - cut.side.start)}};
        land["length"] = land["length"].get<double>() + cut.length;
    }
    auto result = nlohmann::json::array();
    for (const auto& land : lands)
        if (!land.is_null())
            result.push_back(land);
    suspect.Nullify();
    return result;
}

void collectSolid(const TopoDS_Shape& shape, std::vector<TopoDS_Shape>& solids)
{
    if (shape.ShapeType() == TopAbs_SOLID)
    {
        solids.push_back(shape);
        return;
    }
    if (shape.ShapeType() != TopAbs_COMPOUND && shape.ShapeType() != TopAbs_COMPSOLID)
        throw std::runtime_error("В STEP есть отдельная грань, оболочка или ребро. Нужна одна замкнутая деталь.");
    for (TopoDS_Iterator it(shape); it.More(); it.Next())
        collectSolid(it.Value(), solids);
}
// An isometric wire view of the actual B-rep keeps the unsupported face identifiable without inventing a profile.
nlohmann::json previewEdges(const TopoDS_Shape& shape, const TopoDS_Face& suspect)
{
    nlohmann::json drawing = nlohmann::json::array();
    if (shape.IsNull())
        return drawing;
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges, highlighted;
    if (!suspect.IsNull())
        TopExp::MapShapes(suspect, TopAbs_EDGE, highlighted);
    TopExp::MapShapes(shape, TopAbs_EDGE, edges);
    auto append = [&](const TopoDS_Shape& edge, bool marked)
    {
        BRepAdaptor_Curve curve(TopoDS::Edge(edge));
        const auto first = curve.FirstParameter(), last = curve.LastParameter();
        if (!std::isfinite(first) || !std::isfinite(last))
            return;
        nlohmann::json points = nlohmann::json::array();
        const int samples = curve.GetType() == GeomAbs_Line ? 1 : 32;
        for (int i = 0; i <= samples; ++i)
        {
            const auto p = curve.Value(first + (last - first) * i / samples);
            points.push_back({p.X() * .707107 - p.Y() * .707107, p.X() * .408248 + p.Y() * .408248 - p.Z() * .816497});
        }
        drawing.push_back({{"highlight", marked}, {"points", points}});
    };
    for (int i = 1; i <= std::min(200, highlighted.Extent()); ++i)
        append(highlighted(i), true);
    for (int i = 1; i <= edges.Extent() && drawing.size() < 2000; ++i)
        if (!highlighted.Contains(edges(i)))
            append(edges(i), false);
    return drawing;
}
nlohmann::json recognize(bool readPart, TopoDS_Shape& preview, TopoDS_Face& suspect,
                         std::optional<pf_step::FilletDetail>& detail,
                         std::optional<pf_step::AnalyticProfile>& profile)
{
    STEPControl_Reader reader;
    if (reader.ReadStream("part.step", std::cin) != IFSelect_RetDone)
        throw std::runtime_error("Не удалось прочитать STEP. Проверьте формат файла.");
    reader.SetSystemLengthUnit(1.0); // Output coordinates in mm, regardless of STEP file units.
    const auto roots = reader.NbRootsForTransfer();
    if (roots != 1 || reader.TransferRoots() != roots || reader.NbShapes() != 1)
        throw std::runtime_error("Требуется одна деталь. В файле обнаружена сборка или неперенесённая геометрия.");
    std::vector<TopoDS_Shape> solids;
    preview = reader.OneShape();
    collectSolid(preview, solids);
    if (solids.size() != 1 || !BRepCheck_Analyzer(solids.front()).IsValid())
        throw std::runtime_error("Нужно одно корректное замкнутое твёрдое тело.");
    const auto& solid = solids.front();
    std::optional<gp_Ax1> axis;
    std::vector<Surface> surfaces;
    std::vector<double> stations;
    double largestArea = 0;
    bool curvedBore = false;
    for (TopExp_Explorer f(solid, TopAbs_FACE); f.More(); f.Next())
    {
        const auto face = TopoDS::Face(f.Current());
        BRepAdaptor_Surface s(face);
        // A spherical belt can follow a perfectly valid toroidal blend in any
        // face order. Highlight the unsupported sphere, not the first blend.
        if (s.GetType() == GeomAbs_Sphere)
        {
            // A bore generator centered on the axis is written as a sphere.
            // Only the inward facing belt can be part of a stepped bore.
            const auto inward = s.Sphere().Direct() ? TopAbs_REVERSED : TopAbs_FORWARD;
            if (!readPart || face.Orientation() != inward)
            {
                suspect = face;
                throw std::runtime_error("Сферическая поверхность пока не поддерживается. УП для неё не сформирована.");
            }
            curvedBore = true;
        }
        if (readPart && s.GetType() == GeomAbs_SurfaceOfRevolution && s.BasisCurve()->GetType() == GeomAbs_Circle)
            curvedBore = true;
        if (s.GetType() == GeomAbs_Cylinder)
        {
            GProp_GProps properties;
            BRepGProp::SurfaceProperties(face, properties);
            if (properties.Mass() > largestArea)
            {
                largestArea = properties.Mass();
                axis = s.Cylinder().Axis();
            }
        }
    }
    if (!axis)
    {
        TopExp_Explorer first(solid, TopAbs_FACE);
        if (first.More())
            suspect = TopoDS::Face(first.Current());
        for (; first.More(); first.Next())
            if (BRepAdaptor_Surface(TopoDS::Face(first.Current())).GetType() == GeomAbs_Cone)
            {
                suspect = TopoDS::Face(first.Current());
                throw std::runtime_error("У детали нет цилиндрической ступени. Самостоятельная коническая поверхность не является фаской.");
            }
        throw std::runtime_error("Не найдена цилиндрическая поверхность вращения.");
    }
    auto project = [&](const gp_Pnt& pt) { return gp_Vec(axis->Location(), pt).Dot(gp_Vec(axis->Direction())); };
    for (TopExp_Explorer f(solid, TopAbs_FACE); f.More(); f.Next())
    {
        const auto face = TopoDS::Face(f.Current());
        suspect = face;
        BRepAdaptor_Surface s(face);
        if (s.GetType() == GeomAbs_Plane)
        {
            if (!s.Plane().Axis().Direction().IsParallel(axis->Direction(), 1.e-7))
                throw std::runtime_error(
                    "Плоскость вдоль или под углом к оси: обнаружена лыска, паз или наклонный срез.");
            stations.push_back(project(s.Plane().Location()));
            continue;
        }
        if (!curvedBore && s.GetType() == GeomAbs_Torus)
        {
            try
            {
                detail = pf_step::recognizeFilletDetail(solid, face, *axis);
                if (detail)
                    profile = pf_step::recognizeAnalyticProfile(solid, *axis);
            }
            catch (const Standard_Failure&)
            { /* The optional analytical detail must not replace the existing rejection. */ }
            // A complete, independently checked meridian is a CAD result.
            // Legacy inspections still use the diagnostic and detail below.
            if (readPart && profile)
                return {};
            throw std::runtime_error("Тело прошло проверку. Выделена тороидальная поверхность с радиусом профиля " +
                                     diagnosticLength(s.Torus().MinorRadius()) + " мм. " +
                                     (profile ? "Распознан полный осевой профиль детали." : "Полный осевой профиль детали не распознан."));
        }
        const bool circular = curvedBore && (s.GetType() == GeomAbs_Torus || s.GetType() == GeomAbs_Sphere ||
                                             s.GetType() == GeomAbs_SurfaceOfRevolution);
        if (!circular && s.GetType() == GeomAbs_SurfaceOfRevolution)
            throw std::runtime_error("В профиле есть фасонная поверхность вращения. Пока поддерживаются "
                                     "цилиндры, торцы и прямолинейные фаски.");
        const bool cone = s.GetType() == GeomAbs_Cone;
        if (!cone && !circular && s.GetType() != GeomAbs_Cylinder)
            throw std::runtime_error("Обнаружено скругление или поверхность свободной формы. "
                                     "Поддерживаются цилиндры, торцы и прямолинейные фаски.");
        const auto shaft = s.GetType() == GeomAbs_Torus ? s.Torus().Axis()
                         : s.GetType() == GeomAbs_Sphere ? s.Sphere().Position().Axis()
                         : circular ? s.AxeOfRevolution() : cone ? s.Cone().Axis() : s.Cylinder().Axis();
        if (!shaft.Direction().IsParallel(axis->Direction(), 1.e-7))
            throw std::runtime_error(cone ? "Коническая поверхность наклонена к оси детали."
                                          : "Обнаружено поперечное или наклонное отверстие.");
        if (gp_Lin(*axis).Distance(shaft.Location()) > tolerance)
            throw std::runtime_error("Обнаружена поверхность со смещённой осью.");
        double lo = std::numeric_limits<double>::infinity(), hi = -lo, r0 = 0, r1 = 0;
        for (TopExp_Explorer v(face, TopAbs_VERTEX); v.More(); v.Next())
        {
            const auto pt = BRep_Tool::Pnt(TopoDS::Vertex(v.Current()));
            const double z = project(pt), r = gp_Lin(*axis).Distance(pt);
            if (z < lo)
            {
                lo = z;
                r0 = r;
            }
            if (z > hi)
            {
                hi = z;
                r1 = r;
            }
        }
        if (cone && hi > lo && hi - lo < tolerance)
            throw std::runtime_error("Тело прошло проверку. ParamForge не удалось распознать выделенную "
                                     "коническую грань как фаску. Длина грани по оси — " +
                                     diagnosticLength(hi - lo) + " мм. Порог распознавания — " +
                                     diagnosticLength(tolerance) + " мм.");
        if (hi - lo < tolerance || !std::isfinite(hi - lo))
            throw std::runtime_error("Не определена осевая длина поверхности.");
        std::optional<CircleSection> arc;
        if (circular)
        {
            arc = sectionOf(s, *axis, lo, hi, r0, r1);
            if (arc->branch > 0 && !(arc->z > lo + tolerance && arc->z < hi - tolerance))
                throw std::runtime_error("На внутренней дуге наибольший диаметр должен находиться за входом.");
        }
        else if (!cone)
            r0 = r1 = s.Cylinder().Radius();
        else if ((!readPart && std::min(r0, r1) < tolerance) || std::abs(r1 - r0) < tolerance)
            throw std::runtime_error("Конус с вершиной или вырожденная коническая поверхность не является фаской.");
        GProp_GProps area;
        BRepGProp::SurfaceProperties(face, area);
        surfaces.push_back({lo, hi, r0, r1, area.Mass(), face, arc});
        stations.push_back(lo);
        stations.push_back(hi);
    }
    suspect.Nullify();
    std::sort(stations.begin(), stations.end());
    stations.erase(
        std::unique(stations.begin(), stations.end(), [](double a, double b) { return std::abs(a - b) < tolerance; }),
        stations.end());
    if (stations.size() < 2 || stations.size() > 257)
        throw std::runtime_error("Недопустимое число торцов в профиле.");
    std::vector<Band> bands;
    double volume = 0, lateralArea = 0;
    bool solidBand = false, hollowBand = false;
    for (size_t i = 1; i < stations.size(); ++i)
    {
        const auto lo = stations[i - 1], hi = stations[i], mid = (lo + hi) / 2;
        std::vector<Side> sides;
        for (const auto& surface : surfaces)
            if (mid > surface.lo && mid < surface.hi)
            {
                const Side side{surface.radius(lo), surface.radius(hi), surface.face, surface.circle ? &*surface.circle : nullptr};
                const auto duplicate = [&](const Side& other) {
                    return !side.circle && !other.circle && std::abs(side.start - other.start) < tolerance && std::abs(side.end - other.end) < tolerance;
                };
                if (std::none_of(sides.begin(), sides.end(), duplicate))
                    sides.push_back(side);
            }
        std::sort(sides.begin(), sides.end(), [](const Side& a, const Side& b) { return a.middle() < b.middle(); });
        if (sides.empty() || sides.size() > 2)
            throw std::runtime_error("Сечение содержит несколько стенок или замкнутую полость.");
        const auto inner = sides.size() == 2 ? sides.front() : Side{}, outer = sides.back();
        const auto length = hi - lo;
        if (std::min(outer.start, outer.end) < tolerance)
            throw std::runtime_error("Наружный конус с вершиной на оси не поддерживается.");
        solidBand |= inner.face.IsNull();
        hollowBand |= !inner.face.IsNull();
        bands.push_back({length, outer, inner});
        const auto frustum = [length, lo, hi](const Side& side) {
            if (side.circle)
                return side.circle->volumeTo(hi) - side.circle->volumeTo(lo);
            const auto a = side.start, b = side.end;
            return std::numbers::pi * length * (a * a + a * b + b * b) / 3;
        };
        volume += frustum(outer) - frustum(inner);
        for (const auto& side : {outer, inner})
            lateralArea += side.circle ? side.circle->areaTo(hi) - side.circle->areaTo(lo)
                                       : std::numbers::pi * (side.start + side.end) * std::hypot(length, side.start - side.end);
    }
    GProp_GProps props;
    if (curvedBore)
        BRepGProp::VolumeProperties(solid, props, 1.e-10);
    else
        BRepGProp::VolumeProperties(solid, props);
    double area = 0;
    for (const auto& c : surfaces)
        area += c.area;
    if (std::abs(props.Mass() - volume) > std::max(.00001, volume * 1.e-7) ||
        std::abs(area - lateralArea) > std::max(.00001, lateralArea * 1.e-7))
        throw std::runtime_error("Профиль не воспроизводит полный объём детали: поверхность вращения прервана.");
    // Choose the same working end independently of the source axis direction.
    for (size_t i = 0; i < bands.size(); ++i)
    {
        const auto& a = bands[i];
        const auto& b = bands[bands.size() - 1 - i];
        const double comparisons[] = {b.inner.middle() - a.inner.middle(), a.outer.middle() - b.outer.middle(), b.length - a.length};
        bool decided = false;
        for (double diff : comparisons)
            if (std::abs(diff) > tolerance)
            {
                if (diff > 0)
                {
                    std::reverse(bands.begin(), bands.end());
                    for (auto& band : bands)
                    {
                        std::swap(band.inner.start, band.inner.end);
                        std::swap(band.outer.start, band.outer.end);
                    }
                }
                decided = true;
                break;
            }
        if (decided)
            break;
    }
    nlohmann::json part;
    part["outer"] = landChain(bands, false, suspect);
    if (solidBand && hollowBand)
        part["blind"] = blindBottom(bands, suspect);
    for (const auto& band : bands)
        if (!band.inner.face.IsNull() && std::min(band.inner.start, band.inner.end) < tolerance)
            throw std::runtime_error("Вершина конуса допустима только на дне глухого отверстия.");
    auto inner = landChain(bands, true, suspect);
    if (curvedBore && (inner.size() != 2 || !inner.front().contains("boreArc") || inner.back().contains("boreArc")))
        throw std::runtime_error("Нужна одна дуга на входе в ступенчатое отверстие.");
    part["inner"] = std::move(inner);
    // Legacy readers ignore extra properties of straight lands. Never send
    // them a plausible linear approximation of a recess or blind hole.
    if (curvedBore || part.contains("blind"))
        return {{"boredPart", std::move(part)}};
    return part;
}
std::string_view analyticSurfaceName(pf_step::MeridianSurface role)
{
    using enum pf_step::MeridianSurface;
    switch (role)
    {
        case outerCylinder: return "outer-cylinder";
        case outerShoulder: return "outer-shoulder";
        case outerFillet: return "outer-fillet";
        case frontEnd: return "front-end";
        case backEnd: return "back-end";
        case solidAxis: return "solid-axis";
    }
    return {};
}

// The CAD frame can be far from the chosen end. A projection followed by
// subtraction can produce e.g. -31.99000000000001 for a station at -31.99.
// Only remove floating-point residue after the solid and its volume have
// been checked. Keep genuine sub-micron dimensions for the strict reader.
void stabilizePartCoordinates(pf_step::AnalyticProfile& profile)
{
    const auto stable = [](double value, double scale)
    {
        const double candidate = std::round(value * scale) / scale;
        return std::abs(value - candidate) <= 1.e-10 ? candidate : value;
    };
    const auto point = [&](std::array<double, 2>& p)
    {
        p[0] = stable(p[0], 1000.);
        p[1] = stable(p[1], 2000.); // A 0.001 mm change in diameter is 0.0005 mm radially.
    };
    profile.lengthMm = stable(profile.lengthMm, 1000.);
    for (auto& edge : profile.outline)
    {
        point(edge.from);
        point(edge.to);
        if (edge.arc)
            point(edge.arc->center);
    }
}

nlohmann::json analyticProfileReply(const pf_step::AnalyticProfile& profile)
{
    auto outline = nlohmann::json::array();
    for (const auto& edge : profile.outline)
    {
        nlohmann::json record = {{"id", edge.id}, {"surface", analyticSurfaceName(edge.surface)},
                                {"from", edge.from}, {"to", edge.to}};
        if (edge.arc)
        {
            record["center"] = edge.arc->center;
            record["sweepRadians"] = edge.arc->signedSweepRadians;
        }
        outline.push_back(std::move(record));
    }
    return {{"version", 1}, {"units", "mm"}, {"scope", "full-meridian"}, {"datum", "cad-end"},
            {"motionAllowed", false}, {"lengthMm", profile.lengthMm}, {"volumeMm3", profile.volumeMm3},
            {"outline", std::move(outline)}};
}
} // namespace
std::string writeStepModel(std::istream& input);

int main(int argc, char** argv)
{
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    nlohmann::json reply;
    TopoDS_Shape preview;
    TopoDS_Face suspect;
    std::optional<pf_step::FilletDetail> detail;
    std::optional<pf_step::AnalyticProfile> profile;
    const bool readPart = argc == 2 && std::string_view(argv[1]) == "--read-part";
    try
    {
        if (argc == 1 || readPart)
        {
            reply = recognize(readPart, preview, suspect, detail, profile);
            if (readPart && profile)
            {
                stabilizePartCoordinates(*profile);
                reply = {{"partMeridian", analyticProfileReply(*profile)}};
            }
        }
        else if (argc == 2 && (std::string_view(argv[1]) == "--write" || std::string_view(argv[1]) == "--write-arcs"))
            reply = {{"step", writeStepModel(std::cin)}};
        else if (argc == 2 && std::string_view(argv[1]) == "--write-analytic-preview")
            reply = {{"step", pf_step::writeAnalyticPreviewStep(std::cin)}};
        else
            throw std::runtime_error("Неизвестная команда модуля STEP.");
    }
    catch (const Standard_Failure&)
    {
        reply = {{"error", argc == 1 || readPart ? "CAD-ядро не смогло восстановить тело из STEP."
                                     : "CAD-ядро не смогло построить тело по номинальному профилю."}};
    }
    catch (const std::exception& e)
    {
        reply = {{"error", e.what()}};
    }
    if (reply.contains("error") && !preview.IsNull())
    {
        try
        {
            reply["preview"] = previewEdges(preview, suspect);
        }
        catch (const Standard_Failure&)
        { /* The diagnostic text is still available for a damaged B-rep. */
        }
    }
    if (reply.contains("error") && detail)
        reply["analyticPreview"] = {
            {"version", 1}, {"units", "mm"}, {"scope", "fillet-detail"}, {"motionAllowed", false},
            {"reference", "Z=0 at the fillet tangent plane; not a machining datum."},
            {"curves", nlohmann::json::array({{{"type", "arc"}, {"from", detail->from},
                                             {"to", detail->to}, {"center", detail->center},
                                             {"sweepRadians", detail->sweepRadians}}})},
        };
    if (reply.contains("error") && profile)
        reply["analyticProfile"] = analyticProfileReply(*profile);
    std::cout << "\nPF_STEP " << reply.dump() << '\n';
    return reply.contains("error") ? 1 : 0;
}
