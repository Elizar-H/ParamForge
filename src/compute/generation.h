#pragma once

#include "legacy_planning.h"
#include "nc_post.h"
#include "nc_verify.h"
#include "profile_planning.h"
#include <variant>

namespace pf::compute
{
// The persistence adapter supplies the exact compatibility identity/heading.
// The numeric inputs have already been normalized and checked for readiness.
struct PreparedGenerationInput
{
    Controller controller = Controller::AxiomaControl;
    std::string legacyHeading;
    std::variant<LegacySleeveInput, ProfilePlanInput> turning;
};
struct VerifiedOperation
{
    PlannedSetup planned;
    NcPostedProgram posted;
    NcVerification verification;
};
struct VerifiedGeneration
{
    std::string revision;
    std::vector<VerifiedOperation> operations;
    double cutMinutes = 0;
};
struct PreparedGeneration
{
    std::vector<std::string> errors;
    std::optional<VerifiedGeneration> release;
    bool ok() const noexcept { return errors.empty() && release.has_value(); }
};

PreparedGeneration generatePrepared(const PreparedGenerationInput&);
// For a caller which has already retained its typed planning result during
// validation. No recomputation of the plan in the release path.
PreparedGeneration completePrepared(const PreparedGenerationInput&, std::vector<PlannedSetup>);
} // namespace pf::compute
