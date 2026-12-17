#pragma once

#ifdef PARAMFORGE_OFFLINE_QUALIFICATION_TESTS
#include "compute/qualified_arc_job.h"
#include <QByteArray>
#include <array>

namespace pf
{
// In-memory pair: editable route card, then editable technology card. Offline
// qualification tests only. No legacy Project, ready-to-run claim, path or I/O.
std::array<QByteArray, 2> qualificationCards(const compute::qualified_job::Plan&,
                                             const compute::qualified_job::Programs&,
                                             const compute::qualified_job::Verification&);
} // namespace pf
#endif
