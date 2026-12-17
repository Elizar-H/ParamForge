#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pf::compute
{
// Lengths and radial coordinates are mm. Land diameters are not radii.
struct SizeSpec
{
    double nominal = 0, lower = 0, upper = 0;
    double aim() const;
};
struct ChamferSpec
{
    double axial = 0, radial = 0;
    bool present() const { return axial > 0 && radial > 0; }
};
struct AxialLand
{
    std::string id;
    SizeSpec diameter, length;
    ChamferSpec frontChamfer, backChamfer;
};
struct ProfileGeometry
{
    // Both chains are ordered away from the working datum.
    std::vector<AxialLand> outer, inner;
    bool firstEndLeft = false;
    std::string derivedBoreId;
};

struct Point
{
    double z = 0, r = 0;
    bool operator==(const Point&) const = default;
};
struct Segment
{
    Point from, to;
    bool operator==(const Segment&) const = default;
};
struct Outline
{
    std::vector<Point> points;
    std::vector<std::string> surfaces; // IDs correspond to outgoing edges, wrapping at the end.
};

double axialTotal(const ProfileGeometry&, bool calculated = false);
// Coordinates here are positive depth. Spans are at the machining aim.
std::pair<double, double> axialSpan(const ProfileGeometry&, std::string_view surface);

Outline profileOutline(const ProfileGeometry&, bool calculated = false);
std::vector<Segment> sectionProjectionEdges(const ProfileGeometry&, bool calculated = false);
bool isSelectableSurface(bool face, double z0, double z1);

struct SleeveGeometry
{
    double length, flangeDiameter, bodyDiameter, boreDiameter, counterboreDiameter, flangeWidth, counterboreDepth;
};
Outline sleeveOutline(const SleeveGeometry&);
std::vector<Segment> sectionProjectionEdges(const SleeveGeometry&);
Outline drilledStock(double stockDiameter, double boreEntryDiameter, double stockLength, double cutLength,
                     double drillDepth);
} // namespace pf::compute
