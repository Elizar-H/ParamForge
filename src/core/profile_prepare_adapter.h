#pragma once

#include "compute/profile_prepare.h"

namespace pf
{
class Parameters;
struct TurningProfile;

// A null result requests the legacy Qt path because a string identity cannot
// be represented faithfully by the native UTF-8 model.
std::optional<compute::RawProfileTurning> makeRawProfileInput(const Parameters&, const TurningProfile&);
std::optional<compute::RawProfileTurning> makeRawProfileInput(const Parameters&);

// Materialize only if native normalization completed. A readable draft can
// normalize without passing readiness for planning/release.
Parameters materializeProfileParameters(const Parameters&, const TurningProfile&, const compute::ProfilePreparation&);
} // namespace pf
