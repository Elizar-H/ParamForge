#pragma once
#include "model.h"
#include <algorithm>

namespace pf
{
// One diameter envelope, in positive depths measured from the current finished face.
class AxialStock
{
  public:
    struct Range
    {
        double begin, end;
    };

    AxialStock(double length, double diameter, bool bore) : bands{{0, length, diameter}}, inside(bore) {}

    // A cut removes material inside its span. A rapid must also clear any
    // standing wall exactly at either end of the insert.
    enum class Bounds { Interior, IncludeWalls };
    double startingDiameter(double begin, double end, double target, Bounds bounds = Bounds::Interior) const
    {
        for (const auto& band : bands)
            if (bounds == Bounds::IncludeWalls ? band.begin <= end && band.end >= begin
                                               : band.begin < end && band.end > begin)
                target = inside ? std::min(target, band.diameter) : std::max(target, band.diameter);
        return target;
    }

    QVector<Range> remaining(double end, double target) const
    {
        QVector<Range> work;
        for (const auto& band : bands)
        {
            if (band.begin >= end)
                break;
            if (inside ? band.diameter >= target : band.diameter <= target)
                continue;
            const double last = std::min(band.end, end);
            if (!work.isEmpty() && work.last().end == band.begin)
                work.last().end = last;
            else
                work.append({band.begin, last});
        }
        return work;
    }

    void remove(double begin, double end, double diameter)
    {
        QVector<Band> after;
        auto append = [&](double first, double last, double value)
        {
            if (first >= last)
                return;
            if (!after.isEmpty() && after.last().diameter == value)
                after.last().end = last;
            else
                after.append({first, last, value});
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

    void flip(double finishedLength)
    {
        QVector<Band> reversed;
        for (auto it = bands.crbegin(); it != bands.crend(); ++it)
            if (it->begin < finishedLength)
                reversed.append({roundTo(std::max(0., finishedLength - it->end)),
                                 roundTo(finishedLength - it->begin), it->diameter});
        bands.swap(reversed);
    }

  private:
    struct Band
    {
        double begin, end, diameter;
    };
    QVector<Band> bands;
    bool inside;
};
} // namespace pf
