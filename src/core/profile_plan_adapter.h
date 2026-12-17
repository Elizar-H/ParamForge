#pragma once

#include "compute/profile_plan_input.h"

namespace pf
{
class Parameters;
struct Calculations;
struct TurningProfile;
struct SurfaceCut;
struct ProfileTool;

// Projection only: no split discovery, cut assignment, or route preparation.
compute::ProfilePlanTool makeProfilePlanTool(const ProfileTool&);
compute::ProfilePlanCut makeProfilePlanCut(const SurfaceCut&);
compute::ProfilePlanModel makeProfilePlanModel(const TurningProfile&, bool includeLabels = false);
compute::ProfileSetup makeProfileStock(const Calculations&);
Calculations desktopProfileStock(const compute::ProfileSetup&);

// Takes resolved inputs and prepares split cuts for the motion planner.
compute::ProfilePlanInput makeProfilePlanInput(const Parameters&, const Calculations&);

// Completion of an existing plan needs stock limits and configured tooling,
// not another geometry projection or a second route preparation.
compute::ProfilePlanInput makeProfileReleaseInput(const Parameters&, const Calculations&);
} // namespace pf
