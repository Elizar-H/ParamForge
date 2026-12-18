#include "section_dimensions.h"
#include "core/model.h"
#include "theme.h"
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <tuple>

namespace pf::ui
{
QLineF PlacedDimension::stroke() const
{
    const double tail = insideArrows() ? 0 : 17;
    if (text.diameter)
        return fullDiameterLine({line.x1(), std::min(line.y1(), line.y2()) - tail,
                                 line.x1(), std::max(line.y1(), line.y2()) + tail}, caption);
    double left = std::min(line.x1(), line.x2()), right = std::max(line.x1(), line.x2());
    return {caption.right() < left ? std::min(left - tail, caption.left() - 2) : left - tail, line.y1(),
            caption.left() > right ? std::max(right + tail, caption.right() + 2) : right + tail, line.y1()};
}

namespace
{
bool isDiameter(SectionMeasure k)
{
    return k == SectionMeasure::OuterDiameter || k == SectionMeasure::BoreDiameter;
}
constexpr double gap = 8;
constexpr double witnessOvershoot = 3;

void addWitness(QVector<QLineF>& lines, QPointF onPart, QPointF atArrow)
{
    const QLineF segment(onPart, atArrow);
    if (!segment.isNull())
        lines.append({onPart, segment.pointAt(1 + witnessOvershoot / segment.length())});
}

QRectF lineBand(const QLineF& line, double padding)
{
    return QRectF(line.p1(), line.p2()).normalized().adjusted(-padding, -padding, padding, padding);
}

QVector<QRectF> dimensionInk(const PlacedDimension& mark)
{
    QVector<QRectF> ink{mark.caption.adjusted(-2, -2, 2, 2), lineBand(mark.stroke(), 2)};
    for (const auto& extension : mark.extensions)
    {
        // Contact with the measured corner is intended. Exclude only the
        // junction from collision testing; the actual stroke reaches the part.
        const auto start = extension.pointAt(std::min(.5, 2 / extension.length()));
        ink.append(lineBand({start, extension.p2()}, .65));
    }
    return ink;
}

struct WitnessRoute
{
    int crossings = 0;
    int coincident = 0;
    double length = 0;
};

// One witness in the positive half of the section represents its reflected pair.
// The starting shoulder belongs to the measured cylinder, so it is excluded.
WitnessRoute routeToEnd(const SectionDimension& d, double end, bool right, const QVector<QLineF>& edges)
{
    constexpr double eps = 1.e-7;
    const double from = d.witnessX(right);
    const double radius = std::abs(d.first.y());
    const double lo = std::min(from, end), hi = std::max(from, end);
    QVector<double> walls;
    WitnessRoute route{0, 0, hi - lo};
    for (const auto& edge : edges)
    {
        if (std::abs(edge.dx()) < eps)
        {
            const double x = edge.x1();
            if (std::abs(x - from) < eps || x < lo - eps || x > hi + eps ||
                radius < std::min(edge.y1(), edge.y2()) - eps || radius > std::max(edge.y1(), edge.y2()) + eps)
                continue;
            // A corner and its projected circular edge can describe the same crossing.
            if (std::none_of(walls.cbegin(), walls.cend(), [x](double z) { return std::abs(z - x) < eps; }))
                walls.append(x);
        }
        else if (std::abs(edge.dy()) > eps)
        {
            const double t = (radius - edge.y1()) / edge.dy();
            const double x = edge.x1() + t * edge.dx();
            if (t >= -eps && t <= 1 + eps && x >= lo - eps && x <= hi + eps && std::abs(x - from) > eps &&
                std::none_of(walls.cbegin(), walls.cend(), [x](double z) { return std::abs(z - x) < eps; }))
                walls.append(x);
        }
        else if (std::abs(edge.y1() - radius) < eps &&
                 std::min(hi, std::max(edge.x1(), edge.x2())) - std::max(lo, std::min(edge.x1(), edge.x2())) > eps)
            ++route.coincident;
    }
    route.crossings = int(walls.size());
    return route;
}
}

SectionDimensions::SectionDimensions(const QVector<SectionDimension>& dimensions, const QFontMetrics& fm, bool tol,
                                     const QVector<QPointF>& halfOutline, QVector<QLineF> projectedEdges, bool local)
    : labelHeight(fm.height() + 6)
{
    double left = 0, right = 0, radius = 0;
    for (const auto& d : dimensions)
    {
        left = std::min({left, d.first.x(), d.last.x()});
        right = std::max({right, d.first.x(), d.last.x()});
        radius = std::max({radius, std::abs(d.first.y()), std::abs(d.last.y())});
        const bool diameter = isDiameter(d.kind);
        auto text = measureDimensionLabel(fm, d.nominal, d.lower, d.upper, diameter, tol);
        if (!d.callout.isEmpty())
        {
            text.bounds.setWidth(text.bounds.width() + fm.horizontalAdvance(d.callout) - fm.horizontalAdvance(text.nominal));
            text.nominal = d.callout;
        }
        if (d.kind == SectionMeasure::Chamfer)
        {
            const auto leg = d.last - d.first;
            if (std::abs(std::abs(leg.y()) - std::abs(leg.x())) > 1.e-7)
            {
                // Dimension an oblique bevel by its two real legs; rounding
                // its slope to a convenient angle would change the defined part.
                entries.append({d, text, text.bounds.size()});
                auto radial = d;
                radial.kind = SectionMeasure::ChamferRadial;
                radial.nominal = std::abs(leg.y());
                auto label = measureDimensionLabel(fm, radial.nominal, 0, 0, false, false);
                label.diameter = true; // Use vertical lettering without a diameter prefix.
                label.bounds.setSize(label.bounds.size().transposed());
                entries.append({radial, label, label.bounds.size()});
                continue;
            }
            text.nominal = localized(d.nominal) + QStringLiteral("×45°");
            text.bounds.setWidth(fm.horizontalAdvance(text.nominal) + 8);
            entries.append({d, text, text.bounds.size()});
            continue;
        }
        auto reserved = text.bounds.size();
        if (tol && !diameter && (d.lower || d.upper))
            reserved.setHeight(fm.size(0, QStringLiteral("0\n0")).height() + 6.);
        entries.append({d, text, reserved});
    }
    model = QRectF(QPointF(left, -radius), QPointF(right, radius));
    std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        return a.dimension.first.x() + a.dimension.last.x() < b.dimension.first.x() + b.dimension.last.x();
    });
    const bool hollow = std::any_of(entries.cbegin(), entries.cend(), [](const Entry& e) {
        return e.dimension.kind == SectionMeasure::BoreDiameter && e.dimension.nominal > 0;
    });
    if (hollow)
    {
        if (std::any_of(entries.cbegin(), entries.cend(), [](const Entry& e)
            { return e.dimension.kind == SectionMeasure::Chamfer && e.dimension.last.y() < 0; }))
        {
            boreSection = halfOutline;
            boreProjections = projectedEdges;
        }
        // Count only drawing geometry, including the circular edges visible behind the section.
        for (qsizetype i = 0; i < halfOutline.size(); ++i)
            projectedEdges.append({halfOutline[i], halfOutline[(i + 1) % halfOutline.size()]});
        int sideCount[2] = {};
        for (qsizetype i = 0; i < entries.size(); ++i)
        {
            auto& e = entries[i];
            if (!isDiameter(e.dimension.kind) || !e.dimension.visible)
                continue;
            const auto leftRoute = routeToEnd(e.dimension, model.left(), false, projectedEdges);
            const auto rightRoute = routeToEnd(e.dimension, model.right(), true, projectedEdges);
            diameterOrder.append(i);
            // A witness through another surface of the same radius would
            // make a different fit on a middle groove impossible to identify.
            const auto sameOnSide = [&](bool right) {
                return std::any_of(entries.cbegin(), entries.cend(), [&](const Entry& other) {
                    const auto& d = other.dimension;
                    return (d.visible || local) && d.kind == e.dimension.kind && d.nominal == e.dimension.nominal &&
                           d.id != e.dimension.id && (d.first.x() > e.dimension.first.x()) == right;
                });
            };
            // The compact sheet identifies just one land. Keep both arrows on
            // that land when one end would cross a matching cylinder and the
            // other would go through a shoulder.
            const bool blockedSelection = local &&
                ((leftRoute.coincident && sameOnSide(false) && rightRoute.crossings) ||
                 (rightRoute.coincident && sameOnSide(true) && leftRoute.crossings));
            if (blockedSelection || (leftRoute.coincident && rightRoute.coincident && sameOnSide(false) && sameOnSide(true)))
            {
                e.leftOpen = e.rightOpen = false;
                continue;
            }
            e.marginSide = std::tie(rightRoute.crossings, rightRoute.coincident, rightRoute.length, sideCount[1]) <
                           std::tie(leftRoute.crossings, leftRoute.coincident, leftRoute.length, sideCount[0]);
            ++sideCount[e.marginSide];
        }
        return;
    }
    // Project an outside extension only through space visible at this radius from that end.
    // Equal radii also obstruct it: the extension would point to two different shoulders.
    for (const bool fromLeft : {true, false})
    {
        double outer = 0, bore = std::numeric_limits<double>::infinity();
        for (qsizetype i = 0; i < entries.size(); ++i)
        {
            const auto index = fromLeft ? i : entries.size() - 1 - i;
            auto& e = entries[index];
            if (!isDiameter(e.dimension.kind))
                continue;
            const double diameter = e.dimension.nominal;
            const bool outside = e.dimension.kind == SectionMeasure::OuterDiameter;
            (fromLeft ? e.leftOpen : e.rightOpen) = outside ? diameter > outer : diameter < bore;
            if (outside)
                outer = std::max(outer, diameter);
            else
                bore = std::min(bore, diameter);
            if (fromLeft && e.dimension.visible)
                diameterOrder.append(index);
        }
    }
    std::stable_sort(diameterOrder.begin(), diameterOrder.end(), [&](auto a, auto b) {
        return (entries[a].leftOpen || entries[a].rightOpen) < (entries[b].leftOpen || entries[b].rightOpen);
    });
}

