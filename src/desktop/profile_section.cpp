#include "profile_section.h"
#include "core/geometry.h"
#include "core/planning.h"
#include "drawing.h"
#include "setup_drawing.h"
#include "section_dimensions.h"
#include "theme.h"
#include <QApplication>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>
#include <algorithm>
#include <cmath>

namespace pf::ui
{
namespace
{
double distanceTo(QLineF line, QPointF p)
{
    const auto d = line.p2() - line.p1();
    const auto t =
        std::clamp(QPointF::dotProduct(p - line.p1(), d) / std::max(.001, QPointF::dotProduct(d, d)), 0., 1.);
    return QLineF(p, line.p1() + d * t).length();
}
} // namespace
ProfileSection::ProfileSection(QWidget* parent) : QWidget(parent)
{
    setObjectName("profileSection");
    setMinimumHeight(210);
    setAccessibleName("Продольный чертёж детали");
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
}
void ProfileSection::showProfile(const TurningProfile& p)
{
    if (dragging)
        cancelDrag();
    if (p.firstEndLeft != profile.firstEndLeft)
        resetFit();
    if (!p.land(inspectedLand))
        inspectedLand.clear();
    profile = p;
    fitDirty = true;
    if (!profile.land(hoveredSize.section('/', 0, 0)) && hoveredSize != "total")
        hoveredSize.clear();
    update();
}
void ProfileSection::resetFit()
{
    pan.fitAll = false;
    fitDirty = true;
    retainView = false;
    fittedOutline.clear();
    pan.offset = {};
    zoomLimit = std::numeric_limits<double>::infinity();
    update();
}
void ProfileSection::setSurfacePicking(bool enabled)
{
    if (pickingSurface == enabled)
        return;
    pickingSurface = enabled;
    hoveredSize.clear();
    cancelDrag();
    unsetCursor();
    update();
}
void ProfileSection::layoutDimensions(const QFontMetrics& fm, const QVector<QPointF>& points, double span)
{
    auto measures = profileMeasures(profile, shared);
    const auto projections = sectionProjectionEdges(profile);
    const auto standard = dimensionSheetArea(size(), 1, fm, 1, contentsMargins().top());
    const auto above = dimensionSheetArea(size(), 1, fm, 1, contentsMargins().top(), true);
    fitDirty = false;
    const bool resized = fittedViewport != size();
    if (resized)
    {
        if (!fittedViewport.isEmpty())
            pan.fitAll = false;
        fittedViewport = size();
        zoomLimit = std::numeric_limits<double>::infinity();
        retainView = false;
        pan.offset = {};
        revealSelection = true;
    }
    detail = Detail::All;
    // The tools panel already provides Ø and L next to the selected surface.
    // On small panes use the space for picking edges, until an explicit fit.
    const bool omitForTable = surfaceTable && !pan.fitAll && (height() < 24 * fm.height() || width() < 30 * fm.height());
    if (omitForTable)
    {
        // Keep the witness points for SectionDimensions::fit.
        for (auto& m : measures)
            m.visible = false;
        shared = {};
    }
    const auto arrange = [&](QRectF header = {}) {
        const SectionDimensions annotations(measures, fm, tolerances && detail != Detail::Nominals,
                                            points, projections, detail == Detail::Land);
        if ((resized || fittedOutline != points) &&
            (!retainView || !annotations.fits({1, scale, origin}, pan.page)))
        {
            const auto full = standard.united(above);
            // Keep space for a second line of deviations and an extra length
            // row. Use this spare area before moving or shrinking the part.
            const double line = fm.size(0, QStringLiteral("0\n0")).height() - fm.height();
            const double side = std::min(full.width() * .1, line * (profile.inner.isEmpty() ? 2 : 4));
            // A repeated pattern already spans several rows. Keep its narrow
            // grooves legible instead of leaving two more empty rows on each side.
            const double rows = shared.lengths.isEmpty() ? std::min(full.height() * .1, 2 * line) : 0.;
            const auto padded = full.adjusted(side, rows, -side, -rows);
            pan.page = padded.isEmpty() ? full : padded;
            auto frame = annotations.fit(pan.page, zoomLimit, false, size());
            const auto visibleFraction = [&](const SectionFrame& candidate, const QRectF& page)
            {
                SectionPan trial;
                const auto marks = annotations.place(candidate, &trial.extent, size());
                const auto& bounds = trial.extent;
                if (bounds.isEmpty())
                    return 1.;
                trial.controls = pan.controls;
                trial.arrange(standard, above, marks, size(), header);
                const auto visible = page.intersected(trial.page).intersected(bounds);
                return visible.width() * visible.height() / (bounds.width() * bounds.height());
            };
            auto coverage = visibleFraction(frame, pan.page);
            // Avoid making a part tiny just to preserve optional whitespace.
            const auto small = [&] {
                return span * frame.scale < std::min(150., full.width() * .32);
            };
            if (coverage < 1. - 1.e-7 || small())
            {
                // Changing the fit on a shared diameter can split a column.
                // Try to keep that space even when vertical padding is tight.
                const double room = shared.diameters.isEmpty() ? 0. : std::min(side, 2 * line + 4.);
                const auto split = room ? full.adjusted(room, 0, -room, 0) : pan.page;
                const double margin = std::min(side, line + 2.);
                const auto single = full.adjusted(margin, 0, -margin, 0);
                for (const auto& wide : {split, single, full, standard, above})
                {
                    if (wide == pan.page || (coverage >= 1. - 1.e-7 && !small()))
                        continue;
                    const auto alternative = annotations.fit(wide, zoomLimit, false, size());
                    const auto alternativeCoverage = visibleFraction(alternative, wide);
                    if (alternativeCoverage > coverage + 1.e-7 ||
                        (small() && alternativeCoverage >= 1. - 1.e-7 && alternative.scale > frame.scale))
                    {
                        coverage = alternativeCoverage;
                        pan.page = wide;
                        frame = alternative;
                    }
                }
            }
            scale = frame.scale;
            origin = frame.origin;
        }
        layoutMarks = annotations.place({1, scale, origin}, &pan.extent, size());
        sheetScale = pan.arrange(standard, above, layoutMarks, size(), header);
    };
    commonLimits.clear();
    arrange();
    hintArea = QRectF(8, 2, width() - pan.controls.width() - 2 * DimensionTextGap - 8,
                      standard.top() - DimensionTextGap - 4);
    if (tolerances && pan.available())
    {
        commonLimits = collectCommonLimits(measures, fm, hintArea);
        if (!commonLimits.isEmpty())
            arrange(commonLimits.first().bounds.united(commonLimits.last().bounds));
    }
    // Keep an editable, full-size view when even the spare margins are
    // exhausted. An explicit "fit all" always keeps the complete sheet.
    const auto crowded = [&] {
        return pan.available() || span * scale < std::min(width() * .22, fm.height() * 6.);
    };
    if (!measures.isEmpty() && !pan.fitAll && !pan.controls.isEmpty() && crowded() && hintArea.width() >= fm.horizontalAdvance(tr("Допуски по наведению")))
    {
        if (!commonLimits.isEmpty())
        {
            commonLimits.clear();
            measures = profileMeasures(profile, shared);
        }
        if (tolerances && std::any_of(measures.cbegin(), measures.cend(), [](const auto& m) { return m.lower || m.upper; }))
        {
            detail = Detail::Nominals;
            arrange(hintArea);
        }
        if (crowded())
        {
            detail = Detail::Land;
            measures = profileMeasures(profile, shared, currentLand());
            arrange(hintArea);
        }
    }
    fittedOutline = points;
    Q_EMIT fitAvailabilityChanged(!pan.fitAll &&
                                  (omitForTable || detail != Detail::All || pan.available() || !commonLimits.isEmpty()));
}
QString ProfileSection::currentLand() const
{
    return profile.land(inspectedLand) ? inspectedLand : profile.outer.first().id;
}
void ProfileSection::drawDetailHint(QPainter& p) const
{
    if (detail == Detail::All)
        return;
    const auto fm = p.fontMetrics();
    p.setPen(muted());
    if (detail == Detail::Nominals)
    {
        const bool hover = !hoveredSize.isEmpty();
        const auto* land = profile.land(hover ? hoveredSize : selectedSize);
        if (land)
        {
            const bool diameter = hover ? hoveredDiameter : selectedDiameter;
            const auto& value = diameter ? land->diameter : land->length;
            auto label = measureDimensionLabel(fm, value.nominal, value.lower, value.upper, diameter, true);
            if (diameter)
            {
                label.diameter = false;
                label.bounds.setSize(label.bounds.size().transposed());
            }
            if (label.bounds.width() <= hintArea.width() && label.bounds.height() <= hintArea.height())
            {
                label.bounds.moveLeft(hintArea.left());
                label.bounds.moveCenter({label.bounds.center().x(), hintArea.center().y()});
                drawDimensionLabel(p, label);
                return;
            }
        }
        p.drawText(hintArea, Qt::AlignVCenter | Qt::AlignLeft, tr("Допуски по наведению"));
    }
    else
    {
        const auto text = inspectedLand.isEmpty() ? tr("Выберите участок") : profile.label(currentLand());
        p.drawText(hintArea, Qt::AlignVCenter | Qt::AlignLeft, fm.elidedText(text, Qt::ElideRight, int(hintArea.width())));
    }
}
void ProfileSection::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), paper());
    dimensions.clear();
    edges.clear();
    selectableEdges.clear();
    fixtureFaces.clear();
    if (fixture && drawableSetup(*fixture))
    {
        const auto c = fixturePreview ? *fixturePreview : calculate(*fixture);
        auto setup = fixtureSide == 0 ? firstSetupFixture(*fixture, c) : secondSetupFixture(*fixture, c);
        if (fixtureSide == 1)
        {
            setup.gripDiameter = c.softJawPocketDiameter;
            setup.gripLength = c.secondClampEnd - c.secondClampStart;
        }
        const auto bounds = QRectF(contentsRect().adjusted(8, 8, -8, -8));
        const auto viewport = fitSetup(bounds, *fixture, setup, SetupView::Fixture, true, nullptr, &c);
        drawSetup(p, bounds, *fixture, setup, fixtureField, SetupView::Fixture, viewport, &c);
        if (fixtureField == "drill")
        {
            drawCoordinateAxes(p, size(), viewport.zDirection);
            return;
        }
        const auto shape = profileOf(*fixture);
        for (const bool back : {false, true})
        {
            const bool left = shape.firstEndLeft != back;
            const double z = (back != setup.flipped) ? -c.targetLength : 0.;
            const auto faceRadius = [back](const QVector<Land>& chain, bool bore)
            {
                if (chain.isEmpty())
                    return 0.;
                const auto& end = back ? chain.last() : chain.first();
                return end.diameter.aim() / 2 + (bore ? 1 : -1) *
                       (back ? end.backChamfer : end.frontChamfer).radial;
            };
            const double outer = faceRadius(shape.outer, false);
            const double inner = faceRadius(shape.inner, true);
            for (const int sign : {-1, 1})
            {
                const QLineF face(viewport.map(z, sign * inner), viewport.map(z, sign * outer));
                fixtureFaces.append({left, face});
                if (hoveredFace == left)
                {
                    p.setPen(QPen(accentColor(), 1.5));
                    p.drawLine(face);
                }
            }
        }
        if (setup.flipped && setup.gripLength == 0 && c.availableSecondGrip > 0)
        {
            const auto& land = shape.outer.at(c.firstGripLand);
            const double begin = shape.span(land.id).first + land.frontChamfer.axial - c.targetLength;
            p.setPen(QPen(accentColor(), 1.5));
            for (const int sign : {1, -1})
            {
                const double radius = sign * land.diameter.aim() / 2;
                p.drawLine(viewport.map(begin, radius), viewport.map(begin + c.availableSecondGrip, radius));
            }
        }
        drawCoordinateAxes(p, size(), viewport.zDirection);
        return;
    }
    if (profile.outer.isEmpty())
        return;
    const auto outline = profileOutline(profile);
    double maxR = 0;
    for (const auto& pt : outline.points)
        maxR = std::max(maxR, pt.y());
    const auto total = profile.total();
    if (total <= 0 || maxR <= 0)
        return;
    constexpr int direction = 1;
    drawCoordinateAxes(p, size(), direction);
    if (!dragging && (fitDirty || fittedViewport != size()))
        layoutDimensions(p.fontMetrics(), outline.points, std::max(total, maxR * 2));
    for (const auto& note : commonLimits)
        drawDimensionLabel(p, note);
    drawDetailHint(p);
    if (revealSelection && !dragging)
    {
        for (const auto& mark : layoutMarks)
            if (!selectedSize.isEmpty() && mark.id == shared.displayed(selectedSize, selectedDiameter) &&
                (mark.text.diameter && !mark.radialLength) == selectedDiameter)
                pan.reveal(mark.caption);
        revealSelection = false;
    }
    if (pan.available())
        p.setClipRect(pan.page);
    p.translate(pan.offset);
    p.scale(sheetScale, sheetScale);
    QPainterPath material;
    for (int side : {-1, 1})
    {
        QPainterPath wall;
        const auto& first = outline.points.first();
        wall.moveTo(sheetPoint(first.x(), side * first.y()));
        for (const auto& pt : outline.points)
            wall.lineTo(sheetPoint(pt.x(), side * pt.y()));
        wall.closeSubpath();
        material.addPath(wall);
    }
    for (const auto* chain : {&profile.outer, &profile.inner})
    {
        double start = 0;
        for (const auto& land : *chain)
        {
            const double end = start + land.length.nominal, radius = land.diameter.nominal / 2;
            for (int side : {-1, 1})
            {
                edges.append({land.id,
                              true,
                              {sheetPoint(-start - land.frontChamfer.axial, side * radius),
                               sheetPoint(-end + land.backChamfer.axial, side * radius)},
                              {},
                              side});
                const auto index = &land - chain->constData();
                if (profile.derivedBoreLength(land.id))
                    continue;
                const bool startEdge = chain == &profile.inner && index > profile.derivedBoreIndex();
                const auto neighbor = startEdge ? index - 1 : index + 1;
                const double boundary = startEdge ? start : end;
                double nextRadius = 0;
                if (neighbor >= 0 && neighbor < chain->size())
                    nextRadius = chain->at(neighbor).diameter.nominal / 2;
                else if (!profile.inner.isEmpty())
                    nextRadius = profile.inner.last().diameter.nominal / 2;
                edges.append({land.id,
                              false,
                              {sheetPoint(-boundary, side * radius), sheetPoint(-boundary, side * nextRadius)},
                              {},
                              startEdge ? -1 : 1});
            }
            start = end;
        }
    }
    drawHatching(p, material, origin, sectionHatchPitch(material.boundingRect().size()));
    auto marks = layoutMarks;
    MeasureGroups preview;
    if (dragging && edge)
    {
        auto measures = profileMeasures(profile, preview, detail == Detail::Land ? edge->id : QString{});
        if (!commonLimits.isEmpty())
            collectCommonLimits(measures, p.fontMetrics(), hintArea);
        const bool limits = tolerances && detail != Detail::Nominals;
        // Keep the datum and scale, but project every witness from the live outline.
        const SectionDimensions annotations(measures, p.fontMetrics(), limits, outline.points,
                                            sectionProjectionEdges(profile), detail == Detail::Land);
        marks = annotations.place({1, scale, origin}, nullptr, size(), baseline.total());
    }
    const auto& groups = dragging ? preview : shared;
    const auto active = groups.displayed(selectedSize, selectedDiameter);
    for (auto& mark : marks)
    {
        if (mark.id.isEmpty()) // The calculated span of a pattern is a reference dimension.
            continue;
        const bool dia = mark.text.diameter && !mark.radialLength;
        mark.text.emphasis = dimensionEmphasis(mark.id == active && dia == selectedDiameter,
                                               mark.id == hoveredSize && dia == hoveredDiameter);
        dimensions.append({mark.id, dia, mark.line, mark.caption, 1, mark.stroke()});
    }
    SectionLinework linework;
    QVector<Target> bevelEdges;
    const auto device = p.deviceTransform();
    const auto toSheet = device.inverted();
    const double outlineWidth = std::max(1.5, 1. / device.m11());
    linework.contourWidth = outlineWidth;
    // At small scales an edge centred between device pixels fades into two partial pixels.
    // Align both colours identically so selecting a face changes only its colour.
    const auto outlinePoint = [&](double z, double r)
    {
        const auto point = sheetPoint(z, r);
        if (outlineWidth * device.m11() >= 2.)
            return point;
        const auto pixel = device.map(point);
        return toSheet.map(QPointF(std::floor(pixel.x()) + .5, std::floor(pixel.y()) + .5));
    };
    for (int side : {-1, 1})
        for (qsizetype i = 0; i < outline.points.size(); ++i)
        {
            if (outline.surfaces[i].isEmpty())
                continue;
            const auto a = outline.points[i], b = outline.points[(i + 1) % outline.points.size()];
            const auto surface = outline.selectableSurface(i);
            if (a.x() != b.x() && a.y() != b.y())
                bevelEdges.append({surface, false, {sheetPoint(a.x(), side * a.y()), sheetPoint(b.x(), side * b.y())}, {}});
            if (pickingSurface && !surface.isEmpty())
                selectableEdges.append({surface, {projectPoint(a.x(), side * a.y()), projectPoint(b.x(), side * b.y())}});
            const bool hoverFaces = hoveredSize == "total" ||
                (!hoveredDiameter && profile.outer.size() == 1 && profile.outer.first().id == hoveredSize);
            const bool hovered = !hoveredSize.isEmpty() &&
                (hoverFaces ? (surface == "front" || surface == "back") : groups.displayed(surface, hoveredDiameter) == hoveredSize);
            const bool local = detail == Detail::Land && !inspectedLand.isEmpty() && surface == inspectedLand;
            auto& path = local || highlightedSurfaces.contains(outline.surfaces[i]) ? linework.selected
                         : hovered ? linework.hovered : linework.contour;
            path.moveTo(outlinePoint(a.x(), side * a.y()));
            path.lineTo(outlinePoint(b.x(), side * b.y()));
        }
    for (const auto& face : sectionProjectionEdges(profile))
    {
        linework.projections.moveTo(sheetPoint(face.x1(), face.y1()));
        linework.projections.lineTo(sheetPoint(face.x2(), face.y2()));
    }
    auto zLabel = origin + QPointF(direction * 17, -8);
    if (direction < 0)
        zLabel.rx() -= p.fontMetrics().horizontalAdvance("Z0");
    dimensions.append(bevelEdges);
    const auto back = sheetPoint(-total, 0);
    paintSectionDimensions(p, marks, material, linework, {std::min(origin.x(), back.x()) - 18, origin.y(),
                                      std::max(origin.x(), back.x()) + 18, origin.y()}, scale);
    drawWorkOrigin(p, origin);
    p.setPen(ink());
    // Extension lines of small bores can pass through the datum lettering.
    p.fillRect(QRectF(p.fontMetrics().tightBoundingRect("Z0")).translated(zLabel).adjusted(-2, -2, 2, 2), paper());
    p.drawText(zLabel, "Z0");
}

