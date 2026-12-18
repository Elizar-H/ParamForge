#pragma once

#include "compute/planned_setup.h"
#include "compute/nc_verify.h"
#include "model.h"

namespace pf
{
// Desktop/card facade only. Planning has already finished in the native kernel.
Plan desktopPlan(const compute::PlannedSetup&);
ParsedMove desktopParsedMove(const compute::NcParsedMotion&);
} // namespace pf