QVector<PlacedDimension> SectionDimensions::place(const SectionFrame& frame, QRectF* extent, QSize viewport,
                                                  double dragStartLength) const
{
    const double viewportWidth = viewport.width();
    // Fit and rendering must resolve the same collisions, even when two projected
    // rims coincide. Solve in part coordinates, then translate the finished sheet.
    const auto map = [&](QPointF pt) { return QPointF(pt.x(), -pt.y()) * frame.scale; };
    const auto contour = QRectF(map(model.bottomLeft()), map(model.topRight())).normalized();
    constexpr double axis = 0;
    double top = contour.top(), bottom = contour.bottom();
    double sideTop = top, sideBottom = bottom;
    double leftEdge = contour.left() - 18, rightEdge = contour.right() + 18;
    // Leave the datum at its actual face clear, including its Z0 caption.
    if (model.left() < 0)
        rightEdge += 23;
    else
        leftEdge -= 23;
    QVector<PlacedDimension> result;
    QVector<QRectF> edges;
    const auto protect = [&](QLineF line)
    {
        edges.append(QRectF(line.p1(), line.p2()).normalized().adjusted(-1, -1, 1, 1));
    };
    double previousOuter = 0;
    for (const auto& e : entries)
    {
        const auto& d = e.dimension;
        if (!isDiameter(d.kind))
            continue;
        const double left = std::min(map(d.first).x(), map(d.last).x());
        const double right = std::max(map(d.first).x(), map(d.last).x());
        const double radius = std::abs(d.first.y()) * frame.scale;
        for (const int sign : {-1, 1})
        {
            protect({left, axis + sign * radius, right, axis + sign * radius});
            if (d.kind == SectionMeasure::OuterDiameter)
                protect({left, axis + sign * previousOuter, left, axis + sign * radius});
        }
        if (d.kind == SectionMeasure::BoreDiameter)
        {
            protect({left, axis - radius, left, axis + radius});
            protect({right, axis - radius, right, axis + radius});
        }
        else
            previousOuter = radius;
    }
    protect({contour.right(), axis - previousOuter, contour.right(), axis + previousOuter});

    const auto centered = [](const Entry& entry, double span) {
        return std::abs(span) >= entry.caption.width();
    };
    const auto lengthCaptionX = [&](const Entry& entry, const QLineF& land)
    {
        const double half = entry.caption.width() / 2;
        if (centered(entry, land.dx()))
            return land.center().x();
        const double right = std::max(land.x1(), land.x2()), left = std::min(land.x1(), land.x2());
        const bool toRight = entry.dimension.kind == SectionMeasure::Chamfer
            ? land.x1() > land.x2() : land.center().x() >= contour.center().x();
        return toRight ? right + gap + half : left - gap - half;
    };
    const auto lengthMark = [&](const Entry& entry, double y)
    {
        const auto a = map(entry.dimension.first), b = map(entry.dimension.last);
        const QLineF line(a.x(), y, b.x(), y);
        QRectF box(QPointF(), entry.text.bounds.size());
        box.moveCenter({lengthCaptionX(entry, line), y});
        box.moveBottom(y - DimensionTextGap);
        QVector<QLineF> extensions;
        addWitness(extensions, a, line.p1());
        addWitness(extensions, b, line.p2());
        return PlacedDimension{entry.dimension.id, entry.text, box, line, extensions,
                               entry.dimension.kind == SectionMeasure::BoreLength ||
                               ((entry.dimension.kind == SectionMeasure::Chamfer || entry.dimension.kind == SectionMeasure::Pitch)
                                && entry.dimension.last.y() < 0)};
    };
    const double shaftGap = std::max(5. / frame.factor, (labelHeight - 6) / 2.);

    QVector<const Entry*> margins[2];
    const auto captionAt = [](double x, double y, QSizeF size, double clearance = DimensionTextGap)
    {
        return QRectF(x - clearance - size.width(), y - size.height() / 2, size.width(), size.height());
    };
    const auto addDiameter = [&](const Entry& e, double x, double y, const QVector<QLineF>& extensions,
                                 double clearance = DimensionTextGap)
    {
        const auto radius = std::abs(e.dimension.first.y()) * frame.scale;
        const QLineF line(x, axis - radius, x, axis + radius);
        const auto box = captionAt(x, y, e.text.bounds.size(), clearance);
        result.append({e.dimension.id, e.text, box, line, extensions});
        if (!result.last().insideArrows())
        {
            const auto ink = result.last().stroke();
            sideTop = std::min(sideTop, ink.y1());
            sideBottom = std::max(sideBottom, ink.y2());
        }
    };
    // Recessed lands get columns first. Exposed cylinders can use a side margin.
    for (const auto index : diameterOrder)
    {
        const auto& e = entries[index];
        if (e.marginSide >= 0)
        {
            margins[e.marginSide].append(&e);
            continue;
        }
        const auto& d = e.dimension;
        const QLineF land(map(d.first), map(d.last));
        const double left = std::min(land.x1(), land.x2()), right = std::max(land.x1(), land.x2());
        const double radius = std::abs(d.first.y()) * frame.scale;
        const double head = std::min(10., 2 * radius / 3);
        // The text runs beside the arrow, so only its end clearance, not
        // a full column gap, is needed between the text and the two tips.
        const bool inside = radius >= head + 3 + e.caption.height() / 2;
        const auto shaftClearance = [&](double x)
        {
            double distance = std::min(x - left, right - x);
            for (const QRectF& edge : edges)
                if (edge.width() <= 2 && edge.top() < axis + radius && edge.bottom() > axis - radius)
                    distance = std::min(distance, std::abs(x - edge.center().x()));
            for (const auto& other : result)
                distance = std::min(distance, std::abs(other.line.x1() - x));
            return distance;
        };
        // A narrow groove needs the arrow shaft between its flanks. The
        // vertical number can sit next to it, anywhere the section is clear.
        const bool enclosed = !e.leftOpen && !e.rightOpen;
        const double required = enclosed ? std::min(shaftGap, (right - left) / 2) : shaftGap;
        double bestX = land.center().x(), bestDistance = -1.;
        if (inside)
            for (const double u : {.5, .55, .45, .6, .4, .65, .35, .7, .3, .75, .25, .8, .2, .85, .15, .9, .1, .95, .05})
            {
                const double x = left + u * (right - left);
                const double distance = shaftClearance(x);
                if (distance + 1.e-7 < required || distance <= bestDistance)
                    continue;
                const double padding = 5 / frame.factor;
                const auto clearance = captionAt(x, axis, e.caption).adjusted(-padding, -padding, padding, padding);
                const QRectF shaft(x - 2, axis - radius, 4, 2 * radius);
                const auto clashes = [&](const PlacedDimension& other) {
                    return clearance.intersects(other.caption) || clearance.intersects(lineBand(other.stroke(), 2)) ||
                           shaft.intersects(other.caption) || std::abs(x - other.line.x1()) < 4;
                };
                if (std::any_of(edges.cbegin(), edges.cend(), [&](const QRectF& edge) { return edge.intersects(clearance); }) ||
                    std::any_of(result.cbegin(), result.cend(), clashes))
                    continue;
                bestX = x;
                bestDistance = distance;
            }
        if (bestDistance >= 0)
            addDiameter(e, bestX, axis, {});
        else if (enclosed &&
                 std::none_of(result.cbegin(), result.cend(), [&](const PlacedDimension& prior) {
                     return std::abs(prior.line.x1() - land.center().x()) < 4.;
                 }))
        {
            // Keep both arrows on a recessed cylinder even when its land is narrower
            // than the value. Put the number on the continuation beyond the section.
            const double x = land.center().x();
            double y = contour.top() - gap - e.caption.height() / 2;
            // Keep the extension clear of the previous shafts as well as their numbers.
            const auto slot = captionAt(x, y, e.caption);
            for (const auto& other : result)
                if (other.line.x1() >= slot.left() - gap)
                    y = std::min(y, other.caption.top() - gap - e.caption.height() / 2);
            top = std::min(top, y - e.caption.height() / 2);
            leftEdge = std::min(leftEdge, slot.left());
            addDiameter(e, x, y, {});
        }
        else
        {
            const bool rightSide = e.leftOpen == e.rightOpen
                ? land.center().x() > contour.center().x() : e.rightOpen;
            margins[rightSide].append(&e);
        }
    }
    // Account for both margins during fitting, before the final origin is known.
    // A dense row of diameters can spend its column gaps before the part shrinks.
    const auto normalWidth = [&](const auto& group) {
        double width = 0;
        for (const auto* d : group)
            width += d->caption.width() + DimensionTextGap + 4.;
        return width;
    };
    // Do not tighten both diameter columns as a face moves past the edge of the viewport.
    // Keep their pitch from the start of the gesture, but anchor them to the new faces.
    const double layoutLeft = leftEdge + (dragStartLength > 0 ? contour.width() - dragStartLength * frame.scale : 0);
    const bool crowded = viewportWidth > 0 &&
                         rightEdge - layoutLeft + normalWidth(margins[0]) + normalWidth(margins[1]) + witnessOvershoot > viewportWidth - 10;
    for (int side = 0; side < 2; ++side)
    {
        // Small diameters nearest the part keep the longer dimension lines outside
        // the shorter ones. Both extension lines start at the same cylindrical land.
        auto& group = margins[side];
        std::stable_sort(group.begin(), group.end(), [](const Entry* a, const Entry* b) {
            return a->dimension.nominal < b->dimension.nominal;
        });
        // Fit with normal spacing. When a new deviation widens the last column
        // beyond the viewport, spend the white space on that side first.
        const double room = side ? viewportWidth - frame.origin.x() - rightEdge : frame.origin.x() + layoutLeft;
        double endGap = std::max(4., 4 / frame.factor), textGap = DimensionTextGap;
        if (viewportWidth > 0 && !group.isEmpty())
        {
            const auto required = normalWidth(group) + (side ? witnessOvershoot : 0.);
            if (crowded || (!frame.origin.isNull() && required > room))
            {
                endGap /= 2;
                textGap /= 2;
            }
        }
        for (const auto* e : group)
        {
            const auto& d = e->dimension;
            const double radius = std::abs(d.first.y()) * frame.scale;
            const bool outside = e->caption.height() + 2 * gap > 2 * radius;
            // A short diameter may share the horizontal space below Z0.
            // Keep the shaft clear of the datum and its text outside the part.
            const auto width = e->caption.width() + textGap;
            const double x = !side ? leftEdge - endGap :
                (outside && e == group.front() ? std::max(rightEdge, contour.right() + width)
                                             : rightEdge + width) + endGap;
            const double face = d.witnessX(side != 0) * frame.scale;
            const double sign = side ? 1 : -1;
            QVector<QLineF> extensions;
            for (const double height : {axis - radius, axis + radius})
                extensions.append({face, height, x + sign * witnessOvershoot, height});
            double y = axis;
            if (outside)
            {
                // Pass the next horizontal witnesses as well, but only when
                // they would actually run through the number on this column.
                double start = radius + gap;
                for (const auto* next : group)
                {
                    if (next == e)
                        continue;
                    const double edge = std::abs(next->dimension.first.y()) * frame.scale;
                    if (edge >= start - gap && edge < start + e->caption.height() + gap)
                        start = edge + gap;
                }
                // Short diameters extend away from the X/Z legend at the
                // bottom left and from the view buttons at the top right.
                y = sign * (start + e->caption.height() / 2);
                // A fixed view can have most of its spare space above the
                // axis after a long row of groove widths has been collapsed.
                if (!frame.origin.isNull() && viewport.height() > 0)
                {
                    const double verticalRoom = side ? viewport.height() - frame.origin.y() : frame.origin.y();
                    if (std::abs(y) + e->caption.height() / 2 + 3 > verticalRoom && verticalRoom < viewport.height() / 2.)
                        y = -y;
                }
            }
            addDiameter(*e, x, y, extensions, textGap);
            const auto& envelope = result.last().caption;
            sideBottom = std::max(sideBottom, envelope.bottom());
            sideTop = std::min(sideTop, envelope.top());
            leftEdge = std::min(leftEdge, envelope.left());
            rightEdge = std::max(rightEdge, x + (e == group.back() ? witnessOvershoot : 0));
        }
    }
    for (const auto& e : entries)
    {
        const auto& d = e.dimension;
        if (!d.visible || d.kind != SectionMeasure::ChamferRadial)
            continue;
        const auto a = map(d.first), b = map(d.last);
        const int direction = a.x() > b.x() ? 1 : -1;
        const double x = direction > 0 ? rightEdge + gap + e.caption.width() + DimensionTextGap : leftEdge - gap;
        const auto line = QLineF(x, a.y(), x, b.y());
        double y = line.center().y();
        if (line.length() < e.caption.height() + 2 * gap)
            y = d.last.y() > 0 ? std::min(a.y(), b.y()) - gap - e.caption.height() / 2 :
                                 std::max(a.y(), b.y()) + gap + e.caption.height() / 2;
        const auto box = captionAt(x, y, e.caption);
        const QVector<QLineF> extensions{{a.x(), a.y(), x + direction * witnessOvershoot, a.y()},
                                         {b.x(), b.y(), x + direction * witnessOvershoot, b.y()}};
        result.append({d.id, e.text, box, line, extensions, false, true});
        leftEdge = std::min(leftEdge, box.left() - gap);
        rightEdge = std::max(rightEdge, x + gap);
        sideTop = std::min({sideTop, box.top(), a.y() - 17, b.y() - 17});
        sideBottom = std::max({sideBottom, box.bottom(), a.y() + 17, b.y() + 17});
    }
    QPainterPath lowerWall;
    QVector<QRectF> occupied;
    if (!boreSection.isEmpty())
    {
        QPolygonF polygon;
        for (const auto& point : boreSection)
            polygon.append(map({point.x(), -point.y()}));
        lowerWall.addPolygon(polygon);
        lowerWall.closeSubpath();
        for (const auto& mark : result)
            occupied.append(dimensionInk(mark));
        // Deeper pockets can send a length witness past this bore's opening.
        for (const auto& e : entries)
            if (e.dimension.kind == SectionMeasure::BoreLength)
                for (const auto& p : {map(e.dimension.first), map(e.dimension.last)})
                    occupied.append(lineBand({p, {p.x(), contour.bottom() + gap}}, .65));
    }
    const auto placeInBore = [&](const Entry& e)
    {
        if (lowerWall.isEmpty())
            return false;
        const auto a = map(e.dimension.first), b = map(e.dimension.last);
        QVector<QRectF> obstacles = occupied;
        for (const auto& projection : boreProjections)
        {
            const QLineF view(map(projection.p1()), map(projection.p2()));
            // These two projected rims are precisely where the arrows meet.
            if (std::abs(view.x1() - a.x()) > .01 && std::abs(view.x1() - b.x()) > .01)
                obstacles.append(lineBand(view, 1));
        }
        for (double y = std::min(a.y(), b.y()) - 2 * gap;
             y - e.caption.height() - DimensionTextGap > axis + gap; y -= e.caption.height() + gap)
        {
            auto mark = lengthMark(e, y);
            mark.extensions.removeIf([&](const QLineF& witness)
            {
                return std::any_of(boreProjections.cbegin(), boreProjections.cend(), [&](const QLineF& projection)
                {
                    const QLineF rim(map(projection.p1()), map(projection.p2()));
                    return std::abs(rim.x1() - witness.x1()) < .01 &&
                           std::min(rim.y1(), rim.y2()) <= std::min(witness.y1(), witness.y2()) &&
                           std::max(rim.y1(), rim.y2()) >= std::max(witness.y1(), witness.y2());
                });
            });
            for (int side = 0; side < 2; ++side)
            {
                if (side)
                    mark.caption.moveCenter({2 * mark.line.center().x() - mark.caption.center().x(), mark.caption.center().y()});
                const auto ink = dimensionInk(mark);
                const bool clear = std::none_of(ink.cbegin(), ink.cend(), [&](const QRectF& rect)
                {
                    return lowerWall.intersects(rect) || std::any_of(obstacles.cbegin(), obstacles.cend(),
                        [&](const QRectF& obstacle) { return rect.intersects(obstacle); });
                });
                if (clear)
                {
                    occupied.append(ink);
                    for (const auto& rect : ink)
                    {
                        leftEdge = std::min(leftEdge, rect.left());
                        rightEdge = std::max(rightEdge, rect.right());
                    }
                    result.append(mark);
                    return true;
                }
            }
        }
        return false;
    };
    // A diameter on a short bore or the second leg of a bevel can run past
    // the part. Only the rows that actually reach that column need to move.
    QVector<QRectF> sideInk;
    for (const auto& m : result)
        if (m.caption.top() < top || m.caption.bottom() > bottom || m.radialLength || !m.insideArrows())
        {
            sideInk.append(m.caption.adjusted(-3, -3, 3, 3));
            sideInk.append(lineBand(m.stroke(), 3));
        }
    const auto lengths = [&](SectionMeasure kind, bool below)
    {
        QVector<const Entry*> row;
        double tallest = labelHeight, reserve = labelHeight;
        for (const auto& e : entries)
        {
            if (e.dimension.kind != kind || !e.dimension.visible ||
                ((kind == SectionMeasure::Chamfer || kind == SectionMeasure::Pitch) && (e.dimension.last.y() < 0) != below))
                continue;
            if (kind == SectionMeasure::Chamfer && below && placeInBore(e))
                continue;
            row.append(&e);
            tallest = std::max(tallest, e.text.bounds.height());
            reserve = std::max(reserve, e.caption.height());
        }
        if (row.isEmpty())
            return;
        // Text boxes already include white space around the glyphs. Keep at least
        // one row pitch between parallel lines, including a two-line tolerance.
        const double spacing = std::max(2., 2 / frame.factor);
        const double pitch = std::max(DimensionRowGap, tallest + DimensionTextGap + spacing);
        const double contourGap = std::clamp(contour.height() * .13, 16., DimensionContourGap);
        // On the first row make room for a second limit inside the contour
        // gap. Additional rows use the actual text height, without reserving
        // another line each time a symmetric deviation is added.
        const double aboveGap = top < contour.top() ? spacing :
            std::max(16., contourGap - std::max(0., reserve - labelHeight)) + reserve - tallest;
        const double firstY = below ? bottom + pitch + reserve - tallest - (bottom > contour.bottom() ? witnessOvershoot : 0)
                                    : top - aboveGap;
        // Keep dimensions that fit over their own lands on the first row.
        // A short value can then choose a free side without evicting its neighbour.
        const auto firstShort = std::stable_partition(row.begin(), row.end(), [&](const Entry* e) {
            return centered(*e, (e->dimension.last.x() - e->dimension.first.x()) * frame.scale);
        });
        // A group of narrow grooves may occupy a single end of the part.
        // Fan their numbers out from that group, not from the part centre.
        const bool pairShort = row.end() - firstShort > 1 && kind != SectionMeasure::Chamfer;
        QVector<QVector<QLineF>> lanes;
        for (auto it = row.begin(); it != row.end(); ++it)
        {
            const auto* e = *it;
            // Try both continuations before adding a row. Adjacent dimensions
            // may share an arrow plane, but never a piece of the dimension line.
            for (int lane = 0; ; ++lane)
            {
                const double y = firstY + (below ? 1 : -1) * lane * pitch;
                auto mark = lengthMark(*e, y);
                const auto reverseSide = [&] {
                    mark.caption.moveCenter({2 * mark.line.center().x() - mark.caption.center().x(),
                                             mark.caption.center().y()});
                };
                // On a fresh lane leave room on the right for the next short land.
                const bool startPair = lane >= lanes.size() && it + 1 != row.end();
                if (pairShort && it >= firstShort && startPair != (mark.caption.center().x() < mark.line.center().x()))
                    reverseSide();
                const auto fits = [&] {
                    const auto line = mark.stroke();
                    if (lane < lanes.size())
                        for (const auto& other : std::as_const(lanes[lane]))
                            if (line.x1() < other.x2() - .01 && line.x2() > other.x1() + .01)
                                return false;
                    const auto stem = lineBand(line, 2);
                    return std::none_of(sideInk.cbegin(), sideInk.cend(), [&](const QRectF& rect) {
                        return stem.intersects(rect) || mark.caption.intersects(rect);
                    });
                };
                if (!fits())
                {
                    if (std::abs(mark.caption.center().x() - mark.line.center().x()) < .01)
                        continue;
                    reverseSide();
                    if (!fits())
                        continue;
                }
                if (lanes.size() <= lane)
                    lanes.resize(lane + 1);
                const auto stroke = mark.stroke();
                lanes[lane].append(stroke);
                top = std::min(top, mark.caption.top());
                bottom = std::max(bottom, y + witnessOvershoot);
                leftEdge = std::min(leftEdge, stroke.x1());
                rightEdge = std::max(rightEdge, stroke.x2());
                result.append(std::move(mark));
                break;
            }
        }
    };
    // Keep internal depths adjacent to the section, with the overall dimension on the outermost lane.
    lengths(SectionMeasure::Chamfer, false);
    lengths(SectionMeasure::Chamfer, true);
    lengths(SectionMeasure::BoreLength, true);
    lengths(SectionMeasure::OuterLength, false);
    lengths(SectionMeasure::Pitch, true);
    lengths(SectionMeasure::Pitch, false);
    lengths(SectionMeasure::TotalLength, true);
    if (extent)
        *extent = QRectF(QPointF(leftEdge, std::min(top, sideTop)),
                         QPointF(rightEdge, std::max(bottom, sideBottom))).translated(frame.origin);
    if (!frame.origin.isNull())
        for (auto& mark : result)
        {
            mark.caption.translate(frame.origin);
            mark.line.translate(frame.origin);
            for (auto& witness : mark.extensions)
                witness.translate(frame.origin);
        }
    return result;
}

