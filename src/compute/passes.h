#pragma once

#include <cstdint>
#include <vector>

namespace pf::compute
{
// X coordinates are diameters; a radial cutting depth can move X by twice that depth.
enum class PassAxis { Diameter, Z };
std::int64_t passCount(double start, double finish, double depth, PassAxis axis);
std::vector<double> passes(double start, double finish, double depth, PassAxis axis = PassAxis::Diameter);
} // namespace pf::compute
