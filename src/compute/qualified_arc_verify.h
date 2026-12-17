#pragma once

#include "qualified_arc_job.h"

namespace pf::compute::qualified_job
{
// Independent whole-program replay of the fixed offline qualification
// grammar. No producer APIs, machine access, or public release admission.
// It returns neither setup's moves/cutting time if either program fails.
Verification verify(const Plan&, const Programs&);

// Independently replays exactly the project variant of this grammar. No
// generic NC admission. If either setup fails, both timelines are empty.
Verification verifyProject(const Plan&, const Programs&);
} // namespace pf::compute::qualified_job
