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
#include <QWheelEvent>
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
    profile = p;
    fitDirty = true;
    if (!profile.land(hoveredSize.section('/', 0, 0)) && hoveredSize != "total")
        hoveredSize.clear();
    update();
}
void ProfileSection::resetFit()
{
    pan.reset();
    fitDirty = true;
    retainView = false;
    fittedOutline.clear();
    zoomLimit = std::numeric_limits<double>::infinity();
    update();
}
void ProfileSection::setDimensionMode(DimensionMode mode)
{
    if (!pan.setDimensionMode(mode))
        return;
    hoveredSize.clear();
    revealSelection = false;
    if (!pan.manual() && (mode != DimensionMode::Hidden || pan.factor != 1.))
        fittedOutline.clear();
    fitDirty = true;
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
        if (pan.manual())
            pan.recenter(fittedViewport, size());
        else
        {
            pan.offset = {};
            revealSelection = true;
        }
        fittedViewport = size();
        zoomLimit = std::numeric_limits<double>::infinity();
        retainView = false;
    }
    const double readableSpan = SectionPan::readableSpan(fm.height());
    pan.prepareZoom(origin, scale, readableSpan / span);
    const bool hidden = pan.dimensions == DimensionMode::Hidden;
    const bool wasSelected = !hidden && selectionOnly();
    // Compact auto-fit enlarged the contour using the space freed by the labels.
    // Keep that layout while navigating the same pane. A zoom-only reduction
    // must instead be reversible as soon as the contour is large enough.
    const bool keepCompact = detail == Detail::Compact && pan.manual() && !resized;
    detail = Detail::All;
    // The tools panel already provides Ø and L next to the selected surface.
    // On small panes use the space for picking edges, until an explicit fit.
    const bool omitForTable = surfaceTable && !hidden && !pan.showAllDimensions() &&
                              (height() < 24 * fm.height() || width() < 30 * fm.height());
    if (hidden || omitForTable)
    {
        // Keep the witness points for SectionDimensions::fit.
        for (auto& m : measures)
            m.visible = false;
        shared = {};
    }
    // Labels keep their screen size as the contour shrinks. Recheck density
    // on zoom-out, but let the user zoom into an explicit overview intact.
    const bool automatic = !hidden && !pan.showAllDimensions() && !omitForTable;
    const bool mayCollapse = automatic && !pan.controls.isEmpty() &&
                             (!pan.manual() || resized || wasSelected || pan.zoomedOut(scale));
    if (mayCollapse && (keepCompact || width() < 32 * fm.height() || height() < 22 * fm.height()) &&
        std::count_if(measures.cbegin(), measures.cend(), [](const auto& m) { return m.visible; }) >= 8)
    {
        detail = Detail::Compact;
        commonLimits.clear();
        shared = {};
        layoutSelected(fm, points, wasSelected && retainView && fittedOutline == points);
        fittedOutline = points;
        Q_EMIT fitAvailabilityChanged(true);
        return;
    }
    const auto arrange = [&](QRectF header = {}) {
        const SectionDimensions annotations(measures, fm, tolerances && detail != Detail::Nominals,
                                            points, projections);
        if (!pan.manual() && (resized || wasSelected || fittedOutline != points) &&
            (!retainView || !annotations.fits({1, scale, origin}, pan.page)))
        {
            const auto full = SectionPan::initialArea(standard.united(above));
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
            if (pan.dimensions == DimensionMode::Always && span * scale < readableSpan)
            {
                const auto minimum = readableSpan / span;
                origin.rx() += profile.total() * (minimum - scale) / 2.;
                scale = minimum;
            }
            if (pan.showAllDimensions())
            {
                // In overview, leave a reserve for an added deviation on
                // either side before giving the wider margin to the part.
                QRectF bounds;
                annotations.place(frame, &bounds, size());
                const double room = std::min(side, (full.width() - bounds.width()) / 2.);
                if (room > 0.)
                    origin.rx() += std::max(full.left() + room - bounds.left(), 0.)
                                 - std::max(bounds.right() + room - full.right(), 0.);
            }
        }
        layoutMarks = annotations.place({1, scale, origin}, &pan.extent, size());
        pan.arrange(standard, above, layoutMarks, size(), header);
    };
    commonLimits.clear();
    arrange();
    hintArea = QRectF(8, 2, width() - pan.controls.width() - 2 * DimensionTextGap - 8,
                      standard.top() - DimensionTextGap - 4);
    if (automatic && tolerances && pan.available() && !pan.manual())
    {
        commonLimits = collectCommonLimits(measures, fm, hintArea);
        if (!commonLimits.isEmpty())
            arrange(commonLimits.first().bounds.united(commonLimits.last().bounds));
    }
    // Keep an editable, full-size view when even the spare margins are
    // exhausted. An explicit "fit all" always keeps the complete sheet.
    const auto crowded = [&] {
        return !pan.manual() && (pan.available() || span * scale < std::min(width() * .22, fm.height() * 6.));
    };
    if (!measures.isEmpty() && automatic && !pan.controls.isEmpty() && crowded() &&
        hintArea.width() >= fm.horizontalAdvance(tr("Допуски по наведению")))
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
    }
    const bool tooSmall = layoutMarks.size() >= 8 && span * scale < std::min(width() * .46, readableSpan);
    if (mayCollapse && (tooSmall || crowded()))
    {
        detail = pan.manual() ? Detail::ZoomedOut : Detail::Compact;
        commonLimits.clear();
        shared = {};
        layoutSelected(fm, points);
    }
    fittedOutline = points;
    Q_EMIT fitAvailabilityChanged(!pan.fitAll &&
                                  (omitForTable || detail != Detail::All || pan.available() || !commonLimits.isEmpty()));
}
QVector<SectionDimension> ProfileSection::selectedMeasures(const QString& id, bool diameter) const
{
    // Do not merge identical grooves. A row belongs to one physical edge.
    MeasureGroups unused;
    auto measures = profileMeasures(profile, unused, true);
    for (auto& m : measures)
    {
        const bool dia = m.kind == SectionMeasure::OuterDiameter || m.kind == SectionMeasure::BoreDiameter;
        m.visible = !id.isEmpty() && m.id == id && dia == diameter;
    }
    return measures;
}

