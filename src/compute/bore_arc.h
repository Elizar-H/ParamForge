#pragma once

#include "axial_profile.h"

namespace pf::compute
{
// Virtual tip on the final diameter, in Z and physical R. Roughing levels
// translate all five points by the same amount along R.
struct BoreArcPath
{
    Point entry, from, to, exit, center; // G1 to entry, [G1], G3 from -> to, [G1] to exit.
};

// Maximum contour error in the meridian, including the two optional end chords.
inline constexpr double BoreArcPathError = .0002;
// minimumR clips either flank in an already opened bore, in the same frame.
BoreArcPath boreArcPath(const BoreArcGeometry& arc, double nose, double minimumR);
} // namespace pf::compute
