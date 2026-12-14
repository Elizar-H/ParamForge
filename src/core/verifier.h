#pragma once
#include "model.h"

namespace pf
{
Verification verify(const QString& text, const Parameters& parameters, const Setup& setup);
Verification verifyGenerated(const QString& text, const Parameters& parameters, const Plan& plan);
} // namespace pf
