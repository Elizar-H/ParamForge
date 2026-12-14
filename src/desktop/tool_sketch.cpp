#include "tool_sketch.h"
#include "controls.h"
#include "drawing.h"
#include "theme.h"
#include "tool_illustration.h"
#include <QAbstractSpinBox>
#include <QApplication>
#include <QFontMetricsF>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>

namespace pf::ui
{
namespace
{
// Keep the working end legible for the full input range; the drawing is a schematic.
double span(double value, double typical, double small, double large)
{
    const auto v = std::max(0., value);
    return small + (large - small) * v / (v + typical);
}
} // namespace
ToolSketch::ToolSketch(QWidget* parent, Qt::Orientation orientation) : QWidget(parent), vertical(orientation == Qt::Vertical)
{
    setObjectName("profileToolSketch");
    setMouseTracking(true);
    setToolTip(tr("Схема инструмента. Штриховка показывает материал детали. Размеры указаны в мм."));
    setSizePolicy(QSizePolicy::Expanding, vertical ? QSizePolicy::Expanding : QSizePolicy::Fixed);
    if (!vertical)
    {
        setFixedHeight(172);
        addPanelDivider(this, Qt::TopEdge, true);
    }
    connect(qApp, &QApplication::focusChanged, this,
            [this](QWidget*, QWidget* current)
            {
                while (current && !measures.contains(current))
                    current = current->parentWidget();
                const auto next = measures.value(current, None);
                if (active != next)
                {
                    active = next;
                    update();
                }
            });
}

void ToolSketch::setTool(const ProfileTool& value)
{
    if (value.id != tool.id)
        hover(None);
    tool = value;
    mounting.reset();
    setAccessibleName(tool.drill             ? tr("Эскиз сверла")
                      : tool.internal          ? tr("Эскиз расточной оправки")
                      : tool.grooveWidth > 0 ? tr("Эскиз канавочного резца")
                                             : tr("Эскиз наружного резца"));
    update();
}

void ToolSketch::setMountedBar(const BoringTool& bar, double overhang, double grip)
{
    ProfileTool holder;
    holder.id = bar.id;
    holder.internal = true;
    holder.minBore = bar.minBore;
    setTool(holder);
    mounting = Mount{bar, overhang, grip};
}

void ToolSketch::watchField(QWidget* field, Measure measure)
{
    // One visible dimension must refer to exactly one editor.
    Q_ASSERT(!measures.key(measure));
    measures.insert(field, measure);
    connect(field, &QObject::destroyed, this, [this, field] { measures.remove(field); });
}

ToolSketch::Measure ToolSketch::measureAt(QPointF point) const
{
    auto nearest = None;
    double distance = 5.;
    for (auto it = positions.cbegin(); it != positions.cend(); ++it)
    {
        const auto* field = measures.key(it.key());
        if (!field || !field->isEnabled() || !field->isVisible())
            continue;
        if (it->label.adjusted(-4, -4, 4, 4).contains(point))
            return it.key();
        const auto edge = it->line.p2() - it->line.p1();
        const auto length2 = QPointF::dotProduct(edge, edge);
        const double t = QPointF::dotProduct(point - it->line.p1(), edge) / std::max(1., length2);
        const auto d = QLineF(point, it->line.pointAt(std::clamp(t, 0., 1.))).length();
        if (d < distance || (d == distance && it.key() < nearest))
        {
            distance = d;
            nearest = it.key();
        }
    }
    return nearest;
}

void ToolSketch::hover(Measure next)
{
    if (next == hovered)
        return;
    hovered = next;
    switch (hovered)
    {
    case Nose:
        setToolTip(tr("Радиус вершины пластины"));
        break;
    case Opening:
        setToolTip(tr("Минимальный диаметр отверстия"));
        break;
    case Reach:
        setToolTip(tool.drill ? tr("Рабочая длина сверла") :
                   tool.internal ? tr("Осевая глубина расточки") : tr("Радиальная глубина канавки"));
        break;
    case Width:
        setToolTip(tr("Ширина режущей кромки"));
        break;
    case Length:
        setToolTip(tr("Полная длина оправки"));
        break;
    case Overhang:
        setToolTip(tr("Вылет оправки"));
        break;
    case Grip:
        setToolTip(tr("Длина зажима"));
        break;
    case Diameter:
        setToolTip(tool.drill ? tr("Диаметр сверла") : tr("Диаметр оправки"));
        break;
    case PointAngle:
        setToolTip(tr("Полный угол при вершине сверла"));
        break;
    case Offset:
        setToolTip(tr("Расстояние от оси оправки до вершины"));
        break;
    case None:
        setToolTip(tr("Схема инструмента. Штриховка показывает материал детали. Размеры указаны в мм."));
        break;
    }
    setCursor(hovered == None ? Qt::ArrowCursor : Qt::PointingHandCursor);
    update();
}

void ToolSketch::mouseMoveEvent(QMouseEvent* event)
{
    hover(measureAt(event->position()));
}

void ToolSketch::leaveEvent(QEvent* event)
{
    hover(None);
    QWidget::leaveEvent(event);
}

void ToolSketch::mousePressEvent(QMouseEvent* event)
{
    auto* field = measures.key(measureAt(event->position()));
    if (event->button() != Qt::LeftButton || !field)
        return QWidget::mousePressEvent(event);
    field->setFocus(Qt::MouseFocusReason);
    if (auto* editor = qobject_cast<QAbstractSpinBox*>(field))
        editor->selectAll();
    else if (auto* edit = qobject_cast<QLineEdit*>(field->focusProxy()))
        edit->selectAll();
    event->accept();
}

void ToolSketch::paintEvent(QPaintEvent*)
{
    positions.clear();
    QPainter p(this);
    p.fillRect(rect(), paper());
    if (tool.id.isEmpty())
        return;
    constexpr double w = 292, h = 146;
    const bool groove = vertical && tool.grooveWidth > 0;
    const bool turn = vertical && !groove;
    const double frameWidth = groove ? 236 : turn ? h + 20 : w;
    const double frameHeight = groove ? 358 : turn ? w : h;
    const int inset = vertical ? 18 : 8;
    const double scale = std::min((width() - inset) / frameWidth, (height() - inset) / frameHeight);
    if (scale <= 0)
        return;
    p.setRenderHint(QPainter::Antialiasing);
    p.translate((width() - frameWidth * scale) / 2, (height() - frameHeight * scale) / 2);
    p.scale(scale, scale);
    if (vertical)
    {
        auto labelFont = font();
        labelFont.setPixelSize(std::clamp(qRound(fontMetrics().height() / scale), 7, 12));
        p.setFont(labelFont);
    }
    const auto canvas = p.transform();
    // Rotate the long axis of the tool. Numeric labels and leader lines
    // are laid out independently so they remain readable and clickable.
    if (turn)
    {
        p.translate(10, w);
        p.rotate(-90);
    }
    else if (groove)
        p.translate(-28, 192);
    const auto diagram = p.transform();

    const auto measurePen = [&](Measure field)
    { return QPen((hovered != None ? hovered : active) == field ? accentColor() : ink(), .95); };
    const auto dimension =
        [&](Measure field, QPointF a, QPointF b, Qt::Orientation orientation, double ordinate, const QString& text)
    {
        p.setPen(measurePen(field));
        const auto project = [&](QPointF source)
        {
            const auto tip =
                orientation == Qt::Vertical ? QPointF(ordinate, source.y()) : QPointF(source.x(), ordinate);
            const QLineF extension(source, tip);
            if (extension.length() > 2)
                p.drawLine(extension.pointAt(1. / extension.length()),
                           extension.pointAt(1. + 2.5 / extension.length()));
            return tip;
        };
        a = project(a);
        b = project(b);
        drawDimensionArrow(p, a, b, true, 7, true);
        p.save();
        p.translate((a + b) / 2);
        if (orientation == Qt::Vertical)
            p.rotate(turn ? 90 : -90);
        const QFontMetricsF metrics(p.font());
        const auto width = metrics.horizontalAdvance(text) + 2;
        // For a short vertical arrow, place long values on its clear outer side.
        const auto length = QLineF(a, b).length();
        const bool crowded = width + 5 > length;
        const bool outside = orientation == Qt::Vertical &&
                             (turn ? ordinate < w / 2 : crowded && ordinate > w / 2);
        const bool extend = crowded && orientation == Qt::Horizontal && !mounting &&
                            b.x() + width + 7 < (groove ? 264 : w);
        const auto x = extend ? length / 2 + 5 : -width / 2;
        const QRectF label(x, outside ? 4 : -metrics.height() - 3, width, metrics.height());
        if (extend)
            p.drawLine(QPointF(length / 2, 0), QPointF(label.right(), 0));
        if (crowded && !extend)
            p.fillRect(label.adjusted(-1, 0, 1, 0), paper());
        p.drawText(label, Qt::AlignCenter, text);
        positions[field] = {p.transform().mapRect(label), diagram.map(QLineF(a, b))};
        p.restore();
    };

    QPainterPath arc;
    QPointF leader;
    if (mounting)
    {
        // Only a bar with known mounting has an overall length, a physical shank and a grip.
        const auto& [bar, overhang, grip] = *mounting;
        const double total = std::max({.1, bar.length, overhang + grip});
        const double free = std::clamp(183 * overhang / total, 65., 121.);
        const double held = std::clamp(183 * grip / total, 60., 183. - free);
        const double bore = std::max(.1, bar.minBore);
        const double height = std::clamp(60 * bar.diameter / bore, 24., 60.);
        const double offset = std::clamp(60 * bar.offset / bore, height / 2, 60 - height / 2);
        const QRectF opening(51, 44, free + 2, 60);
        const QRectF shaft(61, opening.top() + offset - height / 2, 183, height);
        const QRectF pads(shaft.left() + free, shaft.top() - 11, held, height + 22);
        drawBoringBar(p, opening, shaft, 2., pads);
        const QPointF tip(shaft.left(), opening.top());
        dimension(Opening, opening.topLeft(), opening.bottomLeft(), Qt::Vertical, 23, "Ø" + localized(bar.minBore));
        dimension(Overhang, tip, pads.topLeft(), Qt::Horizontal, 21, localized(overhang));
        dimension(Grip, pads.topLeft(), pads.topRight(), Qt::Horizontal, 21, localized(grip));
        dimension(Length, shaft.bottomLeft(), shaft.bottomRight(), Qt::Horizontal, 134, localized(bar.length));
        dimension(Diameter, shaft.topRight(), shaft.bottomRight(), Qt::Vertical, 268, "Ø" + localized(bar.diameter));
        if (bar.id == "custom")
            dimension(Offset, tip, {shaft.left() - 8, shaft.center().y()}, Qt::Vertical, 48, localized(bar.offset));
        return;
    }
    if (tool.drill)
    {
        const auto radius = span(tool.drill->diameter, 32., 15., 33.);
        const auto length = span(tool.reach, 100., 110., 190.);
        const QRectF body(232 - length, 78 - radius, length, 2 * radius);
        const QPointF tip(body.left(), body.center().y());
        drawAxialDrill(p, body, tool.drill->angle);
        dimension(Reach, tip, body.topRight(), Qt::Horizontal, 20, "L " + localized(tool.reach));
        dimension(Diameter, body.topRight(), body.bottomRight(), Qt::Vertical, 259, "Ø" + localized(tool.drill->diameter));
        p.setPen(measurePen(PointAngle));
        const auto label = localized(tool.drill->angle) + "°";
        const double width = p.fontMetrics().horizontalAdvance(label) + 8;
        if (turn)
        {
            p.setTransform(canvas);
            const QPointF point(tip.y() + 10, w - tip.x());
            const QPointF elbow(point.x() - 25, point.y() + 26);
            const QRectF text(elbow.x() - width, elbow.y() - 19, width, 18);
            p.drawPolyline(QPolygonF{point, elbow, QPointF(text.left(), elbow.y())});
            p.drawText(text, Qt::AlignCenter, label);
            positions[PointAngle] = {canvas.mapRect(text), canvas.map(QLineF(point, elbow))};
            return;
        }
        const auto end = QPointF(std::max(width + 2, tip.x() - 15), 134);
        const QRectF text(end.x() - width, end.y() - 21, width, 20);
        p.drawPolyline(QPolygonF{tip, end, QPointF(text.left(), end.y())});
        p.drawText(text, Qt::AlignCenter, label);
        positions[PointAngle] = {diagram.mapRect(text), diagram.map(QLineF(tip, end))};
        return;
    }
    if (tool.internal)
    {
        const double opening = span(tool.minBore, 16., 40., 84.);
        const QRectF bore(45, 84 - opening / 2, 167, opening);
        const QPointF tip(bore.right() - span(tool.reach, 60., 61., 125.), bore.top());
        const QRectF shaft(tip.x(), tip.y() + 6, 277 - tip.x(), std::min(37., opening - 11));
        arc = drawBoringBar(p, bore, shaft, span(tool.noseRadius, 1., .6, 9.));
        leader = tip + QPointF(-17, 26);
        dimension(Opening, bore.topLeft(), bore.bottomLeft(), Qt::Vertical, 24, "Ø" + localized(tool.minBore));
        dimension(Reach, tip, bore.topRight(), Qt::Horizontal, 20, "L " + localized(tool.reach));
    }
    else if (tool.grooveWidth > 0)
    {
        const auto width = span(tool.grooveWidth, 4., 30., 70.);
        const auto depth = span(tool.reach, 12., 37., 66.);
        const QRectF blade(146 - width / 2, 96 - depth, width, depth);
        const auto corner = std::clamp(width * tool.noseRadius / tool.grooveWidth, .7, std::min(width / 2, 11.));
        arc = drawGroovingHolder(p, blade, corner, groove ? 178. : 0.);
        dimension(Width, blade.bottomLeft(), blade.bottomRight(), Qt::Horizontal, 134,
                  "b " + localized(tool.grooveWidth));
        dimension(Reach, {GrooveWall, blade.top()}, blade.bottomRight(), Qt::Vertical, 247,
                  "h " + localized(tool.reach));
        leader = groove ? QPointF(90, blade.top() - 8) : QPointF(64, 69);
    }
    else
    {
        arc = drawTurningHolder(p, span(tool.noseRadius, 1., 1., 15.));
        leader = {54, 72};
    }

    p.setPen(measurePen(Nose));
    if ((hovered != None ? hovered : active) == Nose)
        p.drawPath(arc);
    const auto text = "R" + localized(tool.noseRadius);
    const auto textWidth = p.fontMetrics().horizontalAdvance(text);
    if (turn)
    {
        const auto tip = arc.pointAtPercent(.5);
        const QPointF point(tip.y() + 10, w - tip.x());
        p.setTransform(canvas);
        const QPointF elbow = point + (tool.internal ? QPointF(8, 41) : QPointF(-32, 27));
        const double left = tool.internal ? elbow.x() : elbow.x() - textWidth - 5;
        const QRectF label(left, elbow.y() - p.fontMetrics().height() - 2, textWidth + 5, p.fontMetrics().height());
        p.drawText(label, Qt::AlignCenter, text);
        p.drawLine(QPointF(left, elbow.y()), QPointF(label.right(), elbow.y()));
        drawDimensionArrow(p, elbow, point, false, 7.);
        positions[Nose] = {canvas.mapRect(label), canvas.map(QLineF(elbow, point))};
        return;
    }
    const double left = std::max(groove ? 34. : tool.internal ? 31. : 3., leader.x() - textWidth - 6);
    leader.setX(std::max(leader.x(), left + textWidth + 3));
    const auto target = arc.pointAtPercent(.5);
    const QRectF label(left, leader.y() - p.fontMetrics().height() - 2, textWidth + 1, p.fontMetrics().height());
    p.drawText(label, Qt::AlignLeft | Qt::AlignVCenter, text);
    p.drawLine(QPointF(left, leader.y()), leader);
    if (tool.grooveWidth > 0)
    {
        p.save();
        p.setPen(QPen(paper(), 3, Qt::SolidLine, Qt::FlatCap));
        p.drawLine(leader, target);
        p.restore();
    }
    drawDimensionArrow(p, leader, target, false, 7.);
    positions[Nose] = {diagram.mapRect(label), diagram.map(QLineF(leader, target))};
}
} // namespace pf::ui
