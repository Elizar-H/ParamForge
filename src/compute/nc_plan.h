#pragma once

#include <optional>
#include <string>
#include <vector>

namespace pf::compute
{
enum class Controller
{
    AxiomaControl,
    Sinumerik840Dsl,
};
enum class MotionMode
{
    Rapid,
    Linear,
    ShoulderFillet, // Clockwise 90° in Z/R, tangent to the preceding OD and the following shoulder.
    BoreArc, // Counterclockwise minor arc across the crown of the bore in Z/R.
};
struct NcArcCenter
{
    double z, r; // Commanded point coordinates. R is physical, even in diameter programming.
    bool operator==(const NcArcCenter&) const = default;
};
struct NcMotion
{
    // X is a diameter at the controller boundary, not a radius.
    double x = 0, z = 0;
    MotionMode mode = MotionMode::Rapid;
    std::string transition;
    std::optional<double> feed;
    double rpm = 0;
    std::optional<NcArcCenter> center = {};
    bool operator==(const NcMotion&) const = default;
};
enum class NcInstructionKind
{
    Prepare,
    Diameter,
    CoolantOff,
    Stop,
    Tool,
    GeometryOffset,
    ApproachFront,
    CoolantOn,
    Speed,
    FeedPerRevolution,
    FeedPerMinute,
    Comment,
    Motion,
    End,
};
struct NcInstruction
{
    NcInstructionKind kind;
    NcMotion motion;
    int tool = 0;
    double value = 0;
    std::string text;
    int corrector = 1;
};
struct NcSetup
{
    std::string id;
    bool flipped = false;
    double stockFrontZ = 0, jawsFrontZ = 0, gripLength = 0, gripDiameter = 0, rearZ = 0;
    bool operator==(const NcSetup&) const = default;
};
struct NcBlank
{
    double frontZ = 0, rearZ = 0, jawsZ = 0, outerDiameter = 0, innerDiameter = 0;
};
struct NcPlan
{
    NcSetup setup;
    std::optional<NcBlank> blank;
    std::vector<std::string> transitionIds;
    std::vector<NcInstruction> instructions;
    std::string profileSummary;
};
} // namespace pf::compute
