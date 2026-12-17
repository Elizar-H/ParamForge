#pragma once
#include "model.h"

namespace pf::compute
{
struct LegacyToolIssue;
struct LegacyToolNameChecks;
}

namespace pf
{
inline constexpr double SleeveNoseRadius = .4; // Fixed tool geometry in the original sleeve template.

struct BoringTool
{
    QString id, name;
    double diameter, minBore, offset, length, minOverhang, maxOverhang;
};

const QVector<BoringTool>& boringTools();
QString turningToolName(const Parameters& parameters);
QString bodyToolName(const Parameters& parameters);
QString partingToolName(const Parameters& parameters);
BoringTool boringTool(const Parameters& parameters);
Error legacyToolIssue(const Parameters&, const compute::LegacyToolIssue&);
compute::LegacyToolNameChecks legacyToolNameChecks(const Parameters&);
QVector<Error> validateToolSetup(const Parameters& parameters);
} // namespace pf
