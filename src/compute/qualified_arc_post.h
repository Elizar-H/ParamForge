#pragma once

#include "qualified_arc_job.h"

namespace pf::compute::qualified_job
{
// Offline wire qualification only. Builds the entire ordered pair or throws
// std::invalid_argument and returns nothing. This is neither a project release
// nor a substitute for independent checking of the completed raw programs.
Programs post(const Plan&);

// Project wire subset: one explicitly directed G18 quarter in 010, no arc in 020.
// The caller must independently verify both bodies and the physical setup.
Programs postProject(const Plan&);
} // namespace pf::compute::qualified_job
