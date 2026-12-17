#include "legacy_planning.h"
#include "native_plan_builder.h"
#include "passes.h"
#include "wire_number.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <string_view>
#include <utility>

namespace pf::compute
{
namespace
{
using Instruction = NcInstructionKind;
using Mode = MotionMode;

enum class ToolRole { Outer, Boring, Body };
enum class SleeveSurface { Flange, Body, Bore, Counterbore };

struct SleeveStage
{
    std::string_view templateRow, caption, suffix, tag;
    ToolRole tool;
    SleeveSurface surface;
    double start, target, zStart, zEnd, depth, reference;
    bool finish;
};

std::string titleFor(const LegacySleeveSurfaceLabels& labels, const SleeveStage& stage)
{
    const auto& alias = stage.surface == SleeveSurface::Flange ? labels.flange
                        : stage.surface == SleeveSurface::Body ? labels.body
                        : stage.surface == SleeveSurface::Bore ? labels.bore : labels.counterbore;
    auto title = alias ? *alias : std::string(stage.caption);
    title += stage.suffix;
    return title;
}

const LegacySleeveTool& toolFor(const LegacySleeveInput& input, ToolRole role)
{
    return role == ToolRole::Boring ? input.boring : role == ToolRole::Body ? input.body : input.outer;
}

std::string boringComment(const LegacySleeveBoringNote& b)
{
    return (b.toolId == "custom" ? "CUSTOM BORING BAR" : b.catalogName) + " BD" + fixedNumber(b.diameter, 3) +
           " DMIN" + fixedNumber(b.minBore, 3) + " OH" + fixedNumber(b.overhang, 3) +
           " CLAMP" + fixedNumber(b.clamp, 3);
}

double rpmFor(const LegacySleeveInput& input, double diameter)
{
    return std::min(input.rpmMax, std::floor(1000 * input.cuttingSpeed / (std::numbers::pi * diameter)));
}

std::array<SleeveStage, 8> firstSetupStages(const LegacySleeveInput& input)
{
    const auto& c = input.stock;
    const auto allowance = input.finishAllowance;
    const auto roughBore = roundTo(c.targetBoreDiameter - 2 * allowance);
    const auto finishEnd = std::min(c.cutLength, roundTo(c.targetLength + LegacySleeveNoseRadius));
    const auto flangeEnd = std::min(c.cutLength, roundTo(c.targetFlangeWidth + LegacySleeveNoseRadius));
    // The saved template row keys are not the order numbers printed in the program.
    return {{
        {"010.01", "Буртик", " — черновое точение", "FLANGE ROUGH", ToolRole::Outer, SleeveSurface::Flange,
         input.stockDiameter, c.targetFlangeDiameter + 2 * allowance, 0, flangeEnd, input.depthOutside,
         input.stockDiameter, false},
        {"010.03", "Тело", " — черновое точение", "BODY ROUGH", ToolRole::Body, SleeveSurface::Body,
         input.stockDiameter, c.targetBodyDiameter + 2 * allowance, c.cutLength, roughSleeveFlangeWidth(c, allowance),
         input.depthOutside, input.stockDiameter, false},
        {"010.04", "Тело", " — чистовое точение", "BODY FINISH", ToolRole::Body, SleeveSurface::Body,
         c.targetBodyDiameter + 2 * allowance, c.targetBodyDiameter, finishEnd, c.targetFlangeWidth,
         allowance, c.targetBodyDiameter, true},
        {"010.02", "Буртик", " — чистовое точение", "FLANGE FINISH", ToolRole::Outer, SleeveSurface::Flange,
         c.targetFlangeDiameter + 2 * allowance, c.targetFlangeDiameter, 0, flangeEnd, allowance,
         c.targetFlangeDiameter, true},
        {"010.05", "Основное отверстие", " — черновое растачивание", "BORE ROUGH", ToolRole::Boring, SleeveSurface::Bore,
         input.stockBore, roughBore, 0, c.cutLength, input.depthInside, c.targetBoreDiameter, false},
        {"010.07", "Внутренняя ступень", " — черновое растачивание", "STEP ROUGH", ToolRole::Boring, SleeveSurface::Counterbore,
         roughBore, c.targetCounterboreDiameter - 2 * allowance, 0, roughSleevePocketDepth(c, allowance),
         input.depthInside, c.targetCounterboreDiameter, false},
        {"010.08", "Внутренняя ступень", " — чистовое растачивание", "STEP FINISH", ToolRole::Boring, SleeveSurface::Counterbore,
         c.targetCounterboreDiameter - 2 * allowance, c.targetCounterboreDiameter, 0, c.targetCounterboreDepth,
         allowance, c.targetCounterboreDiameter, true},
        {"010.06", "Основное отверстие", " — чистовое растачивание", "BORE FINISH", ToolRole::Boring, SleeveSurface::Bore,
         roughBore, c.targetBoreDiameter, c.targetCounterboreDepth, finishEnd, allowance, c.targetBoreDiameter, true},
    }};
}
} // namespace

double roughSleevePocketDepth(const SleeveStock& c, double finishAllowance)
{
    return roundTo(c.targetCounterboreDepth - std::min(finishAllowance, c.targetCounterboreDepth / 2));
}

double roughSleeveFlangeWidth(const SleeveStock& c, double finishAllowance)
{
    return roundTo(c.targetFlangeWidth + std::min(finishAllowance, (c.targetLength - c.targetFlangeWidth) / 2));
}

std::int64_t sleevePassCount(const LegacySleeveInput& input)
{
    // The rear setup roughs to the finishing stock, then faces to Z0 in one pass.
    auto count = 1 + passCount(input.trimAllowance, input.finishAllowance, input.depthOutside, PassAxis::Z);
    for (const auto& stage : firstSetupStages(input))
        count += passCount(stage.start, stage.target, stage.depth, PassAxis::Diameter);
    return count;
}

PlannedSetup planFirstSleeveSetup(const LegacySleeveInput& input)
{
    detail::NativePlanBuilder b(input.first);
    const auto& c = input.stock;
    if (input.simulationBlank)
        b.plan.nc.blank = NcBlank{0, -c.stockLength, c.jawsFrontZ, input.stockDiameter, input.stockBore};
    b.prepare();
    std::optional<ToolRole> activeTool;
    for (const auto& d : firstSetupStages(input))
    {
        PlannedTransition t;
        t.id = b.nextId();
        t.templateRow = d.templateRow;
        t.finishing = d.finish;
        const auto& tool = toolFor(input, d.tool);
        t.tool = "T" + number(tool.number);
        const bool body = d.surface == SleeveSurface::Body;
        const bool pocket = d.surface == SleeveSurface::Counterbore;
        const bool inner = pocket || d.surface == SleeveSurface::Bore;
        t.kind = body ? "body" : inner ? "inner" : "outer";
        t.title = titleFor(input.labels, d);
        t.diameter = roundTo(d.target);
        t.startDiameter = roundTo(d.start);
        t.rpm = rpmFor(input, d.reference);
        t.feed = d.finish ? input.feedFinish : input.feedRough;
        t.depth = d.depth;
        t.referenceDiameter = d.reference;
        t.passes = passes(d.start, d.target, d.depth);
        t.zStart = -d.zStart;
        t.zEnd = -d.zEnd;
        const bool changed = activeTool != d.tool;
        if (changed)
        {
            if (activeTool)
            {
                b.add(Instruction::FeedPerMinute);
                b.add(Instruction::CoolantOff);
                b.add(Instruction::Stop);
            }
            b.selectTool(tool.number, tool.corrector);
            const auto& note = input.boringNote;
            if (d.tool == ToolRole::Boring && note.included())
                b.add(Instruction::Comment, 0, boringComment(note));
            b.add(Instruction::GeometryOffset);
            // A new offset changes tip coordinates; clear the face before moving X.
            b.add(Instruction::ApproachFront, input.clearanceZ);
            b.add(Instruction::CoolantOn);
            activeTool = d.tool;
        }
        auto tag = "TR " + t.id + " ";
        tag += d.tag;
        b.add(Instruction::Comment, 0, std::move(tag));
        b.add(Instruction::Speed, t.rpm);
        b.add(Instruction::FeedPerRevolution);

        const bool linked = inner && d.finish && !pocket;
        if (pocket)
        {
            t.finishesShoulder = d.finish;
            t.axialAllowance = roundTo(c.targetCounterboreDepth - d.zEnd);
        }
        if (body)
        {
            t.finishesShoulder = d.finish;
            t.axialAllowance = roundTo(d.zEnd - c.targetFlangeWidth);
        }
        const auto clear = inner ? c.clearIn : c.clearOut;
        const auto safeZ = input.clearanceZ;
        if (changed)
            b.move(Mode::Rapid, clear, safeZ, &t);
        for (const auto diameter : t.passes)
        {
            if (body) // The left-hand tool cuts towards the front face.
            {
                b.move(Mode::Rapid, clear, -d.zStart, &t);
                if (d.finish && c.cutLength - d.zStart > LegacySleeveNoseRadius)
                    b.move(Mode::Rapid, std::min(clear, d.start + 2 * input.clearanceX), -d.zStart, &t);
                b.move(Mode::Linear, diameter, -d.zStart, &t);
            }
            else if (!linked)
                b.move(Mode::Rapid, diameter, safeZ, &t);
            b.move(Mode::Linear, diameter, -d.zEnd, &t);
            if (t.finishesShoulder)
            {
                if (pocket)
                {
                    b.move(Mode::Linear, c.targetBoreDiameter, -d.zEnd, &t);
                    continue; // The same bar continues directly along the through bore.
                }
                b.move(Mode::Linear, clear, -d.zEnd, &t);
            }
            else
            {
                // Step back along the cut before traversing radially at rapid speed.
                const auto release = body ? std::max(-d.zStart, -d.zEnd - .2) : std::min(0., .2 - d.zEnd);
                b.move(Mode::Linear, diameter, release, &t);
                b.move(Mode::Rapid, clear, release, &t);
            }
            b.move(Mode::Rapid, clear, safeZ, &t);
        }
        b.appendTransition(std::move(t));
    }
    b.move(Mode::Rapid, c.clearOut, input.clearanceZ);
    b.end();
    return std::move(b.plan);
}

PlannedSetup planSecondSleeveSetup(const LegacySleeveInput& input)
{
    detail::NativePlanBuilder b(input.second);
    const auto& c = input.stock;
    const auto safeX = roundTo(c.targetBodyDiameter + 2 * input.clearanceX);
    const auto insideX = roundTo(c.targetBoreDiameter - 2 * input.clearanceX);
    const auto safeZ = roundTo(input.trimAllowance + input.clearanceZ);
    b.prepare();
    b.selectTool(input.outer.number, input.outer.corrector);
    b.add(Instruction::GeometryOffset);
    b.add(Instruction::ApproachFront, safeZ);
    b.add(Instruction::CoolantOn);
    const auto allowance = input.finishAllowance;
    const auto roughPasses = passes(input.trimAllowance, allowance, input.depthOutside, PassAxis::Z);
    for (int stage = 0; stage < 2; ++stage)
    {
        const bool rough = stage == 0;
        if (rough && roughPasses.empty())
            continue;
        PlannedTransition t;
        t.finishing = !rough;
        t.templateRow = rough ? "020.01" : "020.02";
        t.id = b.plan.nc.setup.id + (rough ? ".01" : ".02");
        t.title = input.labels.backFace.value_or("Задний торец") +
                  (rough ? " — черновое торцевание" : " — чистовое торцевание");
        t.tool = "T" + number(input.outer.number);
        t.kind = "face";
        t.diameter = c.targetBodyDiameter;
        t.startDiameter = c.targetBodyDiameter;
        t.rpm = rpmFor(input, c.targetBodyDiameter);
        t.feed = rough ? input.feedRough : input.feedFinish;
        t.depth = rough ? input.depthOutside : allowance;
        t.referenceDiameter = c.targetBodyDiameter;
        t.zStart = rough ? input.trimAllowance : allowance;
        t.zEnd = rough ? allowance : 0;
        t.passes = rough ? roughPasses : std::vector<double>{0};
        b.add(Instruction::Comment, 0, "TR " + t.id + (rough ? " BACK FACE ROUGH" : " BACK FACE FINISH"));
        b.add(Instruction::Speed, t.rpm);
        b.add(Instruction::FeedPerRevolution);
        b.move(Mode::Rapid, safeX, safeZ, &t);
        for (const auto z : t.passes)
        {
            // The entire face cut proceeds at constant Z; retraction first enters the bore.
            b.move(Mode::Rapid, safeX, z, &t);
            b.move(Mode::Linear, insideX, z, &t);
            b.move(Mode::Rapid, insideX, safeZ, &t);
            b.move(Mode::Rapid, safeX, safeZ, &t);
        }
        b.appendTransition(std::move(t));
    }
    b.end();
    return std::move(b.plan);
}
} // namespace pf::compute
