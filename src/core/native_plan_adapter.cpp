#include "native_plan_adapter.h"
#include <stdexcept>
#include <utility>

namespace pf
{
namespace
{
QString fromNative(const std::string& s)
{
    return s.empty() ? QString() : QString::fromStdString(s);
}

InstructionKind desktopKind(compute::NcInstructionKind kind)
{
    using Native = compute::NcInstructionKind;
    switch (kind)
    {
    case Native::Prepare: return InstructionKind::Prepare;
    case Native::Diameter: return InstructionKind::Diameter;
    case Native::CoolantOff: return InstructionKind::CoolantOff;
    case Native::Stop: return InstructionKind::Stop;
    case Native::Tool: return InstructionKind::Tool;
    case Native::GeometryOffset: return InstructionKind::GeometryOffset;
    case Native::ApproachFront: return InstructionKind::ApproachFront;
    case Native::CoolantOn: return InstructionKind::CoolantOn;
    case Native::Speed: return InstructionKind::Speed;
    case Native::FeedPerRevolution: return InstructionKind::FeedPerRevolution;
    case Native::FeedPerMinute: return InstructionKind::FeedPerMinute;
    case Native::Comment: return InstructionKind::Comment;
    case Native::Motion: return InstructionKind::Motion;
    case Native::End: return InstructionKind::End;
    }
    throw std::invalid_argument("Неподдерживаемая команда в плане обработки.");
}

QString desktopMode(compute::MotionMode mode)
{
    switch (mode)
    {
    case compute::MotionMode::Rapid: return QStringLiteral("G0");
    case compute::MotionMode::Linear: return QStringLiteral("G1");
    case compute::MotionMode::ShoulderFillet: return QStringLiteral("G2");
    case compute::MotionMode::BoreArc: return QStringLiteral("G3");
    }
    throw std::invalid_argument("Неподдерживаемый режим движения в плане обработки.");
}

Transition desktopTransition(const compute::PlannedTransition& t)
{
    Transition result{
        .id = fromNative(t.id),
        .title = fromNative(t.title),
        .tool = fromNative(t.tool),
        .kind = fromNative(t.kind),
        .diameter = t.diameter,
        .startDiameter = t.startDiameter,
        .rpm = t.rpm,
        .feed = t.feed,
        .depth = t.depth,
        .referenceDiameter = t.referenceDiameter,
        .zStart = t.zStart,
        .zEnd = t.zEnd,
        .cutMinutes = t.cutMinutes,
        .passes = QVector<double>(t.passes.cbegin(), t.passes.cend()),
        .surface = fromNative(t.surface),
        .toolName = fromNative(t.toolName),
        .templateRow = fromNative(t.templateRow),
        .corrector = t.corrector,
        .finishing = t.finishing,
        .finishesShoulder = t.finishesShoulder,
        .splitBore = t.splitBore,
        .endChamfer = t.endChamfer,
        .axialAllowance = t.axialAllowance,
    };
    for (const auto& id : t.sharedSurfaces)
        result.sharedSurfaces.append(fromNative(id));
    result.strokes.reserve(static_cast<qsizetype>(t.strokes.size()));
    for (const auto& stroke : t.strokes)
        result.strokes.append({stroke.coordinate, stroke.moveCount, stroke.cutMinutes});
    return result;
}
} // namespace

ParsedMove desktopParsedMove(const compute::NcParsedMotion& m)
{
    ParsedMove result{m.x, m.z, desktopMode(m.mode), m.line, m.physicalLine, m.tool, m.feed, m.rpm};
    if (m.circle)
        result.circle = ParsedCircularArc{m.circle->z, m.circle->r, m.circle->signedSweepRadians};
    return result;
}

Plan desktopPlan(const compute::PlannedSetup& native)
{
    Plan result;
    const auto& setup = native.nc.setup;
    result.setup = {fromNative(setup.id), setup.flipped, setup.stockFrontZ, setup.jawsFrontZ,
                    setup.gripLength, setup.gripDiameter, setup.rearZ};
    if (native.nc.blank)
    {
        const auto& blank = *native.nc.blank;
        result.blank = Plan::Blank{blank.frontZ, blank.rearZ, blank.jawsZ, blank.outerDiameter, blank.innerDiameter};
    }
    result.profileSummary = fromNative(native.nc.profileSummary);
    result.transitions.reserve(static_cast<qsizetype>(native.transitions.size()));
    for (const auto& transition : native.transitions)
        result.transitions.append(desktopTransition(transition));

    result.instructions.reserve(static_cast<qsizetype>(native.nc.instructions.size()));
    for (const auto& instruction : native.nc.instructions)
    {
        Instruction i{desktopKind(instruction.kind), {}, instruction.tool, instruction.value,
                      fromNative(instruction.text), instruction.corrector};
        if (instruction.kind == compute::NcInstructionKind::Motion)
        {
            const auto& m = instruction.motion;
            i.motion = {m.x, m.z, desktopMode(m.mode), fromNative(m.transition), 0, m.feed, m.rpm, m.center};
        }
        result.instructions.append(std::move(i));
    }
    return result;
}
} // namespace pf
