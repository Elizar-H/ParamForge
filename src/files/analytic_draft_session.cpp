#include "analytic_draft_session.h"
#include "compute/meridian_fillet_edit.h"
#include <utility>

namespace pf
{
VerifiedAnalyticDraft verifyAnalyticDraft(AnalyticDraftFile file, std::stop_token stop)
{
    auto source = inspectAnalyticStepSource(file.sourceStep, stop);
    auto edited = compute::trialMeridianFilletRadius(*source.analyticProfile, file.filletId, file.radiusMm);
    if (!edited.profile)
        throw std::runtime_error("Не удалось восстановить скругление эскиза из исходного STEP.");
    return {std::move(file), std::move(source), std::move(*edited.profile)};
}

VerifiedAnalyticDraft readVerifiedAnalyticDraft(const QString& path, std::stop_token stop)
{
    return verifyAnalyticDraft(readAnalyticDraftFile(path, stop), stop);
}

void saveVerifiedAnalyticDraftCopy(const QString& path, const AnalyticDraftFile& draft, std::stop_token stop)
{
    const auto verified = verifyAnalyticDraft(draft, stop);
    writeAnalyticDraftCopy(path, verified.file, stop);
}
} // namespace pf
