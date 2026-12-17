#pragma once

#include <iosfwd>
#include <string>

namespace pf_step
{
struct AnalyticProfile;

// Internal exact geometry helper, not a Qt export or manufacturing input.
// Accepts only the canonical single-quarter-fillet solid shaft from the exact
// STEP recognizer. Returns new STEP bytes only after a same-datum re-read;
// throws std::runtime_error if certificate, construction, or re-read fails.
std::string rebuildAnalyticProfileStep(const AnalyticProfile&);

// Geometry-only input for the dedicated analytic-preview worker command.
// Strictly accepts the v1 analyticProfile object, never a project or a motion input.
std::string writeAnalyticPreviewStep(std::istream&);
} // namespace pf_step
