#pragma once
#include "engine.h"
#include "model.h"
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
    QString selectableSurface(qsizetype i) const
    {
        const auto& id = surfaces[i];
        // A neck or bore refers to its cylinder; the adjacent radial shoulder is a different face.
        return id == "front" || id == "back" || points[i].x() != points[(i + 1) % points.size()].x() ? id : QString{};
    }
};
inline ProfileOutline profileOutline(const TurningProfile& profile, bool calculated = false)
{
    ProfileOutline result;
    if (profile.outer.isEmpty())
        return result;
    // A shoulder belongs to the smaller OD or the larger bore, in either setup.
    const auto shoulderId = [](const Land& a, const Land& b, bool inside = false)
    {
        return ((a.diameter.aim() < b.diameter.aim()) != inside ? a.id : b.id) + "/shoulder";
    };
    auto edge = [&](const QPointF& start, const QString& id)
    {
        result.points.append(start);
        result.surfaces.append(id);
    };
    const auto diameter = [&](const Land& l) { return (calculated ? l.diameter.aim() : l.diameter.nominal) / 2; };
    double z = 0;
    const auto appendLand = [&](const Land& land, double endZ, bool inside, const QString& shoulder)
    {
        const double r = diameter(land);
        const double direction = inside ? 1. : -1.;
        const auto& start = inside ? land.backChamfer : land.frontChamfer;
        const auto& end = inside ? land.frontChamfer : land.backChamfer;
        if (start.present())
            edge({z, r + direction * start.radial}, land.id + (inside ? "/backChamfer" : "/frontChamfer"));
        edge({z + direction * start.axial, r}, land.id);
        if (end.present())
            edge({endZ - direction * end.axial, r}, land.id + (inside ? "/frontChamfer" : "/backChamfer"));
        edge({endZ, r + direction * end.radial}, shoulder);
        z = endZ;
    };
    for (qsizetype i = 0; i < profile.outer.size(); ++i)
    {
        const auto& l = profile.outer[i];
        appendLand(l, z - (calculated ? l.length.aim() : l.length.nominal), false,
                   i + 1 < profile.outer.size() ? shoulderId(l, profile.outer[i + 1]) : QString("back"));
    }
    if (profile.inner.isEmpty())
    {
        edge({z, 0}, {});
        edge({0, 0}, "front");
    }
    else
        for (qsizetype i = profile.inner.size(); i-- > 0;)
        {
            const auto& l = profile.inner[i];
            appendLand(l, calculated ? -profile.span(l.id).first : z + l.length.nominal, true,
                       i > 0 ? shoulderId(l, profile.inner[i - 1], true) : QString("front"));
        }
    return result;
}
// Stock after facing and axial drilling, before the bore is enlarged by a bar.
inline ProfileOutline drilledStock(const Parameters& p, const Calculations& c)
{
    const double r = p.n("stockDiameter") / 2, hole = c.boreEntryDiameter / 2;
    if (!(hole > 0 && hole < r && c.cutLength > 0 && c.drillDepth > c.cutLength && c.drillDepth < c.stockLength))
        return {};
    return {{{0, r}, {-c.stockLength, r}, {-c.stockLength, 0}, {-c.drillDepth, 0},
             {-c.cutLength, hole}, {0, hole}}, {{}, {}, {}, "drill/tip", "drill", {}}};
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
    const auto lo = [&](const QString& key)
    {
        const auto& d = dimension(key);
        return p.n(key) + p.n(d.lower);
    };
    const auto hi = [&](const QString& key)
    {
        const auto& d = dimension(key);
        return p.n(key) + p.n(d.upper);
    };
    return hi("flangeWidth") < lo("length") && hi("counterboreDepth") < lo("length") &&
           hi("bodyDiameter") < lo("flangeDiameter") && hi("boreDiameter") < lo("counterboreDiameter") &&
           lo("bodyDiameter") - hi("boreDiameter") >= 6 - 1e-8 &&
           lo("flangeDiameter") - hi("counterboreDiameter") >= 6 - 1e-8 &&
           (hi("counterboreDepth") < lo("flangeWidth") || lo("bodyDiameter") - hi("counterboreDiameter") >= 6 - 1e-8) &&
           lo("flangeWidth") > .5 && lo("counterboreDepth") > .5;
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
    const auto c = calculate(p);
    const auto length = calculated ? c.targetLength : p.n("length");
    const auto flange = calculated ? c.targetFlangeDiameter : p.n("flangeDiameter");
    const auto body = calculated ? c.targetBodyDiameter : p.n("bodyDiameter");
    const auto bore = calculated ? c.targetBoreDiameter : p.n("boreDiameter");
    const auto cb = calculated ? c.targetCounterboreDiameter : p.n("counterboreDiameter");
    const auto width = calculated ? c.targetFlangeWidth : p.n("flangeWidth");
    const auto depth = calculated ? c.targetCounterboreDepth : p.n("counterboreDepth");
    return {{{0, flange / 2},     {-width, flange / 2}, {-width, body / 2}, {-length, body / 2},
             {-length, bore / 2}, {-depth, bore / 2},   {-depth, cb / 2},   {0, cb / 2}},
            {"flangeDiameter", "bodyDiameter/shoulder", "bodyDiameter", "back", "boreDiameter",
             "counterboreDiameter/shoulder", "counterboreDiameter", "front"}};
}
inline QVector<QPointF> axisContour(const Parameters& p, bool calculated = false)
{
    return hasProfile(p) ? profileOutline(profileOf(p), calculated).points : sleeveOutline(p, calculated).points;
}
inline QVector<QLineF> sectionProjectionEdges(const TurningProfile& profile, bool calculated = false)
{
    QVector<QLineF> edges;
    double z = 0, previousRadius = 0;
    for (const auto& land : profile.inner)
    {
        const double radius = (calculated ? land.diameter.aim() : land.diameter.nominal) / 2;
        const double frontRadius = radius + land.frontChamfer.radial;
        if (!qFuzzyCompare(previousRadius, frontRadius))
        {
            const double opening = previousRadius > 0 ? std::min(previousRadius, frontRadius) : frontRadius;
            edges.append({{z, opening}, {z, -opening}});
        }
        if (land.frontChamfer.present())
            edges.append({{z - land.frontChamfer.axial, radius}, {z - land.frontChamfer.axial, -radius}});
        z = calculated ? -profile.span(land.id).second : z - land.length.nominal;
        if (land.backChamfer.present())
            edges.append({{z + land.backChamfer.axial, radius}, {z + land.backChamfer.axial, -radius}});
        previousRadius = radius + land.backChamfer.radial;
    }
    if (!profile.inner.isEmpty())
        edges.append({{z, previousRadius}, {z, -previousRadius}});
    return edges;
}
inline QVector<QLineF> sectionProjectionEdges(const Parameters& p, bool calculated = false)
{
    if (hasProfile(p))
        return sectionProjectionEdges(profileOf(p), calculated);
    const auto c = calculate(p);
    const auto length = calculated ? c.targetLength : p.n("length");
    const auto depth = calculated ? c.targetCounterboreDepth : p.n("counterboreDepth");
    const auto bore = (calculated ? c.targetBoreDiameter : p.n("boreDiameter")) / 2;
    const auto counterbore = (calculated ? c.targetCounterboreDiameter : p.n("counterboreDiameter")) / 2;
    return {
        {{-length, bore}, {-length, -bore}}, {{-depth, bore}, {-depth, -bore}}, {{0, counterbore}, {0, -counterbore}}};
}
} // namespace pf
