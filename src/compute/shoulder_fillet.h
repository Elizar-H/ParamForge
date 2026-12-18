#pragma once

#include "meridian_profile.h"

namespace pf::compute
{
// The axial chain stores the theoretical shoulder plane. These conversions
// preserve the true tangent points and never use the sampled display outline.
std::optional<ProfileGeometry> filletedShaftGeometry(const MeridianProfile&);
std::optional<MeridianProfile> filletedShaftMeridian(const ProfileGeometry&, bool calculated = false);

struct FilletPass
{
    double tangentZ, shoulderX, radius; // Virtual tip, X in diameter mode.
    double stopAt(double x) const;
};

// One outward offset of the nominal quarter, with nose compensation.
FilletPass shoulderPass(double targetX, double shoulderZ, double radius, double nose,
                        double stageX, double stageZ);
} // namespace pf::compute
