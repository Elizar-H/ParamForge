#include "inspection_view.h"
#include "part_3d.h"
#include "core/engine.h"
#include "core/turning_profile.h"
#include "drawing.h"
#include "theme.h"
#include <QMetaMethod>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QWheelEvent>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace pf::ui
{
TrajectoryCanvas::TrajectoryCanvas(QWidget* parent) : QWidget(parent)
{
    setObjectName("trajectoryCanvas");
    setMinimumSize(280, 180);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::OpenHandCursor);
}
Part3D* TrajectoryCanvas::createModel()
{
    if (model)
        return model;
    model = new Part3D(this);
    model->setObjectName("trajectory3D");
    model->setGeometry(rect());
    model->setFocusPolicy(Qt::StrongFocus);
    model->hide();
    connect(model, &Part3D::drawMachiningOverlay, this, &TrajectoryCanvas::drawMoves, Qt::DirectConnection);
    connect(model, &Part3D::viewClicked, this, &TrajectoryCanvas::selectAt);
    return model;
}

void TrajectoryCanvas::resetModel()
{
    model->resetView();
}

void TrajectoryCanvas::syncModel()
{
    if (!model || !solid || !program)
        return;
    QRectF travel;
    for (const auto& m : program->verification.moves)
        travel |= QRectF(m.z - .5, m.x / 2 - .5, 1, 1);
    model->setMachiningSetup(parameters, program->setup.flipped, travel);
    model->setHighlightedSurfaces(highlighted);
    model->show();
}

void TrajectoryCanvas::showModel(bool enabled)
{
    if (solid == enabled)
        return;
    solid = enabled;
    segments.clear();
    if (solid)
    {
        createModel();
        syncModel();
    }
    else if (model)
        model->hide();
    refresh();
}

void TrajectoryCanvas::refresh()
{
    if (focusPath)
    {
        const auto target = activeFrame ? tr("Приблизить ход N%1").arg(activeFrame) :
                            selected.isEmpty() ? tr("Приблизить рабочие ходы") : tr("Приблизить выбранные ходы");
        focusPath->setToolTip(target);
        focusPath->setAccessibleName(target);
        focusPath->setEnabled(!zoomArea().isEmpty());
    }
    if (solid && model)
        model->update();
    update();
}

QRectF TrajectoryCanvas::zoomArea() const
{
    // Match the visible selection. An active block takes priority over its
    // transition. For a group, long positioning moves must not set the scale.
    if (!program || (!all && !activeFrame && selected.isEmpty()))
        return {};
    QRectF cuts, positioning;
    const auto& moves = program->verification.moves;
    for (qsizetype i = 0; i < moves.size(); ++i)
    {
        const auto& b = moves[i];
        if ((activeFrame ? b.line != activeFrame : !selected.isEmpty() && !selected.contains(b.line)) || !visibleMove(b))
            continue;
        const auto& a = i && moves[i - 1].tool == b.tool ? moves[i - 1] : b;
        const auto area = QRectF(QPointF(a.z, a.x / 2), QPointF(b.z, b.x / 2)).normalized().adjusted(-1, -1, 1, 1);
        if (activeFrame)
            return area;
        (b.mode == "G0" ? positioning : cuts) |= area;
    }
    return cuts.isEmpty() ? positioning : cuts;
}

FitButton* TrajectoryCanvas::fitButton(QWidget* parent, const QString& name, bool selectionOnly)
{
    auto* button = new FitButton(parent);
    button->setObjectName(name);
    button->selectionOnly = selectionOnly;
    if (selectionOnly)
    {
        focusPath = button;
        refresh();
    }
    else
    {
        button->setAccessibleName(tr("Вписать деталь и траекторию"));
        button->setToolTip(tr("Вписать деталь и траекторию · двойной щелчок колёсиком\n"
                              "Сдвиг — зажатое колёсико, вращение в 3D — левая кнопка"));
    }
    connect(button, &QToolButton::clicked, this, selectionOnly ? &TrajectoryCanvas::fitSelection : &TrajectoryCanvas::resetView);
    return button;
}

