#pragma once

#include "compute/qualified_arc_plan.h"
#include <QByteArray>
#include <QString>
#include <array>

namespace pf
{
std::array<QByteArray, 2> analyticMachiningCards(
    const compute::qualified_job::Plan&, const compute::qualified_job::Programs&,
    const compute::qualified_job::Verification&, const compute::qualified_job::ArcPlanningInput&,
    const QString& partName, const QString& material);

#ifdef PARAMFORGE_OFFLINE_QUALIFICATION_TESTS
// In-memory pair: editable route card, then editable technology card. Offline
// qualification tests only. No legacy Project, ready-to-run claim, path or I/O.
std::array<QByteArray, 2> qualificationCards(const compute::qualified_job::Plan&,
                                             const compute::qualified_job::Programs&,
                                             const compute::qualified_job::Verification&);
#endif
} // namespace pf
