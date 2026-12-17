#include "passes.h"
#include "errors.h"
#include "numerics.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace pf::compute
{
namespace
{
struct PassGrid
{
    std::int64_t first, last, count; // Absolute posted coordinates in micrometres.
};

PassGrid postedPassGrid(double start, double finish, double depth, PassAxis axis)
{
    constexpr double coordinateLimit = 10000;
    constexpr double tickEpsilon = 1.e-8; // Suppress floating noise on integral micrometres.
    if (!std::isfinite(start) || !std::isfinite(finish) || !std::isfinite(depth) || depth <= 0 ||
        std::abs(start) > coordinateLimit || std::abs(finish) > coordinateLimit)
        throw ComputeError(ComputeErrorCode::InvalidPassParameters, "Некорректные параметры проходов.");
    const auto coordinateScale = axis == PassAxis::Diameter ? 2000. : 1000.;
    const auto step = std::int64_t(std::floor(std::min(depth, 2 * coordinateLimit) * coordinateScale + tickEpsilon));
    if (step <= 0)
        throw ComputeError(ComputeErrorCode::SubResolutionPass, "Глубина прохода меньше дискретности координат УП.");

    // Keep the existing final rounding, but round the incoming stock outward
    // so the first posted pass cannot remove more than the chosen depth.
    const auto finishTicks = dimensionTicks(finish);
    const auto rounded = (std::abs(finishTicks) + 5) / 10;
    const auto last = finishTicks < 0 ? -rounded : rounded;
    const auto startUm = start * 1000.;
    const bool increasing = finish > start;
    if (start == finish || (increasing ? last <= startUm + tickEpsilon : last >= startUm - tickEpsilon))
        return {last, last, 0};
    const auto first = std::int64_t(increasing ? std::floor(startUm + tickEpsilon) : std::ceil(startUm - tickEpsilon));
    return {first, last, (std::abs(last - first) + step - 1) / step};
}
} // namespace

std::int64_t passCount(double start, double finish, double depth, PassAxis axis)
{
    return postedPassGrid(start, finish, depth, axis).count;
}

std::vector<double> passes(double start, double finish, double depth, PassAxis axis)
{
    const auto [a, b, count] = postedPassGrid(start, finish, depth, axis);
    if (count > 400)
        throw ComputeError(ComputeErrorCode::PassLimit, "Число проходов превышает 400.");
    std::vector<double> result;
    result.reserve(static_cast<std::size_t>(count));
    for (std::int64_t i = 1; i <= count; ++i)
    {
        const auto numerator = a * count + (b - a) * i;
        const auto rounded = (std::abs(numerator) + count / 2) / count;
        result.push_back(static_cast<double>(numerator < 0 ? -rounded : rounded) / 1000.);
    }
    return result;
}
} // namespace pf::compute
