#pragma once

#include "compute/profile_plan_input.h"

namespace pf
{
class Parameters;
struct Calculations;

// Takes the same resolved inputs as profilePlans. Route preparation remains
// in the Qt adapter until the setup and tool assignment rules are migrated.
compute::ProfilePlanInput makeProfilePlanInput(const Parameters&, const Calculations&);
} // namespace pf
