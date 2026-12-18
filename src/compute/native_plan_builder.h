#pragma once

#include "numerics.h"
#include "planned_setup.h"
#include <cmath>
#include <optional>
#include <numbers>
#include <stdexcept>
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

    void move(MotionMode mode, double x, double z, PlannedTransition* transition = nullptr,
              std::optional<NcArcCenter> center = {})
    {
        moveOnGrid(mode, roundTo(x), roundTo(z), transition, center);
    }

    // Already quantized controller positions. Keep the four decimal places
    // of a compensated bore contour in the plan as well as in its timing.
    void moveOnGrid(MotionMode mode, double x, double z, PlannedTransition* transition,
                    std::optional<NcArcCenter> center = {})
    {
        if ((mode == MotionMode::BoreArc) != center.has_value() || (center && (!transition || !position)))
            throw std::domain_error("Не задана начальная точка или центр внутренней дуги.");
        if (x != roundTo(x, 4) || z != roundTo(z, 4))
            throw std::domain_error("Координата хода выходит за сетку УП.");
        if (transition)
        {
            double minutes = 0;
            if (mode != MotionMode::Rapid && position)
            {
                const double radial = (x - position->first) / 2, axial = position->second - z;
                const bool arc = mode == MotionMode::ShoulderFillet;
                if (arc && (!(axial > 0) || std::abs(axial - radial) > 1.e-9))
                    throw std::domain_error("Не согласованы точки касания галтели.");
                double length = arc ? axial * std::numbers::pi / 2 : std::hypot(radial, axial);
                if (center)
                {
                    const double az = position->second - center->z, ar = position->first / 2 - center->r;
                    const double bz = z - center->z, br = x / 2 - center->r;
                    const double radius = std::hypot(az, ar);
                    if (!(az > 0 && bz < 0 && ar > 0 && br > 0 && std::abs(radius - std::hypot(bz, br)) < 1.e-9))
                        throw std::domain_error("Не согласованы концы внутренней дуги.");
                    length = radius * std::atan2(az * br - ar * bz, az * bz + ar * br);
                }
                minutes = length / (transition->feed * transition->rpm);
            }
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
             mode != MotionMode::Rapid && transition ? std::optional(transition->feed) : std::nullopt,
             transition ? transition->rpm : 0, center},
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
