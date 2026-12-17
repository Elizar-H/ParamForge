#pragma once
#include "model.h"

namespace pf
{
Verification verify(const QString& text, const Parameters& parameters, const Setup& setup);
Verification verifyGenerated(const QString& text, const Parameters& parameters, const Plan& plan);

// Prerequisites for an already validated plan. Empty only permits subsequent
// independent validation of the posted program, never release by itself.
QString preparedVerificationBlocker(const Parameters&, const Calculations&, const Plan&);
} // namespace pf
