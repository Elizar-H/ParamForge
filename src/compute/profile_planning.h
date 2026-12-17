#pragma once

#include "planned_setup.h"
#include "profile_plan_input.h"
#include <array>
#include <vector>

namespace pf::compute
{
// Numeric G54 fixture projection in release order: active first datum, then flipped.
// Its inputs have already been resolved and validated by the caller.
std::array<NcSetup, 2> profileSetupFixtures(const ProfilePlanInput&);

// Plan the two active datums of a validated stepped profile. The input already
// contains approved cut order and split-bore assignments; this is not a release check.
std::vector<PlannedSetup> planProfile(const ProfilePlanInput&);
} // namespace pf::compute
