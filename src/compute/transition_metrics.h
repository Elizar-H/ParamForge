#pragma once

#include "numerics.h"
#include <algorithm>
#include <cmath>
#include <span>

namespace pf::compute
{
// Pass coordinates are in mm. A facing pass is axial; all other motions
// here are expressed as commanded diameters, so their cut is half the change.
inline double actualMaximumPassDepth(std::span<const double> coordinates, double from, bool facing)
{
    double maximum = 0;
    for (const auto current : coordinates)
    {
        maximum = std::max(maximum, std::abs(current - from));
        from = current;
    }
    return roundTo(facing ? maximum : maximum / 2, 4);
}
} // namespace pf::compute
