#pragma once

#include "compute/planned_setup.h"
#include "model.h"

namespace pf
{
// Desktop/card facade only. Planning has already finished in the native kernel.
Plan desktopPlan(const compute::PlannedSetup&);
} // namespace pf
