#include "profile_setup.h"
#include "numerics.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace pf::compute
{
namespace
{
bool isExternalGroove(std::span<const ProfileGripLand> lands, std::optional<std::size_t> center)
{
    if (!center)
        return false;
    const auto i = *center;
    if (i == 0 || i >= lands.size() - 1)
        throw std::out_of_range("Profile grip groove must refer to an interior land.");
    return lands[i].diameter.aim() < std::min(lands[i - 1].diameter.aim(), lands[i + 1].diameter.aim()) - .00001;
}
}

ProfileSetup calculateProfileSetup(const ProfileSetupInput& input)
{
    ProfileSetup c;
    c.targetLength = input.targetLength;
    if (input.outer.empty())
        return c;
    c.targetBodyDiameter = input.outer.back().diameter.aim();
    c.targetFlangeDiameter = input.outer.front().diameter.aim();
    c.targetBoreDiameter = input.lastBoreDiameter ? input.lastBoreDiameter->aim() : 0;
    c.cutLength = roundTo(c.targetLength + input.trimAllowance);
    c.cutoffWidth = input.cutoffWidth;
    c.partingFrontZ = -c.cutLength;
    c.partingBackZ = roundTo(c.partingFrontZ - c.cutoffWidth);
    const auto front = input.frontFacingAllowance;
    c.boreEntryDiameter = input.stockBore;
    auto overhang = front - c.partingBackZ + input.chuckClearance;
    if (input.lastBoreDiameter && input.stockBore == 0)
    {
        const auto& drill = input.drill;
        if (drill && drill->angle >= .01 && drill->angle <= 179.99 && drill->diameter >= .001 &&
            drill->diameter <= 10000)
        {
            // The full diameter must reach the parting plane. Round the tip extension outwards.
            const auto tip = drill->diameter / (2 * std::tan(drill->angle * std::numbers::pi / 360.));
            c.drillDepth = roundTo(c.cutLength + std::ceil(tip * 1000. - 1.e-8) / 1000.);
            c.boreEntryDiameter = drill->diameter;
            overhang = std::max(overhang, front + c.drillDepth + input.clearanceZ);
        }
    }
    c.stockOverhang = input.autoBlankOverhang ? roundTo(overhang) : input.blankOverhang;
    c.rawStockLength = input.autoBlankLength ? roundTo(c.stockOverhang + input.inputGripLength) : input.blankLength;
    c.stockLength = roundTo(c.rawStockLength - front);
    c.gripLength = roundTo(c.rawStockLength - c.stockOverhang);
    c.jawsFrontZ = roundTo(front - c.stockOverhang);
    c.chuckClearance = roundTo(c.partingBackZ - c.jawsFrontZ);
    c.clearOut = roundTo(input.stockDiameter + 2 * input.clearanceX);
    c.clearIn = roundTo(c.boreEntryDiameter - 2 * input.clearanceX);
    const SizeSpec* previous = nullptr;
    double seatBegin = 0;
    std::ptrdiff_t firstLand = 0;
    for (std::size_t i = 0; i < input.outer.size(); ++i)
    {
        const auto& land = input.outer[i];
        if (!land.turnedInFirstSetup || isExternalGroove(input.outer, land.grooveCenter))
        {
            previous = nullptr;
            continue;
        }
        // Independently toleranced adjacent diameters could leave a shoulder.
        // Join lands only when both specifications fix the same diameter.
        const auto& diameter = land.diameter;
        if (!previous || land.frontChamfer.present() || previous->lower != previous->upper ||
            diameter.lower != diameter.upper ||
            std::abs((previous->nominal + previous->lower) - (diameter.nominal + diameter.lower)) > 1e-8)
        {
            seatBegin = roundTo(land.begin + land.frontChamfer.axial);
            firstLand = static_cast<std::ptrdiff_t>(i);
        }
        previous = land.backChamfer.present() ? nullptr : &diameter;
        const double seatEnd = std::min(land.end - land.backChamfer.axial, c.targetLength - SecondGripFaceClearance);
        const double usable = std::max(0., roundTo(seatEnd - seatBegin));
        if (c.firstGripLand < 0 || usable > c.availableSecondGrip || firstLand == c.firstGripLand)
        {
            c.availableSecondGrip = usable;
            c.firstGripLand = firstLand;
            c.lastGripLand = static_cast<std::ptrdiff_t>(i);
        }
        if (usable >= ProfileGripLength)
        {
            c.secondClampStart = seatBegin;
            c.secondClampEnd = seatBegin + ProfileGripLength;
            c.softJawPocketDiameter = diameter.aim();
            c.softJawPocketDepth = c.secondClampEnd;
            break;
        }
    }
    return c;
}
} // namespace pf::compute
