#pragma once

#include "compute/meridian_curve.h"
#include <QJsonArray>
#include <QJsonObject>
#include <optional>
#include <vector>

namespace pf::step_detail
{
// A detail from a rejected STEP model, never a PartFile or calculating profile.
struct StepAnalyticPreview
{
    std::vector<compute::MeridianArc> curves;
};
struct StepReply
{
    QJsonObject linear;
    QString rejection;
    QJsonArray diagnostic;
    std::optional<StepAnalyticPreview> analytic;
};
// The mere presence of analyticPreview always prevents legacy admission,
// independent of any simultaneous outer/inner keys or missing error string.
StepReply classifyStepReply(const QJsonObject&);
} // namespace pf::step_detail
