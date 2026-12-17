#pragma once

#include "analytic_draft_file.h"
#include "step_import.h"

namespace pf
{
struct VerifiedAnalyticDraft
{
    AnalyticDraftFile file;
    StepGeometryError source;
    compute::MeridianProfile edited;
};

// The saved edit is replayed against these precise embedded CAD bytes, not
// synthesized from settings. This is never a release/Parameters operation.
VerifiedAnalyticDraft verifyAnalyticDraft(AnalyticDraftFile, std::stop_token stop = {});
VerifiedAnalyticDraft readVerifiedAnalyticDraft(const QString&, std::stop_token stop = {});
void saveVerifiedAnalyticDraftCopy(const QString&, const AnalyticDraftFile&, std::stop_token stop = {});
} // namespace pf
