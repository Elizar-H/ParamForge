#pragma once

#include <vector>

namespace pf::compute
{
// One diameter envelope, in positive depths measured from the current finished face.
class AxialStock
{
  public:
    struct Range
    {
        double begin, end;
    };

    AxialStock(double length, double diameter, bool bore);

    // A cut removes material inside its span. A rapid must also clear any
    // standing wall exactly at either end of the insert.
    enum class Bounds { Interior, IncludeWalls };
    double startingDiameter(double begin, double end, double target, Bounds bounds = Bounds::Interior) const;
    std::vector<Range> remaining(double end, double target) const;
    void remove(double begin, double end, double diameter);
    void flip(double finishedLength);

  private:
    struct Band
    {
        double begin, end, diameter;
    };
    std::vector<Band> bands;
    bool inside;
};
} // namespace pf::compute
