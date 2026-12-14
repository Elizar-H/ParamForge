#pragma once
#include "model.h"
#include <cmath>

namespace pf
{
class PlanBuilder
{
  public:
    Plan plan;
    std::optional<std::pair<double, double>> position;
    QString nextId() const
    {
        return plan.setup.id + "." + QString::number(plan.transitions.size() + 1).rightJustified(2, '0');
    }
    void emit(InstructionKind kind, int tool = 0, double value = 0, const QString& text = {})
    {
        plan.instructions.append({kind, {}, tool, value, text});
    }
    void move(const QString& mode, double x, double z, Transition* t)
    {
        x = roundTo(x);
        z = roundTo(z);
        if (t)
        {
            double minutes = 0;
            if (mode == "G1" && position)
                minutes = std::hypot((x - position->first) / 2, z - position->second) / (t->feed * t->rpm);
            t->cutMinutes += minutes;
            if (!t->strokes.isEmpty())
            {
                ++t->strokes.last().moveCount;
                t->strokes.last().cutMinutes += minutes;
            }
        }
        Move motion{x,
                    z,
                    mode,
                    t ? t->id : QString(),
                    0,
                    mode == "G1" ? std::optional<double>(t->feed) : std::nullopt,
                    t ? t->rpm : 0};
        plan.instructions.append({InstructionKind::Motion, motion});
        position = {{x, z}};
    }
    void prepare()
    {
        emit(InstructionKind::Prepare);
        emit(InstructionKind::Diameter);
        emit(InstructionKind::FeedPerMinute);
        emit(InstructionKind::CoolantOff);
        emit(InstructionKind::Stop);
    }
    void selectTool(const Parameters& p, int role)
    {
        const QString prefix = role == 2 ? "boring" : role == 3 ? "body" : "outer";
        Instruction instruction{InstructionKind::Tool, {}};
        instruction.tool = static_cast<int>(p.n(prefix + "ToolNumber"));
        instruction.corrector = static_cast<int>(p.n(prefix + "Corrector"));
        plan.instructions.append(instruction);
    }
    void end()
    {
        emit(InstructionKind::FeedPerMinute);
        emit(InstructionKind::CoolantOff);
        emit(InstructionKind::Stop);
        emit(InstructionKind::End);
    }
};
} // namespace pf
