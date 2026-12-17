#pragma once

#include "qualified_arc_job.h"

namespace pf::compute::qualified_job
{
// Offline wire qualification only. Builds the entire ordered pair or throws
// std::invalid_argument and returns nothing. This is neither a project release
// nor a substitute for independent checking of the completed raw programs.
Programs post(const Plan&);
} // namespace pf::compute::qualified_job