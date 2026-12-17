#include "axial_stock.h"
#include "numerics.h"
#include <algorithm>

namespace pf::compute
{
AxialStock::AxialStock(double length, double diameter, bool bore) : bands{{0, length, diameter}}, inside(bore) {}

double AxialStock::startingDiameter(double begin, double end, double target, Bounds bounds) const
{
    for (const auto& band : bands)
        if (bounds == Bounds::IncludeWalls ? band.begin <= end && band.end >= begin
                                           : band.begin < end && band.end > begin)
            target = inside ? std::min(target, band.diameter) : std::max(target, band.diameter);
    return target;
}

std::vector<AxialStock::Range> AxialStock::remaining(double end, double target) const
{
    std::vector<Range> work;
    for (const auto& band : bands)
    {
        if (band.begin >= end)
            break;
        if (inside ? band.diameter >= target : band.diameter <= target)
            continue;
        const double last = std::min(band.end, end);
        if (!work.empty() && work.back().end == band.begin)
            work.back().end = last;
        else
            work.push_back({band.begin, last});
    }
    return work;
}

void AxialStock::remove(double begin, double end, double diameter)
{
    std::vector<Band> after;
    auto append = [&](double first, double last, double value)
    {
        if (first >= last)
            return;
        if (!after.empty() && after.back().diameter == value)
            after.back().end = last;
        else
            after.push_back({first, last, value});
    };
    for (const auto& band : bands)
    {
        append(band.begin, std::min(begin, band.end), band.diameter);
        append(std::max(begin, band.begin), std::min(end, band.end),
               inside ? std::max(diameter, band.diameter) : std::min(diameter, band.diameter));
        append(std::max(end, band.begin), band.end, band.diameter);
    }
    bands.swap(after);
}

void AxialStock::flip(double finishedLength)
{
    std::vector<Band> reversed;
    for (auto it = bands.crbegin(); it != bands.crend(); ++it)
        if (it->begin < finishedLength)
            reversed.push_back({roundTo(std::max(0., finishedLength - it->end)),
                                roundTo(finishedLength - it->begin), it->diameter});
    bands.swap(reversed);
}
} // namespace pf::compute
