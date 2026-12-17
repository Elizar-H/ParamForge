#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

class gp_Ax1;
class TopoDS_Shape;

namespace pf_step
{
enum class MeridianSurface { outerCylinder, outerShoulder, outerFillet, frontEnd, backEnd, solidAxis };

struct MeridianSweep
{
    std::array<double, 2> center;
    double signedSweepRadians;
};

struct MeridianProfileEdge
{
    std::string id; // Stable within the supported canonical CAD shape, not a machining surface ID.
    MeridianSurface surface;
    std::array<double, 2> from, to;
    std::optional<MeridianSweep> arc;
};

struct AnalyticProfile
{
    double lengthMm, volumeMm3;
    std::vector<MeridianProfileEdge> outline;
};

// Precondition: original STEP recognizer checked one valid solid and identified its cylindrical axis.
// Accepted subset: solid external shaft, two unambiguously different disc end radii, full coaxial
// cylinders, transverse shoulders and one exact quarter fillet. Coordinates are (Z,R) in mm, with
// Z=0 at the narrower CAD end, not a machining datum. The closed outline contains one virtual axis
// edge (zero surface area); returned data are solely a view of the rejected STEP, not a PartFile.
std::optional<AnalyticProfile> recognizeAnalyticProfile(const TopoDS_Shape&, const gp_Ax1&);
} // namespace pf_step
