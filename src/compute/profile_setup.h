#pragma once

#include "axial_profile.h"
#include <cstddef>
#include <optional>
#include <span>

namespace pf::compute
{
inline constexpr double ProfileGripLength = 25, SecondGripFaceClearance = 5;

// All lengths are in mm. Spans increase in depth from the active first datum.
struct ProfileGripLand
{
    double begin = 0, end = 0;
    SizeSpec diameter;
    ChamferSpec frontChamfer, backChamfer;
    bool turnedInFirstSetup = false;
    // First interior land with the same ID in the legacy chain, if any.
    // A potential groove is evaluated only when this seat candidate is reached.
    std::optional<std::size_t> grooveCenter;
    double shoulderRadius = 0; // Rounded part of the seat on its shoulder side.
};

struct ProfileSetupInput
{
    double targetLength = 0;
    std::span<const ProfileGripLand> outer;
    std::optional<SizeSpec> lastBoreDiameter;
    std::optional<ProfileDrillPoint> drill;
    double trimAllowance = 0, cutoffWidth = 0, frontFacingAllowance = 0;
    double stockDiameter = 0, stockBore = 0; // Resolved blank dimensions, independent of drill opening.
    double clearanceX = 0, clearanceZ = 0, chuckClearance = 0;
    double inputGripLength = 0, blankOverhang = 0, blankLength = 0;
    bool autoBlankOverhang = false, autoBlankLength = false;
    std::optional<double> blindDepth = {};
};

struct ProfileSetup
{
    double stockLength = 0, cutLength = 0, clearOut = 0, clearIn = 0;
    double boreEntryDiameter = 0, drillDepth = 0, targetBoreDiameter = 0;
    double targetFlangeDiameter = 0, targetLength = 0;
    double cutoffWidth = 3, partingFrontZ = 0, partingBackZ = 0, jawsFrontZ = 0;
    double rawStockLength = 0, stockOverhang = 0, gripLength = 0, chuckClearance = 0;
    double secondClampStart = 0, secondClampEnd = 0, availableSecondGrip = 0;
    std::ptrdiff_t firstGripLand = -1, lastGripLand = -1; // Indices of the best band in input order.
    double softJawPocketDiameter = 0, softJawPocketDepth = 0, targetBodyDiameter = 0;
};

// Numeric setup calculation, not a tooling or release validation.
ProfileSetup calculateProfileSetup(const ProfileSetupInput&);
} // namespace pf::compute