void ProfileSection::layoutSelected(const QFontMetrics& fm, const QVector<QPointF>& points, bool keepFrame)
{
    selectionDirty = false;
    const auto standard = dimensionSheetArea(size(), 1, fm, 1, contentsMargins().top());
    const auto above = dimensionSheetArea(size(), 1, fm, 1, contentsMargins().top(), true);
    const auto full = standard.united(above);
    if (!keepFrame && !pan.manual())
    {
        // Reserve room once for any single label. Changing rows must not move
        // the datum, even when switching from a length to an outside diameter.
        const double x = std::min(4.5 * fm.height(), full.width() * .21);
        const double y = std::min(3.75 * fm.height(), full.height() * .22);
        const auto box = full.adjusted(x, y, -x, -y);
        const auto bounds = QPolygonF(points).boundingRect();
        const double length = profile.total();
        scale = std::min({zoomLimit, std::max(1., box.width()) / length,
                          std::max(1., box.height()) / (2 * bounds.bottom())});
        origin = box.center() + QPointF(length * scale / 2, 0);
    }
    const SectionDimensions selected(selectedMeasures(selectedSize, selectedDiameter), fm, tolerances,
                                     points, sectionProjectionEdges(profile), true);
    layoutMarks = selected.place({1, scale, origin}, &pan.extent, size());
    if (!pan.manual())
        pan.offset = {};
    pan.arrange(standard, above, layoutMarks, size());
}
void ProfileSection::drawDetailHint(QPainter& p) const
{
    if (detail != Detail::Nominals)
        return;
    const auto fm = p.fontMetrics();
    p.setPen(muted());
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
            const double inner = shape.blind && back != shape.firstEndLeft ? 0. : faceRadius(shape.inner, true);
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
    if (!dragging && (fitDirty || fittedViewport != size()))
        layoutDimensions(p.fontMetrics(), outline.points, std::max(total, maxR * 2));
    else if (!dragging && selectionOnly() && selectionDirty)
        layoutSelected(p.fontMetrics(), outline.points, true);
    for (const auto& note : commonLimits)
        drawDimensionLabel(p, note);
    drawDetailHint(p);
    auto marks = layoutMarks;
    MeasureGroups preview;
    const bool showDimensions = pan.dimensions != DimensionMode::Hidden;
    const bool liveDrag = showDimensions && dragging && edge && (!selectionOnly() || outline.points != fittedOutline);
    if (liveDrag)
    {
        auto measures = selectionOnly() ? selectedMeasures(edge->id, edge->diameter) : profileMeasures(profile, preview);
        if (!commonLimits.isEmpty())
            collectCommonLimits(measures, p.fontMetrics(), hintArea);
        const bool limits = tolerances && detail != Detail::Nominals;
        // Keep the datum and scale, but project every witness from the live outline.
        const SectionDimensions annotations(measures, p.fontMetrics(), limits, outline.points,
                                            sectionProjectionEdges(profile), selectionOnly());
        marks = annotations.place({1, scale, origin}, nullptr, size(), baseline.total());
    }
    // Locate radius leaders before translating the sheet, just as for linear dimensions.
    QVector<RadiusCallout> radii;
    if (showDimensions && (!surfaceTable || !marks.isEmpty()) && (!selectionOnly() || !liveDrag))
    {
        if (profile.hasBoreArc())
            layoutBoreRadius(radii, p.fontMetrics(), marks);
        layoutFillet(radii, p.fontMetrics(), marks);
    }
    if (revealSelection && !dragging)
    {
        for (const auto& mark : layoutMarks)
            if (!selectedSize.isEmpty() && mark.id == shared.displayed(selectedSize, selectedDiameter) &&
                (mark.text.diameter && !mark.radialLength) == selectedDiameter)
                pan.reveal(mark.caption);
        for (const auto& radius : radii)
            if (radius.id == selectedSize)
                pan.reveal(radius.box.united(QRectF(radius.tip, radius.elbow).normalized()));
        revealSelection = false;
    }
    p.save();
    pan.apply(p);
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
        double start = chain == &profile.inner && profile.blind && profile.firstEndLeft
                         ? profile.total() - profile.boreDepth() : 0.;
        for (const auto& land : *chain)
        {
            const double end = start + land.length.nominal, radius = land.diameter.nominal / 2;
            const double frontR = &land == &chain->last() ? land.shoulderRadius : 0.;
            const double backR = &land == &chain->first() ? land.shoulderRadius : 0.;
            for (int side : {-1, 1})
            {
                edges.append({land.id,
                              true,
                              {sheetPoint(-start - land.frontChamfer.axial - frontR -
                                          (&land == &chain->last() ? land.boreArc.axial : 0.), side * radius),
                               sheetPoint(-end + land.backChamfer.axial + backR +
                                          (&land == &chain->first() ? land.boreArc.axial : 0.), side * radius)},
                              {},
                              side});
                const auto index = &land - chain->constData();
                if (profile.derivedBoreLength(land.id) || land.boreArc.present())
                    continue;
                const bool startEdge = chain == &profile.inner && (profile.blind ? profile.firstEndLeft : index > profile.derivedBoreIndex());
                const auto neighbor = startEdge ? index - 1 : index + 1;
                const double boundary = startEdge ? start : end;
                double nextRadius = 0;
                if (neighbor >= 0 && neighbor < chain->size())
                    nextRadius = chain->at(neighbor).diameter.nominal / 2 + chain->at(neighbor).shoulderRadius;
                else if (chain == &profile.inner && profile.blind)
                    nextRadius = profile.blind->diameter / 2;
                else if (!profile.inner.isEmpty() && (!profile.blind || profile.firstEndLeft))
                    nextRadius = profile.inner.last().diameter.nominal / 2;
                edges.append({land.id,
                              false,
                              {sheetPoint(-boundary, side * (radius + backR)), sheetPoint(-boundary, side * nextRadius)},
                              {},
                              startEdge ? -1 : 1});
            }
            start = end;
        }
    }
    drawHatching(p, material, origin, sectionHatchPitch(material.boundingRect().size()));
    const auto& groups = liveDrag ? preview : shared;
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
            const auto surface = surfaceTable ? ProfileOutline::owner(outline.surfaces[i]) : outline.selectableSurface(i);
            if (a.x() != b.x() && a.y() != b.y())
                bevelEdges.append({outline.surfaces[i], false, {sheetPoint(a.x(), side * a.y()), sheetPoint(b.x(), side * b.y())}, {}});
            if (pickingSurface && !surface.isEmpty())
                selectableEdges.append({surface, {projectPoint(a.x(), side * a.y()), projectPoint(b.x(), side * b.y())}});
            const bool hoverFaces = hoveredSize == "total" ||
                (!hoveredDiameter && profile.outer.size() == 1 && profile.outer.first().id == hoveredSize);
            const bool hovered = !hoveredSize.isEmpty() &&
                (hoverFaces ? (surface == "front" || surface == "back") : groups.displayed(surface, hoveredDiameter) == hoveredSize);
            const bool fillet = outline.surfaces[i].endsWith("/shoulderRadius") || outline.surfaces[i].endsWith("/boreArc");
            auto& path = highlightedSurfaces.contains(outline.surfaces[i]) ||
                         (fillet && highlightedSurfaces.contains(surface)) ? linework.selected
                         : hovered ? linework.hovered : linework.contour;
            if (fillet)
            {
                const auto start = sheetPoint(a.x(), side * a.y());
                if (path.currentPosition() != start)
                    path.moveTo(start);
                path.lineTo(sheetPoint(b.x(), side * b.y()));
            }
            else
            {
                path.moveTo(outlinePoint(a.x(), side * a.y()));
                path.lineTo(outlinePoint(b.x(), side * b.y()));
            }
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
    for (const auto& [id, label, tip, elbow, end, box] : radii)
    {
        p.save();
        p.setPen(QPen(selectedSize == id || hoveredSize == id ? accentColor() : ink(), 1.));
        drawDimensionArrow(p, elbow, tip, false, 8.);
        p.drawLine(elbow, end);
        p.drawText(box, Qt::AlignCenter, label);
        p.restore();
        dimensions.prepend({id, false, {elbow, tip}, box});
        dimensions.append({id, false, {elbow, end}, {}});
    }
    drawWorkOrigin(p, origin);
    p.setPen(ink());
    // Extension lines of small bores can pass through the datum lettering.
    p.fillRect(QRectF(p.fontMetrics().tightBoundingRect("Z0")).translated(zLabel).adjusted(-2, -2, 2, 2), paper());
    p.drawText(zLabel, "Z0");
    p.restore();
    drawCoordinateAxes(p, size(), direction);
}

