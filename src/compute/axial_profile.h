#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pf::compute
{
// Limit of a concave quarter on an external shoulder.
inline constexpr double MaxShoulderFilletRadius = 10.;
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
// The wide entry land includes the axial projection of its circular transition.
struct BoreArcSpec
{
    double axial = 0, radius = 0;
    bool present() const { return axial != 0 || radius != 0; }
    bool operator==(const BoreArcSpec&) const = default;
};
struct AxialLand
{
    std::string id;
    SizeSpec diameter, length;
    ChamferSpec frontChamfer, backChamfer;
    double shoulderRadius = 0; // The length remains measured to the shoulder plane.
    BoreArcSpec boreArc{};
};
struct ProfileDrillPoint
{
    double diameter = 0, angle = 0; // Full included angle in degrees.
    bool operator==(const ProfileDrillPoint&) const = default;
    bool valid() const;
    double tipLength() const;
    double programmedTipLength() const;
};
struct ProfileGeometry
{
    // Both chains are ordered away from the working datum.
    std::vector<AxialLand> outer, inner;
    bool firstEndLeft = false;
    std::string derivedBoreId;
    // The annular floor follows the last dimensioned ID. Only the drill
    // cone continues past it. There is no closing length on a blind bore.
    std::optional<ProfileDrillPoint> blind = {};
};

// Depth increases from the mouth, irrespective of the selected first setup.
struct BoreArcGeometry
{
    double start, end, entryR, exitR, centerDepth, centerR, radius;
    double peak() const { return centerR + radius; }
    double radiusAt(double depth) const;
};
std::optional<BoreArcGeometry> boreArcGeometry(const ProfileGeometry&, bool calculated);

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
struct OutlineArc
{
    std::size_t first, count; // The outgoing edges [first, first + count) describe one minor arc.
    Point center;
};
struct Outline
{
    std::vector<Point> points;
    std::vector<std::string> surfaces; // IDs correspond to outgoing edges, wrapping at the end.
    std::vector<OutlineArc> arcs = {};
};

double axialTotal(const ProfileGeometry&, bool calculated = false);
double boreDepth(const ProfileGeometry&, bool calculated = false);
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
