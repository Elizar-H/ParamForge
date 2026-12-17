#include "inspection_view.h"
#include "part_3d.h"
#include "core/engine.h"
#include "core/geometry.h"
#include "core/turning_profile.h"
#include "drawing.h"
#include "theme.h"
#include <QHelpEvent>
#include <QMetaMethod>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QToolTip>
#include <QWheelEvent>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace pf::ui
{
namespace
{
std::optional<compute::MeridianArc> commandedArc(const ParsedMove& from, const ParsedMove& to)
{
    if (!to.circle)
        return {};
    return compute::MeridianArc{{from.z, from.x / 2.}, {to.z, to.x / 2.},
                                {to.circle->z, to.circle->r}, to.circle->signedSweepRadians};
}

QRectF curveArea(const compute::MeridianCurve& curve)
{
    const auto b = compute::meridianBounds(curve);
    return QRectF(QPointF(b.minZ, b.minR), QPointF(b.maxZ, b.maxR));
}

double distanceToSegment(QPointF point, QPointF a, QPointF b)
{
    const auto d = b - a;
    const auto lengthSquared = QPointF::dotProduct(d, d);
    const auto t = lengthSquared > 0 ? std::clamp(QPointF::dotProduct(point - a, d) / lengthSquared, 0., 1.) : 0.;
    return QLineF(point, a + d * t).length();
}

template <typename Add>
void visitArcHitSegments(const compute::MeridianArc& arc, const QTransform& plane, Add add)
{
    const auto radius = std::hypot(arc.from.z - arc.center.z, arc.from.r - arc.center.r);
    const auto origin = plane.map(QPointF());
    const auto pixelsPerMm = std::max(QLineF(origin, plane.map(QPointF(1, 0))).length(),
                                     QLineF(origin, plane.map(QPointF(0, 1))).length());
    const int samples = int(std::clamp(std::ceil(std::abs(arc.signedSweepRadians) *
                                                std::sqrt(radius * pixelsPerMm)), 4., 192.));
    auto before = plane.map(QPointF(arc.from.z, arc.from.r));
    for (int sample = 1; sample <= samples; ++sample)
    {
        const auto point = compute::pointAt(arc, double(sample) / samples);
        const auto after = plane.map(QPointF(point.z, point.r));
        add(before, after);
        before = after;
    }
}

// Reconstruct the chamfer from the verified NC moves, not the drawing.
// In the (Z, outward radius) plane the nose centre is (R,R) from the
// programmed tip. The tangent parallel to a diagonal (−a,b) is offset
// by R * ((a+b)/hypot(a,b) − 1). Intersect it with the face and the
// outgoing cylinder. Use the actual levels of each roughing pass too.
QHash<int, QPointF> chamferContour(const TurningProfile& profile, const Program& program)
{
    QHash<int, QPointF> points;
    if (!program.verification.ok || profile.tools.isEmpty() ||
        std::ranges::none_of(program.transitions, &Transition::endChamfer))
        return points;

    const auto& moves = program.verification.moves;
    for (const auto& step : program.transitions)
    {
        if (!step.endChamfer || step.blocks.isEmpty())
            continue;
        const int number = step.tool.mid(1).toInt();
        const auto tool = std::find_if(profile.tools.cbegin(), profile.tools.cend(), [&](const auto& t)
        {
            return t.number == number && t.corrector == step.corrector;
        });
        if (tool == profile.tools.cend() || !(tool->noseRadius > 0.))
            continue;
        const double sign = tool->internal ? -1. : 1.;
        const QSet<int> blocks(step.blocks.cbegin(), step.blocks.cend());
        for (qsizetype i = 2; i < moves.size(); ++i)
        {
            const auto& approach = moves[i - 2];
            const auto& start = moves[i - 1];
            const auto& end = moves[i];
            if (end.mode != "G1" || start.mode != "G1" || approach.mode != "G0" ||
                end.tool != tool->number || start.tool != end.tool || approach.tool != end.tool ||
                approach.x != start.x || start.z != 0. || approach.z <= start.z ||
                !blocks.contains(end.line) || !blocks.contains(start.line) || !blocks.contains(approach.line))
                continue;
            const double a = start.z - end.z;
            const double b = sign * (end.x - start.x) / 2.;
            if (a <= 0. || b <= 0.)
                continue;
            const double fraction = 2. * tool->noseRadius / (a + b + std::hypot(a, b));
            if (fraction >= 1.) // No straight tangent between these limits.
                continue;
            const double entry = start.x / 2. + sign * b * fraction;
            // Each vertex also starts the next block. Keep the lead and
            // exit connected, even when the cylinder is a different step.
            points.insert(approach.line, QPointF(approach.z, entry));
            points.insert(start.line, QPointF(start.z, entry));
            points.insert(end.line, QPointF(end.z + a * fraction, end.x / 2.));
        }
    }
    return points;
}
} // namespace

QPointF TrajectoryCanvas::pathPoint(const ParsedMove& move) const
{
    const QPointF tip(move.z, move.x / 2.);
    return programmedTip || chamferPoints.isEmpty() ? tip : chamferPoints.value(move.line, tip);
}

bool TrajectoryCanvas::hasChamferPath() const
{
    if (!program || chamferPoints.isEmpty())
        return false;
    // The first cylindrical move can share its start with the preceding chamfer.
    const auto& moves = program->verification.moves;
    for (qsizetype i = 0; i < moves.size(); ++i)
    {
        const auto& move = moves[i];
        if ((all || activeFrame == move.line || selected.contains(move.line)) && visibleMove(move) &&
            (chamferPoints.contains(move.line) ||
             (i && moves[i - 1].tool == move.tool && chamferPoints.contains(moves[i - 1].line))))
            return true;
    }
    return false;
}

void TrajectoryCanvas::showProgrammedTip(bool enabled)
{
    programmedTip = enabled;
    refresh();
}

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
    model->installEventFilter(this);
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
    if (!model || !solid)
        return;
    if (!program)
        return;
    if (analyticNominal)
    {
        model->setVisible(model->setAnalyticMachiningSetup(analyticNominal, analyticArea(), program->setup.flipped));
        return;
    }
    QRectF travel;
    for (const auto& m : program->verification.moves)
        travel |= QRectF(m.z - .5, m.x / 2 - .5, 1, 1);
    model->setMachiningSetup(parameters, program->setup.flipped, travel);
    model->show();
}

