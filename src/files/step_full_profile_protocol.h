#pragma once

#include "compute/meridian_profile.h"
#include <QJsonValue>

namespace pf::step_detail
{
// Internal read-only worker payload. This result cannot initialize Parameters.
std::optional<compute::MeridianProfile> decodeAnalyticProfile(const QJsonValue&);
} // namespace pf::step_detail
