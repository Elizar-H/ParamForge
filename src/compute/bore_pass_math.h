#pragma once

#include "numerics.h"
#include <cmath>
#include <cstddef>

namespace pf::compute::detail
{
struct BorePassValues
{
    double depth = 0, runout = 0, availableRunout = 0;
};

// Same legacy machining-aim traversal for native strings and original Qt IDs.
// Accessors borrow the chain and preserve lookup/exception order, with no model copy.
template<class Matches, class SelectedSpan, class CalculatedTotal, class AimAt, class SpanAt>
BorePassValues borePassEndAt(std::size_t boreCount, bool flipped, double noseRadius, double trimAllowance,
                            Matches&& matches, SelectedSpan&& selectedSpan, CalculatedTotal&& calculatedTotal,
                            AimAt&& aimAt, SpanAt&& spanAt)
{
    const auto [begin, end] = selectedSpan();
    BorePassValues result{flipped ? roundTo(calculatedTotal() - begin) : end};

    const auto count = static_cast<std::ptrdiff_t>(boreCount);
    for (std::ptrdiff_t i = 0; i < count; ++i)
        if (matches(static_cast<std::size_t>(i)))
        {
            const int direction = flipped ? -1 : 1;
            const auto next = i + direction;
            if (next < 0 || next >= count)
            {
                if (!flipped)
                    result.depth = roundTo(result.depth + trimAllowance);
            }
            else if (aimAt(static_cast<std::size_t>(next)) > aimAt(static_cast<std::size_t>(i)))
            {
                // Move the virtual tip past the shoulder so its tangent reaches the corner.
                result.runout = std::ceil(noseRadius * 1000 - 1.e-8) / 1000;
                auto lastOpen = next;
                for (auto j = next + direction; j >= 0 && j < count; j += direction)
                {
                    if (aimAt(static_cast<std::size_t>(j)) < aimAt(static_cast<std::size_t>(i)))
                        break;
                    lastOpen = j;
                }
                const auto [openBegin, openEnd] = spanAt(static_cast<std::size_t>(lastOpen));
                result.availableRunout = flipped ? roundTo(begin - openBegin) : roundTo(openEnd - end);
                result.depth = roundTo(result.depth + result.runout);
            }
            break;
        }
    return result;
}
} // namespace pf::compute::detail
