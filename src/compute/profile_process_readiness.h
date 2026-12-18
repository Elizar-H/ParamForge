#pragma once

#include "profile_preparation.h"
#include <cstddef>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pf::compute
{
struct ProfileProcessInput
{
    ProfileBlankInput blank;
    std::string_view controller;
    double rpmMax = 0, finishAllowance = 0;
};

enum class ProfileProcessParameter
{
    StockDiameter, BlankLength, BlankOverhang, TrimAllowance, FrontFacingAllowance, CutoffWidth,
    ClearanceX, ClearanceZ, GripLength, ChuckClearance, RpmMax, FinishAllowance,
};

enum class ProfileProcessReason
{
    UnknownController, PositiveParameterRange, InvalidStockOpening, FractionalRpmLimit,
    FirstGripTooShort, ChuckClearance, NoSecondGrip, SolidPartWithBoredStock, OutsideAllowance,
    MissingDrill, NoBoringAllowanceAfterDrill, InsufficientDrillReach, DrillOverhang, DrillFeed, DrillSpeed,
    DrillRpm, NoBoringAllowanceInStock, DuplicateToolId, ToolName,
    ToolNumber, DuplicateToolNumber, Corrector, DrillToolType, DrillDiameter, DrillAngle, DrillReach,
    ToolNoseRadius, BoringMinimumOpening, BoringReach, InternalGrooveTool, GrooveWidth, GrooveReach,
    DuplicateOrUnknownCut, NoAccessibleSetup, FacingOrSetupOrder, MissingCutTool, MissingFinishTool,
    FixedRpmLimit, CuttingConditions, FinishFeed, SetupFit, GrooveTooNarrow, NoFlatGrooveEdge,
    GrooveInsufficientDepth, BlockedBoreTool, IncompleteRoute,
    BlindBoreStock, BlindBoreSetup, BlindBoreDrill,
};

inline constexpr std::size_t NoProfileProcessIndex = std::numeric_limits<std::size_t>::max();

struct ProfileProcessIssue
{
    ProfileProcessReason reason;
    std::optional<ProfileProcessParameter> parameter;
    std::size_t tool = NoProfileProcessIndex, previousTool = NoProfileProcessIndex;
    std::size_t cut = NoProfileProcessIndex, outerLand = NoProfileProcessIndex;
    double required = 0, available = 0, deficit = 0, auxiliary = 0;
    bool lacksSplitReserve = false;
    std::vector<ProfileCutIssue> setup, alternate;
    // The first list is in assignment order; the second indexes all matching route rows.
    std::vector<std::string> affectedSurfaces;
    std::vector<std::size_t> affectedCuts;
};

// Visits final findings in legacy order and preserves findings before later
// exceptions. Host display metadata remains between parameter and stock phases.
using ProfileProcessSink = std::function<void(const ProfileProcessIssue&)>;
using ProfileToolMetadataRejected = std::function<bool(std::size_t)>;

void visitProfileParameterIssues(const ProfilePlanModel&, const ProfileProcessInput&, const ProfileProcessSink&);
// Report the integral requirement before evaluating a potentially malformed fixture.
void visitProfileSpeedLimitIssues(const ProfileProcessInput&, const ProfileProcessSink&);
void visitProfileStockIssues(const ProfilePlanModel&, const ProfileProcessInput&, const ProfileSetup&,
                             const ProfileProcessSink&);
void visitProfileToolIssues(const ProfilePlanModel&, const ProfileProcessInput&, const ProfileProcessSink&,
                            const ProfileToolMetadataRejected& = {});
ProfileBoreSplits visitProfileRouteIssues(const ProfilePlanModel&, const ProfileProcessInput&, const ProfileSetup&,
                                         const ProfileProcessSink&);
} // namespace pf::compute