bool SectionDimensions::fits(const SectionFrame& frame, QRectF available) const
{
    QRectF extent;
    place(frame, &extent);
    return available.adjusted(-.01, -.01, .01, .01).contains(extent);
}

SectionFrame SectionDimensions::fit(QRectF available, double maxScale, bool centerContour, QSize viewport) const
{
    SectionFrame frame;
    if (available.isEmpty() || model.isEmpty())
        return frame;
    // Keep room for lettering around the contour, measuring actual lanes at each
    // candidate scale. A crowded sheet stays legible and can be panned.
    const double upper = std::min(available.width() / model.width(), available.height() / model.height());
    const double lower = std::min(upper, std::min(150., available.width() * .22) /
                                          std::max(model.width(), model.height()));
    SectionFrame closest;
    double bestCoverage = -1;
    const auto evaluate = [&](double scale)
    {
        if (scale > maxScale)
            return false;
        frame.scale = scale;
        frame.origin = {};
        QRectF bounds;
        place(frame, &bounds, viewport);
        frame.origin = {available.center().x() - model.center().x() * scale,
                        available.center().y() - bounds.center().y() - 1};
        const auto room = available.adjusted(5, 5, -5, -5);
        if (!centerContour)
        {
            // Unequal numbers of diameter columns at the two ends can use
            // the opposite margin before we reduce the cylindrical profile.
            const auto left = room.left() - bounds.left(), right = room.right() - bounds.right();
            frame.origin.setX(std::clamp(frame.origin.x(), std::min(left, right), std::max(left, right)));
        }
        const auto positioned = bounds.translated(frame.origin);
        const auto visible = positioned.intersected(room);
        const double coverage = visible.width() * visible.height() / (bounds.width() * bounds.height());
        if (coverage > bestCoverage)
        {
            bestCoverage = coverage;
            closest = frame;
        }
        return room.adjusted(-.01, -.01, .01, .01).contains(positioned);
    };
    // Keep an already usable zoom. If shrinking is necessary, sample the same
    // scale grid as a fresh fit so that releasing a drag gives the same view.
    if (maxScale < upper && evaluate(maxScale))
        return frame;
    double previous = upper;
    for (int i = 0; i <= 16; ++i)
    {
        double scale = upper - (upper - lower) * i / 16;
        if (evaluate(scale))
        {
            for (int j = 0; i && j < 8; ++j)
            {
                const double midpoint = (scale + previous) / 2;
                if (evaluate(midpoint))
                    scale = midpoint;
                else
                    previous = midpoint;
            }
            evaluate(scale);
            return frame;
        }
        previous = scale;
    }
    // Narrow views can overflow on either axis. Prefer the least clipped
    // arrangement actually measured above, keeping the lettering readable.
    return closest;
}

