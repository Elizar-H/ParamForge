#include "profile_plan_input.h"
#include "numerics.h"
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
    return cut.setup == "010" && std::ranges::find(toPartingFromFirst, cut.surface) != toPartingFromFirst.end();
}

ProfileBorePassEnd ProfilePlanModel::borePassEnd(std::string_view surface, bool flipped, double noseRadius,
                                                double trimAllowance) const
{
    const auto [begin, end] = span(surface);
    ProfileBorePassEnd result{flipped ? roundTo(total(true) - begin) : end};
    const auto& inner = geometry.inner;
    const auto count = static_cast<std::ptrdiff_t>(inner.size());
    for (std::ptrdiff_t i = 0; i < count; ++i)
        if (inner[i].id == surface)
        {
            const int direction = flipped ? -1 : 1;
            const auto next = i + direction;
            if (next < 0 || next >= count)
            {
                if (!flipped)
                    result.depth = roundTo(result.depth + trimAllowance);
            }
            else if (inner[next].diameter.aim() > inner[i].diameter.aim())
            {
                result.runout = std::ceil(noseRadius * 1000 - 1.e-8) / 1000;
                auto lastOpen = next;
                for (auto j = next + direction; j >= 0 && j < count; j += direction)
                {
                    if (inner[j].diameter.aim() < inner[i].diameter.aim())
                        break;
                    lastOpen = j;
                }
                const auto [openBegin, openEnd] = span(inner[lastOpen].id);
                result.availableRunout = flipped ? roundTo(begin - openBegin) : roundTo(openEnd - end);
                result.depth = roundTo(result.depth + result.runout);
            }
            break;
        }
    return result;
}
} // namespace pf::compute
