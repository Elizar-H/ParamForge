#pragma once

#include "profile_plan_input.h"
#include <functional>
#include <optional>

namespace pf::compute
{
struct ProfileRouteDefaults
{
    double trimAllowance = 0, depthOutside = 0, depthInside = 0;
    double feedRough = 0, feedFinish = 0, cuttingSpeed = 0;
};

void proposeProfileRoute(ProfilePlanModel&, const ProfileRouteDefaults&);
// Physical reversal only; some import callers have already selected a datum.
void reverseProfileGeometry(ProfileGeometry&);

// The geometry is already reversed and dimensioned, but tools and cut settings
// still refer to the previous working datum. Rebuild only the assignments;
// a display adapter can then rebind its logical face labels to the new datum.
void restoreProfileRouteAfterReversal(ProfilePlanModel&, const ProfileRouteDefaults&);
using ProfileDatumGeometryResolver = std::function<void(ProfileGeometry&)>;
// Without a resolver, retain already evaluated grades and recompute the closing bore.
void changeProfileFirstEnd(ProfilePlanModel&, const ProfileRouteDefaults&, const ProfileDatumGeometryResolver& = {});

struct ProfileInitialStock
{
    bool autoStockDiameter, autoStockBore;
    double stockBore;
};

struct ProfileInitialDrill
{
    ProfilePlanTool tool;
    ProfilePlanDrilling drilling;
};

// Fresh imports only. Resolve saved stock/drilling without running these policies.
ProfileInitialStock initialProfileStock(const ProfileGeometry&) noexcept;
std::optional<double> largestStandardProfileDrill(double maximumOpening);
// The caller supplies the localized display name, after accepting the physical drill.
std::optional<ProfileInitialDrill> profileInitialDrill(const ProfileGeometry&);
} // namespace pf::compute
