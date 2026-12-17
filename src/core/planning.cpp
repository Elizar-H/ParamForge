#include "planning.h"
#include "card_additions.h"
#include "compute/legacy_planning.h"
#include "compute/passes.h"
#include "compute/stock_setup.h"
#include "tooling.h"
#include <stdexcept>
#include <utility>

namespace pf
{
namespace
{
static_assert(SleeveNoseRadius == compute::LegacySleeveNoseRadius);

compute::PassAxis computePassAxis(PassAxis axis)
{
    return axis == PassAxis::Diameter ? compute::PassAxis::Diameter : compute::PassAxis::Z;
}

compute::SleeveStock nativeStock(const Calculations& c)
{
    return {.stockLength = c.stockLength,
            .cutLength = c.cutLength,
            .clearOut = c.clearOut,
            .clearIn = c.clearIn,
            .boreEntryDiameter = c.boreEntryDiameter,
            .targetBoreDiameter = c.targetBoreDiameter,
            .targetCounterboreDiameter = c.targetCounterboreDiameter,
            .targetFlangeDiameter = c.targetFlangeDiameter,
            .targetLength = c.targetLength,
            .targetCounterboreDepth = c.targetCounterboreDepth,
            .cutoffWidth = c.cutoffWidth,
            .partingFrontZ = c.partingFrontZ,
            .partingBackZ = c.partingBackZ,
            .jawsFrontZ = c.jawsFrontZ,
            .rawStockLength = c.rawStockLength,
            .stockOverhang = c.stockOverhang,
            .gripLength = c.gripLength,
            .chuckClearance = c.chuckClearance,
            .secondClampStart = c.secondClampStart,
            .secondClampEnd = c.secondClampEnd,
            .softJawPocketDiameter = c.softJawPocketDiameter,
            .softJawPocketDepth = c.softJawPocketDepth,
            .targetBodyDiameter = c.targetBodyDiameter,
            .targetFlangeWidth = c.targetFlangeWidth};
}

compute::LegacySleeveInput passInput(const Parameters& p, const Calculations& c)
{
    // Validation of pass counts does not resolve the route, names or tooling.
    return {.stock = nativeStock(c),
            .stockDiameter = p.n("stockDiameter"),
            .stockBore = p.n("stockBore"),
            .trimAllowance = p.n("trimAllowance"),
            .finishAllowance = p.n("finishAllowance"),
            .depthOutside = p.n("depthOutside"),
            .depthInside = p.n("depthInside")};
}

compute::LegacySleeveInput motionInput(const Parameters& p, const Calculations& c)
{
    auto input = passInput(p, c);
    input.clearanceX = p.n("clearanceX");
    input.clearanceZ = p.n("clearanceZ");
    input.feedRough = p.n("feedRough");
    input.feedFinish = p.n("feedFinish");
    input.cuttingSpeed = p.n("cuttingSpeed");
    input.rpmMax = p.n("rpmMax");
    return input;
}

compute::NcSetup nativeSetup(const Setup& s)
{
    return {s.id.toStdString(), s.flipped, s.stockFrontZ, s.jawsFrontZ, s.gripLength, s.gripDiameter, s.rearZ};
}

compute::LegacySleeveTool nativeTool(const Parameters& p, const char* numberKey, const char* correctorKey)
{
    return {static_cast<int>(p.n(numberKey)), static_cast<int>(p.n(correctorKey))};
}

std::optional<std::string> surfaceAlias(const QJsonObject& names, const char* surface)
{
    const auto value = names.value(surface);
    return value.isString() ? std::optional(value.toString().toStdString()) : std::nullopt;
}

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
    result.strokes.reserve(static_cast<qsizetype>(t.strokes.size()));
    for (const auto& stroke : t.strokes)
        result.strokes.append({stroke.coordinate, stroke.moveCount, stroke.cutMinutes});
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
            i.motion = {m.x, m.z, desktopMode(m.mode), fromNative(m.transition), 0, m.feed, m.rpm};
        }
        result.instructions.append(std::move(i));
    }
    return result;
}
} // namespace

qint64 passCount(double start, double finish, double depth, PassAxis axis)
{
    return compute::passCount(start, finish, depth, computePassAxis(axis));
}
QVector<double> passes(double start, double finish, double depth, PassAxis axis)
{
    const auto result = compute::passes(start, finish, depth, computePassAxis(axis));
    return QVector<double>(result.cbegin(), result.cend());
}
Setup firstSetupFixture(const Parameters& p, const Calculations& c)
{
    const auto f = compute::firstSleeveFixture({p.n("stockDiameter"), c.stockLength, c.gripLength, c.jawsFrontZ});
    return {operationNumber(p, "010"), f.flipped, f.stockFrontZ, f.jawsFrontZ, f.gripLength, f.gripDiameter, f.rearZ};
}
Setup secondSetupFixture(const Parameters& p, const Calculations& c)
{
    const auto f = compute::secondSleeveFixture({p.n("trimAllowance"), c.targetLength, c.secondClampEnd, c.targetBodyDiameter});
    return {operationNumber(p, "020"), f.flipped, f.stockFrontZ, f.jawsFrontZ, f.gripLength, f.gripDiameter, f.rearZ};
}
double roughPocketDepth(const Parameters& p, const Calculations& c)
{
    return compute::roughSleevePocketDepth(nativeStock(c), p.n("finishAllowance"));
}
double roughFlangeWidth(const Parameters& p, const Calculations& c)
{
    return compute::roughSleeveFlangeWidth(nativeStock(c), p.n("finishAllowance"));
}
qint64 sleevePassCount(const Parameters& p, const Calculations& c)
{
    return compute::sleevePassCount(passInput(p, c));
}

Plan firstSetup(const Parameters& p, const Calculations& c)
{
    auto input = motionInput(p, c);
    input.first = nativeSetup(firstSetupFixture(p, c));
    input.outer = nativeTool(p, "outerToolNumber", "outerCorrector");
    input.boring = nativeTool(p, "boringToolNumber", "boringCorrector");
    input.body = nativeTool(p, "bodyToolNumber", "bodyCorrector");
    input.simulationBlank = p.b("simulationBlank");
    const auto names = p.json().value("surfaceNames").toObject();
    input.labels.flange = surfaceAlias(names, "flangeDiameter");
    input.labels.body = surfaceAlias(names, "bodyDiameter");
    input.labels.bore = surfaceAlias(names, "boreDiameter");
    input.labels.counterbore = surfaceAlias(names, "counterboreDiameter");

    auto& note = input.boringNote;
    note.toolId = p.s("boringTool").toStdString();
    note.overhang = p.n("boringOverhang");
    note.clamp = p.n("boringClamp");
    if (note.included())
    {
        const auto tool = boringTool(p);
        note.catalogName = tool.name.toStdString();
        note.diameter = tool.diameter;
        note.minBore = tool.minBore;
    }
    return desktopPlan(compute::planFirstSleeveSetup(input));
}

Plan secondSetup(const Parameters& p, const Calculations& c)
{
    auto input = motionInput(p, c);
    input.second = nativeSetup(secondSetupFixture(p, c));
    input.outer = nativeTool(p, "outerToolNumber", "outerCorrector");
    input.labels.backFace = surfaceAlias(p.json().value("surfaceNames").toObject(), "face.left");
    return desktopPlan(compute::planSecondSleeveSetup(input));
}
} // namespace pf
