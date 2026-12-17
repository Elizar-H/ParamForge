#pragma once

#include "planned_setup.h"
#include "profile_plan_input.h"
#include <vector>

namespace pf::compute
{
// Plan the two active datums of a validated stepped profile. The input already
// contains approved cut order and split-bore assignments; this is not a release check.
std::vector<PlannedSetup> planProfile(const ProfilePlanInput&);
} // namespace pf::compute
