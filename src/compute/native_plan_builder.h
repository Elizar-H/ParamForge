#pragma once

#include "numerics.h"
#include "planned_setup.h"
#include <cmath>
#include <optional>
#include <string>
#include <utility>

namespace pf::compute::detail
{
// Build neutral instructions and measure the same rounded positions posted by the controller.
class NativePlanBuilder
{
  public:
    explicit NativePlanBuilder(NcSetup setup) { plan.nc.setup = std::move(setup); }

    PlannedSetup plan;

    const std::optional<std::pair<double, double>>& currentPosition() const noexcept { return position; }

    std::string nextId() const
    {
        const auto index = plan.transitions.size() + 1;
        return plan.nc.setup.id + (index < 10 ? ".0" : ".") + std::to_string(index);
    }

    void add(NcInstructionKind kind, double value = 0, std::string text = {})
    {
        plan.nc.instructions.push_back({kind, {}, 0, value, std::move(text)});
    }

    void selectTool(int number, int corrector)
    {
        plan.nc.instructions.push_back({NcInstructionKind::Tool, {}, number, 0, {}, corrector});
    }

    void move(MotionMode mode, double x, double z, PlannedTransition* transition = nullptr)
    {
        x = roundTo(x);
        z = roundTo(z);
        if (transition)
        {
            double minutes = 0;
            if (mode == MotionMode::Linear && position)
                minutes = std::hypot((x - position->first) / 2, z - position->second) /
                          (transition->feed * transition->rpm);
            transition->cutMinutes += minutes;
            if (!transition->strokes.empty())
            {
                ++transition->strokes.back().moveCount;
                transition->strokes.back().cutMinutes += minutes;
            }
        }
        plan.nc.instructions.push_back({
            NcInstructionKind::Motion,
            {x, z, mode, transition ? transition->id : std::string(),
             mode == MotionMode::Linear && transition ? std::optional(transition->feed) : std::nullopt,
             transition ? transition->rpm : 0},
        });
        position.emplace(x, z);
    }

    void appendTransition(PlannedTransition transition)
    {
        plan.nc.transitionIds.push_back(transition.id);
        plan.transitions.push_back(std::move(transition));
    }

    void prepare()
    {
        add(NcInstructionKind::Prepare);
        add(NcInstructionKind::Diameter);
        add(NcInstructionKind::FeedPerMinute);
        add(NcInstructionKind::CoolantOff);
        add(NcInstructionKind::Stop);
    }

    void end()
    {
        add(NcInstructionKind::FeedPerMinute);
        add(NcInstructionKind::CoolantOff);
        add(NcInstructionKind::Stop);
        add(NcInstructionKind::End);
    }

  private:
    std::optional<std::pair<double, double>> position;
};
} // namespace pf::compute::detail
