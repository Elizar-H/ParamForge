#include "part_view.h"
#include "core/geometry.h"
#include "core/tolerances.h"
#include "drawing.h"
#include "section_dimensions.h"
#include "numeric_edit.h"
#include "theme.h"
#include <QApplication>
#include <QCheckBox>
#include <QGridLayout>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace pf::ui
{
namespace
{
bool axial(const QString& key)
{
    return key == "length" || key == "flangeWidth" || key == "counterboreDepth";
}
QVector<SectionDimension> sleeveMeasures(const Parameters& p, bool visible = true)
{
    const double end = -p.n("length"), flangeEnd = -p.n("flangeWidth"), boreEnd = -p.n("counterboreDepth");
    const double flange = p.n("flangeDiameter") / 2, body = p.n("bodyDiameter") / 2;
    const double pocket = p.n("counterboreDiameter") / 2, bore = p.n("boreDiameter") / 2;
    QVector<SectionDimension> measures;
    const auto add = [&](const QString& key, SectionMeasure kind, QPointF a, QPointF b)
    {
        const auto& d = dimension(key);
        measures.append({key, kind, a, b, p.n(d.nominal), p.n(d.lower), p.n(d.upper), visible});
    };
    add("flangeDiameter", SectionMeasure::OuterDiameter, {0, -flange}, {flangeEnd, -flange});
    add("bodyDiameter", SectionMeasure::OuterDiameter, {flangeEnd, -body}, {end, -body});
    add("counterboreDiameter", SectionMeasure::BoreDiameter, {0, pocket}, {boreEnd, pocket});
    add("boreDiameter", SectionMeasure::BoreDiameter, {boreEnd, bore}, {end, bore});
    add("flangeWidth", SectionMeasure::OuterLength, {0, flange}, {flangeEnd, flange});
    add("counterboreDepth", SectionMeasure::BoreLength, {0, -pocket}, {boreEnd, -pocket});
    add("length", SectionMeasure::TotalLength, {0, -flange}, {end, -body});
    return measures;
}
} // namespace
PartCanvas::PartCanvas(QWidget* parent) : QWidget(parent)
{
    setObjectName("partCanvas");
    setMinimumHeight(300);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
}
void PartCanvas::setParameters(const Parameters& p)
{
    if (!drawablePart(p))
        return;
    bool changed = false, limitsChanged = false;
    for (const auto& d : dimensions())
    {
        changed |= parameters.n(d.nominal) != p.n(d.nominal);
        limitsChanged |= parameters.n(d.lower) != p.n(d.lower) || parameters.n(d.upper) != p.n(d.upper);
    }
    parameters = p;
    if (!dragging && changed && fittedViewport == size())
        keepView(true);
    layoutDirty |= limitsChanged || changed;
    update();
}
QRectF PartCanvas::dimensionBounds(const QString& key) const
{
    return hits.value(key);
}
QPointF PartCanvas::projectPoint(double z, double radius) const
{
    return pan.toView(sheetPoint(z, radius));
}
QPointF PartCanvas::sheetPoint(double z, double radius) const
{
    return {originX + z * scale, originY - radius * scale};
}
void PartCanvas::setDimensionMode(DimensionMode mode)
{
    if (!pan.setDimensionMode(mode))
        return;
    hoveredSize.clear();
    revealSelection = false;
    if (!pan.manual() && (mode != DimensionMode::Hidden || pan.factor != 1.))
        keepView();
    layoutDirty = true;
    update();
}
void PartCanvas::setShowTolerances(bool value)
{
    if (showTolerances == value)
        return;
    showTolerances = value;
    layoutDirty = true;
    update();
}
static QStringList surfacesForSize(const QString& key)
{
    if (key == "length") return {"front", "back"};
    if (key == "flangeWidth") return {"flangeDiameter"};
    if (key == "counterboreDepth") return {"counterboreDiameter"};
    return key.isEmpty() ? QStringList{} : QStringList{key};
}
void PartCanvas::setSelection(const QString& key, const QStringList& surfaces)
{
    revealSelection |= selectedSize != key;
    selectedSize = key;
    highlightedSurfaces = surfaces;
    update();
}
void PartCanvas::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), paper());
    hits.clear();
    dimensionLines.clear();
    const auto length = parameters.n("length"), diameter = parameters.n("flangeDiameter");
    if (!dragging && fittedViewport != size())
    {
        if (pan.manual())
            pan.recenter(fittedViewport, size());
        else
        {
            pan.fitAll = false;
            pan.offset = {};
            revealSelection = true;
        }
        keepView(true);
    }
    const bool showDimensions = pan.dimensions != DimensionMode::Hidden;
    if (!dragging && layoutDirty)
    {
        const double minimum = SectionPan::readableSpan(fontMetrics().height()) / std::max(length, diameter);
        pan.prepareZoom({originX, originY}, scale, minimum);
        const SectionDimensions annotations(sleeveMeasures(parameters, showDimensions), fontMetrics(), showTolerances,
                                            sleeveOutline(parameters).points, sectionProjectionEdges(parameters));
        layoutMarks = annotations.place({1, scale, {originX, originY}}, &pan.extent, size());
        const auto standard = dimensionSheetArea(size(), 1, fontMetrics(), 1, contentsMargins().top());
        pan.arrange(standard, dimensionSheetArea(size(), 1, fontMetrics(), 1, contentsMargins().top(), true),
                    layoutMarks, size());
        Q_EMIT fitAvailabilityChanged(pan.available());
        layoutDirty = false;
    }
    if (revealSelection && !dragging)
    {
        for (const auto& mark : layoutMarks)
            if (mark.id == selectedSize)
                pan.reveal(mark.caption);
        revealSelection = false;
    }
    p.save();
    pan.apply(p);
    const auto map = [&](double z, double radius) { return sheetPoint(z, radius); };
    const auto outline = sleeveOutline(parameters);
    const auto& contour = outline.points;
    const double pitch = sectionHatchPitch(QSizeF(length * scale, diameter * scale));
    QPainterPath material;
    for (const int sign : {1, -1})
    {
        QPainterPath path;
        path.moveTo(map(contour[0].x(), contour[0].y() * sign));
        for (qsizetype i = 1; i < contour.size(); ++i)
            path.lineTo(map(contour[i].x(), contour[i].y() * sign));
        path.closeSubpath();
        material.addPath(path);
        drawHatching(p, path, map(0, 0), pitch);
    }
    auto marks = layoutMarks;
    if (showDimensions && dragging && moved)
    {
        const SectionDimensions annotations(sleeveMeasures(parameters), fontMetrics(), showTolerances,
                                            sleeveOutline(parameters).points, sectionProjectionEdges(parameters));
        marks = annotations.place({1, scale, {originX, originY}}, nullptr, size(), baseline.n("length"));
    }
    for (auto& mark : marks)
    {
        mark.text.emphasis = dimensionEmphasis(mark.id == selectedSize, mark.id == hoveredSize);
        hits.insert(mark.id, p.transform().mapRect(mark.caption));
        dimensionLines.insert(mark.id, p.transform().map(mark.stroke()));
    }
    SectionLinework linework;
    linework.contourWidth = linework.projectionWidth = 1.7;
    linework.contour = material;
    // A section also shows the circular edges behind its cutting plane.
    // Their projections join the material halves at the two faces and the bore shoulder.
    for (const auto& edge : sectionProjectionEdges(parameters))
    {
        linework.projections.moveTo(map(edge.x1(), edge.y1()));
        linework.projections.lineTo(map(edge.x2(), edge.y2()));
    }
    const auto hoverSurfaces = surfacesForSize(hoveredSize);
    for (qsizetype i = 0; i < contour.size(); ++i)
    {
        const auto surface = outline.selectableSurface(i);
        const bool selected = highlightedSurfaces.contains(outline.surfaces[i]);
        if (selected || hoverSurfaces.contains(surface))
        {
            auto& path = selected ? linework.selected : linework.hovered;
            const auto a = contour[i], b = contour[(i + 1) % contour.size()];
            for (int sign : {-1, 1})
            {
                path.moveTo(map(a.x(), sign * a.y()));
                path.lineTo(map(b.x(), sign * b.y()));
            }
        }
    }
    paintSectionDimensions(p, marks, material, linework, {map(-length, 0) - QPointF(18, 0), map(0, 0) + QPointF(22, 0)}, scale);
    drawWorkOrigin(p, map(0, 0));
    p.restore();
    drawCoordinateAxes(p, size());
}
void PartCanvas::resetView()
{
    pan.reset();
    fittedViewport = {};
    keepView(true);
    update();
}
void PartCanvas::keepView(bool centerLength)
{
    layoutDirty = true;
    if (pan.manual())
    {
        fittedViewport = size();
        return;
    }
    const auto available = SectionPan::initialArea(dimensionSheetArea(size(), 1, fontMetrics(), 1, contentsMargins().top()));
    pan.page = available;
    const SectionDimensions annotations(sleeveMeasures(parameters, pan.dimensions != DimensionMode::Hidden),
                                        fontMetrics(), showTolerances, sleeveOutline(parameters).points,
                                        sectionProjectionEdges(parameters));
    if (!centerLength && annotations.fits({1, scale, {originX, originY}}, available))
        return;
    const auto limit = fittedViewport == size() ? scale : std::numeric_limits<double>::infinity();
    const auto frame = annotations.fit(available, limit, true);
    scale = frame.scale;
    originX = frame.origin.x();
    originY = frame.origin.y();
    fittedViewport = size();
}
QPointF PartCanvas::edgePoint(const QString& key, int side) const
{
    const auto l = parameters.n("length"), w = parameters.n("flangeWidth"), h = parameters.n("counterboreDepth");
    const auto flange = parameters.n("flangeDiameter") / 2, body = parameters.n("bodyDiameter") / 2;
    const auto bore = parameters.n("boreDiameter") / 2, cb = parameters.n("counterboreDiameter") / 2;
    if (key == "length")
        return projectPoint(-l, side * (body + bore) / 2);
    if (key == "flangeWidth")
        return projectPoint(-w, side * (flange + body) / 2);
    if (key == "counterboreDepth")
        return projectPoint(-h, side * (cb + bore) / 2);
    if (key == "flangeDiameter")
        return projectPoint(-w / 2, side * flange);
    if (key == "bodyDiameter")
        return projectPoint(-(l + w) / 2, side * body);
    if (key == "boreDiameter")
        return projectPoint(-(l + h) / 2, side * bore);
    return projectPoint(-h / 2, side * cb);
}
QVector<std::pair<QString, int>> PartCanvas::edgesAt(QPointF pos) const
{
    if (!pan.contains(pos))
        return {};
    QVector<std::pair<QString, int>> result;
    QVector<std::pair<double, std::pair<QString, int>>> nearest;
    const auto contour = axisContour(parameters);
    const QStringList keys{"flangeDiameter", "flangeWidth",      "bodyDiameter",       "length",
                           "boreDiameter",   "counterboreDepth", "counterboreDiameter"};
    for (int side : {1, -1})
        for (int i = 0; i < keys.size(); ++i)
        {
            const auto a = projectPoint(contour[i].x(), side * contour[i].y());
            const auto b = projectPoint(contour[i + 1].x(), side * contour[i + 1].y());
            const auto delta = b - a;
            const auto denominator = QPointF::dotProduct(delta, delta);
            const auto t = denominator > 0 ? std::clamp(QPointF::dotProduct(pos - a, delta) / denominator, 0., 1.) : 0.;
            const auto distance = QLineF(pos, a + t * delta).length();
            if (distance <= 7)
                nearest.append({distance, {keys[i], side}});
        }
    std::stable_sort(nearest.begin(), nearest.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& edge : nearest)
        result.append(edge.second);
    return result;
}
double PartCanvas::constrainedValue(const QString& key, double requested, double step) const
{
    const auto& f = field(key);
    requested = std::clamp(roundTo(requested), f.minimum, f.maximum);
    const auto valid = [&](double value)
    {
        try
        {
            auto candidate = baseline;
            candidate.set(key, value);
            return drawablePart(resolveTolerances(candidate));
        }
        catch (const std::exception&)
        {
            return false;
        }
    };
    if (valid(requested))
        return requested;
    const auto start = baseline.n(key);
    // Stop on the last valid grid step; the gesture can never turn a wall inside out.
    qint64 low = 0, high = static_cast<qint64>(std::ceil(std::abs(requested - start) / step));
    const double direction = requested > start ? 1 : -1;
    while (low < high)
    {
        const auto mid = (low + high + 1) / 2;
        if (valid(roundTo(start + direction * mid * step)))
            low = mid;
        else
            high = mid - 1;
    }
    return roundTo(start + direction * low * step);
}
QString PartCanvas::dimensionAt(QPointF point) const
{
    if (!pan.contains(point))
        return {};
    for (auto it = hits.cbegin(); it != hits.cend(); ++it)
        if (it.value().contains(point))
            return it.key();
    for (auto it = dimensionLines.cbegin(); it != dimensionLines.cend(); ++it)
    {
        const auto line = it.value();
        const auto d = line.p2() - line.p1();
        const double t =
            std::clamp(QPointF::dotProduct(point - line.p1(), d) / std::max(.001, QPointF::dotProduct(d, d)), 0., 1.);
        if (QLineF(point, line.p1() + t * d).length() <= 5)
            return it.key();
    }
    return {};
}
void PartCanvas::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::MiddleButton && !dragging && pan.startPan(e->position()))
    {
        setCursor(Qt::ClosedHandCursor);
        return;
    }
    if (e->button() != Qt::LeftButton)
        return;
    lastDragPos = down = e->position();
    moved = false;
    dragKey.clear();
    pressedDimension.clear();
    candidates.clear();
    if (dragAllowed)
        candidates = edgesAt(down);
    pressedDimension = dimensionAt(down);
    if (!pressedDimension.isEmpty() && (candidates.isEmpty() || hits.value(pressedDimension).contains(down)))
        return;
    if (candidates.isEmpty())
        return;
    dragging = true;
    baseline = parameters;
    dragPixelsPerMm = scale * pan.factor;
    dragKey = candidates.first().first;
    dragSide = candidates.first().second;
    setFocus();
    grabMouse();
}
void PartCanvas::mouseMoveEvent(QMouseEvent* e)
{
    if (pan.held)
    {
        if (pan.panTo(e->position(), scale))
        {
            layoutDirty = true;
            revealSelection = false;
        }
        update();
        return;
    }
    if (!dragging && !pressedDimension.isEmpty())
    {
        if ((e->position() - down).manhattanLength() >= QApplication::startDragDistance())
            pressedDimension.clear();
        return;
    }
    if (!dragging)
    {
        const auto edges = dragAllowed ? edgesAt(e->position()) : QVector<std::pair<QString, int>>{};
        const auto dimension = dimensionAt(e->position());
        if (dimension != hoveredSize)
        {
            hoveredSize = dimension;
            update();
        }
        const bool onLabel = !dimension.isEmpty() && hits.value(dimension).contains(e->position());
        if (!edges.isEmpty() && !onLabel)
            setCursor(axial(edges.first().first) ? Qt::SizeHorCursor : Qt::SizeVerCursor);
        else
            setCursor(!dimension.isEmpty() ? Qt::PointingHandCursor : pan.available() ? Qt::OpenHandCursor : Qt::ArrowCursor);
        return;
    }
    dragTo(e->position(), e->modifiers());
}
void PartCanvas::dragTo(QPointF point, Qt::KeyboardModifiers modifiers)
{
    if (lastDragPos == point)
        return;
    lastDragPos = point;
    const auto delta = point - down;
    if (!moved)
    {
        if (std::hypot(delta.x(), delta.y()) < 3)
            return;
        for (const auto& candidate : candidates)
            if (axial(candidate.first) == (std::abs(delta.x()) >= std::abs(delta.y())))
            {
                dragKey = candidate.first;
                dragSide = candidate.second;
                break;
            }
        moved = true;
        pressedDimension.clear();
        Q_EMIT dragStarted();
    }
    setCursor(axial(dragKey) ? Qt::SizeHorCursor : Qt::SizeVerCursor);
    const auto change = axial(dragKey) ? -delta.x() / dragPixelsPerMm
                                       : -2 * dragSide * delta.y() / dragPixelsPerMm;
    const auto step = modifiers.testFlag(Qt::ControlModifier) ? .01
                      : modifiers.testFlag(Qt::ShiftModifier) ? .1
                                                                   : 1.;
    const auto value = constrainedValue(dragKey, baseline.n(dragKey) + std::round(change / step) * step, step);
    if (value != parameters.n(dragKey))
        Q_EMIT nominalDragged(dragKey, value);
}
void PartCanvas::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() == Qt::MiddleButton && pan.held)
    {
        pan.held = false;
        unsetCursor();
        return;
    }
    if (e->button() != Qt::LeftButton)
        return;
    if (dragging)
        dragTo(e->position(), e->modifiers());
    const auto dimension = pressedDimension;
    pressedDimension.clear();
    if (!dimension.isEmpty())
    {
        if (dragging)
        {
            dragging = false;
            releaseMouse();
            unsetCursor();
        }
        if (dimensionAt(e->position()) == dimension &&
            (e->position() - down).manhattanLength() < QApplication::startDragDistance())
            Q_EMIT editRequested(dimension);
        return;
    }
    if (!dragging)
    {
        if ((e->position() - down).manhattanLength() < QApplication::startDragDistance() &&
            dimensionAt(e->position()).isEmpty())
            Q_EMIT backgroundClicked();
        return;
    }
    const bool changed = moved;
    dragging = false;
    releaseMouse();
    unsetCursor();
    if (changed)
    {
        keepView();
        update();
        Q_EMIT dragFinished();
    }
}
void PartCanvas::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape && dragging)
    {
        const bool changed = moved;
        dragging = false;
        releaseMouse();
        parameters = baseline;
        pressedDimension.clear();
        unsetCursor();
        if (changed)
            Q_EMIT dragCancelled(baseline);
        update();
        return;
    }
    if (e->key() == Qt::Key_Escape)
    {
        pressedDimension.clear();
        if (pan.fitAll || pan.manual())
        {
            resetView();
            return;
        }
    }
    QWidget::keyPressEvent(e);
}
bool PartCanvas::event(QEvent* event)
{
    if (!pan.manual() && pan.available() && event->type() == QEvent::ToolTip)
    {
        QToolTip::showText(static_cast<QHelpEvent*>(event)->globalPos(),
                           tr("Сдвиг средней кнопкой мыши"), this);
        return true;
    }
    if (event->type() == QEvent::FontChange || event->type() == QEvent::DevicePixelRatioChange ||
        event->type() == QEvent::ContentsRectChange)
    {
        if (!pan.manual())
            fittedViewport = {};
        layoutDirty = true;
    }
    if (event->type() == QEvent::Leave || event->type() == QEvent::Hide || event->type() == QEvent::WindowDeactivate)
    {
        hoveredSize.clear();
        update();
    }
    if (event->type() == QEvent::UngrabMouse || event->type() == QEvent::WindowDeactivate ||
        event->type() == QEvent::Hide)
    {
        pan.held = false;
        pressedDimension.clear();
    }
    if ((event->type() == QEvent::UngrabMouse || event->type() == QEvent::WindowDeactivate ||
         event->type() == QEvent::Hide) &&
        dragging)
    {
        const bool changed = dragging && moved;
        dragging = false;
        releaseMouse();
        unsetCursor();
        if (changed)
        {
            keepView();
            update();
            Q_EMIT dragFinished();
        }
    }
    return QWidget::event(event);
}
void PartCanvas::wheelEvent(QWheelEvent* e)
{
    if (dragging || !pressedDimension.isEmpty() || !pan.zoomAt(*e, {originX, originY}, scale))
    {
        e->ignore();
        return;
    }
    hoveredSize.clear();
    revealSelection = false;
    layoutDirty = true;
    update();
    e->accept();
}
void PartCanvas::mouseDoubleClickEvent(QMouseEvent* e)
{
    if (e->button() == Qt::MiddleButton && !dragging)
    {
        resetView();
        unsetCursor();
        e->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(e);
}
PartView::PartView(QWidget* parent) : QWidget(parent)
{
    auto layout = new QHBoxLayout(this);
    layout->setSpacing(0);
    layout->setContentsMargins(0, 0, 0, 0);
    sizePanel = new DimensionPanel(this);
    for (const auto& d : dimensions())
        sizePanel->addRow(field(d.nominal));
    connect(sizePanel, &DimensionPanel::editRequested, this, &PartView::openDimension);
    connect(sizePanel, &DimensionPanel::numberEdited, this, &PartView::numberEdited);
    connect(sizePanel, &DimensionPanel::designationEdited, this, &PartView::designationEdited);
    connect(sizePanel, &DimensionPanel::editorOpened, this, &PartView::dimensionOpened);
    auto preview = new QWidget(this);
    auto previewLayout = new QGridLayout(preview);
    previewLayout->setContentsMargins(0, 0, 0, 0);
    views = new QStackedWidget(preview);
    canvas = new PartCanvas(views);
    layout->insertWidget(0, sizePanel);
    model = new Part3D(views);
    connect(canvas, &PartCanvas::backgroundClicked, sizePanel, &DimensionPanel::dismissEditor);
    connect(model, &Part3D::backgroundClicked, sizePanel, &DimensionPanel::dismissEditor);
    connect(sizePanel, &DimensionPanel::activeDimensionChanged, this, [this](const QString& key)
    {
        const auto surfaces = surfacesForSize(key);
        canvas->setSelection(key, surfaces);
        model->setHighlightedSurfaces(surfaces);
    });
    views->addWidget(canvas);
    views->addWidget(model);
    previewLayout->addWidget(views, 0, 0);
    toolbar = new DrawingToolbar({}, canvas, model, preview);
    connect(toolbar, &DrawingToolbar::modeChanged, views, &QStackedWidget::setCurrentIndex);
    connect(toolbar, &DrawingToolbar::tolerancesChanged, canvas, &PartCanvas::setShowTolerances);
    connect(views, &QStackedWidget::currentChanged, toolbar, &DrawingToolbar::selectMode);
    connect(views, &QStackedWidget::currentChanged, this,
            [this](int i)
            {
                if (i)
                    model->setParameters(validParameters);
            });
    connect(canvas, &PartCanvas::nominalDragged, this, &PartView::nominalDragged);
    connect(canvas, &PartCanvas::editRequested, this, &PartView::focusField);
    connect(canvas, &PartCanvas::dragStarted, this, &PartView::dragStarted);
    connect(canvas, &PartCanvas::dragFinished, this, &PartView::dragFinished);
    connect(canvas, &PartCanvas::dragCancelled, this, &PartView::dragCancelled);
    layout->addWidget(preview, 1);
    setParameters(parameters);
}
void PartView::setParameters(const Parameters& p)
{
    parameters = p;
    for (auto row : rows())
    {
        row->setParameters(p);
        row->setCaption(sleeveDimensionLabel(p, row->key).section(' ', 0, -2));
    }
    if (drawablePart(p))
        validParameters = p;
    const auto& dims = dimensions();
    toolbar->setDimensionOptions(std::any_of(dims.cbegin(), dims.cend(), [&](const Dimension& dim)
        { return validParameters.n(dim.lower) || validParameters.n(dim.upper); }));
    canvas->setParameters(validParameters);
    if (views->currentIndex() == 1 && !canvas->isDragging())
        model->setParameters(validParameters);
    if (auto* pane = dimensionPane())
        pane->setParameters(p);
}
void PartView::setErrors(const QVector<Error>& errors)
{
    for (auto row : rows())
    {
        bool bad = false;
        const auto& d = dimension(row->key);
        for (const auto& e : errors)
            if (e.field == row->key || e.field == d.lower || e.field == d.upper)
                bad = true;
        row->setError(bad);
    }
}
void PartView::focusField(const QString& key)
{
    for (auto* row : rows())
    {
        const auto& d = dimension(row->key);
        if (key != d.nominal && key != d.lower && key != d.upper)
            continue;
        openDimension(row->key);
        if (auto* pane = dimensionPane())
            pane->focusField(key == d.lower ? pane->lower : key == d.upper ? pane->upper : pane->nominal);
        return;
    }
}
void PartView::openDimension(const QString& key)
{
    auto* item = sizePanel->row(key);
    if (!item)
        return;
    sizePanel->showEditor(item, dimension(key), parameters);
}
} // namespace pf::ui
