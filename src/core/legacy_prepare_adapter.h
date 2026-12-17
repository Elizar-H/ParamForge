#pragma once

#include "compute/legacy_prepare.h"

namespace pf
{
class Parameters;

// Translate the existing Qt snapshot without resolving or replacing its defaults.
compute::RawLegacySleeve makeRawLegacyInput(const Parameters&);

// Write only the legacy stock/tolerance normalization after successful preparation.
Parameters materializeLegacyParameters(const Parameters&, const compute::LegacyPreparation&);
} // namespace pf
