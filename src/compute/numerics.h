#pragma once

#include <cstdint>
#include <initializer_list>

namespace pf::compute
{
// Model dimensions are in millimetres. One tick is 0.0001 mm.
double roundTo(double value, int decimals = 3);
std::int64_t dimensionTicks(double value);
double roundedDimensionSum(std::initializer_list<double> terms);
double target(double nominal, double lower, double upper);
} // namespace pf::compute