bool ProfileSection::radiusFits(QRectF area) const
{
    // In a compact view the selected radius is the only dimension. It can
    // extend beyond the contour and be brought into view on a zoomed sheet.
    return selectionOnly() ? pan.manual() || pan.page.contains(area) : pan.extent.contains(area);
}

void ProfileSection::layoutFillet(QVector<RadiusCallout>& radii, const QFontMetrics& fm,
                                  const QVector<PlacedDimension>& marks) const
{
    if (profile.outer.size() < 2)
        return;
    const bool right = profile.outer.first().shoulderRadius > 0;
    const auto& small = right ? profile.outer.first() : profile.outer.last();
    const double radius = small.shoulderRadius;
    if (radius <= 0 || radius >= small.length.nominal ||
        (selectionOnly() && selectedSize != small.id + "/shoulderRadius"))
        return;

    // Aim the leader through the centre of the quarter circle. Reserve the entire
    // elbow and caption above the smaller land, away from the length dimensions.
    const auto id = small.id + "/shoulderRadius";
    const auto label = "R" + localized(radius);
    const double side = right ? 1. : -1.;
    const double inset = radius * (1. - std::sqrt(.5));
    const double shoulder = right ? small.length.nominal : profile.total() - small.length.nominal;
    const auto tip = sheetPoint(-shoulder + side * inset, small.diameter.nominal / 2 + inset);
    const double height = fm.height();
    const double width = fm.horizontalAdvance(label) + 6.;
    // External diameter extensions can span the whole shoulder of a hollow
    // shaft. Prefer a clear leader, then allow it to cross a thin extension
    // while always keeping the arrow, dimension lines and text separate.
    const auto candidate = [&](double lift, double run) {
        const auto elbow = tip + QPointF(side * height * run, -height * lift);
        const auto end = elbow + QPointF(side * width, 0);
        const QRectF box(std::min(elbow.x(), end.x()), end.y() - height - 2., width, height);
        const auto area = box.adjusted(-2, -2, 2, 4);
        if (!radiusFits(area))
            return false;
        const QLineF leader(elbow, tip);
        const auto overlaps = [&](const QLineF& line) {
            return area.intersects(QRectF(line.p1(), line.p2()).normalized().adjusted(-1, -1, 1, 1));
        };
        const auto extension = [&](const QLineF& line) {
            QPointF cross;
            return overlaps(line) || (leader.intersects(line, &cross) == QLineF::BoundedIntersection &&
                   (profile.inner.isEmpty() || QLineF(cross, tip).length() < 5.));
        };
        if (std::any_of(marks.cbegin(), marks.cend(), [&](const PlacedDimension& mark) {
                return area.intersects(mark.caption) || overlaps(mark.stroke()) ||
                       leader.intersects(mark.stroke()) == QLineF::BoundedIntersection ||
                       std::any_of(mark.extensions.cbegin(), mark.extensions.cend(), extension);
            }))
            return false;
        radii.append({id, label, tip, elbow, end, box});
        return true;
    };
    for (const double lift : {1.5, 1., 2., .75, 2.5, 3.})
        if (width + height * lift + 5. <= (small.length.nominal - inset) * scale && candidate(lift, lift))
            return;
    // On compact sheets use the free strip between the bevel and the
    // external diameter extensions. Keep the arrow in the fillet.
    if (!profile.inner.isEmpty())
        for (const double lift : {.8, .65, 1., 1.25, 1.5})
            for (double run = 1.; run <= 10.; run += .5)
                if (candidate(lift, run))
                    return;
}

