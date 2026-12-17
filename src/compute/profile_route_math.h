#pragma once

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <utility>

namespace pf::compute::detail
{
inline constexpr double RouteDiameterTolerance = .00001;

template<class Lands>
void reverseAxialChain(Lands& lands)
{
    std::reverse(lands.begin(), lands.end());
    for (auto& land : lands)
        std::swap(land.frontChamfer, land.backChamfer);
}

template<class Matches, class AimAt>
bool externalGrooveAt(std::size_t outerCount, Matches&& matches, AimAt&& aimAt)
{
    for (std::size_t i = 1; i + 1 < outerCount; ++i)
        if (matches(i))
            return aimAt(i) < std::min(aimAt(i - 1), aimAt(i + 1)) - RouteDiameterTolerance;
    return false;
}

// IDs are borrower-owned: native callers use UTF-8, legacy Qt facades can
// still compare raw UTF-16 without copies or re-encoding aliases.
template<class Groove, class Count, class Matches, class AimAt>
bool canApproachAt(bool first, bool second, bool front, bool back, Groove&& groove,
                   Count&& count, Matches&& matches, AimAt&& aimAt)
{
    if (!first && !second)
        return false;
    if (front || groove())
        return first;
    if (back)
        return second;
    for (const bool inside : {false, true})
        for (std::size_t i = 0; i < count(inside); ++i)
        {
            if (!matches(inside, i))
                continue;
            const auto begin = first ? 0 : i + 1;
            const auto end = first ? i : count(inside);
            for (auto other = begin; other < end; ++other)
            {
                const bool blocked = inside ? aimAt(inside, other) < aimAt(inside, i) - RouteDiameterTolerance
                                            : aimAt(inside, other) > aimAt(inside, i) + RouteDiameterTolerance;
                if (blocked)
                    return false;
            }
            return true;
        }
    return false;
}

template<class Matches, class RearApproach, class RearNext>
bool continuesToPartingAt(bool first, std::size_t outerCount, Matches&& matches,
                          RearApproach&& rearApproach, RearNext&& rearNext)
{
    if (!first || outerCount == 0)
        return false;
    if (matches(outerCount - 1))
        return true;
    for (std::size_t i = 0; i + 1 < outerCount; ++i)
        if (matches(i))
            return rearApproach() && rearNext(i + 1);
    return false;
}
} // namespace pf::compute::detail
