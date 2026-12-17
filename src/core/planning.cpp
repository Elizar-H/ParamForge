#include "planning.h"
#include "card_additions.h"
#include "plan_builder.h"
#include "tooling.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace pf
{
namespace
{
struct PassGrid
{
    qint64 first, last, count; // Absolute posted coordinates in micrometres.
};

PassGrid postedPassGrid(double start, double finish, double depth, PassAxis axis)
{
    constexpr double coordinateLimit = 10000;
    constexpr double tickEpsilon = 1.e-8; // Suppress floating noise on integral micrometres.
    if (!std::isfinite(start) || !std::isfinite(finish) || !std::isfinite(depth) || depth <= 0 ||
        std::abs(start) > coordinateLimit || std::abs(finish) > coordinateLimit)
        throw std::invalid_argument("Некорректные параметры проходов.");
    const auto coordinateScale = axis == PassAxis::Diameter ? 2000. : 1000.;
    const auto step = qint64(std::floor(std::min(depth, 2 * coordinateLimit) * coordinateScale + tickEpsilon));
    if (step <= 0)
        throw std::invalid_argument("Глубина прохода меньше дискретности координат УП.");

    // Keep the existing final rounding, but round the incoming stock outward
    // so the first posted pass cannot remove more than the chosen depth.
    const auto finishTicks = dimensionTicks(finish);
    const auto rounded = (std::abs(finishTicks) + 5) / 10;
    const auto last = finishTicks < 0 ? -rounded : rounded;
    const auto startUm = start * 1000.;
    const bool increasing = finish > start;
    if (start == finish || (increasing ? last <= startUm + tickEpsilon : last >= startUm - tickEpsilon))
        return {last, last, 0};
    const auto first = qint64(increasing ? std::floor(startUm + tickEpsilon) : std::ceil(startUm - tickEpsilon));
    return {first, last, (std::abs(last - first) + step - 1) / step};
}
} // namespace

qint64 passCount(double start, double finish, double depth, PassAxis axis)
{
    return postedPassGrid(start, finish, depth, axis).count;
}
QVector<double> passes(double start, double finish, double depth, PassAxis axis)
{
    const auto [a, b, count] = postedPassGrid(start, finish, depth, axis);
    if (count > 400)
        throw std::invalid_argument("Число проходов превышает 400.");
    QVector<double> result;
    for (qint64 i = 1; i <= count; ++i)
    {
        const auto numerator = a * count + (b - a) * i;
        const auto rounded = (std::abs(numerator) + count / 2) / count;
        result.append(static_cast<double>(numerator < 0 ? -rounded : rounded) / 1000.);
    }
    return result;
}
Setup firstSetupFixture(const Parameters& p, const Calculations& c)
{
    return {operationNumber(p, "010"), false, 0, c.jawsFrontZ, c.gripLength, p.n("stockDiameter"), -c.stockLength};
}
Setup secondSetupFixture(const Parameters& p, const Calculations& c)
{
    return {operationNumber(p, "020"), true, p.n("trimAllowance"), roundTo(-c.targetLength + c.secondClampEnd),
            25, c.targetBodyDiameter, -c.targetLength};
}
struct SleeveStage
{
    QString templateRow, title, tag, kind;
    int tool;
    double start, target, zStart, zEnd, depth, reference;
    bool finish;
};
double roughPocketDepth(const Parameters& p, const Calculations& c)
{
    return roundTo(c.targetCounterboreDepth - std::min(p.n("finishAllowance"), c.targetCounterboreDepth / 2));
}
double roughFlangeWidth(const Parameters& p, const Calculations& c)
{
    return roundTo(c.targetFlangeWidth + std::min(p.n("finishAllowance"), (c.targetLength - c.targetFlangeWidth) / 2));
}
static QVector<SleeveStage> firstSetupStages(const Parameters& p, const Calculations& c)
{
    const auto allowance = p.n("finishAllowance");
    const auto roughBore = roundTo(c.targetBoreDiameter - 2 * allowance);
    const auto finishEnd = std::min(c.cutLength, roundTo(c.targetLength + SleeveNoseRadius));
    const auto flangeEnd = std::min(c.cutLength, roundTo(c.targetFlangeWidth + SleeveNoseRadius));
    // The original row keys are used by saved card text. Number the NC transitions
    // separately so that the surface and its overrides stay together.
    return {
        {"010.01", "Буртик — черновое точение", "FLANGE ROUGH", "outer", 1, p.n("stockDiameter"),
         c.targetFlangeDiameter + 2 * allowance, 0, flangeEnd, p.n("depthOutside"), p.n("stockDiameter"),
         false},
        {"010.03", "Тело — черновое точение", "BODY ROUGH", "body", 3, p.n("stockDiameter"),
         c.targetBodyDiameter + 2 * allowance, c.cutLength, roughFlangeWidth(p, c), p.n("depthOutside"),
         p.n("stockDiameter"), false},
        {"010.04", "Тело — чистовое точение", "BODY FINISH", "body", 3, c.targetBodyDiameter + 2 * allowance,
         c.targetBodyDiameter, finishEnd, c.targetFlangeWidth, allowance, c.targetBodyDiameter, true},
        {"010.02", "Буртик — чистовое точение", "FLANGE FINISH", "outer", 1, c.targetFlangeDiameter + 2 * allowance,
         c.targetFlangeDiameter, 0, flangeEnd, allowance, c.targetFlangeDiameter, true},
        {"010.05", "Основное отверстие — черновое растачивание", "BORE ROUGH", "inner", 2, p.n("stockBore"),
         roughBore, 0, c.cutLength, p.n("depthInside"), c.targetBoreDiameter, false},
        {"010.07", "Внутренняя ступень — черновое растачивание", "STEP ROUGH", "inner", 2, roughBore,
         c.targetCounterboreDiameter - 2 * allowance, 0, roughPocketDepth(p, c), p.n("depthInside"),
         c.targetCounterboreDiameter, false},
        {"010.08", "Внутренняя ступень — чистовое растачивание", "STEP FINISH", "inner", 2,
         c.targetCounterboreDiameter - 2 * allowance, c.targetCounterboreDiameter, 0, c.targetCounterboreDepth,
         allowance, c.targetCounterboreDiameter, true},
        {"010.06", "Основное отверстие — чистовое растачивание", "BORE FINISH", "inner", 2, roughBore,
         c.targetBoreDiameter, c.targetCounterboreDepth, finishEnd,
         allowance, c.targetBoreDiameter, true}};
}
qint64 sleevePassCount(const Parameters& p, const Calculations& c)
{
    // The second setup roughs to the finishing stock, then faces to Z0 in one pass.
    qint64 count = 1 + passCount(p.n("trimAllowance"), p.n("finishAllowance"), p.n("depthOutside"), PassAxis::Z);
    for (const auto& stage : firstSetupStages(p, c))
        count += passCount(stage.start, stage.target, stage.depth, PassAxis::Diameter);
    return count;
}
Plan firstSetup(const Parameters& p, const Calculations& c)
{
    PlanBuilder b;
    b.plan.setup = firstSetupFixture(p, c);
    if (p.b("simulationBlank"))
        b.plan.blank = Plan::Blank{0, -c.stockLength, c.jawsFrontZ, p.n("stockDiameter"), p.n("stockBore")};
    b.prepare();
    int activeTool = 0;
    for (const auto& d : firstSetupStages(p, c))
    {
        Transition t;
        t.id = b.nextId();
        t.templateRow = d.templateRow;
        t.finishing = d.finish;
        t.tool = "T" + number(p.n(d.tool == 2 ? "boringToolNumber" : d.tool == 3 ? "bodyToolNumber" : "outerToolNumber"));
        t.kind = d.kind;
        t.title = p.json().value("surfaceNames").toObject().value(t.sleeveSurface())
                      .toString(d.title.section(" —", 0, 0)) + d.title.mid(d.title.indexOf(" —"));
        t.diameter = roundTo(d.target);
        t.startDiameter = roundTo(d.start);
        t.rpm = std::min(p.n("rpmMax"), std::floor(1000 * p.n("cuttingSpeed") / (std::numbers::pi * d.reference)));
        t.feed = p.n(d.finish ? "feedFinish" : "feedRough");
        t.depth = d.depth;
        t.referenceDiameter = d.reference;
        t.passes = passes(d.start, d.target, d.depth);
        t.zStart = -d.zStart;
        t.zEnd = -d.zEnd;
        const bool changed = d.tool != activeTool;
        if (changed)
        {
            if (activeTool != 0)
            {
                b.emit(InstructionKind::FeedPerMinute);
                b.emit(InstructionKind::CoolantOff);
                b.emit(InstructionKind::Stop);
            }
            b.selectTool(p, d.tool);
            if (d.tool == 2 &&
                (p.s("boringTool") != "a32t" || p.n("boringOverhang") != 125 || p.n("boringClamp") != 128))
            {
                const auto tool = boringTool(p);
                b.emit(InstructionKind::Comment, 0, 0,
                       (tool.id == "custom" ? QString("CUSTOM BORING BAR") : tool.name) + " BD" +
                           QString::number(tool.diameter, 'f', 3) + " DMIN" + QString::number(tool.minBore, 'f', 3) +
                           " OH" + QString::number(p.n("boringOverhang"), 'f', 3) + " CLAMP" +
                           QString::number(p.n("boringClamp"), 'f', 3));
            }
            b.emit(InstructionKind::GeometryOffset);
            // A new offset changes the tip coordinates; clear the face before moving X.
            b.emit(InstructionKind::ApproachFront, 0, p.n("clearanceZ"));
            b.emit(InstructionKind::CoolantOn);
            activeTool = d.tool;
        }
        b.emit(InstructionKind::Comment, 0, 0, "TR " + t.id + " " + d.tag);
        b.emit(InstructionKind::Speed, 0, t.rpm);
        b.emit(InstructionKind::FeedPerRevolution);
        const bool pocket = t.sleeveSurface() == "counterboreDiameter";
        const bool linked = d.kind == "inner" && d.finish && !pocket;
        if (pocket)
        {
            t.finishesShoulder = d.finish;
            t.axialAllowance = roundTo(c.targetCounterboreDepth - d.zEnd);
        }
        if (d.kind == "body")
        {
            t.finishesShoulder = d.finish;
            t.axialAllowance = roundTo(d.zEnd - c.targetFlangeWidth);
        }
        const auto clear = d.kind == "inner" ? c.clearIn : c.clearOut;
        const auto safeZ = p.n("clearanceZ");
        if (changed)
            b.move("G0", clear, safeZ, &t);
        for (const auto diameter : t.passes)
        {
            const bool body = d.kind == "body"; // The left-hand tool cuts towards the front face.
            if (body)
            {
                b.move("G0", clear, -d.zStart, &t);
                if (d.finish && c.cutLength - d.zStart > SleeveNoseRadius)
                    b.move("G0", std::min(clear, d.start + 2 * p.n("clearanceX")), -d.zStart, &t);
                b.move("G1", diameter, -d.zStart, &t);
            }
            else if (!linked)
                b.move("G0", diameter, safeZ, &t);
            b.move("G1", diameter, -d.zEnd, &t);
            if (t.finishesShoulder)
            {
                if (pocket)
                {
                    b.move("G1", c.targetBoreDiameter, -d.zEnd, &t);
                    continue; // The same bar continues directly along the through bore.
                }
                b.move("G1", clear, -d.zEnd, &t);
            }
            else
            {
                // Step back along the cut before traversing radially at rapid speed.
                const auto release = body ? std::max(-d.zStart, -d.zEnd - .2) : std::min(0., .2 - d.zEnd);
                b.move("G1", diameter, release, &t);
                b.move("G0", clear, release, &t);
            }
            b.move("G0", clear, safeZ, &t);
        }
        b.plan.transitions.append(t);
    }
    b.move("G0", c.clearOut, p.n("clearanceZ"), nullptr);
    b.end();
    return b.plan;
}
Plan secondSetup(const Parameters& p, const Calculations& c)
{
    PlanBuilder b;
    b.plan.setup = secondSetupFixture(p, c);
    const auto safeX = roundTo(c.targetBodyDiameter + 2 * p.n("clearanceX"));
    const auto insideX = roundTo(c.targetBoreDiameter - 2 * p.n("clearanceX"));
    const auto safeZ = roundTo(p.n("trimAllowance") + p.n("clearanceZ"));
    b.prepare();
    b.selectTool(p, 1);
    b.emit(InstructionKind::GeometryOffset);
    b.emit(InstructionKind::ApproachFront, 0, safeZ);
    b.emit(InstructionKind::CoolantOn);
    const auto allowance = p.n("finishAllowance");
    const auto roughPasses = passes(p.n("trimAllowance"), allowance, p.n("depthOutside"), PassAxis::Z);
    for (int stage = 0; stage < 2; ++stage)
    {
        if (stage == 0 && roughPasses.isEmpty())
            continue;
        Transition t;
        t.finishing = stage == 1;
        t.templateRow = stage == 0 ? "020.01" : "020.02";
        t.id = b.plan.setup.id + (stage == 0 ? ".01" : ".02");
        t.title = p.json().value("surfaceNames").toObject().value("face.left").toString("Задний торец") +
                  (stage == 0 ? " — черновое торцевание" : " — чистовое торцевание");
        t.tool = "T" + number(p.n("outerToolNumber"));
        t.kind = "face";
        t.diameter = c.targetBodyDiameter;
        t.startDiameter = c.targetBodyDiameter;
        t.rpm =
            std::min(p.n("rpmMax"), std::floor(1000 * p.n("cuttingSpeed") / (std::numbers::pi * c.targetBodyDiameter)));
        t.feed = p.n(stage == 0 ? "feedRough" : "feedFinish");
        t.depth = stage == 0 ? p.n("depthOutside") : allowance;
        t.referenceDiameter = c.targetBodyDiameter;
        t.zStart = stage == 0 ? p.n("trimAllowance") : allowance;
        t.zEnd = stage == 0 ? allowance : 0;
        t.passes = stage == 0 ? roughPasses : QVector<double>{0};
        b.emit(InstructionKind::Comment, 0, 0, "TR " + t.id + (stage == 0 ? " BACK FACE ROUGH" : " BACK FACE FINISH"));
        b.emit(InstructionKind::Speed, 0, t.rpm);
        b.emit(InstructionKind::FeedPerRevolution);
        b.move("G0", safeX, safeZ, &t);
        for (const auto z : t.passes)
        {
            // The entire face cut proceeds at constant Z; retraction first enters the bore.
            b.move("G0", safeX, z, &t);
            b.move("G1", insideX, z, &t);
            b.move("G0", insideX, safeZ, &t);
            b.move("G0", safeX, safeZ, &t);
        }
        b.plan.transitions.append(t);
    }
    b.end();
    return b.plan;
}
} // namespace pf
