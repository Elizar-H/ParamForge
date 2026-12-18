#include "postprocessor.h"
#include "compute/nc_post.h"
#include "compute/planned_setup.h"

#include <stdexcept>
#include <utility>
#include <vector>

namespace pf
{
namespace
{
compute::Controller nativeController(const QString& controller)
{
    if (controller == "axioma")
        return compute::Controller::AxiomaControl;
    if (controller == "sinumerik840dsl")
        return compute::Controller::Sinumerik840Dsl;
    throw std::invalid_argument("Неизвестный профиль ЧПУ.");
}

compute::NcInstructionKind nativeKind(InstructionKind kind)
{
    using Native = compute::NcInstructionKind;
    switch (kind)
    {
    case InstructionKind::Prepare: return Native::Prepare;
    case InstructionKind::Diameter: return Native::Diameter;
    case InstructionKind::CoolantOff: return Native::CoolantOff;
    case InstructionKind::Stop: return Native::Stop;
    case InstructionKind::Tool: return Native::Tool;
    case InstructionKind::GeometryOffset: return Native::GeometryOffset;
    case InstructionKind::ApproachFront: return Native::ApproachFront;
    case InstructionKind::CoolantOn: return Native::CoolantOn;
    case InstructionKind::Speed: return Native::Speed;
    case InstructionKind::FeedPerRevolution: return Native::FeedPerRevolution;
    case InstructionKind::FeedPerMinute: return Native::FeedPerMinute;
    case InstructionKind::Comment: return Native::Comment;
    case InstructionKind::Motion: return Native::Motion;
    case InstructionKind::End: return Native::End;
    }
    throw std::invalid_argument("Неподдерживаемая команда в плане обработки.");
}

compute::MotionMode nativeMode(const QString& mode)
{
    if (mode == "G0")
        return compute::MotionMode::Rapid;
    if (mode == "G1")
        return compute::MotionMode::Linear;
    if (mode == "G2")
        return compute::MotionMode::ShoulderFillet;
    if (mode == "G3")
        return compute::MotionMode::BoreArc;
    throw std::invalid_argument("Неподдерживаемый режим движения в плане обработки.");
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

compute::NcPlan nativePlan(const Plan& plan)
{
    compute::NcPlan native;
    const auto& s = plan.setup;
    native.setup = {s.id.toStdString(), s.flipped, s.stockFrontZ, s.jawsFrontZ, s.gripLength, s.gripDiameter, s.rearZ};
    if (plan.blank)
    {
        const auto& b = *plan.blank;
        native.blank = compute::NcBlank{b.frontZ, b.rearZ, b.jawsZ, b.outerDiameter, b.innerDiameter};
    }
    native.profileSummary = plan.profileSummary.toStdString();
    native.transitionIds.reserve(static_cast<std::size_t>(plan.transitions.size()));
    for (const auto& transition : plan.transitions)
        native.transitionIds.push_back(transition.id.toStdString());

    native.instructions.reserve(static_cast<std::size_t>(plan.instructions.size()));
    for (const auto& i : plan.instructions)
    {
        compute::NcInstruction instruction{nativeKind(i.kind), {}, i.tool, i.value, i.text.toStdString(), i.corrector};
        if (i.kind == InstructionKind::Motion)
        {
            const auto& m = i.motion;
            instruction.motion = {m.x, m.z, nativeMode(m.mode), m.transition.toStdString(), m.feed, m.rpm, m.center};
        }
        native.instructions.push_back(std::move(instruction));
    }
    return native;
}

compute::PlannedTransition nativeTransition(const Transition& transition)
{
    compute::PlannedTransition native{
        .id = transition.id.toStdString(),
        .title = transition.title.toStdString(),
        .tool = transition.tool.toStdString(),
        .kind = transition.kind.toStdString(),
        .diameter = transition.diameter,
        .startDiameter = transition.startDiameter,
        .rpm = transition.rpm,
        .feed = transition.feed,
        .depth = transition.depth,
        .referenceDiameter = transition.referenceDiameter,
        .zStart = transition.zStart,
        .zEnd = transition.zEnd,
        .cutMinutes = transition.cutMinutes,
        .passes = std::vector<double>(transition.passes.cbegin(), transition.passes.cend()),
        .surface = transition.surface.toStdString(),
        .toolName = transition.toolName.toStdString(),
        .templateRow = transition.templateRow.toStdString(),
        .corrector = transition.corrector,
        .finishing = transition.finishing,
        .finishesShoulder = transition.finishesShoulder,
        .splitBore = transition.splitBore,
        .endChamfer = transition.endChamfer,
        .axialAllowance = transition.axialAllowance,
        .strokes = {},
    };
    for (const auto& id : transition.sharedSurfaces)
        native.sharedSurfaces.push_back(id.toStdString());
    native.strokes.reserve(static_cast<std::size_t>(transition.strokes.size()));
    for (const auto& stroke : transition.strokes)
        native.strokes.push_back({stroke.coordinate, stroke.moveCount, stroke.cutMinutes});
    return native;
}
} // namespace

compute::PlannedSetup nativePreparedPlan(const Plan& plan)
{
    compute::PlannedSetup prepared{nativePlan(plan), {}};
    prepared.transitions.reserve(static_cast<std::size_t>(plan.transitions.size()));
    for (const auto& transition : plan.transitions)
        prepared.transitions.push_back(nativeTransition(transition));
    return prepared;
}

Program restorePostedProgram(const Plan& plan, const compute::NcPostedProgram& native)
{
    if (native.setupId != plan.setup.id.toStdString() ||
        native.transitionBlocks.size() != static_cast<std::size_t>(plan.transitions.size()))
        throw std::invalid_argument("Установ или привязка переходов УП не совпадает с подготовленным планом.");
    Program p;
    p.setup = plan.setup;
    p.setupId = QString::fromStdString(native.setupId);
    p.name = QString::fromStdString(native.name);
    p.fileName = QString::fromStdString(native.fileName);
    p.text = QString::fromStdString(native.text);
    p.moves.reserve(static_cast<qsizetype>(native.moves.size()));
    for (const auto& m : native.moves)
    {
        const auto& motion = m.motion;
        p.moves.append({motion.x, motion.z, desktopMode(motion.mode), QString::fromStdString(motion.transition),
                        m.line, motion.feed, motion.rpm, motion.center});
    }
    p.transitions = plan.transitions;
    for (qsizetype i = 0; i < p.transitions.size(); ++i)
    {
        const auto& blocks = native.transitionBlocks[static_cast<std::size_t>(i)];
        p.transitions[i].blocks.assign(blocks.begin(), blocks.end());
    }
    return p;
}

void postprocess(const QVector<Plan>& plans, Project& project)
{
    const auto controller = nativeController(project.parameters.s("controller"));
    const auto heading = std::string("PARAMFORGE ") + Version + " - " + project.id.toStdString();
    std::vector<compute::NcPlan> native;
    native.reserve(static_cast<std::size_t>(plans.size()));
    for (const auto& plan : plans)
        native.push_back(nativePlan(plan));
    const auto& c = project.calculations;
    const auto posted = compute::postprocess(controller, heading, native,
        {c.drillDepth, c.targetFlangeDiameter, c.targetBoreDiameter, c.targetCounterboreDiameter,
         c.targetLength, c.targetCounterboreDepth});

    QVector<Program> programs;
    programs.reserve(plans.size());
    for (qsizetype i = 0; i < plans.size(); ++i)
        programs.append(restorePostedProgram(plans[i], posted.programs[static_cast<std::size_t>(i)]));
    project.ncRevision = QString::fromStdString(posted.revision);
    project.programs = std::move(programs);
}
} // namespace pf