QRectF SectionPan::initialArea(QRectF area)
{
    // At desktop sizes share the extra space equally between the two margins
    // and the drawing. Keep the entire work area on smaller displays.
    const double x = std::max(0., area.width() - 1280.) / 3.;
    const double y = std::max(0., area.height() - 820.) / 3.;
    return area.adjusted(x, y, -x, -y);
}
void SectionPan::reset()
{
    held = fitAll = false;
    factor = 1;
    referenceScale = 0;
    axesLimit = {};
    offset = {};
}
void SectionPan::recenter(QSize before, QSize after)
{
    if (!before.isEmpty())
        offset += QPointF(after.width() - before.width(), after.height() - before.height()) / 2.;
}
void SectionPan::prepareZoom(QPointF origin, double& scale, double minimum)
{
    if (!manual())
        return;
    // At very small scales there is no room between fixed-size labels for
    // radius leaders. Lay out a legible sheet, then shrink it about the datum.
    const double current = scale * factor;
    scale = dimensions == DimensionMode::Always ? std::max(current, minimum) : current;
    const double next = current / scale;
    offset += origin * (factor - next);
    factor = next;
}
bool SectionPan::startPan(QPointF position)
{
    if (extent.isEmpty() || (!manual() && factor != 1.))
        return false;
    heldAt = position;
    held = true;
    return true;
}
bool SectionPan::panTo(QPointF position, double scale)
{
    const auto delta = position - heldAt;
    heldAt = position;
    if (delta.isNull())
        return false;
    offset += delta;
    if (!available())
    {
        // Detach a fitted drawing on the first actual movement. A plain
        // middle click leaves automatic fitting and the toolbar unchanged.
        referenceScale = scale;
        fitAll = false;
        return true;
    }
    constrain();
    return false;
}
bool SectionPan::zoomAt(const QWheelEvent& event, QPointF origin, double& scale)
{
    const double steps = wheelZoomSteps(event);
    if (held || steps == 0 || extent.isEmpty())
        return false;
    const double current = scale * factor;
    if (!manual())
        referenceScale = current;
    const double next = std::clamp(current * std::pow(1.15, steps), referenceScale * .4, referenceScale * 16.);
    // The datum is in sheet coordinates. Keep the same point in model space
    // under the cursor even when coming from a scaled overview.
    const auto anchor = event.position();
    offset = anchor + (toView(origin) - anchor) * (next / current) - origin;
    scale = next;
    factor = 1.;
    fitAll = false;
    return true;
}
bool SectionPan::available() const
{
    return manual() || (!showAllDimensions() && !page.isEmpty() && !page.adjusted(-.01, -.01, .01, .01).contains(extent));
}
bool SectionPan::contains(QPointF point) const
{
    return !available() || page.contains(point);
}
void SectionPan::apply(QPainter& painter) const
{
    if (available())
        painter.setClipRect(page);
    painter.translate(offset);
    painter.scale(factor, factor);
}
void SectionPan::arrange(QRectF standard, QRectF aboveAxes, const QVector<PlacedDimension>& marks,
                         QSize viewport, QRectF notes)
{
    if (manual())
    {
        // The axes are a fixed overlay. Avoid them when revealing a caption,
        // but do not cut a rectangular hole out of a magnified section.
        page = QRectF(QPointF(), QSizeF(viewport));
        page.setTop(standard.top());
        axesLimit = {std::max(90., standard.left()), aboveAxes.bottom()};
        constrain();
        return;
    }
    factor = 1.;
    // The axes only occupy the bottom left corner. A longer deviation can use
    // the free margins without changing the model scale or the datum.
    page = standard;
    page.setRight(aboveAxes.right());
    const QRectF corner(aboveAxes.bottomLeft(), standard.bottomLeft());
    const auto clearOf = [&](QRectF area) {
        if (!extent.intersects(area))
            return true;
        for (const auto& mark : marks)
            for (const auto& ink : dimensionInk(mark))
                if (area.intersects(ink))
                    return false;
        return true;
    };
    if (clearOf(corner))
        page.setLeft(aboveAxes.left());
    // Keep the usual centred fit. If longer annotations only need the blank
    // margins, use them before clipping, clear of the two occupied corners.
    if (!viewport.isEmpty() && !page.contains(extent))
    {
        const auto canvas = QRectF(QPointF(), QSizeF(viewport)).adjusted(3, 3, -3, -3);
        const auto limit = controls.isEmpty() ? 0. : viewport.width() - controls.width() - DimensionTextGap;
        const QRectF buttons(QPointF(limit, 0), QPointF(viewport.width(), standard.top()));
        const QRectF axes(QPointF(0, aboveAxes.bottom()), QPointF(standard.left(), viewport.height()));
        // The two arms form an L. Nothing is drawn in the upper right
        // portion of that corner, so a nearby value can use this space.
        const auto base = partAxesOrigin(viewport, 1);
        const QRectF vertical(axes.topLeft(), QPointF(base.x() + 12, axes.bottom()));
        const QRectF horizontal(QPointF(0, base.y() - 15), axes.bottomRight());
        if (canvas.contains(extent) && clearOf(buttons) && clearOf(notes) && clearOf(vertical) && clearOf(horizontal))
            page = canvas;
    }
    if (!showAllDimensions() || page.isEmpty() || extent.isEmpty() || page.contains(extent))
    {
        constrain();
        return;
    }
    // Reduce lettering only if the user requested the complete drawing.
    const auto ratio = [&](QRectF area) {
        return std::min({1., std::max(1., area.width() - 8) / extent.width(),
                         std::max(1., area.height() - 8) / extent.height()});
    };
    factor = ratio(page);
    offset = page.center() - extent.center() * factor;
    // Recentring the sheet can put a different label over the fixed X/Z legend.
    const QRectF movedCorner((corner.topLeft() - offset) / factor, corner.size() / factor);
    if (!clearOf(movedCorner) || ratio(aboveAxes) > factor)
    {
        page = ratio(aboveAxes) >= ratio(standard) ? aboveAxes : standard;
        factor = ratio(page);
        offset = page.center() - extent.center() * factor;
    }
}
void SectionPan::constrain()
{
    if (manual())
    {
        // Allow a detail near either end to reach the centre without losing the sheet.
        const auto axis = [](double shift, double first, double last, double low, double high) {
            const double visible = std::min({100., (last - first) / 2., (high - low) / 2.});
            return std::clamp(shift, low + visible - last, high - visible - first);
        };
        offset = {axis(offset.x(), extent.left() * factor, extent.right() * factor, page.left(), page.right()),
                  axis(offset.y(), extent.top() * factor, extent.bottom() * factor, page.top(), page.bottom())};
        return;
    }
    const auto axis = [](double shift, double low, double high)
    {
        return std::clamp(shift, std::min(0., low), std::max(0., high));
    };
    offset = {axis(offset.x(), page.right() - extent.right(), page.left() - extent.left()),
              axis(offset.y(), page.bottom() - extent.bottom(), page.top() - extent.top())};
    if (!available())
        offset = {};
}
void SectionPan::reveal(QRectF caption)
{
    if (!available() || caption.isEmpty())
        return;
    caption = toView(caption);
    if (manual() && !page.intersects(caption))
    {
        // A selection from the list can be many screen widths away. Bring
        // the surrounding detail into view, keeping the chosen zoom level.
        offset += page.center() - caption.center();
        constrain();
        return;
    }
    const auto shift = [](double first, double last, double low, double high)
    {
        if (last - first > high - low) return (low + high - first - last) / 2;
        if (first < low) return low - first;
        if (last > high) return high - last;
        return 0.;
    };
    const double dx = shift(caption.left(), caption.right(), page.left() + 3, page.right() - 3);
    const double bottom = manual() && caption.left() + dx < axesLimit.x() ? axesLimit.y() : page.bottom();
    offset += QPointF(dx, shift(caption.top(), caption.bottom(), page.top() + 3, bottom - 3));
    constrain();
}

