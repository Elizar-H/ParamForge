#pragma once
#include <QPainterPath>

class QPainter;

namespace pf::ui
{
// Orthographic diagrams. The returned arc locates the working corner of the insert.
QPainterPath drawTurningHolder(QPainter&, double radius);
QPainterPath drawBoringBar(QPainter&, QRectF opening, QRectF shaft, double radius, QRectF grip = {});
inline constexpr double GrooveWall = 212.;
QPainterPath drawGroovingHolder(QPainter&, QRectF blade, double radius, double extension = 0);
// Drill depth is dimensioned from the returned corner of the stock face.
QPointF drawAxialDrill(QPainter&, QRectF envelope, double pointAngle);
} // namespace pf::ui
