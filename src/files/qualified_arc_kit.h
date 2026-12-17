#pragma once

#include "compute/qualified_arc_plan.h"
#include <QByteArray>
#include <QStringList>
#include <cstddef>
#include <optional>
#include <stop_token>

namespace pf
{
// Serializes exact fixture declarations only, not a public file format.
QByteArray offlineArcEvidenceBytes(const compute::qualified_job::ArcPlanningInput&);

class OfflineArcQualification
{
  public:
    const compute::qualified_job::Plan& plan() const { return prepared; }

  private:
    explicit OfflineArcQualification(compute::qualified_job::Plan);
    compute::qualified_job::Plan prepared;
    friend OfflineArcQualification certifyOfflineArcQualification(
        const QByteArray&, const QByteArray&, const compute::qualified_job::ArcPlanningInput&);
};
OfflineArcQualification certifyOfflineArcQualification(const QByteArray& sourceStep, const QByteArray& explicitEvidence,
    const compute::qualified_job::ArcPlanningInput&);

struct PublishedQualificationKit
{
    QString directory;
    QStringList files;
};

// Built only for isolated qualification tests. The destination is an
// explicitly given local QA directory, not Window's Export Kit action.
// An optional fault index exercises rollback after staging earlier files.
PublishedQualificationKit publishOfflineArcQualification(
    const QString& qaParent, const OfflineArcQualification&, const compute::qualified_job::Programs&,
    std::stop_token stop = {}, std::optional<std::size_t> faultBeforeFile = {});
} // namespace pf
