#include "inspection_view.h"
#include "part_3d.h"
#include "core/engine.h"
#include "core/geometry.h"
#include "core/turning_profile.h"
#include "drawing.h"
#include "theme.h"
#include <QMetaMethod>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPainterPathStroker>
#include <QResizeEvent>
#include <QWheelEvent>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace pf::ui
{
namespace
{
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
    if (circularTrial)
    {
        if (model->setAnalyticMachiningSetup(circularTrial->sourceProfile, circularTrialArea(true)))
            model->show();
        return;
    }
    if (!program)
        return;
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
    if (circularTrial)
        return circularTrialArea(!activeFrame);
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
    if (solid && (!circularTrial || !model->isHidden()))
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
    if (circularTrial)
    {
        circularTrial.reset();
        circularTrialLine = 0;
        resetView();
    }
    const auto profile = hasProfile(p) ? profileOf(p) : TurningProfile{};
    if (hasProfile(p) != hasProfile(parameters) ||
        (hasProfile(p) && profile.firstEndLeft != profileOf(parameters).firstEndLeft))
        resetView();
    else if (!manualViewport)
        view.reset();
    parameters = p;
    program = value;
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
    circularTrial.reset();
    circularTrialLine = 0;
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
    if (circularTrial)
    {
        auto fit = SetupMapping{};
        const auto box = QRectF(rect()).adjusted(20, SetupTopMargin, -20, -SetupBottomMargin);
        const auto area = circularTrialArea(true);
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
    if (!program && !circularTrial)
        return {};
    if (solid && (!circularTrial || !model->isHidden()))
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

void TrajectoryCanvas::setCircularTrial(const AnalyticNcTrial& value, int line)
{
    if (!value.sourceProfile)
        showModel(false);
    clear();
    circularTrial = value;
    circularTrialLine = line;
    resetView();
    syncModel();
}

QRectF TrajectoryCanvas::circularTrialArea(bool includeLeads) const
{
    const auto& trial = *circularTrial;
    auto b = compute::meridianBounds(trial.decodedArc);
    if (includeLeads)
        for (const auto& line : {trial.leadIn, trial.leadOut})
            for (const auto& p : {line.from, line.to})
            {
                b.minZ = std::min(b.minZ, p.z);
                b.maxZ = std::max(b.maxZ, p.z);
                b.minR = std::min(b.minR, p.r);
                b.maxR = std::max(b.maxR, p.r);
            }
    return QRectF(QPointF(b.minZ, b.minR), QPointF(b.maxZ, b.maxR)).adjusted(-.35, -.35, .35, .35);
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

void TrajectoryCanvas::drawCircularTrial(QPainter& painter, const QTransform& projection)
{
    const auto& trial = *circularTrial;
    const auto& arc = trial.decodedArc;
    const auto project = [&](compute::Point point) { return projection.map(QPointF(point.z, point.r)); };
    const bool active = activeFrame == circularTrialLine;
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(Qt::NoBrush);
    const auto cutting = stageColor(PathStage::Finish);
    const auto background = paper();
    const float fade = !active ? 0.f : dark() ? .64f : .19f;
    const auto tangentInk = QColor::fromRgbF(std::lerp(cutting.redF(), background.redF(), fade),
                                            std::lerp(cutting.greenF(), background.greenF(), fade),
                                            std::lerp(cutting.blueF(), background.blueF(), fade));
    painter.setPen(QPen(tangentInk, 1.8, Qt::SolidLine, Qt::RoundCap));
    for (const auto& line : {trial.leadIn, trial.leadOut})
        painter.drawLine(project(line.from), project(line.to));

    painter.setPen(QPen(cutting, active ? 2.3 : 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(projectedCircularArc(arc, projection));

    const auto tip = project(compute::pointAt(arc, .57));
    const auto delta = tip - project(compute::pointAt(arc, .49));
    const auto travel = std::hypot(delta.x(), delta.y());
    if (travel > 1)
    {
        const auto tangent = delta / travel;
        const QPointF wing(-tangent.y() * 3.2, tangent.x() * 3.2);
        painter.setPen(QPen(cutting, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolyline(QPolygonF{tip - tangent * 8 + wing, tip, tip - tangent * 8 - wing});
    }
    painter.restore();
}

void TrajectoryCanvas::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), paper());
    p.setRenderHint(QPainter::Antialiasing);
    if (circularTrial)
    {
        if (solid && model && !model->isHidden())
            return;
        const auto& mapping = viewport();
        QTransform projection;
        projection.translate(mapping.origin.x(), mapping.origin.y());
        projection.scale(mapping.scale * mapping.zDirection, -mapping.scale);
        drawMoves(p, projection);
        drawCoordinateAxes(p, size(), mapping.zDirection);
        drawScale(p, size(), mapping);
        return;
    }
    if (!program || solid)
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
    if (circularTrial)
    {
        drawCircularTrial(p, projection);
        return;
    }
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
            const double width = focused ? 2.3 : rapid ? (light ? 1.15 : .9)
                                 : stage == PathStage::Finish ? 1.8 : light ? 1.45 : 1.25;
            QPen pen(color, width, rapid ? Qt::DashLine : Qt::SolidLine);
            auto lineStart = start, lineEnd = end;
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
            if (solid && (light || focused || (chosen && !rapid)))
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
                p.drawLine(lineStart, lineEnd);
            }
            p.setPen(pen);
            p.drawLine(lineStart, lineEnd);
            if (focused)
            {
                const auto& steps = program->transitions;
                const auto t = std::find_if(steps.cbegin(), steps.cend(), [this](const auto& step)
                                            { return step.blocks.contains(activeFrame); });
                drawToolSymbol(p, projection, end, t == steps.cend() ? QString{} : t->kind, color, grooveTool(b.tool));
            }
            segments.append({start, end, b.line, focused ? 4 : (chosen ? 2 : 0) + (rapid ? 0 : 1)});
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
    if ((!program && !circularTrial) || (e->button() != Qt::LeftButton && e->button() != Qt::MiddleButton))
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
    if (circularTrial)
    {
        // A code selection or a zoom clears the previous paint's hit map
        // immediately. Test the current exact curve even before the next paint.
        const auto zero = projectPoint(0, 0);
        const auto z = projectPoint(1, 0) - zero, r = projectPoint(0, 1) - zero;
        const QTransform projection(z.x(), z.y(), r.x(), r.y(), zero.x(), zero.y());
        QPainterPathStroker clickArea;
        clickArea.setCapStyle(Qt::RoundCap);
        clickArea.setJoinStyle(Qt::RoundJoin);
        clickArea.setWidth(16.);
        if (clickArea.createStroke(projectedCircularArc(circularTrial->decodedArc, projection)).contains(position))
            Q_EMIT blockClicked(circularTrialLine, modifiers);
        else
            Q_EMIT clearSelectionRequested();
        return;
    }
    const auto distanceTo = [position](QPointF a, QPointF b)
    {
        const auto d = b - a;
        const auto denominator = QPointF::dotProduct(d, d);
        const auto t = denominator > 0 ? std::clamp(QPointF::dotProduct(position - a, d) / denominator, 0., 1.) : 0.;
        return QLineF(position, a + d * t).length();
    };
    int line = 0;
    int priority = -1;
    double best = 8;
    for (const auto& segment : segments)
    {
        // A rounded mouse position is up to half a pixel away on each axis. At a crossing
        // keep the active block, then the selected path, then the working stroke.
        const auto offset = distanceTo(segment.a, segment.b);
        const auto distance = offset <= std::sqrt(.5) ? 0. :
                              offset + (!selected.isEmpty() && !selected.contains(segment.line) ? 1.5 : 0.);
        if (distance < 8 &&
            (!line || distance < best - 1e-6 || (std::abs(distance - best) <= 1e-6 && segment.priority >= priority)))
        {
            best = distance;
            line = segment.line;
            priority = segment.priority;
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
    if (pressed == Qt::NoButton || (!program && !circularTrial))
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
void TrajectoryCanvas::wheelEvent(QWheelEvent* e)
{
    if ((!program && !circularTrial) || pressed != Qt::NoButton)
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