namespace
{
void paintDimensionLine(QPainter& p, const PlacedDimension& mark)
{
    if (mark.text.diameter)
    {
        drawDimensionArrow(p, mark.line.p1(), mark.line.p2(), true, mark.radialLength ? 7. : 10., mark.insideArrows());
        const auto top = std::min(mark.line.y1(), mark.line.y2()), bottom = std::max(mark.line.y1(), mark.line.y2());
        if (mark.caption.top() < top)
            p.drawLine(QPointF(mark.line.x1(), top), QPointF(mark.line.x1(), mark.caption.top()));
        if (mark.caption.bottom() > bottom)
            p.drawLine(QPointF(mark.line.x1(), bottom), QPointF(mark.line.x1(), mark.caption.bottom()));
    }
    else
    {
        drawDimensionArrow(p, mark.line.p1(), mark.line.p2(), true, 9, mark.insideArrows());
        const double left = std::min(mark.line.x1(), mark.line.x2()), right = std::max(mark.line.x1(), mark.line.x2());
        if (mark.caption.right() < left)
            p.drawLine(QPointF(mark.caption.left() - 2, mark.line.y1()), QPointF(left, mark.line.y1()));
        else if (mark.caption.left() > right)
            p.drawLine(QPointF(right, mark.line.y1()), QPointF(mark.caption.right() + 2, mark.line.y1()));
    }
}

void paintWitnesses(QPainter& p, const QVector<PlacedDimension>& marks, DimensionEmphasis emphasis,
                    const QPainterPath& clear, const QPainterPath& outsideMaterial)
{
    for (const bool outside : {false, true})
    {
        bool clipping = false;
        for (const auto& mark : marks)
        {
            if (mark.text.emphasis != emphasis || mark.extensions.isEmpty() || outside == (mark.boreDepth || mark.text.diameter))
                continue;
            if (!clipping)
            {
                p.save();
                p.setClipPath(outside ? outsideMaterial : clear, Qt::IntersectClip);
                clipping = true;
            }
            p.drawLines(mark.extensions);
        }
        if (clipping)
            p.restore();
    }
}
}

