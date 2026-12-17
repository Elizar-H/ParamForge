#pragma once

#include "compute/legacy_numeric.h"
#include "model.h"

namespace pf
{
inline compute::LegacyNumericInputs legacyNumericInput(const Parameters& p)
{
    compute::LegacyNumericInputs input;
    for (const auto& rule : compute::legacyNumericRules())
        input.set(rule.id, p.n(QString::fromLatin1(rule.key.data(), static_cast<qsizetype>(rule.key.size()))));
    return input;
}
} // namespace pf
