#include "tool_illustration.h"
#include "drawing.h"
#include "profile_tools.h"
#include "theme.h"
#include <QPainter>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace pf::ui
{
namespace
{
// The sketches share sectioned stock and a neutral tool outline.
void workpiece(QPainter& p, const QPainterPath& section)
{
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(muted(), .85));
    drawHatching(p, section, {}, 6);
    p.drawPath(section);
}

void holder(QPainter& p, const QPolygonF& outline)
{
    p.setPen(QPen(ink(), 1.1, Qt::SolidLine, Qt::SquareCap, Qt::RoundJoin));
    p.setBrush(selection());
    p.drawPolygon(outline);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(muted(), .8));
}

// A circular nose tangent to both straight cutting edges.
QPainterPath noseArc(QPointF corner, QPointF before, QPointF after, double radius)
{
    const auto unit = [](QPointF v) { return v / std::hypot(v.x(), v.y()); };
    const auto u = unit(before - corner), v = unit(after - corner);
    const double halfAngle = std::acos(std::clamp(QPointF::dotProduct(u, v), -1., 1.)) / 2;
    const auto center = corner + unit(u + v) * (radius / std::sin(halfAngle));
    const auto tangent1 = corner + u * (radius / std::tan(halfAngle));
    const auto tangent2 = corner + v * (radius / std::tan(halfAngle));
    const double start = QLineF(center, tangent1).angle();
    QPainterPath arc(tangent1);
    arc.arcTo(QRectF(center - QPointF(radius, radius), QSizeF(2 * radius, 2 * radius)), start,
              std::remainder(QLineF(center, tangent2).angle() - start, 360.));
    return arc;
}