void TrajectoryCanvas::showModel(bool enabled)
{
    if (solid == enabled)
        return;
    solid = enabled;
    checkPartVisibility = true;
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
    segments.clear();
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

const ProfileTool* TrajectoryCanvas::grooveTool(int number) const
{
    const auto it = grooveTools.constFind(number);
    return it == grooveTools.cend() ? nullptr : &it.value();
}

QString TrajectoryCanvas::toolMarkerHint(int line) const
{
    if (!program || !line)
        return {};
    if (analyticNominal)
        return tr("Показана запрограммированная точка. Габариты державки не показаны.");
    for (const auto& m : program->verification.moves)
        if (m.line == line)
        {
            if (const auto* insert = grooveTool(m.tool))
                return tr("Пластина %1 мм, R%2. По Z от %3 до %4 мм.\nТочка УП задаёт край со стороны +Z. Державка не показана.")
                    .arg(localized(insert->grooveWidth), localized(insert->noseRadius, 4), localized(m.z),
                         localized(roundTo(m.z - insert->grooveWidth)));
            return tr("Значок инструмента показан условно. Габариты державки не моделируются.");
        }
    return {};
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
        auto area = QRectF(pathPoint(a), pathPoint(b)).normalized().adjusted(-1, -1, 1, 1);
        if (const auto arc = commandedArc(a, b))
        {
            // Keep the immediate straight lands in view when inspecting a
            // small fillet, without letting a distant rapid set the zoom.
            const auto radius = std::hypot(arc->from.z - arc->center.z, arc->from.r - arc->center.r);
            const auto margin = analyticNominal && activeFrame ? std::clamp(2.2 * radius, 2.4, 8.) : 1.;
            area = curveArea(*arc).adjusted(-margin, -margin, margin, margin);
        }
        if (const auto* insert = grooveTool(b.tool))
            area.adjust(-insert->grooveWidth, 0., 0., insert->noseRadius);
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
    if (solid && model && !model->isHidden())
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

void TrajectoryCanvas::setProgram(const Parameters& p, const Program& value,
                                  std::shared_ptr<const compute::MeridianProfile> nominal)
{
    const auto profile = !nominal && hasProfile(p) ? profileOf(p) : TurningProfile{};
    if (nominal != analyticNominal ||
        (nominal && program && program->setup.flipped != value.setup.flipped) ||
        (!nominal && (hasProfile(p) != hasProfile(parameters) ||
                      (hasProfile(p) && profile.firstEndLeft != profileOf(parameters).firstEndLeft))))
        resetView();
    else if (!manualViewport)
        view.reset();
    parameters = p;
    program = value;
    analyticNominal = std::move(nominal);
    checkPartVisibility = true;
    chamferPoints = chamferContour(profile, value);
    grooveTools.clear();
    if (value.verification.ok)
        for (const auto& tool : profile.tools)
            if (tool.grooveWidth > 0.)
                grooveTools.insert(tool.number, tool);
    syncModel();
    blockStages.clear();
    for (const auto& step : value.transitions)
        for (int line : step.blocks)
            blockStages.insert(line, pathStage(step));
    refresh();
}
void TrajectoryCanvas::selectBlocks(const QSet<int>& value, int frame, bool singlePass)
{
    selected = value;
    activeFrame = frame;
    showDirections = singlePass;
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
    // A rapid belongs to the selected pass, but its visibility is independent of the cutting stage.
    if (move.mode == "G0")
        return rapids;
    return !hiddenStages.contains(blockStages.value(move.line, PathStage::Rough));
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
    {
        model->hide();
        model->clearAnalyticMachiningSetup();
    }
    program.reset();
    analyticNominal.reset();
    chamferPoints.clear();
    grooveTools.clear();
    selected.clear();
    activeFrame = 0;
    blockStages.clear();
    segments.clear();
    selectableEdges.clear();
    refresh();
}
SetupMapping TrajectoryCanvas::fittedViewport() const
{
    if (analyticNominal)
    {
        auto fit = SetupMapping{};
        const auto box = QRectF(rect()).adjusted(20, SetupTopMargin, -20, -SetupBottomMargin);
        const auto area = analyticArea();
        fit.scale = std::clamp(std::min(box.width() / area.width(), box.height() / area.height()), .0001, 100.);
        fit.origin = box.center() - QPointF(area.center().x(), -area.center().y()) * fit.scale;
        return fit;
    }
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
    if (solid && model && !model->isHidden())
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

// The reference point is the virtual front corner. The working edge extends
// towards negative Z, even after the 3D view is rotated. No holder shape is known.
void drawGrooveEdge(QPainter& painter, const QTransform& frame, const ProfileTool& insert)
{
    const auto w = insert.grooveWidth, r = insert.noseRadius;
    QPainterPath edge(QPointF(-w, r));
    if (r > 0.)
        edge.arcTo(QRectF(-w, 0., 2 * r, 2 * r), 180., -90.);
    edge.lineTo(-r, 0.);
    if (r > 0.)
        edge.arcTo(QRectF(-2 * r, 0., 2 * r, 2 * r), 90., -90.);

    // The neutral edge must not look like a transverse feed. The usable
    // depth is a translucent guide so the actual moves stay visible.
    const auto steel = dark() ? QColor("#c1d3e2") : QColor("#42586c");
    if (insert.reach > r)
    {
        auto body = edge;
        body.lineTo(0., insert.reach);
        body.lineTo(-w, insert.reach);
        body.closeSubpath();
        auto fill = steel;
        fill.setAlpha(40);
        painter.fillPath(frame.map(body), fill);
        auto side = steel;
        side.setAlpha(175);
        painter.setPen(QPen(side, 1.));
        for (double z : {-w, 0.})
            painter.drawLine(frame.map(QPointF(z, r)), frame.map(QPointF(z, insert.reach)));
    }
    const auto curve = frame.map(edge);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(paper(), 3.7, Qt::SolidLine, Qt::RoundCap));
    painter.drawPath(curve);
    painter.setPen(QPen(steel, 2.2, Qt::SolidLine, Qt::RoundCap));
    painter.drawPath(curve);
}

// Tool types without a measured outline retain a fixed-size marker.
void drawToolSymbol(QPainter& painter, const QTransform& plane, QPointF end, const QString& kind, QColor color,
                    const ProfileTool* groove)
{
    const auto along = plane.map(QPointF(1, 0)) - plane.map(QPointF());
    const auto radial = plane.map(QPointF(0, 1)) - plane.map(QPointF());
    const auto scale = std::max(std::hypot(along.x(), along.y()), std::hypot(radial.x(), radial.y()));
    painter.save();
    if (groove)
        drawGrooveEdge(painter, QTransform(along.x(), along.y(), radial.x(), radial.y(), end.x(), end.y()),
                       *groove);
    else if (!kind.isEmpty() && kind != "groove" && scale > 1e-6 && std::abs(plane.determinant()) > .085 * scale * scale)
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
bool TrajectoryCanvas::partInView() const
{
    if (analyticNominal)
    {
        const auto fit = view ? *view : fittedViewport();
        double radius = 0.;
        for (const auto& edge : analyticNominal->outer())
            radius = std::max(radius, compute::meridianBounds(edge.curve).maxR);
        const QRectF drawn(fit.map(-analyticNominal->length(), radius), fit.map(0., -radius));
        return drawn.normalized().intersects(rect());
    }
    const auto contour = axisContour(parameters, true);
    const double length = program->setup.flipped ? calculate(parameters).targetLength : 0.;
    for (const int side : {1, -1})
    {
        QPolygonF wall;
        for (const auto& point : contour)
            wall.append(view->map(program->setup.flipped ? -length - point.x() : point.x(), side * point.y()));
        QPainterPath material;
        material.addPolygon(wall);
        material.closeSubpath();
        if (material.intersects(rect()))
            return true;
    }
    return false;
}

namespace
{
QPainterPath projectedCircularArc(const compute::MeridianArc& arc, const QTransform& projection)
{
    const auto radius = std::hypot(arc.from.z - arc.center.z, arc.from.r - arc.center.r);
    const QRectF disc(arc.center.z - radius, -arc.center.r - radius, 2 * radius, 2 * radius);
    constexpr double degrees = 180. / std::numbers::pi;
    const auto angle = std::atan2(arc.from.r - arc.center.r, arc.from.z - arc.center.z) * degrees;
    QPainterPath motion;
    motion.arcMoveTo(disc, angle);
    motion.arcTo(disc, angle, arc.signedSweepRadians * degrees);
    return projection.map(QTransform::fromScale(1, -1).map(motion));
}
} // namespace

QRectF TrajectoryCanvas::analyticArea() const
{
    double r = 0.;
    for (const auto& edge : analyticNominal->outer())
        r = std::max(r, compute::meridianBounds(edge.curve).maxR);
    QRectF area(-analyticNominal->length(), -r, analyticNominal->length(), 2. * r);
    const auto& moves = program->verification.moves;
    for (qsizetype i = 0; i < moves.size(); ++i)
    {
        const auto& move = moves[i];
        area |= QRectF(move.z - .5, move.x / 2. - .5, 1., 1.);
        if (i)
            if (const auto arc = commandedArc(moves[i - 1], move))
                area |= curveArea(*arc).adjusted(-.5, -.5, .5, .5);
    }
    return area.adjusted(-.5, -.5, .5, .5);
}

QTransform TrajectoryCanvas::canvasProjection() const
{
    const auto zero = projectPoint(0, 0);
    const auto z = projectPoint(1, 0) - zero, r = projectPoint(0, 1) - zero;
    return {z.x(), z.y(), r.x(), r.y(), zero.x(), zero.y()};
}

void TrajectoryCanvas::drawAnalyticSection(QPainter& painter, const QTransform& projection) const
{
    const bool flipped = program->setup.flipped;
    for (const double side : {1., -1.})
    {
        const QTransform setup(flipped ? -1. : 1., 0., 0., side, flipped ? -analyticNominal->length() : 0., 0.);
        const auto plane = setup * projection;
        QPainterPath outline;
        const auto append = [&](const compute::MeridianEdge& edge, bool reversed = false)
        {
            const auto curve = reversed ? compute::reverseMeridianCurve(edge.curve) : edge.curve;
            if (const auto* arc = std::get_if<compute::MeridianArc>(&curve))
                outline.connectPath(projectedCircularArc(*arc, plane));
            else
            {
                const auto& line = std::get<compute::MeridianLine>(curve);
                if (outline.isEmpty())
                    outline.moveTo(plane.map(QPointF(line.from.z, line.from.r)));
                outline.lineTo(plane.map(QPointF(line.to.z, line.to.r)));
            }
        };
        if (const auto& edge = analyticNominal->frontFace())
            append(*edge);
        for (const auto& edge : analyticNominal->outer())
            append(edge);
        if (const auto& edge = analyticNominal->backFace())
            append(*edge);
        for (auto it = analyticNominal->inner().rbegin(); it != analyticNominal->inner().rend(); ++it)
            append(*it, true);
        outline.closeSubpath();
        auto fill = ink();
        fill.setAlpha(34);
        painter.setBrush(fill);
        painter.setPen(QPen(ink(), 1.25));
        painter.drawPath(outline);
    }
}

void TrajectoryCanvas::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), paper());
    p.setRenderHint(QPainter::Antialiasing);
    if (!program || (solid && (!analyticNominal || (model && !model->isHidden()))))
        return;
    // Wait for the real pane size, including a splitter resized while hidden.
    // Never pull the view back while the user is inspecting a particular move.
    if (checkPartVisibility)
    {
        checkPartVisibility = false;
        if (manualViewport && view && !partInView())
        {
            manualViewport = false;
            view.reset();
        }
    }
    if (analyticNominal)
    {
        const auto& mapping = viewport();
        const auto projection = canvasProjection();
        drawAnalyticSection(p, projection);
        drawMoves(p, projection);
        drawCoordinateAxes(p, size(), mapping.zDirection);
        drawScale(p, size(), mapping);
        return;
    }
    auto mapping = drawSetup(p, rect().adjusted(10, 5, -10, -5), parameters, program->setup, {},
                             SetupView::FullPath, viewport());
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
                drawToolSymbol(p, projection, projection.map(pathPoint(m)), {}, rapidColor(), grooveTool(m.tool));
        }
    struct Arrow
    {
        QPointF tip, direction;
        QColor color;
    };
    QVector<Arrow> arrows;
    const bool light = !dark();
    const auto canvas = paper();
    const auto activeCircle = analyticNominal && activeFrame
                              ? std::find_if(moves.cbegin(), moves.cend(), [this](const auto& move) {
                                    return move.line == activeFrame && move.circle && visibleMove(move);
                                })
                              : moves.cend();
    const bool circularFocus = activeCircle != moves.cend();
    const auto circleIndex = activeCircle - moves.cbegin();
    // At some depths the return coincides exactly with an earlier cut.
    // Put the dashes over it, leaving the cut visible through the gaps.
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
            if (layer != (focused ? 4 : (chosen ? 2 : 0) + (rapid ? 1 : 0)))
                continue;
            if ((!all && !chosen) || !visibleMove(b))
                continue;
            const auto start = projection.map(pathPoint(a));
            const auto end = projection.map(pathPoint(b));
            const auto arc = commandedArc(a, b);
            const auto arcPath = arc ? projectedCircularArc(*arc, projection) : QPainterPath{};
            const auto stage = blockStages.value(b.line, PathStage::Rough);
            QColor color = rapid ? rapidColor() : stageColor(stage);
            const bool background = !chosen && (!selected.isEmpty() || activeFrame);
            // White washes out thin strokes much faster than the dark background.
            const float fade = background ? (light ? .19f : .64f)
                               : rapid && !focused && !showDirections ? (light ? .08f : .27f) : 0.f;
            if (fade > 0)
                color = QColor::fromRgbF(std::lerp(color.redF(), canvas.redF(), fade),
                                         std::lerp(color.greenF(), canvas.greenF(), fade),
                                         std::lerp(color.blueF(), canvas.blueF(), fade));
            // The tree selects the whole transition as well as the frame.
            // Retain every visible move and its hit target; visually separate
            // the selected arc from its short leads and the more distant route.
            const bool context = circularFocus && !focused;
            const bool adjacentCut = context && !rapid && b.tool == activeCircle->tool &&
                                     (i + 1 == circleIndex || i == circleIndex + 1);
            if (context)
                color.setAlphaF(adjacentCut ? .56f : .28f);
            const double width = focused ? (circularFocus ? 2.5 : 2.3) : context ? 1.15
                                 : rapid ? (light ? 1.15 : .9)
                                 : stage == PathStage::Finish ? 1.8 : light ? 1.45 : 1.25;
            QPen pen(color, width, rapid ? Qt::DashLine : Qt::SolidLine);
            if (focused && circularFocus)
                pen.setCapStyle(Qt::RoundCap);
            auto lineStart = start, lineEnd = end;
            const auto stroke = [&]
            {
                if (arc)
                    p.drawPath(arcPath);
                else
                    p.drawLine(lineStart, lineEnd);
            };
            if (rapid)
            {
                pen.setCapStyle(Qt::FlatCap);
                pen.setDashPattern({4, 4});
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
            // A white outline drawn over the shaded fillet resembles a
            // second path, especially when it crosses the part silhouette.
            if (solid && !(analyticNominal && (circularFocus || arc)) && (light || focused || (chosen && !rapid)))
            {
                auto borderPen = pen;
                borderPen.setWidthF(width + (light && !chosen ? 1.2 : 1.8));
                if (light && rapid)
                {
                    const auto ratio = width / borderPen.widthF();
                    borderPen.setDashPattern({4 * ratio, 4 * ratio});
                    borderPen.setDashOffset(pen.dashOffset() * ratio);
                }
                else
                    borderPen.setStyle(Qt::SolidLine);
                borderPen.setColor(light ? QColor(255, 255, 255, chosen ? 215 : 145) :
                                           QColor(20, 25, 30, focused ? 165 : 92));
                p.setPen(borderPen);
                stroke();
            }
            p.setPen(pen);
            stroke();
            if (focused && circularFocus)
            {
                p.setPen(Qt::NoPen);
                p.setBrush(color);
                p.drawEllipse(end, 2.7, 2.7);
                p.setBrush(Qt::NoBrush);
            }
            else if (focused)
            {
                const auto& steps = program->transitions;
                const auto t = std::find_if(steps.cbegin(), steps.cend(), [this](const auto& step)
                                            { return step.blocks.contains(activeFrame); });
                drawToolSymbol(p, projection, end, analyticNominal || t == steps.cend() ? QString{} : t->kind,
                               color, grooveTool(b.tool));
            }
            if (!analyticNominal)
                segments.append({start, end, b.line, focused ? 4 : (chosen ? 2 : 0) + (rapid ? 0 : 1)});
            if (activeFrame ? !focused : !showDirections || !chosen)
                continue;
            if (arc)
            {
                const auto tail = compute::pointAt(*arc, .57), tip = compute::pointAt(*arc, .63);
                const auto aPixel = projection.map(QPointF(tail.z, tail.r));
                const auto bPixel = projection.map(QPointF(tip.z, tip.r));
                const auto distance = QLineF(aPixel, bPixel).length();
                if (distance > 2. && rect().adjusted(8, 8, -8, -8).contains(bPixel.toPoint()))
                    arrows.append({bPixel, (bPixel - aPixel) / distance, color});
                continue;
            }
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
    if (const auto line = motionAt(position))
    {
        Q_EMIT blockClicked(line, modifiers);
        return;
    }
    if (!solid && isSignalConnected(QMetaMethod::fromSignal(&TrajectoryCanvas::surfacePicked)))
    {
        QString surface;
        double best = 5.;
        for (const auto& [id, edge] : std::as_const(selectableEdges))
        {
            const double distance = distanceToSegment(position, edge.p1(), edge.p2());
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

int TrajectoryCanvas::motionAt(QPointF position) const
{
    int line = 0;
    int priority = -1;
    double best = 8;
    const auto consider = [&](const Segment& segment)
    {
        // A rounded mouse position is up to half a pixel away on each axis. At a crossing
        // keep the active block, then the selected path, then the working stroke.
        const auto offset = distanceToSegment(position, segment.a, segment.b);
        const auto distance = offset <= std::sqrt(.5) ? 0. :
                              offset + (!selected.isEmpty() && !selected.contains(segment.line) ? 1.5 : 0.);
        if (distance < 8 &&
            (!line || distance < best - 1e-6 || (std::abs(distance - best) <= 1e-6 && segment.priority >= priority)))
        {
            best = distance;
            line = segment.line;
            priority = segment.priority;
        }
    };
    if (analyticNominal && program)
    {
        // Selection, fitting and orbit can invalidate the last paint before a
        // pointer event arrives. Pick against the current verified geometry.
        const auto plane = canvasProjection();
        const auto& moves = program->verification.moves;
        for (qsizetype i = 1; i < moves.size(); ++i)
        {
            const auto& a = moves[i - 1];
            const auto& b = moves[i];
            const bool focused = b.line == activeFrame;
            const bool chosen = focused || selected.contains(b.line);
            if (a.tool != b.tool || (!all && !chosen) || !visibleMove(b))
                continue;
            const int rank = focused ? 4 : (chosen ? 2 : 0) + (b.mode == "G0" ? 0 : 1);
            if (const auto arc = commandedArc(a, b))
                visitArcHitSegments(*arc, plane, [&](QPointF from, QPointF to) { consider({from, to, b.line, rank}); });
            else
                consider({plane.map(pathPoint(a)), plane.map(pathPoint(b)), b.line, rank});
        }
    }
    else
        for (const auto& segment : segments)
            consider(segment);
    return line;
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
    if (event->type() == QEvent::ToolTip && showMotionToolTip(event))
        return true;
    if (event->type() == QEvent::Show)
        checkPartVisibility = true;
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

bool TrajectoryCanvas::eventFilter(QObject* object, QEvent* event)
{
    if (object == model && event->type() == QEvent::ToolTip && model->toolTip().isEmpty() && showMotionToolTip(event))
        return true;
    return QWidget::eventFilter(object, event);
}

bool TrajectoryCanvas::showMotionToolTip(QEvent* event)
{
    if (!analyticNominal || !program)
        return false;
    const auto* help = static_cast<QHelpEvent*>(event);
    const int line = motionAt(help->pos());
    if (!line)
    {
        QToolTip::hideText();
        event->ignore();
        return true;
    }
    const auto& moves = program->verification.moves;
    for (const auto& move : moves)
        if (move.line == line)
        {
            QString kind;
            if (move.circle)
                kind = tr("Дуга");
            else if (move.mode == "G0")
                kind = tr("Холостой ход");
            else
                kind = tr("Прямой ход");
            const auto label = tr("УП %1   N%2 %3\n%4   X%5   Z%6")
                .arg(program->setupId).arg(line).arg(move.mode, kind, localized(move.x, 4), localized(move.z, 4));
            QToolTip::showText(help->globalPos(), label, solid ? static_cast<QWidget*>(model) : this,
                               QRect(help->pos() - QPoint(5, 5), QSize(11, 11)));
            return true;
        }
    return false;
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
