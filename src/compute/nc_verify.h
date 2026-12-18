#pragma once

#include "nc_plan.h"
#include <span>
#include <string_view>

namespace pf::compute
{
struct NcToolSetting
{
    double tool = 0, corrector = 0;
};
struct NcDrillLimit
{
    int tool = 0;
    double depth = 0;
};
struct NcVerifyContext
{
    Controller controller = Controller::AxiomaControl;
    NcSetup setup;
    bool profiled = false;
    std::optional<NcBlank> blank; // Independently calculated, not supplied by the NC text.
    std::optional<NcDrillLimit> drill;
    double maxX = 0, minZ = 0, maxZ = 0, rpmMax = 0;
    std::span<const NcToolSetting> configuredTools;
    std::span<const int> expectedCuttingTools;
    std::span<const NcInstruction> expectedInstructions;
};
struct NcParsedCircle
{
    double z = 0, r = 0, signedSweepRadians = 0;
};
struct NcParsedMotion
{
    double x = 0, z = 0;
    MotionMode mode = MotionMode::Rapid;
    int line = 0, physicalLine = 0, tool = 0;
    std::optional<double> feed, rpm;
    std::optional<NcParsedCircle> circle = {};
};
struct NcVerification
{
    bool ok = false;
    std::vector<std::string> errors; // UTF-8, with original physical line references.
    std::vector<NcParsedMotion> moves;
    double cutMinutes = 0;
};
// The caller supplies the validated setup and independent planning expectation.
// UTF-16 keeps the public length bound and handling of blank lines compatible.
NcVerification verifyNc(std::u16string_view text, const NcVerifyContext&);
} // namespace pf::compute
