#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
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
    BRepBuilderAPI_MakePolygon wire;
    for (const auto& point : contour)
        wire.Add(gp_Pnt(point.at(1).get<double>(), 0., point.at(0).get<double>()));
    wire.Close();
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
