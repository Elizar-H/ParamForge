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
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>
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

struct Surface
{
    double lo, hi, r0, r1, area;
    TopoDS_Face face;
    double radius(double z) const { return r0 + (r1 - r0) * (z - lo) / (hi - lo); }
};
struct Side
{
    double start = 0, end = 0;
    TopoDS_Face face;
    double middle() const { return (start + end) / 2; }
};
struct Band
{
    double length;
    Side outer, inner;
};

nlohmann::json landChain(const std::vector<Band>& bands, bool inside, TopoDS_Face& suspect)
{
    struct Piece
    {
        Side side;
        double length;
        double slope() const { return (side.end - side.start) / length; }
        bool cylinder() const { return std::abs(side.end - side.start) < tolerance; }
    };
    std::vector<Piece> pieces;
    for (const auto& band : bands)
    {
        const Piece part{inside ? band.inner : band.outer, band.length};
        if (part.side.face.IsNull())
            continue;
        if (!pieces.empty() && std::abs(pieces.back().side.end - part.side.start) < tolerance &&
            pieces.back().cylinder() == part.cylinder() && std::abs(pieces.back().slope() - part.slope()) < 1.e-7)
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
nlohmann::json recognize(TopoDS_Shape& preview, TopoDS_Face& suspect,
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
    for (TopExp_Explorer f(solid, TopAbs_FACE); f.More(); f.Next())
    {
        const auto face = TopoDS::Face(f.Current());
        BRepAdaptor_Surface s(face);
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
        if (s.GetType() == GeomAbs_Sphere)
            throw std::runtime_error("Сферическая поверхность пока не поддерживается. УП для неё не сформирована.");
        if (s.GetType() == GeomAbs_Torus)
        {
            try
            {
                detail = pf_step::recognizeFilletDetail(solid, face, *axis);
                if (detail)
                    profile = pf_step::recognizeAnalyticProfile(solid, *axis);
            }
            catch (const Standard_Failure&)
            { /* The optional analytical detail must not replace the existing rejection. */ }
            throw std::runtime_error("Тело прошло проверку. Выделена тороидальная поверхность с радиусом профиля " +
                                     diagnosticLength(s.Torus().MinorRadius()) + " мм. "
                                     "ParamForge пока не рассчитывает обработку таких скруглений.");
        }
        if (s.GetType() == GeomAbs_SurfaceOfRevolution)
            throw std::runtime_error("В профиле есть фасонная поверхность вращения. Пока поддерживаются "
                                     "цилиндры, торцы и прямолинейные фаски.");
        const bool cone = s.GetType() == GeomAbs_Cone;
        if (!cone && s.GetType() != GeomAbs_Cylinder)
            throw std::runtime_error("Обнаружено скругление или поверхность свободной формы. "
                                     "Поддерживаются цилиндры, торцы и прямолинейные фаски.");
        const auto shaft = cone ? s.Cone().Axis() : s.Cylinder().Axis();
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
        if (!cone)
            r0 = r1 = s.Cylinder().Radius();
        else if (std::min(r0, r1) < tolerance || std::abs(r1 - r0) < tolerance)
            throw std::runtime_error("Конус с вершиной или вырожденная коническая поверхность не является фаской.");
        GProp_GProps area;
        BRepGProp::SurfaceProperties(face, area);
        surfaces.push_back({lo, hi, r0, r1, area.Mass(), face});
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
                const Side side{surface.radius(lo), surface.radius(hi), surface.face};
                const auto duplicate = [&](const Side& other) {
                    return std::abs(side.start - other.start) < tolerance && std::abs(side.end - other.end) < tolerance;
                };
                if (std::none_of(sides.begin(), sides.end(), duplicate))
                    sides.push_back(side);
            }
        std::sort(sides.begin(), sides.end(), [](const Side& a, const Side& b) { return a.middle() < b.middle(); });
        if (sides.empty() || sides.size() > 2)
            throw std::runtime_error("Сечение содержит несколько стенок или замкнутую полость.");
        const auto inner = sides.size() == 2 ? sides.front() : Side{}, outer = sides.back();
        const auto length = hi - lo;
        solidBand |= inner.face.IsNull();
        hollowBand |= !inner.face.IsNull();
        bands.push_back({length, outer, inner});
        const auto frustum = [length](const Side& side) {
            const auto a = side.start, b = side.end;
            return std::numbers::pi * length * (a * a + a * b + b * b) / 3;
        };
        volume += frustum(outer) - frustum(inner);
        for (const auto& side : {outer, inner})
            lateralArea += std::numbers::pi * (side.start + side.end) * std::hypot(length, side.start - side.end);
    }
    if (solidBand && hollowBand)
    {
        for (size_t i = 0; i < bands.size(); ++i)
        {
            const auto& b = bands[i];
            if (b.inner.face.IsNull() ||
                !((i > 0 && bands[i - 1].inner.face.IsNull()) || (i + 1 < bands.size() && bands[i + 1].inner.face.IsNull())))
                continue;
            suspect = b.inner.face;
            break;
        }
        throw std::runtime_error("Обнаружено глухое отверстие. Поддерживается сквозное ступенчатое отверстие.");
    }
    GProp_GProps props;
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
    auto outer = landChain(bands, false, suspect);
    auto inner = landChain(bands, true, suspect);
    return {{"outer", outer}, {"inner", inner}};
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
    try
    {
        if (argc == 1)
            reply = recognize(preview, suspect, detail, profile);
        else if (argc == 2 && std::string_view(argv[1]) == "--write")
            reply = {{"step", writeStepModel(std::cin)}};
        else if (argc == 2 && std::string_view(argv[1]) == "--write-analytic-preview")
            reply = {{"step", pf_step::writeAnalyticPreviewStep(std::cin)}};
        else
            throw std::runtime_error("Неизвестная команда модуля STEP.");
    }
    catch (const Standard_Failure&)
    {
        reply = {{"error", argc == 1 ? "CAD-ядро не смогло восстановить тело из STEP."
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