void ProfileSection::layoutBoreRadius(QVector<RadiusCallout>& radii, const QFontMetrics& fm,
                                      const QVector<PlacedDimension>& marks) const
{
    const auto arc = compute::boreArcGeometry(geometry_detail::axialProfile(profile), false);
    if (!arc)
        return;
    const bool rear = profile.inner.last().boreArc.present();
    const auto& mouth = rear ? profile.inner.last() : profile.inner.first();
    if (selectionOnly() && selectedSize != mouth.id + "/boreArc")
        return;
    const auto id = mouth.id + "/boreArc";
    const auto label = "R" + localized(arc->radius);
    const double height = fm.height();
    const double width = fm.horizontalAdvance(label) + 6.;
    const auto z = [&](double depth) { return rear ? depth - profile.total() : -depth; };
    const auto center = sheetPoint(z(arc->centerDepth), arc->centerR);
    const auto axis = sheetPoint(0., 0.).y();
    // Prefer a radial leader inside the opening. When the caption is
    // wider than the recess, point at the lower arc from below the part.
    for (bool outside : {false, true})
        for (double fraction : {.72, .55, .82, .96, .35})
            for (double lift : {2., 2.75, 1.5, 3.5, 4.5, 5., 6., 7., 8.})
            {
                const double depth = std::lerp(arc->start, arc->end, fraction);
                const double r = arc->radiusAt(depth);
                const auto tip = sheetPoint(z(depth), outside ? -r : r);
                const auto lower = sheetPoint(z(arc->centerDepth), -arc->centerR);
                QLineF leader(tip, outside ? tip + (tip - lower) : center);
                const double side = outside == rear ? 1. : -1.;
                leader.setLength(height * lift);
                const auto elbow = leader.p2();
                const auto end = elbow + QPointF(width * side, 0.);
                const QRectF box(std::min(elbow.x(), end.x()), end.y() - height - 2., width, height);
                const auto area = box.adjusted(-2., -2., 2., 4.);
                const double left = sheetPoint(z(rear ? arc->start : arc->end), 0).x();
                if (outside)
                {
                    if (!radiusFits(area) || area.top() <= axis + profile.largestOuterLimit() * scale / 2. + 2.)
                        continue;
                }
                else if (area.left() <= left || area.right() >= left + mouth.boreArc.axial * scale ||
                         area.bottom() >= axis - 3. || area.top() <= axis - arc->exitR * scale + 2.)
                    continue;
                const auto overlaps = [&](const QLineF& line) {
                    return area.intersects(QRectF(line.p1(), line.p2()).normalized().adjusted(-1, -1, 1, 1)) ||
                           (!outside && leader.intersects(line) == QLineF::BoundedIntersection);
                };
                if (std::any_of(marks.cbegin(), marks.cend(), [&](const PlacedDimension& mark) {
                        return area.intersects(mark.caption) || overlaps(mark.stroke()) ||
                               leader.intersects(mark.stroke()) == QLineF::BoundedIntersection ||
                               std::any_of(mark.extensions.cbegin(), mark.extensions.cend(), overlaps);
                    }))
                    continue;
                radii.append({id, label, tip, elbow, end, box});
                return;
            }
}