void paintSectionDimensions(QPainter& p, const QVector<PlacedDimension>& marks, const QPainterPath& material,
                            const SectionLinework& outline, QLineF axis, double scale)
{
    QPainterPath captions, page;
    captions.setFillRule(Qt::WindingFill);
    double left = std::min(axis.x1(), axis.x2()), right = std::max(axis.x1(), axis.x2());
    const double y = axis.y1();
    for (const auto& mark : marks)
    {
        // Length labels already include padding on all four sides. Extending
        // the mask upwards clips the highlighted contour above the first row.
        const double inset = mark.text.diameter ? -2. : .5;
        captions.addRect(mark.caption.adjusted(inset, inset, -inset, -inset));
        if (mark.text.diameter && mark.caption.top() <= y && y <= mark.caption.bottom())
        {
            left = std::min(left, mark.caption.left() - 8);
            right = std::max(right, mark.caption.right() + 8);
        }
    }
    page.addRect(drawingViewport(p).adjusted(-4, -4, 4, 4));
    const auto clear = page.subtracted(captions), outsideMaterial = clear.subtracted(material);
    const auto paintLines = [&](DimensionEmphasis emphasis)
    {
        for (const auto& mark : marks)
            if (mark.text.emphasis == emphasis)
                paintDimensionLine(p, mark);
    };
    p.save();
    p.setPen(QPen(muted(), .85));
    paintWitnesses(p, marks, DimensionEmphasis::Normal, clear, outsideMaterial);
    p.setPen(QPen(ink(), outline.contourWidth));
    p.drawPath(outline.contour);
    p.setPen(QPen(ink(), outline.projectionWidth));
    p.drawPath(outline.projections);
    p.setPen(QPen(ink(), 1));
    paintLines(DimensionEmphasis::Normal);
    drawCenterLine(p, {left, y}, {right, y}, scale);
    // Shared witnesses and arrow tips belong to the active annotation at crossings.
    // The projected geometry, caption masks and hit areas stay the same when selection changes.
    for (auto emphasis : {DimensionEmphasis::Hovered, DimensionEmphasis::Selected})
    {
        const auto& edges = emphasis == DimensionEmphasis::Selected ? outline.selected : outline.hovered;
        if (edges.isEmpty() && std::none_of(marks.cbegin(), marks.cend(), [emphasis](const auto& mark) {
                return mark.text.emphasis == emphasis;
            }))
            continue;
        p.setPen(QPen(accentColor(), 1.15));
        paintWitnesses(p, marks, emphasis, clear, outsideMaterial);
        p.save();
        p.setClipPath(clear, Qt::IntersectClip);
        p.setPen(QPen(accentColor(), outline.contourWidth));
        p.drawPath(edges);
        p.setPen(QPen(accentColor(), 1.15));
        paintLines(emphasis);
        p.restore();
    }
    for (auto emphasis : {DimensionEmphasis::Normal, DimensionEmphasis::Hovered, DimensionEmphasis::Selected})
        for (const auto& mark : marks)
            if (mark.text.emphasis == emphasis)
            {
                auto label = mark.text;
                label.bounds = mark.caption;
                drawDimensionLabel(p, label);
            }
    p.restore();
}
} // namespace pf::ui
