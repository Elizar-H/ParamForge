#pragma once

#include "profile_setup.h"
#include <string_view>
#include <unordered_map>

namespace pf::compute
{
int groovePlungeColumns(double width, double grooveWidth, double noseRadius);
double profileSpindleRpm(double diameter, double speed, int fixedRpm, double limit);
double cuttingSpeedForExistingDrillRpm(double diameter, int rpm);

struct ProfilePlanTool
{
    std::string id, name;
    bool internal = false;
    int number = 1, corrector = 1;
    double minBore = 0, reach = 0, noseRadius = .4, grooveWidth = 0;
    std::optional<ProfileDrillPoint> drill;
    int plungeColumns(double width) const;
};
struct ProfilePlanCut
{
    std::string surface, setup, tool; // setup is the logical "010" or "020", not the printed number.
    bool finishPass = true;
    double depth = 2, feed = .2, finishFeed = .1, speed = 100;
    std::string finishTool;
    int fixedRpm = 0;

    bool sameSpindleMode(const ProfilePlanCut& other) const
    {
        return fixedRpm == other.fixedRpm && (fixedRpm || speed == other.speed);
    }
    const std::string& toolFor(bool finishing) const
    {
        return finishing && finishPass && !finishTool.empty() ? finishTool : tool;
    }
    double spindleRpm(double diameter, double limit) const;
};
struct ProfilePlanDrilling
{
    std::string tool;
    double feed = 0;
    int rpm = 0;
    double speed = 0;
    ProfilePlanCut asCut() const;
};
struct ProfileSplitBore
{
    double frontDepth = 0, backDepth = 0, overlap = 0;
};
struct ProfileBorePassEnd
{
    double depth = 0, runout = 0, availableRunout = 0;
};
struct ProfilePlanModel
{
    ProfileGeometry geometry;
    std::vector<ProfilePlanTool> tools;
    std::vector<ProfilePlanCut> cuts; // Includes the expanded split-bore cuts, in approved route order.
    ProfilePlanDrilling drilling;
    std::unordered_map<std::string, std::string> labels;

    const AxialLand* land(std::string_view id) const;
    const ProfilePlanTool* tool(std::string_view id) const;
    std::string label(const std::string& id) const;
    double total(bool calculated = false) const;
    std::pair<double, double> span(std::string_view id) const;
    bool continuesToPartingPlane(const ProfilePlanCut&) const;
    ProfileBorePassEnd borePassEnd(std::string_view surface, bool flipped, double noseRadius,
                                   double trimAllowance) const;
};
struct ProfilePlanInput
{
    ProfilePlanModel model;
    ProfileSetup stock;
    std::unordered_map<std::string, ProfileSplitBore> split;
    std::string firstSetupId, secondSetupId;
    double stockDiameter = 0, stockBore = 0, trimAllowance = 0, frontFacingAllowance = 0;
    double clearanceX = 0, clearanceZ = 0, finishAllowance = 0, rpmMax = 0;
    bool simulationBlank = false;
};
} // namespace pf::compute