QLineF ProfileSection::dimensionLine(const QString& id, bool diameter) const
{
    const auto label = shared.displayed(id, diameter);
    for (const auto& d : dimensions)
        if (d.id == label && d.diameter == diameter)
            return QLineF(pan.toView(d.line.p1()), pan.toView(d.line.p2()));
    return {};
}
QRectF ProfileSection::dimensionBounds(const QString& id, bool diameter) const
{
    const auto label = shared.displayed(id, diameter);
    for (const auto& d : dimensions)
        if (d.id == label && d.diameter == diameter)
            return pan.toView(d.label);
    return {};
}
std::optional<ProfileSection::Target> ProfileSection::dimensionAt(QPointF p) const
{
    if (!pan.contains(p))
        return {};
    p = pan.toSheet(p);
    for (const auto& d : dimensions)
        if (d.label.contains(p))
            return d;
    const Target* nearest = nullptr;
    double best = 5;
    for (const auto& d : dimensions)
    {
        const auto distance = distanceTo(d.stroke.isNull() ? d.line : d.stroke, p) * pan.factor;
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
    if (!pan.contains(p))
        return {};
    p = pan.toSheet(p);
    std::optional<Target> hit;
    double nearest = 8;
    for (const auto& e : edges)
    {
        const double d = distanceTo(e.line, p) * pan.factor;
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
    if (!pan.contains(point))
        return {};
    const auto dimension = dimensionAt(point);
    const auto surface = dimension ? dimension->id.section('/', 0, 0) : QString{};
    if (dimension && dimension->label.contains(pan.toSheet(point)))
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
    if (!pan.contains(p))
        return {};
    const auto at = [&](const QVector<Land>& chain) -> const Land*
    {
        double z = &chain == &profile.inner && profile.blind && profile.firstEndLeft
                    ? profile.boreDepth() - profile.total() : 0.;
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
    if (!selectionOnly() || choosingLengthLand)
        return {};
    const auto pos = pan.toSheet(point);
    if (dimension && (dimension->label.contains(pos) || distanceTo(dimension->stroke, pos) * pan.factor <= 2))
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
void ProfileSection::wheelEvent(QWheelEvent* e)
{
    if (fixture || profile.outer.isEmpty() || dragging || edge || pressedDimension || !pressedLand.isEmpty() ||
        !pan.zoomAt(*e, origin, scale))
    {
        e->ignore();
        return;
    }
    hoveredSize.clear();
    revealSelection = false;
    fitDirty = true;
    update();
    e->accept();
}
void ProfileSection::mouseDoubleClickEvent(QMouseEvent* e)
{
    if (e->button() == Qt::MiddleButton && !fixture && !dragging)
    {
        resetFit();
        unsetCursor();
        e->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(e);
}
void ProfileSection::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::MiddleButton && !fixture && !dragging && pan.startPan(e->position()))
    {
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
    const auto sheetDown = pan.toSheet(down);
    if (edge && pressedDimension && (pressedDimension->id.contains('/') || pressedDimension->label.contains(sheetDown) ||
        distanceTo(edge->line, sheetDown) * pan.factor > 2))
        edge.reset();
    if (edge)
    {
        baseline = profile;
        dragPixelsPerMm = scale * pan.factor;
    }
}
void ProfileSection::mouseMoveEvent(QMouseEvent* e)
{
    const auto point = e->position();
    if (pan.held)
    {
        if (pan.panTo(point, scale))
        {
            fitDirty = true;
            revealSelection = false;
        }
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
        const auto sheetPos = pan.toSheet(point);
        if (hit && ((!dimension && local.isEmpty()) || ((!dimension || !dimension->label.contains(sheetPos)) &&
                                                         distanceTo(hit->line, sheetPos) * pan.factor <= 2)))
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
        zoomLimit = dragPixelsPerMm / pan.factor;
        // A short drag stays anchored like a live numeric adjustment. If its
        // last pixel moves a label outside the page, panning keeps it reachable.
        if (QLineF(down, point).length() <= 8)
            fittedOutline = profileOutline(profile).points;
        const auto* l = profile.land(target->id);
        if (l && selectionOnly() && profileOutline(profile).points != profileOutline(baseline).points)
            setSelection({target->id}, target->id, target->diameter);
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
            const bool diameter = !target || target->id != pressedLand || target->diameter;
            setSelection({pressedLand}, pressedLand, diameter);
            Q_EMIT dimensionRequested(pressedLand, diameter);
        }
        else if (!choosingLengthLand && !dimension && !up && !target && pressedLand.isEmpty())
        {
            if (selectionOnly())
                setSelection({});
            Q_EMIT backgroundClicked();
        }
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
    else if (e->key() == Qt::Key_Escape && (pan.fitAll || pan.manual()))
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
        const auto point = pan.toSheet(QPointF(help->pos()));
        if (target && target->id.endsWith("/boreArc"))
        {
            QToolTip::showText(help->globalPos(), tr("Радиус внутренней дуги, мм"), this);
            return true;
        }
        if (target && target->id.endsWith("/shoulderRadius"))
        {
            QToolTip::showText(help->globalPos(), tr("Радиус галтели, мм"), this);
            return true;
        }
        if (!target && pan.contains(help->pos()))
            for (const auto& mark : layoutMarks)
                if (mark.id.isEmpty() && mark.caption.contains(point))
                {
                    QToolTip::showText(help->globalPos(), tr("* Расстояние от начала первой до начала последней канавки, для справки.\n"
                                                             "Шаг = ширина канавки + ширина пояска."), this);
                    return true;
                }
        if (detail == Detail::Nominals && hintArea.contains(help->pos()))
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
    if (!fixture && !pan.manual() && pan.available() && e->type() == QEvent::ToolTip)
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