void cuttingPlate(QPainter& p, const QPainterPath& outline)
{
    p.setBrush(dark() ? QColor("#888888") : QColor("#aeaeae"));
    p.setPen(QPen(ink(), 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(outline);
    p.setBrush(Qt::NoBrush);
}

QPainterPath insert(QPainter& p, QPointF tip, QPointF u, QPointF v, double radius)
{
    const QPointF corners[]{tip, tip + u, tip + u + v, tip + v};
    const auto workingEdge = noseArc(tip, corners[3], corners[1], radius);
    const auto box = workingEdge.boundingRect();
    const auto offset = tip - (u.y() < 0 ? box.bottomLeft() : box.topLeft());
    p.save();
    p.translate(offset);
    auto plate = workingEdge;
    for (int i = 1; i < 4; ++i)
        plate.connectPath(noseArc(corners[i], corners[i - 1], corners[(i + 1) % 4], radius));
    plate.closeSubpath();
    cuttingPlate(p, plate);

    const auto center = tip + (u + v) / 2;
    const auto r = std::min(QLineF(QPointF(), u).length(), QLineF(QPointF(), v).length()) * .21;
    p.setBrush(selection());
    p.setPen(QPen(ink(), 1));
    p.drawEllipse(center, r, r);
    QPolygonF hex;
    for (int i = 0; i < 6; ++i)
    {
        const double a = i * std::numbers::pi / 3;
        hex << center + .52 * r * QPointF(std::cos(a), std::sin(a));
    }
    p.setPen(Qt::NoPen);
    p.setBrush(ink());
    p.drawPolygon(hex);
    p.restore();
    return workingEdge.translated(offset);
}
} // namespace

QIcon toolIcon(ToolKind kind, Qt::Orientation orientation)
{
    // At table size the cutting end must be recognisable without the dimension lines.
    static QHash<int, QIcon> icons;
    const int key = 2 * int(kind) + (orientation == Qt::Vertical);
    if (icons.contains(key))
        return icons.value(key);
    QPixmap pix(216, 132);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(6, 6);
    const QColor edge("#52595f");
    const QPen outline(edge, .9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    QLinearGradient metal(0, 5, 0, 17);
    metal.setColorAt(0, QColor("#929ba2"));
    metal.setColorAt(.35, QColor("#dce1e4"));
    metal.setColorAt(.65, QColor("#afb7be"));
    metal.setColorAt(1, QColor("#7a828a"));
    p.setPen(outline);
    p.setBrush(metal);
    const auto plate = [&](const QPolygonF& shape, QPointF screw)
    {
        p.setBrush(QColor("#e9edf0"));
        p.drawPolygon(shape);
        p.setBrush(edge);
        p.drawEllipse(screw, 1.05, 1.05);
    };
    switch (kind)
    {
        case ToolKind::Outside:
            p.drawPolygon(QPolygonF{{3, 16}, {4, 3}, {12, 3}, {15, 5}, {35, 5}, {35, 15}, {14, 15}, {9, 18}});
            p.drawLine(15, 5, 15, 15);
            plate({{1, 20}, {2, 11}, {11, 10}, {10, 19}}, {6, 15});
            break;
        case ToolKind::Boring:
            p.drawPolygon(QPolygonF{{2, 5}, {9, 5}, {13, 10}, {35, 10}, {35, 17}, {7, 17}, {3, 14}});
            p.drawLine(15, 12, 34, 12);
            plate({{1, 2}, {9, 3}, {10, 11}, {2, 10}}, {5.5, 6.5});
            break;
        case ToolKind::Grooving:
            p.drawPolygon(QPolygonF{{4, 2}, {35, 2}, {35, 11}, {12, 11}, {9, 16}, {4, 16}});
            p.drawLine(14, 5, 34, 5);
            plate({{3, 11}, {10, 11}, {9, 18}, {10, 20}, {3, 20}, {4, 18}}, {6.5, 14});
            break;
        case ToolKind::Drill:
            p.drawPolygon(QPolygonF{{1, 11}, {5, 5.5}, {35, 5.5}, {35, 16.5}, {5, 16.5}});
            p.setBrush(edge);
            for (int x : {5, 14, 23})
            {
                QPainterPath flute(QPointF(x, 5.5));
                flute.cubicTo(x + 5, 6, x + 3, 15, x + 9, 16.5);
                flute.lineTo(x + 5, 16.5);
                flute.cubicTo(x, 15, x + 2, 8, x, 5.5);
                p.drawPath(flute);
            }
            break;
    }
    p.end();
    if (orientation == Qt::Vertical)
        pix = pix.transformed(QTransform().rotate(-90));
    QIcon result(pix);
    result.addPixmap(pix, QIcon::Selected);
    icons.insert(key, result);
    return result;
}

QPointF drawAxialDrill(QPainter& p, QRectF envelope, double pointAngle)
{
    const double r = envelope.height() / 2;
    const auto tip = QPointF(envelope.left(), envelope.center().y());
    const auto cone = std::min(r / std::tan(std::clamp(pointAngle, .01, 179.99) * std::numbers::pi / 360.),
                               envelope.width() / 2);
    const auto top = tip + QPointF(cone, -r), bottom = tip + QPointF(cone, r);
    const double face = envelope.left() + .6 * envelope.width();
    QPainterPath stock;
    const QRectF upperWall(tip.x(), envelope.top() - 13, face - tip.x(), 10);
    stock.addRect(upperWall);
    stock.addRect(tip.x(), envelope.bottom() + 3, face - tip.x(), 10);
    workpiece(p, stock);
    const QPolygonF outline{tip, top, envelope.topRight(), envelope.bottomRight(), bottom};
    holder(p, outline);
    QPainterPath clip;
    clip.addPolygon(outline);
    p.save();
    p.setClipPath(clip, Qt::IntersectClip);
    p.setBrush(dark() ? QColor("#666666") : QColor("#bdbdbd"));
    // Show the flutes schematically. Only the outside diameter and the point are measured.
    for (double x = top.x() - 2 * r; x < envelope.right(); x += 2.4 * r)
    {
        QPainterPath flute;
        flute.moveTo(x, top.y());
        flute.cubicTo(x + r, top.y(), x + r, bottom.y(), x + 2 * r, bottom.y());
        flute.lineTo(x + 2.8 * r, bottom.y());
        flute.cubicTo(x + 1.8 * r, bottom.y(), x + 1.8 * r, top.y(), x + .8 * r, top.y());
        p.drawPath(flute);
    }
    p.restore();
    p.setPen(QPen(ink(), 1.1));
    p.drawPolygon(outline);
    p.setPen(QPen(muted(), .8, Qt::DashDotLine));
    p.drawLine(tip - QPointF(7, 0), QPointF(envelope.right() + 7, tip.y()));
    return upperWall.topRight();
}

QPainterPath drawTurningHolder(QPainter& p, double radius)
{
    // One plan view. The tangent at the bottom of the insert meets the finished surface.
    constexpr double edge = 100;
    const QPointF tip(79, edge);
    QPainterPath stock;
    stock.addRect(24, edge, 244, 22);
    workpiece(p, stock);
    holder(
        p,
        {{86, 90}, {91, 24}, {130, 24}, {143, 33}, {261, 33}, {264, 36}, {264, 78}, {261, 81}, {143, 81}, {130, 87}});
    p.drawLine(143, 33, 143, 81);
    p.drawLine(143, 38, 264, 38);
    p.drawLine(143, 76, 264, 76);

    return insert(p, tip, {4., -46.}, {46., -4.}, radius);
}

QPainterPath drawBoringBar(QPainter& p, QRectF opening, QRectF shaft, double radius, QRectF grip)
{
    QPainterPath stock;
    stock.addRect(opening.left(), opening.top() - 9, opening.width(), 9);
    stock.addRect(opening.left(), opening.bottom(), opening.width(), 9);
    workpiece(p, stock);

    const QPointF tip(shaft.left(), opening.top());
    p.save();
    p.translate(tip);
    const double end = shaft.width(), y = shaft.top() - tip.y(), bottom = y + shaft.height();
    const double head = std::min(26., bottom - 4.);
    holder(p, {{5, 6},
               {33, y + 3},
               {42, y},
               {end - 3, y},
               {end, y + 3},
               {end, bottom - 3},
               {end - 3, bottom},
               {42, bottom},
               {33, bottom - 3},
               {21, bottom - 3},
               {5, bottom - 8}});
    p.drawLine(QPointF(42, y), QPointF(42, bottom));
    p.drawLine(QPointF(42, y + 5), QPointF(end, y + 5));
    const auto arc = insert(p, {}, {head, head * .09}, {head * .09, head}, radius);
    p.restore();

    if (!grip.isEmpty())
    {
        p.setPen(QPen(muted(), .8, Qt::DashDotLine));
        p.drawLine(shaft.left() - 8, shaft.center().y(), shaft.right() + 8, shaft.center().y());
        for (const auto top : {grip.top(), shaft.bottom()})
        {
            const QRectF pad(grip.left(), top, grip.width(), shaft.top() - grip.top());
            holder(p, {pad.topLeft(), pad.topRight(), pad.bottomRight(), pad.bottomLeft()});
        }
    }
    return arc.translated(tip);
}

QPainterPath drawGroovingHolder(QPainter& p, QRectF blade, double radius, double extension)
{
    const double l = blade.left(), r = blade.right(), y = blade.top(), bottom = blade.bottom();
    // In a single axial section the width spans the cutting edge and depth runs radially.
    const auto corner = noseArc({l, bottom}, {l, blade.top()}, {r, bottom}, radius);
    auto edge = corner;
    edge.lineTo(r - radius, bottom);
    edge.arcTo(QRectF(r - 2 * radius, bottom - 2 * radius, 2 * radius, 2 * radius), -90, 90);
    const auto wall = 2 * blade.center().x() - GrooveWall;
    QPainterPath stock({wall, y});
    stock.lineTo(l, y);
    stock.connectPath(edge);
    stock.lineTo(r, y);
    stock.lineTo(GrooveWall, y);
    stock.lineTo(GrooveWall, bottom + 10);
    stock.lineTo(wall, bottom + 10);
    stock.closeSubpath();
    workpiece(p, stock);
    const double inset = std::min(5., blade.width() * .13);
    const double seat = bottom - 24;
    const double top = y - 24 - extension;
    holder(p, {{99, top},
               {193, top},
               {193, y - 8},
               {r - inset, y - 8},
               {r - inset, seat + 10},
               {l + inset, seat + 10},
               {l + inset, y - 8},
               {99, y - 8}});
    p.drawLine(QPointF(l + inset, y - 8), QPointF(r - inset, y - 8));
    p.drawLine(QPointF(99, y - 19), QPointF(193, y - 19));
    if (extension > 0)
        for (const double x : {106., 186.})
            p.drawLine(QPointF(x, top), QPointF(x, y - 19));

    auto plate = edge;
    plate.lineTo(r - inset, seat);
    plate.lineTo(l + inset, seat);
    plate.closeSubpath();
    cuttingPlate(p, plate);
    p.setPen(QPen(ink(), 1));
    p.drawLine(QPointF(l + inset, seat + 6), QPointF(r - inset, seat + 6));
    return corner;
}
} // namespace pf::ui
