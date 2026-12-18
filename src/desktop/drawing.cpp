#include "drawing.h"
#include "controls.h"
#include "core/model.h"
#include "theme.h"
#include <QLineF>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace pf::ui
{
double wheelZoomSteps(const QWheelEvent& event, WheelZoom mode)
{
    if (event.buttons() != Qt::NoButton ||
        (mode == WheelZoom::WithCtrl && !event.modifiers().testFlag(Qt::ControlModifier)))
        return 0.;
    // Touchpads report pixel distances, wheels report eighths of a degree.
    return event.pixelDelta().isNull() ? event.angleDelta().y() / 120. : event.pixelDelta().y() / 40.;
}

QString toleranceText(double lower, double upper, DeviationLayout layout)
{
    const auto sign = [](double v)
    { return (v > 0 ? QString("+") : QString()) + localized(v).replace('-', QChar(0x2212)); };
    if (lower == -upper)
        return upper == 0 ? QString("0") : "±" + localized(upper);
    if (layout == DeviationLayout::Range)
        return sign(lower) + QChar(0x2026) + sign(upper);
    if (layout == DeviationLayout::Drawing)
    {
        // GOST 2.307, 6.6–6.7. An empty line preserves the position of the
        // nonzero limit. Both values are still explicit in the input fields.
        auto top = upper ? sign(upper) : QString{};
        auto bottom = lower ? sign(lower) : QString{};
        if (upper && lower)
        {
            const auto digits = [](const QString& s) { return s.contains(',') ? s.size() - s.indexOf(',') - 1 : 0; };
            const auto precision = std::max(digits(top), digits(bottom));
            for (auto* value : {&top, &bottom})
                if (digits(*value) < precision)
                {
                    if (!value->contains(','))
                        *value += ',';
                    *value += QString(precision - digits(*value), '0');
                }
        }
        return top + '\n' + bottom;
    }
    return sign(upper) + "\n" + sign(lower);
}
namespace
{
constexpr double TextInset = 3;
constexpr double DeviationGap = 4;
constexpr double LimitScale = .8;
constexpr double limitOffset(double lower, double upper)
{
    return lower && upper ? .5 : .25;
}
QSize drawingLimits(const QFontMetrics& font, double lower, double upper)
{
    const auto text = toleranceText(lower, upper, DeviationLayout::Drawing);
    if (lower == -upper)
        return font.size(0, text);
    // A single index uses the nominal line and its inset. Keep the same
    // diameter column when a one-sided tolerance is entered.
    return {qCeil(font.size(0, text).width() * LimitScale),
            lower && upper ? qCeil(2 * font.height() * LimitScale) : font.height()};
}
QSizeF labelSize(const QFontMetrics& font, int nominalWidth, QSize limits)
{
    return {2 * TextInset + nominalWidth + (limits.width() ? DeviationGap + limits.width() : 0),
            2 * TextInset + std::max(font.height(), limits.height())};
}
void drawDimensionText(QPainter& p, const QRectF& bounds, Qt::Alignment align, const QString& text)
{
    const QFontMetricsF metrics(p.font(), p.device());
    const double x = align.testFlag(Qt::AlignHCenter) ? bounds.center().x() - metrics.horizontalAdvance(text) / 2
                                                       : bounds.left();
    const QPointF baseline(x, bounds.center().y() + (metrics.ascent() - metrics.descent()) / 2);
    QPainterPath letters;
    letters.addText(baseline, p.font(), text);
    p.strokePath(letters, QPen(paper(), 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawText(baseline, text);
}
} // namespace
void drawDeviation(QPainter& p, const QRectF& bounds, double lower, double upper, const QColor& color, bool onDrawing)
{
    p.save();
    p.setPen(color);
    const auto text = toleranceText(lower, upper, onDrawing ? DeviationLayout::Drawing : DeviationLayout::Stacked);
    const auto draw = [&](const QRectF& area, const QString& value)
    {
        const auto align = Qt::AlignLeft | Qt::AlignVCenter;
        if (onDrawing)
            drawDimensionText(p, area, align, value);
        else
            p.drawText(area, align, value);
    };
    if (text.contains('\n'))
    {
        const auto scale = onDrawing ? LimitScale : std::min(.9, bounds.height() / (2. * p.fontMetrics().height()));
        p.translate(bounds.left(), bounds.center().y());
        p.scale(scale, scale);
        const auto lines = text.split('\n');
        const auto height = p.fontMetrics().height();
        const double offset = height * (onDrawing ? limitOffset(lower, upper) : .5);
        for (int i = 0; i < 2; ++i)
            if (!lines[i].isEmpty())
                draw({0, -height / 2. + (i ? offset : -offset), bounds.width() / scale, double(height)}, lines[i]);
    }
    else
        draw(bounds, text);
    p.restore();
}
DimensionLabel measureDimensionLabel(const QFontMetrics& font, double nominal, double lower, double upper,
                                     bool diameter, bool showTolerances)
{
    const auto text = (diameter ? QStringLiteral("Ø") : QString()) + localized(nominal);
    const auto limits = showTolerances && (lower != 0 || upper != 0) ? drawingLimits(font, lower, upper) : QSize(0, 0);
    const auto size = labelSize(font, font.horizontalAdvance(text), limits);
    return {{QPointF(), diameter ? size.transposed() : size}, text, lower, upper, double(limits.width()), diameter};
}
QLineF fullDiameterLine(QLineF measured, const QRectF& label)
{
    return {{measured.x1(), std::min(measured.y1(), label.top())},
            {measured.x2(), std::max(measured.y2(), label.bottom())}};
}
void drawDimensionLabel(QPainter& p, const DimensionLabel& label)
{
    p.save();
    const auto color = label.emphasis == DimensionEmphasis::Normal ? ink() : accentColor();
    p.setPen(color);
    auto box = label.bounds;
    if (label.diameter)
    {
        p.fillRect(box, paper());
        p.translate(box.bottomLeft());
        p.rotate(-90);
        box = QRectF(QPointF(), box.size().transposed());
    }
    const auto dw = label.deviationWidth;
    drawDimensionText(p, box.adjusted(TextInset, 0, -TextInset - (dw > 0 ? dw + DeviationGap : 0), 0),
                      Qt::AlignCenter, label.nominal);
    if (dw > 0)
        drawDeviation(p, box.adjusted(box.width() - dw - TextInset, 0, -TextInset, 0),
                      label.lower, label.upper, color, true);
    p.restore();
}
void drawDimensionArrow(QPainter& p, QPointF a, QPointF b, bool bothEnds, double headLength, bool inside)
{
    const QLineF line(a, b);
    const auto length = line.length();
    if (length < .1)
        return;
    const auto u = (b - a) / length;
    const QPointF normal(-u.y(), u.x());
    const bool outside = !inside && bothEnds && length < 24;
    const double direction = outside ? -1 : 1;
    p.save();
    auto pen = p.pen();
    pen.setCapStyle(Qt::FlatCap);
    p.setPen(pen);
    p.drawLine(a - (outside ? u * 17 : QPointF()), b + (outside ? u * 17 : QPointF()));
    p.setBrush(pen.color());
    p.setPen(Qt::NoPen);
    const double head = inside && bothEnds ? std::min(headLength, length / 3) : headLength;
    const double halfWidth = head * .18;
    if (bothEnds)
        p.drawPolygon(
            QPolygonF{a, a + direction * u * head + normal * halfWidth, a + direction * u * head - normal * halfWidth});
    p.drawPolygon(
        QPolygonF{b, b - direction * u * head + normal * halfWidth, b - direction * u * head - normal * halfWidth});
    p.restore();
}
void drawCenterLine(QPainter& p, QPointF a, QPointF b, double scale)
{
    // Long dash / dot, with equal gaps and full dashes at the ends (GOST 2.303).
    const QLineF line(a, b);
    const auto length = line.length();
    if (length < 1)
        return;
    const auto direction = (b - a) / length;
    const double target = std::clamp(10 * scale, 24., 68.), gap = 5., dot = 1.2;
    const int count = std::max(1, qRound((length + 2 * gap + dot) / (target + 2 * gap + dot)));
    const auto dash = (length - (count - 1) * (2 * gap + dot)) / count;
    p.save();
    p.setPen(QPen(muted(), .85, Qt::SolidLine, Qt::FlatCap));
    double at = 0;
    for (int i = 0; i < count; ++i)
    {
        p.drawLine(a + at * direction, a + (at + dash) * direction);
        at += dash;
        if (i + 1 < count)
        {
            at += gap;
            p.drawLine(a + at * direction, a + (at + dot) * direction);
            at += dot + gap;
        }
    }
    p.restore();
}
void drawWorkOrigin(QPainter& p, QPointF center)
{
    p.save();
    p.setBrush(paper());
    p.setPen(QPen(ink(), 1));
    p.drawEllipse(center, 8, 8);
    p.drawEllipse(center, 5.5, 5.5);
    QPainterPath quadrant;
    quadrant.moveTo(center);
    quadrant.lineTo(center + QPointF(5.5, 0));
    quadrant.arcTo(QRectF(center - QPointF(5.5, 5.5), QSizeF(11, 11)), 0, -90);
    quadrant.closeSubpath();
    p.fillPath(quadrant, ink());
    p.drawLine(center - QPointF(WorkOriginArm, 0), center + QPointF(WorkOriginArm, 0));
    p.drawLine(center - QPointF(0, WorkOriginArm), center + QPointF(0, WorkOriginArm));
    p.restore();
}
QRectF drawingViewport(const QPainter& painter)
{
    // The window is already in logical pixels. Undo only the drawing's world transform.
    return painter.worldTransform().inverted().mapRect(QRectF(painter.window()));
}
double sectionHatchPitch(QSizeF projectedSection)
{
    // Perpendicular spacing in the drawing (GOST 2.306, clauses 5–6), using Qt's reference 96 dpi.
    constexpr double pixelsPerMm = 96. / 25.4;
    return std::clamp(std::sqrt(projectedSection.width() * projectedSection.height()) / 36.,
                      1.5 * pixelsPerMm, 4. * pixelsPerMm);
}
void drawHatching(QPainter& p, const QPainterPath& path, QPointF origin, double pitch, const QColor& color, double width)
{
    const auto bounds = path.boundingRect().intersected(drawingViewport(p));
    if (bounds.isEmpty() || !(pitch > 0))
        return;
    const double step = pitch * std::numbers::sqrt2; // Intercepts of the parallel lines x + y = constant.
    const double anchor = origin.x() + origin.y();
    const int first = int(std::floor((bounds.left() + bounds.top() - anchor) / step));
    const int last = int(std::ceil((bounds.right() + bounds.bottom() - anchor) / step));
    p.save();
    p.setClipPath(path, Qt::IntersectClip);
    const QColor graphite = dark() ? QColor("#747474") : QColor("#999999");
    p.setPen(QPen(color.isValid() ? color : graphite, width));
    for (int i = first; i <= last; ++i)
    {
        const double sum = anchor + i * step;
        const auto pixelAligned = [](double value) { return std::round(value * 64) / 64; };
        p.drawLine(QPointF(pixelAligned(bounds.left()), pixelAligned(sum - bounds.left())),
                   QPointF(pixelAligned(bounds.right()), pixelAligned(sum - bounds.right())));
    }
    p.restore();
}
namespace
{
constexpr double AxisArm = 44;
}
QPointF partAxesOrigin(QSize viewport, double zDirection)
{
    return {zDirection > 0 ? 25. : 75., viewport.height() - 22.};
}
QRectF dimensionSheetArea(QSize viewport, double sheetScale, const QFontMetrics& fm, double zDirection,
                          int toolbarHeight, bool aboveAxes)
{
    QRectF sheet(QPointF(), QSizeF(viewport) / sheetScale);
    // Keep annotations between the menu's header and footer, below the view controls.
    const double half = std::max(0., (viewport.height() - 1) / 2.);
    sheet.setTop(std::min(half, std::max(SidebarBandHeight, toolbarHeight) + DimensionTextGap) / sheetScale);
    sheet.setBottom(sheet.bottom() - std::min(half, SidebarBandHeight + DimensionTextGap) / sheetScale);
    const auto base = partAxesOrigin(viewport, zDirection);
    const double right = base.x() + (zDirection > 0 ? AxisArm + 6 + fm.horizontalAdvance("Z")
                                                    : fm.horizontalAdvance("X") / 2.);
    const double side = (right + DimensionTextGap + 2) / sheetScale;
    // On a very narrow canvas place the overall length above the axes instead of squeezing the part sideways.
    if (aboveAxes || side > sheet.width() / 5)
        sheet.setBottom(std::clamp((base.y() - AxisArm - 7 - fm.ascent() - DimensionTextGap) / sheetScale,
                                   sheet.top(), sheet.bottom()));
    else
        sheet.adjust(side, 0, -side, 0);
    return sheet;
}
void drawAxisArrow(QPainter& p, QPointF from, QPointF end, QColor color)
{
    const auto length = QLineF(from, end).length();
    if (length < 1)
        return;
    const auto u = (end - from) / length;
    const QPointF n(-u.y(), u.x());
    const auto base = end - u * std::min(length, 7.);
    p.setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(from, base);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    const auto halfWidth = n * (2.7 * std::min(1., length / 7.));
    p.drawPolygon(QPolygonF{end, base + halfWidth, base - halfWidth});
}

QRectF drawCoordinateAxes(QPainter& p, QSize viewport, double zDirection)
{
    const auto base = partAxesOrigin(viewport, zDirection);
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    auto label = p.font();
    label.setWeight(QFont::DemiBold);
    p.setFont(label);
    const QFontMetricsF fm(p.font(), p.device());
    const double xHalf = fm.horizontalAdvance("X") / 2, zWidth = fm.horizontalAdvance("Z");
    const double arm = AxisArm;
    const QPointF xLabel(-xHalf, -arm - 7);
    const QPointF zLabel(zDirection > 0 ? arm + 6 : -arm - 6 - zWidth, 4);
    const QRectF bounds = fm.boundingRect("X").translated(xLabel)
                              .united(fm.boundingRect("Z").translated(zLabel))
                              .united(QRectF(QPointF(0, -arm), QPointF(zDirection * arm, 0)).normalized())
                              .adjusted(-1, -1, 1, 1);
    drawAxisArrow(p, base, base + QPointF(arm * zDirection, 0), contourColor());
    drawAxisArrow(p, base, base - QPointF(0, arm), rapidColor());
    p.setPen(contourColor());
    p.drawText(base + zLabel, "Z");
    p.setPen(rapidColor());
    p.drawText(base + xLabel, "X");
    p.restore();
    return bounds.translated(base);
}
} // namespace pf::ui
