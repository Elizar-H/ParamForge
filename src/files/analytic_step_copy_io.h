#pragma once

#include "compute/meridian_profile.h"
#include <QString>
#include <stop_token>

namespace pf
{
// Explicit checked geometry copy for the supported analytic subset. Refuses
// to replace an existing file; nothing is written if travel/NC was requested
// by another entry point, or if the shape cannot be rebuilt exactly.
void saveAnalyticStepCopy(const QString& newPath, const compute::MeridianProfile&, std::stop_token stop = {});
} // namespace pf
