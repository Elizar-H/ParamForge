#pragma once

#include "compute/profile_prepare.h"
#include "model.h"

namespace pf
{
struct ProfileJob
{
    compute::ProfilePreparation prepared;
    std::optional<Parameters> parameters;
    Calculations stock;
    QVector<Error> errors;
};
// The caller may preserve legacy diagnostics for a QString identity that
// cannot be represented in the native model. Other failures carry errors.
std::optional<ProfileJob> prepareProfileJob(const Parameters&);
} // namespace pf
