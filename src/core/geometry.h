#pragma once
#include "compute/axial_profile.h"
#include "compute/legacy_geometry_validation.h"
#include "engine.h"
#include "model.h"
#include "sleeve_input_adapter.h"
#include "turning_profile.h"
#include <QLineF>
#include <QPointF>
#include <algorithm>
#include <cmath>

namespace pf
{
struct ProfileOutline
{
    QVector<QPointF> points;
    QStringList surfaces; // Identifies the edge starting at each point.
    std::vector<compute::OutlineArc> arcs = {};
    // A cut owns the complete contour under its land ID, including both
    // walls of a groove. Read the actual outline instead of NC block flags.
    static QString owner(const QString& edge) { return edge.section('/', 0, 0); }
    QStringList withEdges(const QStringList& owners) const
    {
        QStringList result = owners;
        for (const auto& edge : surfaces)
            if (edge.contains('/') && owners.contains(owner(edge)) && !result.contains(edge))
                result.append(edge);
        return result;
    }
    QString selectableSurface(qsizetype i) const
    {
        const auto& id = surfaces[i];
        if (id.endsWith("/shoulderRadius") || id.endsWith("/boreArc"))
            return owner(id);
        const bool face = id == "front" || id == "back";
        return face || compute::isSelectableSurface(false, points[i].x(), points[(i + 1) % points.size()].x())
            ? id : QString{};
    }
};

namespace geometry_detail
{
inline compute::ProfileGeometry axialProfile(const TurningProfile& profile, bool includeOutside = true)
{
    const auto size = [](const ProfileSize& s) { return compute::SizeSpec{s.nominal, s.lower, s.upper}; };
    const auto chamfer = [](const Chamfer& c) { return compute::ChamferSpec{c.axial, c.radial}; };
    const auto chain = [&](const QVector<Land>& lands)
    {
        std::vector<compute::AxialLand> result;
        result.reserve(static_cast<std::size_t>(lands.size()));
        for (const auto& land : lands)
            result.push_back({land.id.toStdString(), size(land.diameter), size(land.length),
                              chamfer(land.frontChamfer), chamfer(land.backChamfer), land.shoulderRadius, land.boreArc});
        return result;
    };
    return {includeOutside ? chain(profile.outer) : std::vector<compute::AxialLand>{}, chain(profile.inner),
            profile.firstEndLeft, profile.derivedBoreId.toStdString(), profile.blind};
}

inline ProfileOutline qtOutline(const compute::Outline& outline)
{
    ProfileOutline result;
    result.arcs = outline.arcs;
    result.points.reserve(static_cast<qsizetype>(outline.points.size()));
    result.surfaces.reserve(static_cast<qsizetype>(outline.surfaces.size()));
    for (const auto& point : outline.points)
        result.points.append(QPointF(point.z, point.r));
    for (const auto& id : outline.surfaces)
        result.surfaces.append(QString::fromStdString(id));
    return result;
}

inline QVector<QLineF> qtSegments(const std::vector<compute::Segment>& segments)
{
    QVector<QLineF> result;
    result.reserve(static_cast<qsizetype>(segments.size()));
    for (const auto& segment : segments)
        result.append({{segment.from.z, segment.from.r}, {segment.to.z, segment.to.r}});
    return result;
}

inline compute::SleeveGeometry sleeve(const Parameters& p, bool calculated)
{
    const auto c = calculate(p);
    return {calculated ? c.targetLength : p.n("length"),
            calculated ? c.targetFlangeDiameter : p.n("flangeDiameter"),
            calculated ? c.targetBodyDiameter : p.n("bodyDiameter"),
            calculated ? c.targetBoreDiameter : p.n("boreDiameter"),
            calculated ? c.targetCounterboreDiameter : p.n("counterboreDiameter"),
            calculated ? c.targetFlangeWidth : p.n("flangeWidth"),
            calculated ? c.targetCounterboreDepth : p.n("counterboreDepth")};
}
} // namespace geometry_detail

inline ProfileOutline profileOutline(const TurningProfile& profile, bool calculated = false)
{
    if (profile.outer.isEmpty())
        return {};
    return geometry_detail::qtOutline(compute::profileOutline(geometry_detail::axialProfile(profile), calculated));
}

inline ProfileOutline drilledStock(const Parameters& p, const Calculations& c)
{
    double fullDepth = c.cutLength;
    if (p.json().contains("turning"))
    {
        const auto profile = profileOf(p);
        if (profile.blind)
            fullDepth = profile.boreDepth(true);
    }
    return geometry_detail::qtOutline(compute::drilledStock(p.n("stockDiameter"), c.boreEntryDiameter, c.stockLength,
                                                           fullDepth, c.drillDepth));
}

inline bool drawablePart(const Parameters& p)
{
    if (hasProfile(p))
        return !profileOf(p).outer.isEmpty();
    for (const auto& d : dimensions())
    {
        const auto& f = field(d.nominal);
        if (!std::isfinite(p.n(d.nominal)) || p.n(d.nominal) < f.minimum || p.n(d.nominal) > f.maximum ||
            !std::isfinite(p.n(d.lower)) || !std::isfinite(p.n(d.upper)) || p.n(d.lower) > p.n(d.upper) ||
            p.n(d.nominal) + p.n(d.lower) <= 0)
            return false;
    }
    return compute::sleeveDrawableGeometry(sleeve_detail::geometryInput(p));
}
inline bool drawableSetup(const Parameters& p)
{
    if (hasProfile(p))
        return drawablePart(p) && p.n("stockDiameter") > p.n("stockBore") && p.n("stockBore") >= 0;
    return drawablePart(p) && std::isfinite(p.n("stockDiameter")) && std::isfinite(p.n("stockBore")) &&
           p.n("stockDiameter") > p.n("stockBore") && p.n("stockBore") > 0;
}

inline ProfileOutline sleeveOutline(const Parameters& p, bool calculated = false)
{
    return geometry_detail::qtOutline(compute::sleeveOutline(geometry_detail::sleeve(p, calculated)));
}

inline QVector<QPointF> axisContour(const Parameters& p, bool calculated = false)
{
    return hasProfile(p) ? profileOutline(profileOf(p), calculated).points : sleeveOutline(p, calculated).points;
}

inline QVector<QLineF> sectionProjectionEdges(const TurningProfile& profile, bool calculated = false)
{
    return geometry_detail::qtSegments(
        compute::sectionProjectionEdges(geometry_detail::axialProfile(profile, calculated), calculated));
}

inline QVector<QLineF> sectionProjectionEdges(const Parameters& p, bool calculated = false)
{
    if (hasProfile(p))
        return sectionProjectionEdges(profileOf(p), calculated);
    return geometry_detail::qtSegments(compute::sectionProjectionEdges(geometry_detail::sleeve(p, calculated)));
}
} // namespace pf
