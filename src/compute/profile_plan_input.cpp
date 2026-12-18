#include "profile_plan_input.h"
#include "bore_pass_math.h"
#include "numerics.h"
#include "profile_route.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace pf::compute
{
int groovePlungeColumns(double width, double grooveWidth, double noseRadius)
{
    if (grooveWidth <= 0)
        return 1;
    const double flat = grooveWidth - 2 * noseRadius;
    if (flat <= 1.e-8)
        return 0;
    const int travel = int(std::lround(1000 * (width - grooveWidth)));
    if (travel <= 0)
        return 1;
    const int pitch = int(std::floor(1000 * std::min(flat, .8 * grooveWidth) + 1.e-8));
    return pitch > 0 ? 1 + (travel + pitch - 1) / pitch : 0;
}

double profileSpindleRpm(double diameter, double speed, int fixedRpm, double limit)
{
    if (fixedRpm)
    {
        if (fixedRpm < 1 || fixedRpm > limit)
            throw std::invalid_argument("Заданные обороты выходят за допустимые пределы.");
        return fixedRpm;
    }
    return std::clamp(std::floor(1000 * speed / (std::numbers::pi * diameter)), 1., limit);
}

double cuttingSpeedForExistingDrillRpm(double diameter, int rpm)
{
    // Round up to 0.001 m/min when a project moves from fixed RPM to auto.
    return std::ceil(std::numbers::pi * diameter * rpm) / 1000.;
}

int ProfilePlanTool::plungeColumns(double width) const
{
    return groovePlungeColumns(width, grooveWidth, noseRadius);
}

double ProfilePlanCut::spindleRpm(double diameter, double limit) const
{
    return profileSpindleRpm(diameter, speed, fixedRpm, limit);
}

ProfilePlanCut ProfilePlanDrilling::asCut() const
{
    ProfilePlanCut cut{"drill", "010", tool, false};
    cut.feed = feed;
    cut.speed = speed;
    cut.fixedRpm = rpm;
    return cut;
}

const AxialLand* ProfilePlanModel::land(std::string_view id) const
{
    for (const auto* chain : {&geometry.outer, &geometry.inner})
        for (const auto& entry : *chain)
            if (entry.id == id)
                return &entry;
    return nullptr;
}

const ProfilePlanTool* ProfilePlanModel::tool(std::string_view id) const
{
    for (const auto& entry : tools)
        if (entry.id == id)
            return &entry;
    return nullptr;
}

std::string ProfilePlanModel::label(const std::string& id) const
{
    const auto label = labels.find(id);
    return label != labels.end() ? label->second : id;
}

double ProfilePlanModel::total(bool calculated) const
{
    return axialTotal(geometry, calculated);
}

std::pair<double, double> ProfilePlanModel::span(std::string_view id) const
{
    return axialSpan(geometry, id);
}

bool ProfilePlanModel::continuesToPartingPlane(const ProfilePlanCut& cut) const
{
    return pf::compute::continuesToPartingPlane(*this, cut);
}

ProfileBorePassEnd ProfilePlanModel::borePassEnd(std::string_view surface, bool flipped, double noseRadius,
                                                double trimAllowance) const
{
    const auto& inner = geometry.inner;
    if (geometry.blind && !inner.empty() && surface == (geometry.firstEndLeft ? inner.front() : inner.back()).id)
        return {boreDepth(geometry, true), 0., 0.};
    const auto pass = detail::borePassEndAt(inner.size(), flipped, noseRadius, trimAllowance,
        [&](std::size_t i) { return inner[i].id == surface; },
        [&] { return span(surface); }, [&] { return total(true); },
        [&](std::size_t i) { return inner[i].diameter.aim(); },
        [&](std::size_t i) { return span(inner[i].id); });
    return {pass.depth, pass.runout, pass.availableRunout};
}
} // namespace pf::compute
