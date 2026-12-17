#pragma once

#include "generation.h"
#include "profile_process_readiness.h"
#include "profile_shape_readiness.h"
#include <array>

namespace pf::compute
{
struct RawProfileGrade
{
    std::optional<ProfileGrade> setting;
    bool malformed = false; // Interpreted lazily; the closing-bore length is never queried.
};
using RawProfileLandGrades = std::array<RawProfileGrade, 2>; // Diameter, length.
struct RawProfileTurning
{
    // Physical chain orientation as stored; raw route without split clones.
    // Nonempty labels override defaults for the two active faces and lands.
    ProfilePlanModel model;
    ProfileBlankInput blank;
    std::vector<RawProfileLandGrades> outerGrades, innerGrades; // Empty: all deviations are manual.
    std::string controller = "sinumerik840dsl";
    std::string firstSetupId = "010", secondSetupId = "020";
    double rpmMax = 0, finishAllowance = 0;
    bool simulationBlank = false;
};

enum class ProfilePreparationFaultKind { Profile, Route };
struct ProfilePreparationFault
{
    ProfilePreparationFaultKind kind;
    std::string detail;
};
using ProfilePreparationIssue = std::variant<ProfileShapeIssue, ProfileProcessIssue, ProfilePreparationFault>;
struct ProfilePreparation
{
    std::optional<PreparedProfile> normalized;
    std::vector<ProfilePreparationIssue> issues;
    std::optional<Controller> controller;
    // Host metadata diagnostics go immediately after these native findings.
    std::optional<std::size_t> afterParameterIssues;
    std::optional<ProfilePlanInput> recipe; // Geometry, tooling/route and stock have passed all checks.
    std::vector<PlannedSetup> plans; // Retained once, then parsed independently after formatting.
    bool ok() const noexcept { return issues.empty() && recipe.has_value() && controller.has_value(); }
};
struct ProfilePreparationMetadata
{
    ProfileLandMetadataRejected rejectedLand;
    ProfileToolMetadataRejected rejectedTool;
    bool blockPlanning = false; // Host metadata is invalid; retain findings but never plan.
};

ProfilePreparation prepareProfile(const RawProfileTurning&, const ProfilePreparationMetadata& = {});
struct RawProfileGeneration
{
    ProfilePreparation preparation;
    PreparedGeneration generation;
    bool ok() const noexcept { return preparation.ok() && generation.ok(); }
};
RawProfileGeneration generateProfile(const RawProfileTurning&, std::string legacyHeading,
                                     const ProfilePreparationMetadata& = {});
} // namespace pf::compute
