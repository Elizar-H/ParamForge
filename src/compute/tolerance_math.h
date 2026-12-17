#pragma once

#include <utility>

namespace pf::compute
{
// Authorization and parsing of a saved designation are performed by the caller.
enum class TolerancePosition { Hole, Shaft, SymmetricHole, SymmetricShaft, Standard };

// Nominal dimensions, tolerance widths and signed deviations are in millimetres.
double toleranceWidth(double nominal, int grade);
std::pair<double, double> standardDeviations(double nominal, TolerancePosition position, int grade);
std::pair<double, double> mediumDeviations(double nominal);
} // namespace pf::compute
