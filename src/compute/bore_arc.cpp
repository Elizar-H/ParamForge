#include "bore_arc.h"
#include "nc_circular_candidate.h"
#include "numerics.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <unordered_map>

namespace pf::compute
{
namespace
{
constexpr double scale = ArcWireTicksPerMillimetre;
using Tick = std::int64_t;

// I and K are relative offsets in whole wire ticks, even when X is odd.
struct Offset
{
    Tick z, r;
    Tick squared() const { return z * z + r * r; }
};

double distance(Point a, Point b)
{
    return std::hypot(a.z - b.z, a.r - b.r);
}

Point snapped(Point p)
{
    return {roundTo(p.z, 4), roundTo(2 * p.r, 4) / 2};
}

// A chord's maximum distance to the ideal center is at an endpoint, the
// minimum is at the clamped orthogonal projection. Check the entire link.
bool fits(Point a, Point b, Point center, double radius)
{
    const double z = b.z - a.z, r = b.r - a.r;
    if (a == b)
        return true;
    const double t = std::clamp(((center.z - a.z) * z + (center.r - a.r) * r) / (z * z + r * r), 0., 1.);
    return distance({a.z + t * z, a.r + t * r}, center) >= radius - BoreArcPathError &&
           std::max(distance(a, center), distance(b, center)) <= radius + BoreArcPathError;
}

[[noreturn]] void noFit()
{
    throw std::domain_error("Не удалось вписать внутреннюю дугу в сетку координат УП с точностью 0,0002 мм.");
}
} // namespace

BoreArcPath boreArcPath(const BoreArcGeometry& arc, double nose, double minimumR)
{
    if (!(nose > 0 && nose < arc.radius))
        throw std::domain_error("Радиус вершины оправки должен быть меньше радиуса внутренней дуги.");
    const double radius = arc.radius - nose;
    const Point center{-arc.centerDepth - nose, arc.centerR + nose};
    const double ratio = radius / arc.radius;
    // If a translated rough contour would run below the return diameter,
    // intersect it with the previously opened cylinder before compensating.
    const auto offset = [&](double z, double r)
    {
        const double y = std::max(r, minimumR) - arc.centerR;
        if (!(y > 0 && y < arc.radius))
            noFit();
        if (minimumR > r)
            z = std::sqrt((arc.radius - y) * (arc.radius + y));
        return Point{z * ratio, y * ratio};
    };
    const Point a = offset(arc.centerDepth - arc.start, arc.entryR);
    const Point b = offset(arc.end - arc.centerDepth, arc.exitR);
    const double target = radius * scale;
    if (!(target >= 1 && target <= ArcPhysicalCoordinateLimit && a.z > 0 && a.r > 0 && b.z > 0 && b.r > 0 &&
          std::isfinite(center.z) && std::isfinite(center.r)))
        noFit();

    const Point first{center.z + a.z, center.r + a.r}, last{center.z - b.z, center.r + b.r};
    const auto entry = snapped(first), exit = snapped(last), c = snapped(center);
    const auto point = [c](Offset v, int side)
    {
        return snapped({c.z + side * v.z / scale, c.r + v.r / scale});
    };
    const auto nearest = [](Point p) { return Offset{std::llround(p.z * scale), std::llround(p.r * scale)}; };
    Offset u = nearest(a), v = nearest(b);
    // Keep an exactly representable arc (including a symmetric crown) in one
    // block. Otherwise find the shortest pair of end chords on the same grid.
    if (u.squared() != v.squared())
    {
        // Both rays point up. Walking towards the crown decreases |Z| and
        // increases R. Limit the search by the sagitta of one wire tick.
        const double trim = std::sqrt(8 * target - 4);
        const auto visit = [&](Point p, auto accept)
        {
            const double x = p.z * scale, y = p.r * scale;
            const bool steep = x > y;
            const auto base = std::llround(steep ? y : x);
            for (Tick i = 0; i <= trim; ++i)
            {
                const Tick coord = steep ? base + i : base - i;
                if (coord <= 0 || coord >= target)
                    break;
                const Tick other = std::llround(std::sqrt((target - coord) * (target + coord)));
                for (Tick j = other - 1; j <= other + 1; ++j)
                {
                    if (j <= 0)
                        continue;
                    const Offset w = steep ? Offset{j, coord} : Offset{coord, j};
                    const double length = std::hypot(x - w.z, y - w.r);
                    if (length <= trim && std::abs(std::sqrt(double(w.squared())) - target) <= 1.)
                        accept(w, length);
                }
            }
        };
        struct Candidate { Offset offset; double length; };
        std::unordered_map<Tick, Candidate> starts;
        visit(a, [&](Offset w, double length)
        {
            const auto p = point(w, 1);
            if (distance(p, first) > BoreArcPathError && (p.z >= entry.z || p.r < entry.r))
                return;
            const auto [it, added] = starts.emplace(w.squared(), Candidate{w, length});
            if (!added && length < it->second.length)
                it->second = {w, length};
        });
        double best = std::numeric_limits<double>::infinity();
        visit(b, [&](Offset w, double length)
        {
            const auto it = starts.find(w.squared());
            if (it == starts.end() || length + it->second.length >= best)
                return;
            const auto p = point(w, -1), q = point(it->second.offset, 1);
            if (distance(p, last) > BoreArcPathError && (p.z <= exit.z || p.r < exit.r))
                return;
            if (!fits(entry, q, center, radius) || !fits(p, exit, center, radius))
                return;
            best = length + it->second.length;
            u = it->second.offset;
            v = w;
        });
    }
    const auto from = point(u, 1), to = point(v, -1);
    // Equal squared radii are mandatory, not a floating-point tolerance.
    // The center shift plus radius change bounds every point on the G3.
    if (u.z <= 0 || v.z <= 0 || u.r <= 0 || v.r <= 0 || u.squared() != v.squared() ||
        distance(c, center) + std::abs(distance(from, c) - radius) > BoreArcPathError)
        noFit();
    return {distance(from, first) <= BoreArcPathError ? from : entry, from, to,
            distance(to, last) <= BoreArcPathError ? to : exit, c};
}
} // namespace pf::compute
