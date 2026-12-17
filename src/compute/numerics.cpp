#include "numerics.h"
#include "errors.h"
#include <cmath>
#include <cstdlib>

namespace pf::compute
{
double roundTo(double value, int decimals)
{
    const auto scale = std::pow(10.L, decimals);
    return static_cast<double>(std::round(static_cast<long double>(value) * scale) / scale);
}
std::int64_t dimensionTicks(double value)
{
    if (!std::isfinite(value) || std::abs(value) > 100000)
        throw ComputeError(ComputeErrorCode::DimensionOutOfRange, "Размеры превышают числовой диапазон расчёта.");
    return std::llround(value * 10000);
}
double roundedDimensionSum(std::initializer_list<double> terms)
{
    std::int64_t ticks = 0;
    for (const auto value : terms)
        ticks += dimensionTicks(value);
    const auto rounded = (std::abs(ticks) + 5) / 10;
    return static_cast<double>(ticks < 0 ? -rounded : rounded) / 1000.;
}
double target(double nominal, double lower, double upper)
{
    // Integer tenths of a micrometre preserve JS half-widths and midpoint ties.
    const auto numerator = 2 * dimensionTicks(nominal) + dimensionTicks(lower) + dimensionTicks(upper);
    const auto magnitude = std::abs(numerator);
    const auto rounded = (magnitude + 10) / 20;
    return static_cast<double>(numerator < 0 ? -rounded : rounded) / 1000.;
}
} // namespace pf::compute
