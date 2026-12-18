void boreArcLattice()
{
    c::ProfileGeometry shape;
    shape.inner = {{"id1", {56.}, {30.}, {1., 1.}, {}, 0., {22., 25.}},
                   {"id2", {46.}, {88.}, {}, {}}};
    // Exercise both signs of the center and a fractional dimension. Check
    // the whole compensated path independently of the circular post.
    for (double bore : {46., 47.3, 48., 50.})
        for (double radius : {17., 25., 25.001, 28., 30., 34., 45.})
        {
            shape.inner[1].diameter.nominal = bore;
            shape.inner[0].boreArc.radius = radius;
            const auto arc = c::boreArcGeometry(shape, true);
            check(bool(arc), "supported bore shape");
            if (!arc)
                continue;
            checkNear(arc->radiusAt(8.), 28., "entry radius on the cylinder");
            checkNear(arc->radiusAt(30.), bore / 2, "exit radius on the cylinder");
            check(arc->peak() > 28. && (radius < 30. || arc->centerR < 0.), "trimmed upper branch");
            for (double nose : {.2, .4, .8})
                for (double floor : {bore / 2, 26., 28.})
                {
                    const auto path = c::boreArcPath(*arc, nose, floor);
                    const auto ticks = [](c::Point p) { return c::exactXzTickPoint(p.z, p.r); };
                    const auto a = ticks(path.from), b = ticks(path.to), center = ticks(path.center);
                    check(a && b && center && ticks(path.entry) && ticks(path.exit), "all points on controller grid");
                    if (!a || !b || !center)
                        continue;
                    const auto norm = [&](auto p)
                    {
                        const auto z = p.z - center->z, r = p.r - center->r;
                        return z * z + r * r;
                    };
                    check(norm(*a) == norm(*b) && (center->r - a->r) % 2 == 0 &&
                          (center->z - a->z) % 2 == 0, "I/K offsets and both squared radii exact");
                    check(path.entry.z >= path.from.z && a->z > center->z && center->z > b->z &&
                          path.to.z >= path.exit.z && a->r > center->r && b->r > center->r, "G3 crosses the crown");
                    const auto error = [&](c::Point p)
                    {
                        return std::abs(std::hypot(p.z + nose + arc->centerDepth, p.r - nose - arc->centerR)
                                        + nose - radius);
                    };
                    const double cutRadius = std::hypot(path.from.z - path.center.z, path.from.r - path.center.r);
                    const double start = std::atan2(path.from.r - path.center.r, path.from.z - path.center.z);
                    const double end = std::atan2(path.to.r - path.center.r, path.to.z - path.center.z);
                    for (int i = 0; i <= 32; ++i)
                    {
                        const double t = i / 32., angle = std::lerp(start, end, t);
                        const auto between = [t](c::Point u, c::Point v)
                        { return c::Point{std::lerp(u.z, v.z, t), std::lerp(u.r, v.r, t)}; };
                        check(error(between(path.entry, path.from)) < .000201 &&
                              error(between(path.to, path.exit)) < .000201 &&
                              error({path.center.z + cutRadius * std::cos(angle),
                                     path.center.r + cutRadius * std::sin(angle)}) < .000201, "bounded contour error");
                    }
                    const auto contact = [&](c::Point p)
                    {
                        const double dz = p.z - path.center.z, dr = p.r - path.center.r;
                        const double size = std::hypot(dz, dr);
                        return c::Point{p.z + nose + nose * dz / size, p.r - nose + nose * dr / size};
                    };
                    const auto entry = contact(path.entry), exit = contact(path.exit);
                    check(std::hypot(entry.z + 8., entry.r - 28.) < .00021, "entry reaches lip");
                    check(std::abs(exit.r - floor) < .00021, "exit touches current bore");
                    if (floor == bore / 2)
                        check(std::abs(exit.z + 30.) < .00021, "full path reaches bore junction");
                }
        }
}
