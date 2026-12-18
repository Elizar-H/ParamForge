#pragma once

#include "numerics.h"
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <utility>

namespace pf::compute::detail
{
// Borrow either native or Qt chains through their accessors. This computation
// never copies the chain or converts its identifiers.
enum class ProfileChain { outer, inner };

template<class LengthAt>
double sumAxialLengths(std::size_t count, LengthAt&& lengthAt)
{
    double sum = 0;
    for (std::size_t i = 0; i < count; ++i)
        sum += lengthAt(i);
    return roundTo(sum);
}

template<class ExplicitMatches>
std::optional<std::size_t> findDerivedBoreIndex(
    std::size_t count, bool firstEndLeft, bool hasExplicitId, ExplicitMatches&& explicitMatches)
{
    if (count == 0)
        return std::nullopt;
    if (hasExplicitId)
        for (std::size_t i = 0; i < count; ++i)
            if (explicitMatches(i))
                return i;
    // Older projects specify depths from the physical right face of the drawing.
    return firstEndLeft ? 0 : count - 1;
}

template<class AimAt, class Matches, class IsDerivedBore, class SameBoreId>
std::pair<double, double> findAxialSpan(
    std::size_t outerCount, std::size_t innerCount, AimAt&& aimAt, Matches&& matches,
    IsDerivedBore&& isDerivedBore, SameBoreId&& sameBoreId, bool opensAtBack = false)
{
    for (const auto chain : {ProfileChain::outer, ProfileChain::inner})
    {
        const bool inside = chain == ProfileChain::inner;
        const auto count = inside ? innerCount : outerCount;
        double start = 0;
        if (inside && opensAtBack)
        {
            start = sumAxialLengths(outerCount, [&](std::size_t od) { return aimAt(ProfileChain::outer, od); });
            start = roundTo(start - sumAxialLengths(innerCount, [&](std::size_t id) { return aimAt(ProfileChain::inner, id); }));
        }
        for (std::size_t i = 0; i < count; ++i)
        {
            // The original aim is checked even when the closing bore replaces it.
            double length = aimAt(chain, i);
            if (inside && isDerivedBore(i))
            {
                length = sumAxialLengths(outerCount, [&](std::size_t od) { return aimAt(ProfileChain::outer, od); });
                for (std::size_t other = 0; other < innerCount; ++other)
                    // Legacy duplicates are compared by ID, not by their index.
                    if (!sameBoreId(i, other))
                        length -= aimAt(ProfileChain::inner, other);
            }
            const auto end = roundTo(start + length);
            if (matches(chain, i))
                return {start, end};
            start = end;
        }
    }
    return {};
}
} // namespace pf::compute::detail
