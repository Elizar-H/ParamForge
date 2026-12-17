#pragma once

#include "profile_cut_check.h"

namespace pf::compute
{
inline constexpr double ProfileOuterStockAllowance = 4, ProfileBoreStockAllowance = 2;

struct ProfileBlankInput
{
    double stockDiameter = 0, stockBore = 0;
    double trimAllowance = 0, cutoffWidth = 0, frontFacingAllowance = 0;
    double clearanceX = 0, clearanceZ = 0, chuckClearance = 0, gripLength = 0;
    double blankOverhang = 0, blankLength = 0;
    bool autoStockDiameter = false, autoStockBore = false;
    bool autoBlankOverhang = false, autoBlankLength = false;
};

struct PreparedProfile
{
    ProfilePlanModel model;
    ProfileBlankInput blank;
    ProfileSetup stock;
};

// The geometry has already had its standard tolerances and closing bore resolved.
// This query uses the supplied blank without applying automatic OD/ID policies.
ProfileSetup profileSetupFor(const ProfilePlanModel&, const ProfileBlankInput&);
void assignProfileSetups(ProfilePlanModel&, const ProfileBlankInput&);
PreparedProfile resolveProfileBlank(ProfilePlanModel, ProfileBlankInput);

// Only expand the original assignments; a non-empty split map triggers the
// same reordering as in the route prepared by the desktop adapter.
void expandBoreSplits(ProfilePlanModel&, const ProfileBoreSplits&);
} // namespace pf::compute
