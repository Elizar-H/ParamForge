#pragma once
#include "model.h"

namespace pf::compute
{
struct LegacySleeveInput;
}

namespace pf
{
enum class PassAxis { Diameter, Z };
qint64 passCount(double start, double finish, double depth, PassAxis axis);
QVector<double> passes(double start, double finish, double depth, PassAxis axis = PassAxis::Diameter);
qint64 sleevePassCount(const Parameters& parameters, const Calculations& calculations);
double roughPocketDepth(const Parameters& parameters, const Calculations& calculations);
double roughFlangeWidth(const Parameters& parameters, const Calculations& calculations);
Setup firstSetupFixture(const Parameters& parameters, const Calculations& calculations);
Setup secondSetupFixture(const Parameters& parameters, const Calculations& calculations);
compute::LegacySleeveInput makeLegacyReleaseInput(const Parameters&, const Calculations&, const Setup&, const Setup&);
Plan firstSetup(const Parameters& parameters, const Calculations& calculations);
Plan secondSetup(const Parameters& parameters, const Calculations& calculations);
} // namespace pf