QLineF ProfileSection::dimensionLine(const QString& id, bool diameter) const
{
    const auto label = shared.displayed(id, diameter);
    for (const auto& d : dimensions)
        if (d.id == label && d.diameter == diameter)
            return QLineF(d.line.p1() * sheetScale + pan.offset, d.line.p2() * sheetScale + pan.offset);
    return {};
}
QRectF ProfileSection::dimensionBounds(const QString& id, bool diameter) const
{
    const auto label = shared.displayed(id, diameter);
    for (const auto& d : dimensions)
        if (d.id == label && d.diameter == diameter)
            return QRectF(d.label.topLeft() * sheetScale + pan.offset, d.label.size() * sheetScale);
    return {};
}
std::optional<ProfileSection::Target> ProfileSection::dimensionAt(QPointF p) const
{
    if (pan.available() && !pan.page.contains(p))
        return {};
    p = (p - pan.offset) / sheetScale;
    for (const auto& d : dimensions)
        if (d.label.contains(p))
            return d;
    const Target* nearest = nullptr;
    double best = 5;
    for (const auto& d : dimensions)
    {
        const auto distance = distanceTo(d.stroke.isNull() ? d.line : d.stroke, p) * sheetScale;
        if (distance < best)
        {
            nearest = &d;
            best = distance;
        }
    }
    return nearest ? std::optional(*nearest) : std::nullopt;
}
std::optional<ProfileSection::Target> ProfileSection::edgeAt(QPointF p) const
{
    if (pan.available() && !pan.page.contains(p))
        return {};
    p = (p - pan.offset) / sheetScale;
    std::optional<Target> hit;
    double nearest = 8;
    for (const auto& e : edges)
    {
        const double d = distanceTo(e.line, p) * sheetScale;
        if (e.line.length() > .2 && d < nearest)
        {
            hit = e;
            nearest = d;
        }
    }
    return hit;
}
QString ProfileSection::surfaceAt(QPointF point) const
{
    if (pan.available() && !pan.page.contains(point))
        return {};
    const auto dimension = dimensionAt(point);
    const auto surface = dimension ? dimension->id.section('/', 0, 0) : QString{};
    if (dimension && dimension->label.contains((point - pan.offset) / sheetScale))
        return profile.land(surface) ? surface : QString{};
    QString nearest;
    double distance = 5.;
    for (const auto& [id, line] : selectableEdges)
    {
        const auto d = distanceTo(line, point);
        if (d < distance)
        {
            distance = d;
            nearest = id;
        }
    }
    if (nearest.isEmpty() && dimension && profile.land(surface))
        return surface;
    return nearest;
}
QString ProfileSection::landAt(QPointF p, bool forLength) const
{
    if (pan.available() && !pan.page.contains(p))
        return {};
    const auto at = [&](const QVector<Land>& chain) -> const Land*
    {
        double z = 0;
        for (const auto& land : chain)
        {
            const auto end = z - land.length.nominal, r = land.diameter.nominal / 2;
            if (QRectF(projectPoint(z, r), projectPoint(end, -r)).normalized().contains(p))
                return &land;
            z = end;
        }
        return nullptr;
    };
    const auto* bore = at(profile.inner);
    if (forLength && choosingBore)
        return bore && !profile.derivedBoreLength(bore->id) ? bore->id : QString{};
    if (bore)
        return forLength ? QString{} : bore->id;
    const auto* land = at(profile.outer);
    return land ? land->id : QString{};
}
QString ProfileSection::detailAt(QPointF point, const std::optional<Target>& dimension) const
{
    if (detail != Detail::Land || choosingLengthLand)
        return {};
    const auto pos = (point - pan.offset) / sheetScale;
    if (dimension && (dimension->label.contains(pos) || distanceTo(dimension->stroke, pos) * sheetScale <= 2))
        return {};
    return landAt(point);
}
std::optional<bool> ProfileSection::fixtureFaceAt(QPointF point) const
{
    double nearest = 7.;
    std::optional<bool> hit;
    for (const auto& [left, face] : fixtureFaces)
    {
        const auto distance = distanceTo(face, point);
        if (distance < nearest)
        {
            nearest = distance;
            hit = left;
        }
    }
    return hit;
}
void ProfileSection::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::MiddleButton && !fixture && pan.available() && !dragging)
    {
        pan.held = true;
        pan.heldAt = e->position();
        setCursor(Qt::ClosedHandCursor);
        return;
    }
    if (e->button() != Qt::LeftButton)
        return;
    setFocus(Qt::MouseFocusReason);
    lastDragPos = down = e->position();
    if (fixture)
    {
        pressedFace = fixtureFaceAt(down);
        return;
    }
    if (pickingSurface)
    {
        pressedLand = surfaceAt(down);
        return;
    }
    pressedDimension = choosingLengthLand ? std::nullopt : dimensionAt(down);
    pressedLand = choosingLengthLand ? landAt(down, true) : detailAt(down, pressedDimension);
    if (!pressedLand.isEmpty())
        pressedDimension.reset();
    edge = choosingLengthLand || !dragAllowed ? std::nullopt : edgeAt(down);
    // The arrow tip and its physical edge can share a pixel. A click still opens
    // the dimension, while a drag starting on the actual contour edits that edge.
    const auto sheetDown = (down - pan.offset) / sheetScale;
    if (edge && pressedDimension && (pressedDimension->id.contains('/') || pressedDimension->label.contains(sheetDown) ||
        distanceTo(edge->line, sheetDown) * sheetScale > 2))
        edge.reset();
    if (edge)
    {
        baseline = profile;
        dragPixelsPerMm = scale * sheetScale;
    }
}
void ProfileSection::mouseMoveEvent(QMouseEvent* e)
{
    const auto point = e->position();
    if (pan.held)
    {
        pan.offset += point - pan.heldAt;
        pan.heldAt = point;
        pan.constrain();
        update();
        return;
    }
    if (fixture)
    {
        const auto hit = fixtureFaceAt(point);
        if (hoveredFace != hit)
        {
            hoveredFace = hit;
            update();
        }
        setCursor(hit ? Qt::PointingHandCursor : Qt::ArrowCursor);
        return;
    }
    if (pickingSurface)
    {
        setCursor(surfaceAt(point).isEmpty() ? Qt::ArrowCursor : Qt::PointingHandCursor);
        return;
    }
    if (!e->buttons().testFlag(Qt::LeftButton))
    {
        const auto dimension = choosingLengthLand ? std::nullopt : dimensionAt(point);
        const auto local = detailAt(point, dimension);
        const QString id = local.isEmpty() && dimension ? dimension->id : local;
        const bool diameter = local.isEmpty() && dimension && dimension->diameter;
        if (id != hoveredSize || diameter != hoveredDiameter)
        {
            hoveredSize = id;
            hoveredDiameter = diameter;
            update();
        }
        if (choosingLengthLand)
        {
            setCursor(landAt(point, true).isEmpty() ? Qt::ArrowCursor : Qt::PointingHandCursor);
            return;
        }
        const auto hit = dragAllowed ? edgeAt(point) : std::nullopt;
        const auto sheetPos = (point - pan.offset) / sheetScale;
        if (hit && ((!dimension && local.isEmpty()) || ((!dimension || !dimension->label.contains(sheetPos)) &&
                                                         distanceTo(hit->line, sheetPos) * sheetScale <= 2)))
            setCursor(hit->diameter ? Qt::SizeVerCursor : Qt::SizeHorCursor);
        else
            setCursor(!id.isEmpty() ? Qt::PointingHandCursor : pan.available() ? Qt::OpenHandCursor : Qt::ArrowCursor);
        return;
    }
    if (edge)
        dragTo(point, e->modifiers());
}
void ProfileSection::dragTo(QPointF point, Qt::KeyboardModifiers modifiers)
{
    if (lastDragPos == point)
        return;
    lastDragPos = point;
    const double offset =
        edge->diameter ? down.y() - point.y() : down.x() - point.x();
    if (!dragging && std::abs(offset) < std::min(4, QApplication::startDragDistance()))
        return;
    dragging = true;
    const double delta = edge->side * offset * (edge->diameter ? 2 : 1);
    const auto* start = baseline.land(edge->id);
    const auto* current = profile.land(edge->id);
    if (!start || !current)
        return;
    const auto value = [&](const Land* l) { return (edge->diameter ? l->diameter : l->length).nominal; };
    const double step = modifiers.testFlag(Qt::ControlModifier) ? .01
                        : modifiers.testFlag(Qt::ShiftModifier) ? .1
                                                                : 1.;
    const double change = std::round(delta / dragPixelsPerMm / step);
    const auto requested = roundTo(value(start) + change * step);
    if (requested == value(current))
        return;
    auto candidate = baseline.movedEdge(edge->id, edge->diameter, requested);
    if (!candidate)
    {
        // A fast move can cross a shoulder in one event. Stop at the last valid grid point.
        qint64 low = 0, high = qint64(std::abs(change));
        const double direction = std::copysign(step, change);
        while (low < high)
        {
            const auto middle = (low + high + 1) / 2;
            auto trial = baseline.movedEdge(edge->id, edge->diameter, roundTo(value(start) + middle * direction));
            if (trial)
            {
                low = middle;
                candidate = std::move(trial);
            }
            else
                high = middle - 1;
        }
        if (!low)
            candidate = baseline;
    }
    if (value(candidate->land(edge->id)) == value(current))
        return;
    profile = std::move(*candidate);
    Q_EMIT sizePreviewed(profile);
    update();
}
QString ProfileSection::editTarget(const Target& target) const
{
    // A group label keeps the individual row chosen in the editor.
    if (selectedDiameter == target.diameter && shared.displayed(selectedSize, selectedDiameter) == target.id)
        return selectedSize;
    return target.id;
}
void ProfileSection::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() == Qt::MiddleButton && pan.held)
    {
        pan.held = false;
        unsetCursor();
        return;
    }
    if (e->button() != Qt::LeftButton)
        return;
    const auto point = e->position();
    if (fixture)
    {
        const auto hit = fixtureFaceAt(point);
        const auto pressed = pressedFace;
        pressedFace.reset();
        if (pressed && hit == pressed && (point - down).manhattanLength() < QApplication::startDragDistance())
            Q_EMIT firstEndPicked(*pressed);
        return;
    }
    if (pickingSurface)
    {
        const auto id = pressedLand;
        pressedLand.clear();
        if (!id.isEmpty() && (point - down).manhattanLength() < QApplication::startDragDistance() && surfaceAt(point) == id)
            Q_EMIT surfacePicked(id, e->modifiers());
        return;
    }
    if (edge)
        dragTo(point, e->modifiers());
    const auto target = edge;
    const auto dimension = pressedDimension;
    edge.reset();
    pressedDimension.reset();
    if (dragging && target)
    {
        dragging = false;
        fitDirty = true;
        retainView = true;
        zoomLimit = dragPixelsPerMm / sheetScale;
        // A short drag stays anchored like a live numeric adjustment. If its
        // last pixel moves a label outside the page, panning keeps it reachable.
        if (QLineF(down, point).length() <= 8)
            fittedOutline = profileOutline(profile).points;
        const auto* l = profile.land(target->id);
        if (l)
            Q_EMIT sizeCommitted(target->id, target->diameter,
                                 target->diameter ? l->diameter.nominal : l->length.nominal);
    }
    else if ((point - down).manhattanLength() < QApplication::startDragDistance())
    {
        const auto up = choosingLengthLand ? std::nullopt : dimensionAt(point);
        if (dimension && up && up->id == dimension->id && up->diameter == dimension->diameter)
            Q_EMIT dimensionRequested(editTarget(*up), up->diameter);
        else if (choosingLengthLand && pressedLand == landAt(point, true))
            Q_EMIT lengthLandPicked(pressedLand);
        else if (!choosingLengthLand && !pressedLand.isEmpty() && pressedLand == landAt(point))
        {
            inspectedLand = pressedLand;
            fitDirty = true;
        }
        else if (!choosingLengthLand && !dimension && !up && !target && pressedLand.isEmpty())
            Q_EMIT backgroundClicked();
    }
    pressedLand.clear();
    update();
}
void ProfileSection::cancelDrag()
{
    pan.held = false;
    if (dragging)
    {
        profile = baseline;
        dragging = false;
        Q_EMIT sizePreviewed(profile);
        update();
    }
    edge.reset();
    pressedDimension.reset();
    pressedLand.clear();
    pressedFace.reset();
}
void ProfileSection::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape && (edge || pressedDimension || !pressedLand.isEmpty()))
        cancelDrag();
    else if (e->key() == Qt::Key_Escape && pan.fitAll)
        resetFit();
    else
        QWidget::keyPressEvent(e);
}
bool ProfileSection::event(QEvent* e)
{
    if (e->type() == QEvent::ToolTip && !fixture && !pickingSurface && !choosingLengthLand)
    {
        const auto* help = static_cast<QHelpEvent*>(e);
        const auto target = dimensionAt(help->pos());
        const auto point = (QPointF(help->pos()) - pan.offset) / sheetScale;
        if (!target && (!pan.available() || pan.page.contains(help->pos())))
            for (const auto& mark : layoutMarks)
                if (mark.id.isEmpty() && mark.caption.contains(point))
                {
                    QToolTip::showText(help->globalPos(), tr("* Расстояние от начала первой до начала последней канавки, для справки.\n"
                                                             "Шаг = ширина канавки + ширина пояска."), this);
                    return true;
                }
        if (detail != Detail::All && hintArea.contains(help->pos()))
        {
            QToolTip::showText(help->globalPos(), tr("Чтобы увидеть все размеры с отклонениями, выберите\n"
                                                     "«Вписать все размеры»."), this, hintArea.toRect());
            return true;
        }
        if (target && shared.hasAliases(target->id, target->diameter))
        {
            const auto title = profile.label(editTarget(*target));
            QToolTip::showText(help->globalPos(), tr("Общий размер. Щелчок откроет «%1».\n"
                                                     "Чтобы изменить другой участок, выберите его слева.").arg(title.toHtmlEscaped()), this);
            return true;
        }
        const auto local = detailAt(help->pos(), target);
        const auto id = target && local.isEmpty() ? target->id : local;
        if (const auto* land = profile.land(id))
        {
            QToolTip::showText(help->globalPos(), profile.label(id).toHtmlEscaped() + '\n' +
                               surfaceDimensions(profile, *land, tolerances), this,
                               QRect(help->pos() - QPoint(2, 2), QSize(5, 5)));
            return true;
        }
    }
    if (!fixture && pan.available() && e->type() == QEvent::ToolTip)
    {
        auto* help = static_cast<QHelpEvent*>(e);
        if (!pickingSurface || surfaceAt(help->pos()).isEmpty())
        {
            QToolTip::showText(help->globalPos(), tr("Сдвиг средней кнопкой мыши"), this);
            return true;
        }
    }
    if (fixture && e->type() == QEvent::ToolTip)
    {
        const auto* help = static_cast<QHelpEvent*>(e);
        const auto hit = fixtureFaceAt(help->pos());
        if (hit)
            QToolTip::showText(help->globalPos(), faceHints[*hit].toHtmlEscaped(), this);
        else
            QToolTip::hideText();
        return true;
    }
    if (pickingSurface && e->type() == QEvent::ToolTip)
    {
        const auto* help = static_cast<QHelpEvent*>(e);
        const auto id = surfaceAt(help->pos());
        if (!id.isEmpty())
            QToolTip::showText(help->globalPos(), profile.label(id).toHtmlEscaped(), this);
        else
            QToolTip::hideText();
        return true;
    }
    if (e->type() == QEvent::FontChange || e->type() == QEvent::ContentsRectChange ||
        e->type() == QEvent::DevicePixelRatioChange)
    {
        fittedOutline.clear();
        fitDirty = true;
    }
    if (e->type() == QEvent::Leave || e->type() == QEvent::Hide || e->type() == QEvent::WindowDeactivate)
    {
        hoveredSize.clear();
        hoveredFace.reset();
        update();
    }
    if (e->type() == QEvent::Hide || e->type() == QEvent::UngrabMouse || e->type() == QEvent::WindowDeactivate)
        cancelDrag();
    return QWidget::event(e);
}
} // namespace pf::ui
