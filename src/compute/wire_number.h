#pragma once

#include <string>

namespace pf::compute
{
// Locale-independent decimal spelling for wire text. Validate the physical NC value
// before formatting it; "nan"/"inf" are presentation values, never NC operands.
inline constexpr int MaxWireDecimals = 15;

// Fixed base-10 precision in [0, MaxWireDecimals]; midpoints round away from zero.
std::string fixedNumber(double value, int decimals);
// As above, but trim fractional trailing zeros and normalize rounded minus zero.
std::string number(double value, int decimals = 4);
} // namespace pf::compute
