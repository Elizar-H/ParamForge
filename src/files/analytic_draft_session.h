#pragma once

#include "analytic_draft_file.h"
#include "step_import.h"
#include <optional>
#include <string>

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

// Exact input snapshot for machining, not evidence that the part can be
// machined. The effective nominal is always the source or one replayable edit.
class AnalyticMachiningGeometry
{
  public:
    struct FilletEdit
    {
        std::string filletId;
        double radiusMm;
    };

    static AnalyticMachiningGeometry fromFullStep(const StepGeometryError&);
    static AnalyticMachiningGeometry fromVerifiedDraft(const VerifiedAnalyticDraft&);
    AnalyticMachiningGeometry withFilletEdit(std::string filletId, double radiusMm) const;

    const QByteArray& sourceStep() const { return bytes; }
    const compute::MeridianProfile& nominal() const { return edited ? *edited : original; }
    const std::optional<FilletEdit>& filletEdit() const { return edit; }

    // Re-import the owned bytes, reapply the edit, and reject any mismatch
    // with the frozen source/effective contour. Never consult a source path.
    compute::MeridianProfile replayNominal(std::stop_token stop = {}) const;

  private:
    AnalyticMachiningGeometry(QByteArray, compute::MeridianProfile);

    QByteArray bytes;
    compute::MeridianProfile original;
    std::optional<FilletEdit> edit;
    std::optional<compute::MeridianProfile> edited;
};
} // namespace pf
