#pragma once

#include "qualified_arc_job.h"
#include <string_view>

namespace pf::compute::qualified_job
{
bool hasQualificationIdentity(const Plan&) noexcept;
bool hasProjectIdentity(const Plan&) noexcept;
// Shared canonical digest protocol only, not a normative parser or a check
// that the two bodies actually implement the promised setup and motion.
std::string revisionFor(const Plan&, std::array<std::string_view, 2> rawBodies);
std::string projectRevisionFor(const Plan&, std::array<std::string_view, 2> rawBodies);
} // namespace pf::compute::qualified_job
