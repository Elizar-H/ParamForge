#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <TopoDS_Edge.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <STEPControl_Writer.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Ax1.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <nlohmann/json.hpp>
#include <sstream>
#include <stdexcept>

std::string writeStepModel(std::istream& input)
{
    const auto contour = nlohmann::json::parse(input);
    if (!contour.is_array() || contour.size() < 3)
        throw std::runtime_error("Не хватает точек для замыкания профиля детали.");
    const auto vertex = [](const auto& p, int index = 0)
    {
        if (!p.is_array() || (p.size() != 2 && p.size() != 4))
            throw std::runtime_error("Неверное описание участка профиля детали.");
        return gp_Pnt(p.at(index + 1).template get<double>(), 0., p.at(index).template get<double>());
    };
    BRepBuilderAPI_MakeWire wire;
    for (std::size_t i = 0; i < contour.size(); ++i)
    {
        const auto& piece = contour.at(i);
        const auto a = vertex(piece), b = vertex(contour.at((i + 1) % contour.size()));
        if (piece.size() == 4)
        {
            GC_MakeArcOfCircle arc(a, vertex(piece, 2), b);
            if (!arc.IsDone())
                throw std::runtime_error("Не удалось восстановить дугу STEP по трём точкам.");
            wire.Add(BRepBuilderAPI_MakeEdge(arc.Value()).Edge());
        }
        else if (!a.IsEqual(b, 1.e-9))
            wire.Add(BRepBuilderAPI_MakeEdge(a, b).Edge());
    }
    if (!wire.IsDone())
        throw std::runtime_error("Не удалось замкнуть номинальный профиль детали.");
    BRepBuilderAPI_MakeFace face(wire.Wire(), true);
    if (!face.IsDone() || !BRepCheck_Analyzer(face.Face()).IsValid())
        throw std::runtime_error("Номинальный профиль пересекает сам себя.");
    BRepPrimAPI_MakeRevol revolve(face.Face(), gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)));
    if (!revolve.IsDone() || revolve.Shape().ShapeType() != TopAbs_SOLID ||
        !BRepCheck_Analyzer(revolve.Shape()).IsValid())
        throw std::runtime_error("Из номинального профиля не получается одно замкнутое тело.");

    STEPControl_Writer writer;
    std::ostringstream data;
    if (writer.Transfer(revolve.Shape(), STEPControl_ManifoldSolidBrep) != IFSelect_RetDone ||
        writer.WriteStream(data) != IFSelect_RetDone || !data)
        throw std::runtime_error("Не удалось записать точное тело в STEP.");
    return data.str();
}
