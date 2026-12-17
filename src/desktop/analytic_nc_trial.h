#pragma once

#include "compute/meridian_profile.h"
#include <optional>
#include <string>

namespace pf::ui
{
struct AnalyticNcTrial
{
    compute::MeridianLine leadIn, leadOut;
    compute::MeridianArc decodedArc;
    std::string controller, leadWords, arcWords;
    double lengthMm = 0, cutMinutes = 0;
};

// Bounded display fixture on a supported true STEP shape. Generates and
// independently decodes a partial arc snippet in a stated synthetic frame;
// neither this type nor its data can enter a release or create a file.
std::optional<AnalyticNcTrial> makeAnalyticNcTrial(const compute::MeridianProfile&);
} // namespace pf::ui
