#pragma once

#include "profile_plan_input.h"
#include <string_view>

namespace pf::compute
{
bool externalGroove(const ProfileGeometry&, std::string_view surface);
bool canApproach(const ProfileGeometry&, std::string_view surface, std::string_view setup);
// Returns the logical setup, not the operation number printed on the cards.
std::string_view accessibleSetup(const ProfileGeometry&, std::string_view surface);

// Identifiers are well-formed UTF-8; order is the corresponding sequence of
// UTF-16 code units, as in the legacy Qt route. An adapter must not use this
// path if it cannot preserve original string identity in that representation.
void orderProfileCuts(ProfilePlanModel&);
bool continuesToPartingPlane(const ProfilePlanModel&, const ProfilePlanCut&);
} // namespace pf::compute
