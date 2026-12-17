#pragma once
#include "model.h"

namespace pf::compute
{
struct NcPostedProgram;
struct PlannedSetup;
} // namespace pf::compute

namespace pf
{
// Translate a preflighted Qt plan without recalculating it. Blocks are output metadata.
compute::PlannedSetup nativePreparedPlan(const Plan& plan);
Program restorePostedProgram(const Plan& plan, const compute::NcPostedProgram& native);

void postprocess(const QVector<Plan>& plans, Project& project);
} // namespace pf
