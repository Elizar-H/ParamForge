#pragma once

#include <array>
#include <optional>

class gp_Ax1;
class TopoDS_Face;
class TopoDS_Shape;

namespace pf_step
{
struct FilletDetail
{
    // Exact meridian in (Z, R) mm. Z=0 is the fillet's tangent plane,
    // not an approved machining datum. Positive sweep is CCW in (Z, R).
    std::array<double, 2> from, to, center;
    double sweepRadians;
};

// Caller has already required one validated solid and identified a cylinder axis.
// Returns only a detail of one full, coaxial quarter torus between a plane and cylinder.
std::optional<FilletDetail> recognizeFilletDetail(const TopoDS_Shape&, const TopoDS_Face&, const gp_Ax1&);
} // namespace pf_step