void TrajectoryCanvas::fitSelection()
{
    const auto area = zoomArea();
    if (area.isEmpty())
        return;
    if (solid)
    {
        model->zoomToSetupArea(area);
        return;
    }
    auto& fit = viewport();
    fit.scale = std::min({100., .82 * width() / area.width(), .78 * height() / area.height()});
    fit.origin = QRectF(rect()).center() - QPointF(area.center().x(), -area.center().y()) * fit.scale;
    manualViewport = true;
    update();
}

void TrajectoryCanvas::setProgram(const Parameters& p, const Program& value)
{
    if (hasProfile(p) != hasProfile(parameters) ||
        (hasProfile(p) && profileOf(p).firstEndLeft != profileOf(parameters).firstEndLeft))
        resetView();
    else if (!manualViewport)
        view.reset();
    parameters = p;
    program = value;
    highlighted.clear();
    syncModel();
    blockStages.clear();
    const auto stages = pathStages(p, value.transitions);
    for (qsizetype i = 0; i < stages.size(); ++i)
        for (int line : value.transitions[i].blocks)
            blockStages.insert(line, stages[i]);
    refresh();
}
void TrajectoryCanvas::selectBlocks(const QSet<int>& value, int frame, bool singlePass)
{
    selected = value;
    activeFrame = frame;
    showDirections = singlePass;
    highlighted.clear();
    if (program && !value.isEmpty())
        for (const auto& t : program->transitions)
            if (std::any_of(t.blocks.cbegin(), t.blocks.cend(), [&](int line) { return value.contains(line); }))
            {
                const auto id = !t.surface.isEmpty() ? t.surface :
                    t.kind == "face" ? (program->setup.flipped ? "back" : "front") : t.sleeveSurface();
                if (!highlighted.contains(id))
                    highlighted.append(id);
                if (t.finishesShoulder)
                    highlighted.append(id + "/shoulder");
            }
    if (model && solid)
        model->setHighlightedSurfaces(highlighted);
    refresh();
}
void TrajectoryCanvas::showRapids(bool value)
{
    rapids = value;
    refresh();
}
void TrajectoryCanvas::showAll(bool value)
{
    all = value;
    refresh();
}
void TrajectoryCanvas::showStage(PathStage stage, bool visible)
{
    if (visible)
        hiddenStages.remove(stage);
    else
        hiddenStages.insert(stage);
    refresh();
}
bool TrajectoryCanvas::visibleMove(const ParsedMove& move) const
{
    if (!rapids && move.mode == "G0")
        return false;
    const auto stage = blockStages.constFind(move.line);
    return stage == blockStages.cend() || !hiddenStages.contains(*stage);
}
int TrajectoryCanvas::adjacentBlock(bool forward) const
{
    if (!program || selected.isEmpty())
        return 0;
    const auto& moves = program->verification.moves;
    bool pastCurrent = !activeFrame;
    for (qsizetype step = 0; step < moves.size(); ++step)
    {
        const auto i = forward ? step : moves.size() - 1 - step;
        const auto& move = moves[i];
        if (pastCurrent && selected.contains(move.line) && visibleMove(move) &&
            i > 0 && moves[i - 1].tool == move.tool)
            return move.line;
        pastCurrent |= move.line == activeFrame;
    }
    return 0;
}
void TrajectoryCanvas::clear()
{
    if (model)
        model->hide();
    program.reset();
    selected.clear();
    activeFrame = 0;
    blockStages.clear();
    segments.clear();
    selectableEdges.clear();
    refresh();
}
SetupMapping TrajectoryCanvas::fittedViewport() const
{
    return fitSetup(rect().adjusted(10, 5, -10, -5), parameters, program->setup, SetupView::FullPath, true);
}
SetupMapping& TrajectoryCanvas::viewport()
{
    if (!view)
        view = fittedViewport();
    return *view;
}
QPointF TrajectoryCanvas::projectPoint(double z, double radius) const
{
    if (!program)
        return {};
    if (solid)
        return model->setupProjection().map(QPointF(z, radius));
    return view ? view->map(z, radius) : fittedViewport().map(z, radius);
}
void TrajectoryCanvas::resetView()
{
    if (solid && model)
        model->fitView();
    manualViewport = false;
    view.reset();
    refresh();
}
void TrajectoryCanvas::resizeEvent(QResizeEvent* e)
{
    const QPointF offset((e->size().width() - e->oldSize().width()) / 2.,
                         (e->size().height() - e->oldSize().height()) / 2.);
    if (manualViewport && view)
        view->origin += offset;
    else
        view.reset();
    if (model)
        model->setGeometry(rect());
    QWidget::resizeEvent(e);
}
namespace
{
void drawScale(QPainter& p, QSize size, const SetupMapping& view)
{
    if (size.width() < 370 || size.height() < 220 || !(view.scale > 0.))
        return;
    // Keep a round number of physical millimetres as the view zooms.
    const double limit = 124. / view.scale;
    const double decade = std::pow(10., std::floor(std::log10(limit)));
    const double mm = decade * (limit >= 5 * decade ? 5 : limit >= 2 * decade ? 2 : 1);
    const double pixels = mm * view.scale;
    const int ticks = mm == 2 * decade ? 4 : 5;
    const double left = view.zDirection > 0 ? size.width() - 18 - pixels : 18;
    const double y = size.height() - 17.;
    p.save();
    p.setPen(QPen(muted(), 1.));
    p.drawLine(QPointF(left, y), QPointF(left + pixels, y));
    for (int i = 0; i <= ticks; ++i)
    {
        const double x = left + pixels * i / ticks;
        p.drawLine(QPointF(x, y), QPointF(x, y - (i == 0 || i == ticks ? 7 : 3.5)));
    }
    const double w = std::max(pixels, 62.);
    p.drawText(QRectF(left - (w - pixels) / 2., y - 28, w, 20), Qt::AlignCenter, localized(mm) + " мм");
    p.restore();
}

// The NC coordinate is the virtual tool tip. Use a constant-size symbol in
// the rotating XZ plane, not an invented holder envelope for interference checks.
void drawToolSymbol(QPainter& painter, const QTransform& plane, QPointF end, const QString& kind, QColor color)
{
    const auto along = plane.map(QPointF(1, 0)) - plane.map(QPointF());
    const auto radial = plane.map(QPointF(0, 1)) - plane.map(QPointF());
    const auto scale = std::max(std::hypot(along.x(), along.y()), std::hypot(radial.x(), radial.y()));
    painter.save();
    if (!kind.isEmpty() && scale > 1e-6 && std::abs(plane.determinant()) > .085 * scale * scale)
    {
        const auto z = along / scale, x = radial / scale * (kind == "inner" ? -1. : 1.);
        const QTransform symbol(z.x(), z.y(), x.x(), x.y(), end.x(), end.y());
        const auto edge = QColor("#252a31");
        const QColor steel("#a9b5c1");
        painter.setPen(QPen(edge, 1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        auto shape = [&](QColor fill, const QPolygonF& path)
        {
            painter.setBrush(fill);
            painter.drawPolygon(symbol.map(path));
        };
        if (kind == "drill")
        {
            shape(steel, {{0, 0}, {4, 6}, {45, 6}, {45, -6}, {4, -6}});
            for (int i = 0; i < 3; ++i)
                painter.drawLine(symbol.map(QPointF(6 + 10 * i, 5)), symbol.map(QPointF(12 + 10 * i, -5)));
        }
        else if (kind == "groove")
        {
            shape(steel, {{0, 6}, {0, 25}, {32, 25}, {32, 14}, {7, 14}, {6, 6}});
            shape(color, {{0, 0}, {0, 9}, {6, 9}, {6, 0}});
        }
        else
        {
            shape(steel, {{3, 5}, {5, 15}, {44, 15}, {44, 6}, {13, 6}, {10, 4}});
            shape(color, {{0, 0}, {1, 10}, {12, 12}, {10, 2}});
            painter.setBrush(edge);
            painter.drawEllipse(symbol.map(QPointF(6, 6)), 1.7, 1.7);
        }
    }
    painter.setPen(QPen(QColor("#202329"), 1.2));
    painter.setBrush(color);
    painter.drawEllipse(end, 3.6, 3.6);
    painter.restore();
}

// Clip before placing a direction arrow, so its tip remains on the visible part of a long move.
bool visibleSegment(QPointF& a, QPointF& b, const QRectF& bounds)
{
    const auto delta = b - a;
    double begin = 0, end = 1;
    const auto clip = [&](double p, double q)
    {
        if (p == 0)
            return q >= 0;
        const auto t = q / p;
        if (p < 0)
            begin = std::max(begin, t);
        else
            end = std::min(end, t);
        return begin <= end;
    };
    if (!clip(-delta.x(), a.x() - bounds.left()) || !clip(delta.x(), bounds.right() - a.x()) ||
        !clip(-delta.y(), a.y() - bounds.top()) || !clip(delta.y(), bounds.bottom() - a.y()))
        return false;
    b = a + end * delta;
    a += begin * delta;
    return true;
}
} // namespace
void TrajectoryCanvas::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), paper());
    p.setRenderHint(QPainter::Antialiasing);
    if (!program || solid)
        return;
    auto mapping = drawSetup(p, rect().adjusted(10, 5, -10, -5), parameters, program->setup, {},
                             SetupView::FullPath, viewport(), highlighted);
    selectableEdges = std::move(mapping.selectableEdges);
    QTransform projection;
    projection.translate(mapping.origin.x(), mapping.origin.y());
    projection.scale(mapping.scale * mapping.zDirection, -mapping.scale);
    drawMoves(p, projection);
    drawCoordinateAxes(p, size(), mapping.zDirection);
    drawScale(p, size(), mapping);
}

