#include "step_analytic_writer.h"
#include "step_analytic_profile.h"
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <Geom_Circle.hxx>
#include <STEPControl_Reader.hxx>
#include <STEPControl_Writer.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopoDS_Vertex.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Circ.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>
#include <gp_Torus.hxx>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace pf_step
{
namespace
{
using Point = std::array<double, 2>;
using Surface = MeridianSurface;
constexpr double mm = 1.e-5, angular = 1.e-10;
constexpr double pi = std::numbers::pi;

void require(bool condition, const char* reason)
{
    if (!condition)
        throw std::runtime_error(reason);
}

bool near(double a, double b)
{
    return std::isfinite(a) && std::isfinite(b) &&
           std::abs(a - b) <= std::max(1.e-8, 1.e-12 * std::max(std::abs(a), std::abs(b)));
}

bool near(const Point& a, const Point& b)
{
    return near(a[0], b[0]) && near(a[1], b[1]);
}

bool nearVolume(double a, double b)
{
    return a > 0. && b > 0. && std::isfinite(a) && std::isfinite(b) &&
           std::abs(a - b) <= std::max(mm, 1.e-8 * std::max(a, b));
}

Point minus(const Point& a, const Point& b) { return {a[0] - b[0], a[1] - b[1]}; }
gp_Pnt world(const Point& p) { return {p[1], 0., p[0]}; }

Point at(const MeridianProfileEdge& edge, double t)
{
    const auto relative = minus(edge.from, edge.arc->center);
    const auto a = edge.arc->signedSweepRadians * t;
    return {edge.arc->center[0] + relative[0] * std::cos(a) - relative[1] * std::sin(a),
            edge.arc->center[1] + relative[0] * std::sin(a) + relative[1] * std::cos(a)};
}

bool tangentMatches(const Point& endpoint, const MeridianSweep& arc, const Point& line)
{
    const auto relative = minus(endpoint, arc.center);
    const auto r = std::hypot(relative[0], relative[1]), d = std::hypot(line[0], line[1]);
    const auto sign = std::copysign(1., arc.signedSweepRadians);
    const Point a{-sign * relative[1] / r, sign * relative[0] / r};
    const Point b{line[0] / d, line[1] / d};
    return a[0] * b[0] + a[1] * b[1] >= 1. - angular &&
           std::abs(a[0] * b[1] - a[1] * b[0]) <= angular;
}

void checkCanonicalProfile(const AnalyticProfile& p)
{
    const char* invalid = "Analytic STEP rebuild requires one certified solid shaft with a quarter fillet.";
    const auto n = p.outline.size();
    require(n >= 7 && n <= 257 && std::isfinite(p.lengthMm) && p.lengthMm > mm &&
            std::isfinite(p.volumeMm3) && p.volumeMm3 > 0., invalid);
    const auto physical = n - 3;
    const Point axisFront{0., 0.}, axisBack{-p.lengthMm, 0.};
    const auto& front = p.outline.back();
    const auto& back = p.outline[physical];
    const auto& axis = p.outline[physical + 1];
    require(front.surface == Surface::frontEnd && front.id == "cad.end.front" && front.from == axisFront &&
            front.to[0] == 0. && front.to[1] > mm && back.surface == Surface::backEnd && back.id == "cad.end.back" &&
            back.to == axisBack && back.from[0] == axisBack[0] && back.from[1] - front.to[1] > mm &&
            axis.surface == Surface::solidAxis && axis.id == "cad.axis" && axis.from == axisBack && axis.to == axisFront &&
            p.outline.front().surface == Surface::outerCylinder && p.outline[physical - 1].surface == Surface::outerCylinder,
            invalid);
    for (std::size_t i = 0; i < n; ++i)
    {
        const auto& edge = p.outline[i];
        require(std::isfinite(edge.from[0]) && std::isfinite(edge.from[1]) && edge.from[0] <= 0. &&
                edge.from[0] >= -p.lengthMm && edge.from[1] >= 0. && edge.from != edge.to &&
                edge.to == p.outline[(i + 1) % n].from && edge.arc.has_value() == (edge.surface == Surface::outerFillet), invalid);
        for (std::size_t j = 0; j < i; ++j)
            require(edge.from != p.outline[j].from && edge.id != p.outline[j].id, invalid);
    }
    std::size_t cylinders = 0, shoulders = 0, arcs = 0;
    long double integral = 0.;
    for (std::size_t i = 0; i < physical; ++i)
    {
        const auto& edge = p.outline[i];
        const auto depth = edge.from[0] - edge.to[0];
        require(edge.from[1] > mm && edge.to[1] > mm, invalid);
        if (edge.surface == Surface::outerCylinder)
        {
            require(edge.id == "cad.od." + std::to_string(++cylinders) && depth > mm && edge.from[1] == edge.to[1], invalid);
            integral += static_cast<long double>(edge.from[1]) * edge.from[1] * depth;
        }
        else if (edge.surface == Surface::outerShoulder)
            require(edge.id == "cad.shoulder." + std::to_string(++shoulders) && !near(edge.from[1], edge.to[1]) &&
                    depth == 0. && i > 0 && p.outline[i - 1].surface != Surface::outerShoulder, invalid);
        else if (edge.surface == Surface::outerFillet)
        {
            require(++arcs == 1 && edge.id == "cad.fillet.1" && depth > mm && i > 0 && i + 1 < physical && edge.arc, invalid);
            const auto& arc = *edge.arc;
            const auto f = minus(edge.from, arc.center), t = minus(edge.to, arc.center);
            const auto a = std::hypot(f[0], f[1]);
            const bool annulusFirst = near(f[1], 0.) && near(t[0], 0.);
            const auto actualSweep = arc.signedSweepRadians;
            require(std::isfinite(a) && a > mm && std::isfinite(arc.center[1]) && arc.center[1] - a > mm &&
                    std::abs(std::abs(actualSweep) - pi / 2.) <= angular && near(a, std::hypot(t[0], t[1])) &&
                    (annulusFirst || (near(f[0], 0.) && near(t[1], 0.))) && near(at(edge, 1.), edge.to), invalid);
            const auto& prev = p.outline[i - 1];
            const auto& next = p.outline[i + 1];
            require(prev.surface == (annulusFirst ? Surface::outerShoulder : Surface::outerCylinder) &&
                    next.surface == (annulusFirst ? Surface::outerCylinder : Surface::outerShoulder) &&
                    tangentMatches(edge.from, arc, minus(prev.to, prev.from)) &&
                    tangentMatches(edge.to, arc, minus(next.to, next.from)), invalid);
            const long double radius = a, center = arc.center[1];
            const auto sign = std::copysign(1., annulusFirst ? t[1] : f[1]);
            integral += radius * (center * center + sign * std::numbers::pi_v<long double> / 2 * center * radius + 2 * radius * radius / 3);
        }
        else
            require(false, invalid);
    }
    require(arcs == 1 && nearVolume(static_cast<double>(integral * std::numbers::pi_v<long double>), p.volumeMm3), invalid);
}

TopoDS_Edge exactEdge(const MeridianProfileEdge& item, const TopoDS_Vertex& from, const TopoDS_Vertex& to)
{
    TopoDS_Edge result;
    if (!item.arc)
    {
        BRepBuilderAPI_MakeEdge make(from, to);
        require(make.IsDone(), "Cannot construct the shared straight STEP edge.");
        result = make.Edge();
    }
    else
    {
        const auto& arc = *item.arc;
        const auto u = minus(item.from, arc.center);
        const auto radius = std::hypot(u[0], u[1]);
        const auto beta = std::abs(arc.signedSweepRadians);
        // Choose a directed circle basis beginning at the certified first point.
        // This bounded positive parameter never crosses the periodic seam, even
        // for a negative mathematical sweep in Z,R.
        const gp_Ax2 frame(world(arc.center), gp_Dir(0., std::copysign(1., arc.signedSweepRadians), 0.), gp_Dir(u[1], 0., u[0]));
        const occ::handle<Geom_Curve> curve = new Geom_Circle(gp_Circ(frame, radius));
        BRepBuilderAPI_MakeEdge make(curve, from, to, 0., beta);
        require(make.IsDone(), "Cannot construct the bounded circular STEP edge.");
        result = make.Edge();
        const BRepAdaptor_Curve check(result);
        const auto lo = check.FirstParameter(), hi = check.LastParameter();
        const auto agrees = [](const gp_Pnt& p, const Point& q) { return near(p.X(), q[1]) && near(p.Y(), 0.) && near(p.Z(), q[0]); };
        require(check.GetType() == GeomAbs_Circle && std::abs(hi - lo - beta) <= angular &&
                agrees(check.Value(lo), item.from) && agrees(check.Value((lo + hi) / 2), at(item, .5)) &&
                agrees(check.Value(hi), item.to), "The STEP edge changed the signed circular trim.");
    }
    TopoDS_Vertex first, last;
    TopExp::Vertices(result, first, last, true);
    require(first.IsSame(from) && last.IsSame(to), "The STEP edge changed shared endpoints or direction.");
    return result;
}

TopoDS_Shape buildSolid(const AnalyticProfile& p, const gp_Ax1& axis)
{
    const auto n = p.outline.size();
    std::vector<TopoDS_Vertex> vertices;
    vertices.reserve(n);
    for (const auto& item : p.outline)
        vertices.push_back(BRepBuilderAPI_MakeVertex(world(item.from)).Vertex());
    BRepBuilderAPI_MakeWire make;
    std::vector<TopoDS_Edge> edges;
    edges.reserve(n);
    for (std::size_t i = 0; i < n; ++i)
    {
        auto edge = exactEdge(p.outline[i], vertices[i], vertices[(i + 1) % n]);
        make.Add(edge);
        require(make.IsDone(), "Cannot close the shared STEP meridian wire.");
        edges.push_back(std::move(edge));
    }
    const auto wire = make.Wire();
    require(wire.Closed() && BRepCheck_Analyzer(wire).IsValid(), "Rebuilt STEP meridian is not a valid closed wire.");
    std::size_t count = 0, offset = 0;
    for (BRepTools_WireExplorer items(wire); items.More(); items.Next(), ++count)
    {
        if (count == 0)
        {
            const auto first = std::ranges::find_if(edges, [&](const TopoDS_Edge& e) { return e.IsEqual(items.Current()); });
            require(first != edges.end(), "The STEP wire changed the initial edge.");
            offset = static_cast<std::size_t>(first - edges.begin());
        }
        require(count < n && items.Current().IsEqual(edges[(offset + count) % n]), "The STEP wire changed edge order or orientation.");
    }
    require(count == n, "Rebuilt STEP wire lost a boundary edge.");
    const BRepBuilderAPI_MakeFace face(wire, true);
    require(face.IsDone() && BRepCheck_Analyzer(face.Face()).IsValid(), "Rebuilt STEP meridian is not a valid planar face.");
    BRepPrimAPI_MakeRevol poly(face.Face(), axis, true);
    const auto solid = poly.Shape();
    require(poly.IsDone() && !solid.IsNull() && solid.ShapeType() == TopAbs_SOLID && BRepCheck_Analyzer(solid).IsValid(),
            "Exact revolution did not produce one valid solid.");
    return solid;
}

void checkWorldDatum(const TopoDS_Shape& solid, const AnalyticProfile& p)
{
    std::size_t front = 0, back = 0, lateral = 0, torus = 0, shells = 0;
    for (TopExp_Explorer all(solid, TopAbs_SHELL); all.More(); all.Next())
    {
        require(BRep_Tool::IsClosed(all.Current()), "Rebuilt STEP shell is not closed.");
        ++shells;
    }
    for (TopExp_Explorer all(solid, TopAbs_FACE); all.More(); all.Next())
    {
        const auto f = TopoDS::Face(all.Current());
        const BRepAdaptor_Surface surface(f);
        const auto type = surface.GetType();
        if (type == GeomAbs_Plane)
        {
            const auto plane = surface.Plane();
            const auto z = plane.Location().Z();
            require(plane.Axis().Direction().IsParallel(gp_Dir(0., 0., 1.), angular) &&
                    (z > -p.lengthMm || near(z, -p.lengthMm)) && (z < 0. || near(z, 0.)), "Rebuilt STEP changed its transverse CAD reference.");
            if (near(z, 0.) || near(z, -p.lengthMm))
            {
                const bool first = near(z, 0.);
                const auto r = first ? p.outline.front().from[1] : p.outline[p.outline.size() - 3].from[1];
                GProp_GProps measured;
                BRepGProp::SurfaceProperties(f, measured);
                require(nearVolume(pi * r * r, measured.Mass()), "Rebuilt STEP swapped or changed a CAD end.");
                first ? ++front : ++back;
            }
        }
        else
        {
            require(type == GeomAbs_Cylinder || type == GeomAbs_Torus, "Rebuilt STEP lost an exact cylinder or torus.");
            const auto a = type == GeomAbs_Cylinder ? surface.Cylinder().Axis() : surface.Torus().Axis();
            require(a.Direction().IsParallel(gp_Dir(0., 0., 1.), angular) && near(a.Location().X(), 0.) && near(a.Location().Y(), 0.),
                    "Rebuilt STEP moved off its canonical CAD axis.");
            ++lateral;
            if (type == GeomAbs_Torus)
                ++torus;
        }
    }
    require(shells == 1 && front == 1 && back == 1 && lateral >= 3 && torus == 1,
            "Rebuilt STEP did not preserve one closed analytic shaft.");
    GProp_GProps properties;
    BRepGProp::VolumeProperties(solid, properties);
    require(nearVolume(properties.Mass(), p.volumeMm3), "Rebuilt STEP changed analytic material volume.");
}

bool sameProfile(const AnalyticProfile& a, const AnalyticProfile& b)
{
    if (a.outline.size() != b.outline.size() || !near(a.lengthMm, b.lengthMm) || !nearVolume(a.volumeMm3, b.volumeMm3))
        return false;
    for (std::size_t i = 0; i < a.outline.size(); ++i)
    {
        const auto& x = a.outline[i];
        const auto& y = b.outline[i];
        if (x.id != y.id || x.surface != y.surface || !near(x.from, y.from) || !near(x.to, y.to) ||
            x.arc.has_value() != y.arc.has_value())
            return false;
        if (x.arc && (!near(x.arc->center, y.arc->center) || !near(at(x, .5), at(y, .5)) ||
                      std::abs(x.arc->signedSweepRadians - y.arc->signedSweepRadians) > angular))
            return false;
    }
    return true;
}

TopoDS_Shape readSolid(std::string_view bytes)
{
    std::istringstream input{std::string(bytes)};
    STEPControl_Reader reader;
    require(reader.ReadStream("verified-analytic-shaft.step", input) == IFSelect_RetDone, "Cannot re-read the reconstructed STEP.");
    reader.SetSystemLengthUnit(1.0);
    require(reader.NbRootsForTransfer() == 1 && reader.TransferRoots() == 1 && reader.NbShapes() == 1,
            "Reconstructed STEP is not a single root.");
    auto solid = reader.OneShape();
    while (!solid.IsNull() && solid.ShapeType() == TopAbs_COMPOUND)
    {
        TopoDS_Iterator children(solid);
        require(children.More(), "Reconstructed STEP is empty.");
        auto child = children.Value();
        children.Next();
        require(!children.More(), "Reconstructed STEP has multiple bodies or free geometry.");
        solid = std::move(child);
    }
    require(!solid.IsNull() && solid.ShapeType() == TopAbs_SOLID && BRepCheck_Analyzer(solid).IsValid(),
            "Reconstructed STEP did not return one valid solid.");
    return solid;
}
using Json = nlohmann::json;
constexpr const char* invalidRequest = "Требуется полный аналитический профиль STEP v1 в мм, с базой CAD и запретом движения.";

std::string boundedJsonInput(std::istream& in)
{
    constexpr std::size_t limit = 128 * 1024;
    std::array<char, 4096> buffer{};
    std::string bytes;
    while (bytes.size() <= limit && in.good())
    {
        const auto amount = std::min(buffer.size(), limit + 1 - bytes.size());
        in.read(buffer.data(), static_cast<std::streamsize>(amount));
        bytes.append(buffer.data(), static_cast<std::size_t>(in.gcount()));
    }
    require(bytes.size() <= limit, "Данные аналитического профиля STEP превышают 128 КиБ.");
    require(!bytes.empty() && bytes.find('\0') == std::string::npos && !in.bad() && (!in.fail() || in.eof()), invalidRequest);
    return bytes;
}

Json parseProfileJson(std::istream& in)
{
    const auto bytes = boundedJsonInput(in);
    std::vector<std::set<std::string>> objectKeys;
    const auto callback = [&](int depth, Json::parse_event_t event, Json& node)
    {
        using Event = Json::parse_event_t;
        require(depth <= 6, invalidRequest);
        if (event == Event::object_start)
            objectKeys.emplace_back();
        else if (event == Event::key)
            require(!objectKeys.empty() && objectKeys.back().insert(node.get_ref<const std::string&>()).second,
                    "Повторяющиеся поля в аналитическом профиле STEP не допускаются.");
        else if (event == Event::object_end)
        {
            require(!objectKeys.empty(), invalidRequest);
            objectKeys.pop_back();
        }
        return true;
    };
    try
    {
        return Json::parse(bytes, callback);
    }
    catch (const Json::exception&)
    {
        throw std::runtime_error("Некорректный JSON аналитического профиля STEP.");
    }
}

bool exactFields(const Json& value, std::initializer_list<const char*> fields)
{
    return value.is_object() && value.size() == fields.size() &&
           std::ranges::all_of(fields, [&](const char* field) { return value.contains(field); });
}

double finiteNumber(const Json& value)
{
    require(value.is_number(), invalidRequest);
    const auto number = value.get<double>();
    require(std::isfinite(number), invalidRequest);
    return number;
}

Point readPoint(const Json& point)
{
    require(point.is_array() && point.size() == 2, invalidRequest);
    return {finiteNumber(point[0]), finiteNumber(point[1])};
}

Surface readSurface(const Json& value)
{
    if (value == "outer-cylinder") return Surface::outerCylinder;
    if (value == "outer-shoulder") return Surface::outerShoulder;
    if (value == "outer-fillet") return Surface::outerFillet;
    if (value == "front-end") return Surface::frontEnd;
    if (value == "back-end") return Surface::backEnd;
    if (value == "solid-axis") return Surface::solidAxis;
    throw std::runtime_error(invalidRequest);
}

AnalyticProfile decodeProfile(const Json& json)
{
    require(exactFields(json, {"version", "units", "scope", "datum", "motionAllowed", "lengthMm", "volumeMm3", "outline"}) &&
            json["version"].is_number_integer() && json["version"] == 1 && json["units"] == "mm" &&
            json["scope"] == "full-meridian" && json["datum"] == "cad-end" &&
            json["motionAllowed"].is_boolean() && json["motionAllowed"] == false, invalidRequest);
    const auto& outline = json["outline"];
    require(outline.is_array() && outline.size() >= 7 && outline.size() <= 256, invalidRequest);
    AnalyticProfile result{finiteNumber(json["lengthMm"]), finiteNumber(json["volumeMm3"]), {}};
    result.outline.reserve(outline.size());
    for (const auto& item : outline)
    {
        require(item.is_object() && item.contains("surface"), invalidRequest);
        const auto surface = readSurface(item["surface"]);
        const bool hasArc = surface == Surface::outerFillet;
        require((hasArc ? exactFields(item, {"id", "surface", "from", "to", "center", "sweepRadians"})
                        : exactFields(item, {"id", "surface", "from", "to"})) && item["id"].is_string(), invalidRequest);
        const auto& id = item["id"].get_ref<const std::string&>();
        require(!id.empty() && id.size() <= 64, invalidRequest);
        MeridianProfileEdge resultEdge{id, surface, readPoint(item["from"]), readPoint(item["to"]), {}};
        if (hasArc)
            resultEdge.arc = MeridianSweep{readPoint(item["center"]), finiteNumber(item["sweepRadians"])};
        result.outline.push_back(std::move(resultEdge));
    }
    return result;
}
} // namespace

std::string rebuildAnalyticProfileStep(const AnalyticProfile& p)
{
    try
    {
        checkCanonicalProfile(p);
        const gp_Ax1 axis(gp_Pnt(0., 0., 0.), gp_Dir(0., 0., 1.));
        const auto solid = buildSolid(p, axis);
        checkWorldDatum(solid, p);
        STEPControl_Writer writer;
        std::ostringstream output;
        require(writer.Transfer(solid, STEPControl_ManifoldSolidBrep) == IFSelect_RetDone &&
                writer.WriteStream(output) == IFSelect_RetDone && output, "Cannot serialize the exact analytic STEP solid.");
        auto bytes = output.str();
        require(bytes.find("TOROIDAL_SURFACE(") != std::string::npos, "Reconstructed STEP did not serialize the exact torus.");
        const auto verification = readSolid(bytes);
        checkWorldDatum(verification, p);
        const auto recovered = recognizeAnalyticProfile(verification, axis);
        require(recovered && sameProfile(p, *recovered), "Reconstructed STEP changed its exact analytic meridian.");
        return bytes;
    }
    catch (const Standard_Failure&)
    {
        throw std::runtime_error("OCCT could not rebuild or verify the exact analytic STEP.");
    }
}

std::string writeAnalyticPreviewStep(std::istream& input)
{
    const auto profile = decodeProfile(parseProfileJson(input));
    try
    {
        return rebuildAnalyticProfileStep(profile);
    }
    catch (const std::runtime_error&)
    {
        throw std::runtime_error("Указанный профиль не удалось точно восстановить и проверить. STEP не сформирован.");
    }
}
} // namespace pf_step
