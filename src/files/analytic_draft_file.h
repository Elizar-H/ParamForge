#pragma once

#include <QByteArray>
#include <QString>
#include <stop_token>
#include <string>

namespace pf
{
// Transport only: original opaque source bytes and one proposed radius, never
// Parameters, a verified STEP profile, a calculation, or manufacturing readiness.
struct AnalyticDraftFile
{
    QByteArray sourceStep;
    std::string filletId;
    double radiusMm = 0.;
};

// Read is schema-based, independent of filename. Callers must separately replay
// the embedded STEP and the radius in the exact editor before applying a draft.
AnalyticDraftFile readAnalyticDraftFile(const QString& path, std::stop_token stop = {});
// Writes only a fresh .pfarc sibling copy, atomically and without replacement.
void writeAnalyticDraftCopy(const QString& path, const AnalyticDraftFile&, std::stop_token stop = {});
} // namespace pf