void TrajectoryCanvas::drawMoves(QPainter& p, const QTransform& projection)
{
    segments.clear();
    if (!program)
        return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(Qt::NoBrush);
    const auto& moves = program->verification.moves;
    if (solid)
    {
        p.save();
        p.translate(projection.map(QPointF()));
        p.scale(.78, .78);
        drawWorkOrigin(p, {});
        p.restore();
    }
    // At a tool change the preceding X is undefined. Show only the first
    // resolved position, never a connecting line from the previous tool.
    if (activeFrame)
        for (qsizetype i = 0; i < moves.size(); ++i)
        {
            const auto& m = moves[i];
            if (m.line == activeFrame && (!i || moves[i - 1].tool != m.tool) && visibleMove(m))
                drawToolSymbol(p, projection, projection.map(QPointF(m.z, m.x / 2)), {}, rapidColor());
        }
    struct Arrow
    {
        QPointF tip, direction;
        QColor color;
    };
    QVector<Arrow> arrows;
    const bool light = !dark();
    const auto canvas = paper();
    // Keep working strokes legible where a return shares their screen pixels.
    // The active NC block always stays on top, also for hit testing.
    for (int layer = 0; layer <= (activeFrame ? 4 : 3); ++layer)
        for (qsizetype i = 1; i < moves.size(); ++i)
        {
            const auto& a = moves[i - 1];
            const auto& b = moves[i];
            if (a.tool != b.tool)
                continue;
            const bool focused = b.line == activeFrame;
            const bool chosen = selected.contains(b.line) || focused;
            const bool rapid = b.mode == "G0";
            if (layer != (focused ? 4 : (chosen ? 2 : 0) + (rapid ? 0 : 1)))
                continue;
            if ((!all && !chosen) || !visibleMove(b))
                continue;
            const auto start = projection.map(QPointF(a.z, a.x / 2));
            const auto end = projection.map(QPointF(b.z, b.x / 2));
            const auto stage = blockStages.value(b.line, PathStage::Turning);
            QColor color = rapid ? rapidColor() : stageColor(stage);
            const bool background = !chosen && (!selected.isEmpty() || activeFrame);
            // White washes out thin strokes much faster than the dark background.
            const float fade = background ? (light ? .19f : .64f)
                               : rapid && !focused && !showDirections ? (light ? .08f : .27f) : 0.f;
            if (fade > 0)
                color = QColor::fromRgbF(std::lerp(color.redF(), canvas.redF(), fade),
                                         std::lerp(color.greenF(), canvas.greenF(), fade),
                                         std::lerp(color.blueF(), canvas.blueF(), fade));
            const double width = focused ? 2.3 : rapid ? (light ? 1.15 : .9)
                                 : stage == PathStage::Finish ? 1.8 : light ? 1.45 : 1.25;
            QPen pen(color, width, rapid ? Qt::DashLine : Qt::SolidLine);
            auto lineStart = start, lineEnd = end;
            if (rapid)
            {
                if (lineStart.x() > lineEnd.x() ||
                    (qFuzzyCompare(lineStart.x(), lineEnd.x()) && lineStart.y() > lineEnd.y()))
                    std::swap(lineStart, lineEnd);
                const auto distance = QLineF(lineStart, lineEnd).length();
                if (distance > .1)
                {
                    const auto unit = (lineEnd - lineStart) / distance;
                    pen.setDashOffset((lineStart.x() * unit.x() + lineStart.y() * unit.y()) / pen.widthF());
                }
            }
            if (solid && (light || focused || (chosen && !rapid)))
            {
                auto borderPen = pen;
                borderPen.setWidthF(width + (light && !chosen ? 1.2 : 1.8));
                if (light && rapid)
                {
                    const auto ratio = width / borderPen.widthF();
                    borderPen.setDashPattern({4 * ratio, 2 * ratio});
                    borderPen.setDashOffset(pen.dashOffset() * ratio);
                }
                else
                    borderPen.setStyle(Qt::SolidLine);
                borderPen.setColor(light ? QColor(255, 255, 255, chosen ? 215 : 145) :
                                           QColor(20, 25, 30, focused ? 165 : 92));
                p.setPen(borderPen);
                p.drawLine(lineStart, lineEnd);
            }
            p.setPen(pen);
            p.drawLine(lineStart, lineEnd);
            if (focused)
            {
                const auto& steps = program->transitions;
                const auto t = std::find_if(steps.cbegin(), steps.cend(), [this](const auto& step)
                                            { return step.blocks.contains(activeFrame); });
                drawToolSymbol(p, projection, end, t == steps.cend() ? QString{} : t->kind, color);
            }
            segments.append({start, end, b.line});
            if (activeFrame ? !focused : !showDirections || !chosen)
                continue;
            auto visibleStart = start, visibleEnd = end;
            if (!visibleSegment(visibleStart, visibleEnd, rect().adjusted(8, 8, -8, -8)))
                continue;
            const auto delta = visibleEnd - visibleStart;
            const auto distance = std::hypot(delta.x(), delta.y());
            if (distance > 40)
            {
                const auto tip = visibleStart + delta * .65;
                bool nearby = false;
                for (const auto& arrow : arrows)
                    nearby |= QLineF(arrow.tip, tip).length() < 24;
                if (!nearby)
                    arrows.append({tip, delta / distance, color});
            }
        }
    for (const auto& arrow : arrows)
    {
        const auto u = arrow.direction;
        const QPointF n(-u.y(), u.x());
        p.setPen(QPen(arrow.color, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPolyline(QPolygonF{arrow.tip - u * 8 + n * 3.2, arrow.tip, arrow.tip - u * 8 - n * 3.2});
    }
    p.restore();
}
void TrajectoryCanvas::mousePressEvent(QMouseEvent* e)
{
    if (!program || (e->button() != Qt::LeftButton && e->button() != Qt::MiddleButton))
        return;
    setFocus(Qt::MouseFocusReason);
    pressed = e->button();
    pressPoint = lastMouse = e->position();
    panning = false;
    grabMouse();
}
void TrajectoryCanvas::mouseReleaseEvent(QMouseEvent* e)
{
    if (pressed == Qt::NoButton)
        return;
    const bool select = pressed == Qt::LeftButton && !panning;
    pressed = Qt::NoButton;
    releaseMouse();
    setCursor(Qt::OpenHandCursor);
    if (!select)
        return;
    selectAt(e->position(), e->modifiers());
}
void TrajectoryCanvas::selectAt(QPointF position, Qt::KeyboardModifiers modifiers)
{
    const auto distanceTo = [position](QPointF a, QPointF b)
    {
        const auto d = b - a;
        const auto denominator = QPointF::dotProduct(d, d);
        const auto t = denominator > 0 ? std::clamp(QPointF::dotProduct(position - a, d) / denominator, 0., 1.) : 0.;
        return QLineF(position, a + d * t).length();
    };
    int line = 0;
    double best = 8;
    for (const auto& segment : segments)
    {
        // A rounded mouse position is up to half a pixel away on each axis. At a crossing
        // pick the stroke drawn on top, not a background rapid fractionally closer to the cursor.
        const auto offset = distanceTo(segment.a, segment.b);
        const auto distance = offset <= std::sqrt(.5) ? 0. :
                              offset + (!selected.isEmpty() && !selected.contains(segment.line) ? 1.5 : 0.);
        if (distance < 8 &&
            (!line || distance < best - 1e-6 || (std::abs(distance - best) <= 1e-6 && line != activeFrame)))
        {
            best = distance;
            line = segment.line;
        }
    }
    if (line)
    {
        Q_EMIT blockClicked(line, modifiers);
        return;
    }
    if (!solid && isSignalConnected(QMetaMethod::fromSignal(&TrajectoryCanvas::surfacePicked)))
    {
        QString surface;
        best = 5.;
        for (const auto& [id, edge] : std::as_const(selectableEdges))
        {
            const double distance = distanceTo(edge.p1(), edge.p2());
            if (distance < best)
            {
                best = distance;
                surface = id;
            }
        }
        if (!surface.isEmpty())
        {
            Q_EMIT surfacePicked(surface);
            return;
        }
    }
    Q_EMIT clearSelectionRequested();
}
void TrajectoryCanvas::mouseMoveEvent(QMouseEvent* e)
{
    if (pressed == Qt::NoButton || !program)
        return;
    if (!panning && (e->position() - pressPoint).manhattanLength() < 3)
        return;
    panning = true;
    viewport().origin += e->position() - lastMouse;
    manualViewport = true;
    lastMouse = e->position();
    setCursor(Qt::ClosedHandCursor);
    refresh();
}
void TrajectoryCanvas::mouseDoubleClickEvent(QMouseEvent*)
{
    resetView();
}
bool TrajectoryCanvas::event(QEvent* event)
{
    if ((event->type() == QEvent::UngrabMouse || event->type() == QEvent::WindowDeactivate ||
         event->type() == QEvent::Hide) &&
        pressed != Qt::NoButton)
    {
        pressed = Qt::NoButton;
        panning = false;
        releaseMouse();
        setCursor(Qt::OpenHandCursor);
    }
    return QWidget::event(event);
}
void TrajectoryCanvas::wheelEvent(QWheelEvent* e)
{
    if (!program || pressed != Qt::NoButton)
        return;
    auto& mapping = viewport();
    const auto next = std::clamp(mapping.scale * std::pow(1.15, e->angleDelta().y() / 120.), .0001, 100.);
    mapping.origin = e->position() + (mapping.origin - e->position()) * (next / mapping.scale);
    mapping.scale = next;
    manualViewport = true;
    refresh();
    e->accept();
}
} // namespace pf::ui
