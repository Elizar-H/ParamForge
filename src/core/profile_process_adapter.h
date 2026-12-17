#pragma once

#include "compute/profile_process_readiness.h"
#include "model.h"
#include <functional>
#include <span>
#include <string_view>

namespace pf
{
struct TurningProfile;

// The caller retains the controller spelling for the lifetime of the result.
compute::ProfileProcessInput makeProfileProcessInput(const Parameters&, std::string_view controller);
bool rejectProfileToolMetadata(const TurningProfile&, std::size_t index);
QStringList formatProfileSetupIssues(const Parameters&, std::span<const compute::ProfileCutIssue>);
Error formatProfileProcessIssue(const Parameters&, const TurningProfile&, const Calculations&,
                                const compute::ProfileProcessIssue&);

struct ProfileProcessReview
{
    Calculations stock;
    compute::ProfileBoreSplits split;
};

// Supplied metadata checks run between the legacy parameter and RPM/stock stages.
// The caller retains the shape phase, exception handling and final planning.
ProfileProcessReview appendProfileProcessIssues(const Parameters&, const TurningProfile&, QVector<Error>&,
                                                 const std::function<void()>& metadata = {});
} // namespace pf
