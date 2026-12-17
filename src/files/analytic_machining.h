#pragma once

#include "analytic_draft_session.h"
#include "compute/qualified_arc_plan.h"

namespace pf
{
struct AnalyticMachiningRequest
{
    AnalyticMachiningGeometry geometry;
    compute::qualified_job::ArcPlanningInput setup;
    QString partName, material;
    bool nominalIsAim = false;
};

// Only the supported finishing process can produce a project. No legacy
// Parameters-based calculation, CAD preview or offline test can issue one.
Generation calculateAnalyticMachining(const AnalyticMachiningRequest&, std::stop_token stop = {});

// Reimport the owned STEP, replay any radius edit, repeat both planning and
// independent checks, and compare the exact result before creating any files.
QStringList exportAnalyticMachining(const AnalyticMachiningRequest&, const Project&, const QString& folder,
                                   std::stop_token stop = {});

namespace detail
{
QByteArray arcEvidenceBytes(const compute::qualified_job::ArcPlanningInput&, bool offline);
}
} // namespace pf

