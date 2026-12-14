#include "axial_stock.h"
#include "card_additions.h"
#include "plan_builder.h"
#include "planning.h"
#include "turning_profile.h"
#include <algorithm>
#include <cmath>
#include <ranges>
#include <stdexcept>

namespace pf
{
static const Land* adjacentLand(const QVector<Land>& lands, const QString& surface, bool flipped)
{
    for (qsizetype i = 0; i < lands.size(); ++i)
        if (lands[i].id == surface)
        {
            const auto next = flipped ? i - 1 : i + 1;
            return next < 0 || next >= lands.size() ? nullptr : &lands[next];
        }
    return nullptr;
}

struct ProfilePassStage
{
    double start, end, depth;
    bool finishing;
};

struct ProfileTask
{
    enum Action { Surface, Chamfer, Drill };
    Action action;
    qsizetype cutIndex = 0;
    bool finishing = false;
    bool inside = false;
};

static QVector<ProfileTask> setupTasks(const TurningProfile& pr, const QString& setup, bool drill)
{
    QVector<ProfileTask> tasks;
    for (bool inside : {false, true})
    {
        if (inside && drill)
            tasks.append({ProfileTask::Drill});
        QVector<ProfileTask> rough, finish, grooveRough, grooveFinish;
        for (qsizetype i = 0; i < pr.cuts.size(); ++i)
        {
            const auto& cut = pr.cuts[i];
            if (cut.setup != setup)
                continue;
            const auto& tool = *pr.tool(cut.tool);
            if (tool.internal != inside)
                continue;
            // orderCuts already puts the roughing diameters in stock-removal order.
            const bool groove = tool.grooveWidth > 0;
            // A common OD interrupted by grooves only needs one roughing envelope.
            // Separate finish feeds and surface identifiers are retained.
            if (!inside && !groove && cut.finishPass && !rough.isEmpty() && pr.land(cut.surface))
            {
                const auto& prev = pr.cuts[rough.last().cutIndex];
                const auto* land = pr.land(prev.surface);
                if (land && prev.finishPass && prev.tool == cut.tool && prev.depth == cut.depth &&
                    prev.feed == cut.feed && prev.sameSpindleMode(cut) &&
                    land->diameter.aim() == pr.land(cut.surface)->diameter.aim())
                    rough.removeLast();
            }
            (groove ? grooveRough : rough).append({ProfileTask::Surface, i});
            if (cut.finishPass)
                (groove ? grooveFinish : finish).append({ProfileTask::Surface, i, true});
        }
        // Finish from the active face. Keep the two groove stages together to
        // avoid two extra changes of tool, even with multiple grooves.
        const auto start = [&](const auto& task)
        {
            const auto& cut = pr.cuts[task.cutIndex];
            if (!pr.land(cut.surface))
                return -1.;
            const auto [first, last] = pr.span(cut.surface);
            return setup == "020" ? roundTo(pr.total(true) - last) : first;
        };
        std::ranges::sort(finish, {}, start);
        tasks += rough;
        tasks.append({ProfileTask::Chamfer, 0, false, inside});
        tasks += grooveRough;
        tasks += grooveFinish;
        tasks += finish;
        tasks.append({ProfileTask::Chamfer, 0, true, inside});
    }
    return tasks;
}

static QVector<ProfilePassStage> profilePassStages(const Parameters& p, const SurfaceCut& cut, double start,
                                                   double end, bool face, bool shoulder)
{
    const auto scale = face ? 1. : 2.;
    const auto stock = std::min(std::abs(start - end), p.n("finishAllowance") * scale);
    const auto split = cut.finishPass ? roundTo(end + (start > end ? stock : -stock)) : end;
    QVector<ProfilePassStage> stages;
    if (std::abs(start - split) >= .00001)
        stages.append({start, split, cut.depth, false});
    if (cut.finishPass && std::abs(split - end) >= .00001)
        stages.append({split, end, std::abs(split - end) / scale, true});
    if (stages.isEmpty() && shoulder)
        stages.append({end, end, cut.depth, cut.finishPass});
    return stages;
}

struct ProfileStroke
{
    double coordinate, first, last;
};

// A pass across another land can remove its entire finishing allowance before its assigned tool arrives.
static void checkFinishingRoute(const TurningProfile& pr, qsizetype cutIndex, bool flipped, double length,
                                const Transition& transition, const QVector<ProfileStroke>& strokes)
{
    const auto& cut = pr.cuts[cutIndex];
    const auto& tool = *pr.tool(cut.toolFor(transition.finishing));
    for (qsizetype i = cutIndex + 1; i < pr.cuts.size(); ++i)
    {
        const auto& pending = pr.cuts[i];
        const auto* land = pr.land(pending.surface);
        if (!land || !pending.finishPass || land->diameter.aim() != transition.diameter)
            continue;
        const auto& nextTool = *pr.tool(pending.toolFor(true));
        if (nextTool.internal != tool.internal || nextTool.grooveWidth > 0 ||
            (nextTool.id == tool.id && pending.finishFeed == transition.feed && pending.sameSpindleMode(cut)))
            continue;
        const auto [begin, end] = pr.span(land->id);
        const double first = flipped ? roundTo(length - end) : begin;
        const double last = flipped ? roundTo(length - begin) : end;
        for (const auto& stroke : strokes)
            if (stroke.coordinate == transition.diameter &&
                std::max(first, stroke.first) < std::min(last, roundTo(stroke.last - tool.noseRadius)))
            {
                const auto message =
                    QString("Переход «%1» снимает чистовой припуск с поверхности «%2» до её обработки заданным резцом "
                            "и режимом. Поставьте «%2» раньше в доступном установе или согласуйте чистовой инструмент, "
                            "подачу и режим вращения обеих поверхностей.").arg(pr.label(cut.surface), pr.label(pending.surface));
                throw std::domain_error(message.toStdString());
            }
    }
}

// Each insert footprint may meet a different remaining diameter. Search only columns whose
// cutting edge can touch a remaining band (a narrow insert can give thousands of theoretical columns).
static void grooveStrokes(AxialStock& stock, const ProfileTool& tool, double begin, double end, double coordinate,
                          QVector<ProfileStroke>& strokes, int& totalPasses)
{
    const int columns = tool.plungeColumns(end - begin);
    const auto indices = std::views::iota(0, columns);
    const double travel = roundTo(end - begin - tool.grooveWidth);
    const auto at = [&](int i) { return roundTo(begin + (columns > 1 ? i * travel / (columns - 1) : 0.)); };
    const auto work = stock.remaining(end, coordinate);
    int previous = -1;
    for (const auto& band : work)
    {
        if (band.end <= begin)
            continue;
        const auto first = std::ranges::upper_bound(indices, band.begin, {}, [&](int i) { return roundTo(at(i) + tool.grooveWidth); });
        for (auto it = first; it != indices.end() && at(*it) < band.end; ++it)
        {
            if (*it <= previous)
                continue;
            previous = *it;
            const double front = at(*it), rear = roundTo(front + tool.grooveWidth);
            if (stock.startingDiameter(front, rear, coordinate) <= coordinate)
                continue;
            if (++totalPasses > 400)
                throw std::length_error("Для выбранной глубины потребуется более 400 проходов.");
            strokes.append({coordinate, front, rear});
            const double flatBegin = roundTo(front + tool.noseRadius), flatEnd = roundTo(rear - tool.noseRadius);
            if (flatBegin < flatEnd)
                stock.remove(flatBegin, flatEnd, coordinate);
        }
    }
}

static void selectProfileTool(PlanBuilder& b, QString& active, const ProfileTool& tool, double safeZ, double clearOut)
{
    if (active == tool.id)
        return;
    if (!active.isEmpty())
    {
        b.emit(InstructionKind::FeedPerMinute);
        b.emit(InstructionKind::CoolantOff);
        b.emit(InstructionKind::Stop);
    }
    Instruction select{InstructionKind::Tool, {}};
    select.tool = tool.number;
    select.corrector = tool.corrector;
    b.plan.instructions.append(select);
    b.emit(InstructionKind::GeometryOffset);
    b.emit(InstructionKind::ApproachFront, 0, safeZ);
    b.emit(InstructionKind::CoolantOn);
    b.move("G0", clearOut, safeZ, nullptr);
    active = tool.id;
}

static void drillFromFront(PlanBuilder& b, QString& active, const TurningProfile& pr,
                           const Calculations& c, double safeZ)
{
    const auto& tool = *pr.tool(pr.drilling.tool);
    Transition t;
    t.id = b.nextId();
    t.surface = t.kind = "drill";
    t.title = pr.label(t.surface) + " Ø" + localized(c.boreEntryDiameter);
    t.tool = "T" + QString::number(tool.number);
    t.toolName = tool.name;
    t.corrector = tool.corrector;
    t.diameter = t.referenceDiameter = c.boreEntryDiameter;
    t.depth = t.diameter / 2;
    t.feed = pr.drilling.feed;
    t.rpm = pr.drilling.rpm;
    t.zEnd = -c.drillDepth;
    t.passes.append(t.diameter);
    t.strokes.append({t.zEnd});
    selectProfileTool(b, active, tool, safeZ, c.clearOut);
    b.emit(InstructionKind::Comment, 0, 0, "TR " + t.id + " DRILL - Z AT TIP");
    b.emit(InstructionKind::Speed, 0, t.rpm);
    b.emit(InstructionKind::FeedPerRevolution);
    b.move("G0", 0., safeZ, &t);
    b.move("G1", 0., t.zEnd, &t);
    b.move("G0", 0., safeZ, &t);
    b.move("G0", c.clearOut, safeZ, &t);
    b.plan.transitions.append(t);
}

// Work in outward radius q: on an OD q = X/2, in a bore q = -X/2.
// A virtual sharp tip is offset from the nose centre by (-R, -R) in (q, Z).
// Intersect its compensated cone with the faced plane and the cut cylinder.
static void cutEndChamfer(PlanBuilder& b, QString& active, int& totalPasses, const TurningProfile& pr,
                             const Land& land, const AxialStock& stock, const Parameters& p, const Calculations& c,
                             bool finishing)
{
    const bool flipped = b.plan.setup.flipped;
    const auto& chamfer = flipped ? land.backChamfer : land.frontChamfer;
    if (!chamfer.present())
        return;
    const auto cut = std::find_if(pr.cuts.cbegin(), pr.cuts.cend(), [&](const auto& item) { return item.surface == land.id; });
    if (cut == pr.cuts.cend() || !pr.tool(cut->toolFor(finishing)))
        throw std::domain_error((pr.label(land.id) + ": для обработки фаски нужен назначенный инструмент.").toStdString());
    const auto& tool = *pr.tool(cut->toolFor(finishing));
    const auto side = (flipped != pr.firstEndLeft) ? QString("левый торец") : QString("правый торец");
    const auto title = (tool.internal ? QString("Фаска отверстия") : QString("Наружная фаска")) + " — " + side;
    const auto fail = [&](const QString& text) { throw std::domain_error((title + ". " + text).toStdString()); };
    const double axial = chamfer.axial, radial = chamfer.radial;
    const double divisor = axial + radial + std::hypot(axial, radial);
    const double depth = axial + 2. * tool.noseRadius * axial / divisor;
    const double faceWidth = radial + 2. * tool.noseRadius * radial / divisor;
    const double sign = tool.internal ? -1. : 1.;
    const double target = land.diameter.aim();
    const double faceX = roundTo(target - 2. * sign * faceWidth);
    const auto [begin, end] = pr.span(land.id);
    const auto& otherEnd = flipped ? land.frontChamfer : land.backChamfer;
    const double cylinderDepth = end - begin - otherEnd.axial;
    if (depth > cylinderDepth + 1.e-8)
        fail(QString("Вершине резца нужен ход %1 мм от торца, до следующей кромки %2 мм.")
                 .arg(localized(roundTo(depth)), localized(roundTo(cylinderDepth))));
    const double jawGap = -b.plan.setup.jawsFrontZ - depth;
    if (jawGap < 2. - 1.e-8)
        fail(QString("До кулачков при выходе с фаски остаётся %1 мм, требуется не менее 2 мм.")
                 .arg(localized(roundTo(jawGap))));
    if (tool.internal && depth > tool.reach + 1.e-8)
        fail(QString("Глубина фаски с поправкой на вершину %1 мм превышает рабочую глубину оправки %2 мм.")
                 .arg(localized(roundTo(depth)), localized(tool.reach)));
    if (tool.grooveWidth > 0 || faceX < 0 || faceX > c.clearOut)
        fail("Назначенным резцом нельзя пройти профиль фаски с заданным радиусом вершины.");
    const double initial = stock.startingDiameter(0., depth, target);
    const double safeZ = roundTo(b.plan.setup.stockFrontZ + p.n("clearanceZ"));
    for (const auto& stage : profilePassStages(p, *cut, initial, faceX, false, false))
    {
        if (stage.finishing != finishing)
            continue;
        if (passCount(stage.start, stage.end, stage.depth, PassAxis::Diameter) + totalPasses > 400)
            throw std::length_error("Для выбранной глубины потребуется более 400 проходов.");
        Transition t;
        t.surface = land.id;
        t.endChamfer = true;
        t.finishing = stage.finishing;
        t.kind = tool.internal ? "inner" : "outer";
        t.id = b.nextId();
        t.title = title + (stage.finishing ? ", чистовая" : cut->finishPass ? ", черновая" : "");
        t.tool = "T" + QString::number(tool.number);
        t.corrector = tool.corrector;
        t.toolName = tool.name;
        t.startDiameter = stage.start;
        t.diameter = target;
        t.referenceDiameter = std::max(target, faceX);
        t.depth = stage.depth;
        t.feed = stage.finishing ? cut->finishFeed : cut->feed;
        t.rpm = cut->spindleRpm(t.referenceDiameter, p.n("rpmMax"));
        t.passes = passes(stage.start, stage.end, stage.depth, PassAxis::Diameter);
        totalPasses += int(t.passes.size());
        selectProfileTool(b, active, tool, safeZ, c.clearOut);
        b.emit(InstructionKind::Comment, 0, 0, "TR " + t.id + (tool.internal ? " BORE CHAMFER" : " OD CHAMFER"));
        b.emit(InstructionKind::Speed, 0, t.rpm);
        b.emit(InstructionKind::FeedPerRevolution);
        for (const double x : t.passes)
        {
            t.strokes.append(Transition::Stroke{x});
            // Parallel roughing cuts start in front of the faced blank. Clip each cut to the
            // remaining stock envelope, including when the cylinder is assigned to the other setup.
            const bool finalContour = x == faceX;
            const double advance = finalContour ? depth : std::min(depth, sign * (initial - x) * .5 * axial / radial);
            const double endX = finalContour ? target : roundTo(x + 2. * sign * advance * radial / axial);
            t.zEnd = -roundTo(advance);
            b.move("G0", x, safeZ, &t);
            b.move("G1", x, 0., &t);
            b.move("G1", endX, t.zEnd, &t);
            // Toward the faced end the OD gets smaller and the bore opens up.
            // Leaving axially at the end diameter clears either bevel.
            b.move("G1", endX, 0., &t);
            b.move("G0", endX, safeZ, &t);
        }
        b.move("G0", c.clearOut, safeZ, &t);
        b.plan.transitions.append(t);
    }
}

QVector<Plan> profilePlans(const Parameters& p, const Calculations& c)
{
    auto pr = profileOf(p);
    const auto split = splitBores(pr, p, c);
    if (!split.isEmpty())
    {
        const auto assigned = pr.cuts;
        for (auto cut : assigned)
            if (split.contains(cut.surface))
            {
                cut.setup = cut.setup == "010" ? "020" : "010";
                pr.cuts.append(cut);
            }
        pr.orderCuts();
    }
    AxialStock outsideStock(c.cutLength, p.n("stockDiameter"), false);
    AxialStock boreStock(c.cutLength, p.n("stockBore"), true);
    int totalPasses = 0;
    QVector<Plan> plans;
    for (const bool flipped : {false, true})
    {
        if (flipped)
        {
            outsideStock.flip(c.targetLength);
            boreStock.flip(c.targetLength);
        }
        const QString setup = flipped ? "020" : "010";
        const auto allowance = p.n(flipped ? "trimAllowance" : "frontFacingAllowance");
        const double safeZ = roundTo(allowance + p.n("clearanceZ"));
        PlanBuilder b;
        b.plan.profileSummary = "STEPPED PROFILE - L " + number(c.targetLength) + " MM - Z0 " +
                                ((flipped != pr.firstEndLeft) ? "LEFT" : "RIGHT") + " DRAWING END D" +
                                number((flipped ? pr.outer.last() : pr.outer.first()).diameter.nominal);
        b.plan.setup = {operationNumber(p, setup),
                        flipped,
                        allowance,
                        flipped ? roundTo(-c.targetLength + c.secondClampEnd) : c.jawsFrontZ,
                        flipped ? c.secondClampEnd - c.secondClampStart : c.gripLength,
                        flipped ? c.softJawPocketDiameter : p.n("stockDiameter"),
                        flipped ? -c.targetLength : -c.stockLength};
        if (!flipped && p.b("simulationBlank"))
            b.plan.blank = Plan::Blank{allowance, -c.stockLength, c.jawsFrontZ, p.n("stockDiameter"), p.n("stockBore")};
        b.prepare();
        QString active;
        const auto liftFromShoulder = [&](Transition& t, double diameter, bool betweenPasses = false)
        {
            // Break contact with both surfaces on feed. This short diagonal is
            // independent of the radial clearance for the longitudinal rapid.
            const double lift = std::min({pr.tool(active)->noseRadius, p.n("clearanceX"), p.n("clearanceZ")});
            const double releaseX = roundTo(diameter + 2 * lift);
            const double releaseZ = roundTo(t.zEnd + lift);
            b.move("G1", releaseX, releaseZ, &t);
            // X is programmed in diameters. Finish the radial move at fixed Z
            // before starting back along the cylinder just cut from the front.
            const double returnX = betweenPasses ? roundTo(diameter + 2 * p.n("clearanceX")) : c.clearOut;
            if (returnX != releaseX)
                b.move("G0", returnX, releaseZ, &t);
            return returnX;
        };
        // Wait for the next actual stroke. A nominal neighbour may be empty, assigned
        // to the other setup, or require another tool. Never link across such a gap.
        bool atShoulder = false;
        const auto leaveShoulder = [&](Transition* next = nullptr, double start = 0.)
        {
            if (!atShoulder)
                return false;
            atShoulder = false;
            auto& prev = b.plan.transitions.last();
            const bool inside = prev.kind == "inner";
            if (next && prev.finishing && next->finishing && prev.kind == next->kind &&
                prev.zEnd == -start && next->zEnd < prev.zEnd &&
                std::abs(next->zStart - prev.zEnd) <= pr.tool(active)->noseRadius + .0005 &&
                (inside ? prev.diameter > next->diameter : prev.diameter < next->diameter))
            {
                b.move("G1", next->diameter, prev.zEnd, &prev);
                next->zStart = prev.zEnd;
                return true;
            }
            if (inside)
            {
                b.move("G1", c.clearIn, prev.zEnd, &prev);
                b.move("G0", c.clearIn, safeZ, &prev);
            }
            else
            {
                liftFromShoulder(prev, prev.diameter);
                // Approach the separate facing stroke from outside the remaining stock.
                const double outer = outsideStock.startingDiameter(0., -prev.zEnd, prev.diameter);
                const double approach = roundTo(outer + 2 * p.n("clearanceX"));
                b.move("G0", c.clearOut, safeZ, &prev);
                if (approach < c.clearOut)
                    b.move("G0", approach, safeZ, &prev);
                b.move("G0", approach, prev.zEnd, &prev);
                b.move("G1", prev.diameter, prev.zEnd, &prev);
                liftFromShoulder(prev, prev.diameter);
            }
            b.move("G0", c.clearOut, safeZ, &prev);
            return false;
        };
        double frontStock = allowance;
        for (const auto& task : setupTasks(pr, setup, !flipped && c.drillDepth > 0))
        {
            if (task.action == ProfileTask::Drill)
            {
                drillFromFront(b, active, pr, c, safeZ);
                boreStock.remove(0., c.cutLength, c.boreEntryDiameter);
                ++totalPasses;
                continue;
            }
            if (task.action == ProfileTask::Chamfer)
            {
                leaveShoulder();
                const auto& chain = task.inside ? pr.inner : pr.outer;
                if (!chain.isEmpty())
                    cutEndChamfer(b, active, totalPasses, pr, flipped ? chain.last() : chain.first(),
                                  task.inside ? boreStock : outsideStock, p, c, task.finishing);
                continue;
            }
            const auto cutIndex = task.cutIndex;
            const auto& cut = pr.cuts[cutIndex];
            const auto& tool = *pr.tool(cut.toolFor(task.finishing));
            const auto* land = pr.land(cut.surface);
            const bool face = !land;
            const bool inside = tool.internal;
            auto& stock = inside ? boreStock : outsideStock;
            const auto [begin, end] = pr.span(cut.surface);
            const auto joint = split.constFind(cut.surface);
            const bool partial = joint != split.cend();
            const auto* next = adjacentLand(inside ? pr.inner : pr.outer, cut.surface, flipped);
            const bool shoulder = next && !partial && tool.grooveWidth == 0 &&
                (inside ? next->diameter.aim() < land->diameter.aim() : next->diameter.aim() > land->diameter.aim());
            const double nearEdge = flipped ? roundTo(c.targetLength - end) : begin;
            const double farEdge = flipped ? roundTo(c.targetLength - begin) : end;
            const bool toParting = pr.continuesToPartingPlane(cut);
            // A longitudinal pass may traverse preceding lands, whose material envelope admits this diameter.
            double zEnd = -farEdge;
            if (partial)
                zEnd = -(flipped ? joint->backDepth : joint->frontDepth);
            else if (inside)
                zEnd = -pr.borePassEnd(cut.surface, flipped, tool.noseRadius, p.n("trimAllowance")).depth;
            else if (toParting)
                zEnd = c.partingFrontZ;
            const bool groove = tool.grooveWidth > 0;
            const auto target = face ? 0. : land->diameter.aim();
            const auto initial = face ? allowance : stock.startingDiameter(groove ? begin : 0., groove ? end : -zEnd, target);
            for (const auto& stage : profilePassStages(p, cut, initial, target, face, shoulder))
            {
                if (task.finishing != stage.finishing)
                    continue;
                const auto from = stage.start, to = stage.end;
                Transition t;
                t.surface = cut.surface;
                t.finishing = stage.finishing;
                t.splitBore = partial;
                t.id = b.nextId();
                t.title = pr.label(cut.surface) +
                          (cut.finishPass ? (stage.finishing ? " — чистовая" : " — черновая") : " — точение");
                if (partial)
                    t.title += flipped ? ", со второго торца" : ", с первого торца";
                t.kind = face ? "face" : tool.grooveWidth > 0 ? "groove" : inside ? "inner" : "outer";
                t.tool = "T" + QString::number(tool.number);
                t.toolName = tool.name;
                t.corrector = tool.corrector;
                t.diameter = face ? (flipped ? pr.outer.last() : pr.outer.first()).diameter.aim() : to;
                t.depth = stage.depth;
                t.feed = stage.finishing ? cut.finishFeed : cut.feed;
                t.referenceDiameter = face ? (stage.finishing ? outsideStock.startingDiameter(0., .001, t.diameter)
                                                               : p.n("stockDiameter"))
                                           : std::max(from, to);
                t.rpm = cut.spindleRpm(t.referenceDiameter, p.n("rpmMax"));
                t.zStart = face ? from : 0;
                t.zEnd = face ? to : zEnd;
                const bool finishLand = stage.finishing && !face && !partial && !groove;
                if (finishLand)
                {
                    // Only roughing follows the blank beyond the actual land. The finishing
                    // tip needs just enough runout for its cylindrical tangent to clear the edge.
                    const double runout = std::ceil(tool.noseRadius * 1000 - 1.e-8) / 1000;
                    const double limit = roundTo(farEdge + runout);
                    if (!inside && next && next->diameter.aim() < target && !toParting)
                    {
                        if (next->length.aim() < runout || limit > -b.plan.setup.jawsFrontZ - 2. + 1.e-8)
                            throw std::domain_error((pr.label(cut.surface) + ": для выхода вершины за кромку нужно " +
                                                     localized(runout) + " мм.").toStdString());
                        t.zEnd = -limit;
                    }
                    else
                        t.zEnd = std::max(t.zEnd, -limit);
                }
                const bool finishShoulder = shoulder && (stage.finishing || !cut.finishPass);
                if (shoulder && !finishShoulder)
                {
                    t.zEnd = roundTo(zEnd + std::min({p.n("finishAllowance"), cut.depth, (end - begin) / 2}));
                    t.axialAllowance = roundTo(t.zEnd - zEnd);
                }
                t.finishesShoulder = finishShoulder;
                if (finishShoulder)
                    t.title += ", с подрезкой уступа";
                if (groove)
                {
                    t.zStart = -begin;
                    t.zEnd = -end;
                }
                // Roughing can stop short of the shoulder. Use the stock within this stage's actual reach.
                const double stageStart = face ? from : groove ? initial : stock.startingDiameter(0, -t.zEnd, to);
                const double radialStart = stage.finishing ? from : stageStart;
                t.startDiameter = face ? t.referenceDiameter : radialStart;
                const auto axis = face ? PassAxis::Z : PassAxis::Diameter;
                auto limit = [] { throw std::length_error("Для выбранной глубины потребуется более 400 проходов."); };
                if (passCount(radialStart, to, t.depth, axis) + totalPasses > 400)
                    limit();
                auto levels = passes(radialStart, to, t.depth, axis);
                if (levels.isEmpty() && finishShoulder)
                    levels.append(to);
                QVector<ProfileStroke> strokes;
                const auto addStroke = [&](double coordinate, double first, double last)
                {
                    if (++totalPasses > 400)
                        limit();
                    strokes.append({coordinate, first, last});
                    t.passes.append(coordinate);
                };
                for (double coordinate : levels)
                {
                    if (groove)
                    {
                        const auto before = strokes.size();
                        grooveStrokes(stock, tool, begin, end, coordinate, strokes, totalPasses);
                        if (strokes.size() != before)
                            t.passes.append(coordinate);
                        continue;
                    }
                    if (face)
                    {
                        addStroke(coordinate, begin, end);
                        continue;
                    }
                    auto work = stock.remaining(-t.zEnd, coordinate);
                    if (finishShoulder && coordinate == levels.last() &&
                        (work.isEmpty() || work.last().end < -t.zEnd))
                        work.append({-t.zEnd, -t.zEnd});
                    for (const auto& span : work)
                    {
                        if (finishLand && span.end <= nearEdge)
                            continue;
                        // The cylindrical tangency trails the tip by R. Carry it across the joint with a
                        // previously cut cylinder, within the validated limits of this transition.
                        double stop = std::min(-t.zEnd, roundTo(span.end + tool.noseRadius));
                        if (partial && flipped && to == target && coordinate == target &&
                            stop >= roundTo(-t.zEnd - joint->overlap))
                            stop = -t.zEnd;
                        addStroke(coordinate, finishLand ? std::max(span.begin, nearEdge) : span.begin, stop);
                    }
                }
                if (strokes.isEmpty())
                    continue;
                if (!face && !groove)
                {
                    if (to == target)
                        checkFinishingRoute(pr, cutIndex, flipped, c.targetLength, t, strokes);
                    const auto nearest = std::min_element(strokes.cbegin(), strokes.cend(), [](const auto& a, const auto& b)
                                                         { return a.first < b.first; });
                    t.zStart = -nearest->first;
                }
                const bool adjacent = !face && !groove && !partial && active == tool.id && strokes.size() == 1;
                const bool linked = leaveShoulder(adjacent ? &t : nullptr, nearEdge);
                selectProfileTool(b, active, tool, safeZ, c.clearOut);
                b.emit(InstructionKind::Comment, 0, 0,
                       "TR " + t.id + " " +
                           (face                   ? "FACE"
                            : tool.grooveWidth > 0 ? "GROOVE"
                            : inside               ? "BORE"
                                                   : "OD"));
                b.emit(InstructionKind::Speed, 0, t.rpm);
                b.emit(InstructionKind::FeedPerRevolution);
                for (qsizetype i = 0; i < strokes.size(); ++i)
                {
                    const auto& stroke = strokes[i];
                    const double coordinate = stroke.coordinate;
                    t.strokes.append(Transition::Stroke{coordinate});
                    if (face)
                    {
                        const auto insideX = !flipped && c.drillDepth > 0 ? 0. : std::max(0., c.clearIn);
                        const double approach = roundTo(t.startDiameter + 2 * p.n("clearanceX"));
                        if (approach < c.clearOut)
                            b.move("G0", approach, safeZ, &t);
                        b.move("G0", approach, coordinate, &t);
                        b.move("G1", insideX, coordinate, &t);
                        frontStock = coordinate;
                        b.move("G0", insideX, safeZ, &t);
                    }
                    else if (tool.grooveWidth > 0)
                    {
                        // The tool's Z reference is its front cutting edge. Its rear edge stays inside the groove.
                        b.move("G0", c.clearOut, -stroke.first, &t);
                        b.move("G1", coordinate, -stroke.first, &t);
                        b.move("G0", c.clearOut, -stroke.first, &t);
                    }
                    else
                    {
                        const double stop = -stroke.last;
                        double clearX = inside ? c.clearIn : c.clearOut;
                        if (!linked)
                        {
                            const double entry = stroke.first == 0 ? roundTo(frontStock + p.n("clearanceZ")) :
                                roundTo(-stroke.first + std::max(tool.noseRadius, p.n("clearanceZ")));
                            const double gap = roundTo(coordinate + (inside ? 2 : -2) * p.n("clearanceX"));
                            const bool open = entry > 0 || (t.finishing && stock.startingDiameter(0., -entry, gap) == gap);
                            if (open)
                            {
                                b.move("G0", coordinate, safeZ, &t);
                                // Approach the remaining face allowance or a verified clear prefix.
                                if (entry < safeZ)
                                    b.move("G0", coordinate, entry, &t);
                            }
                            else
                            {
                                if (inside)
                                    b.move("G0", clearX, safeZ, &t);
                                b.move("G0", clearX, entry, &t);
                                b.move("G1", coordinate, entry, &t);
                            }
                        }
                        b.move("G1", coordinate, stop, &t);
                        if (finishShoulder && stop == t.zEnd && i + 1 == strokes.size())
                        {
                            atShoulder = true;
                            continue;
                        }
                        if (shoulder && !inside && stop == t.zEnd)
                        {
                            const bool betweenPasses = !finishShoulder && stroke.first == 0 &&
                                i + 1 < strokes.size() && strokes[i + 1].first == 0 &&
                                strokes[i + 1].last == stroke.last && strokes[i + 1].coordinate < coordinate;
                            clearX = liftFromShoulder(t, coordinate, betweenPasses);
                        }
                        else
                        {
                            // Back away along the cut before retracting radially beside a shoulder.
                            const double release = std::min(0., roundTo(stop + .2));
                            b.move("G1", coordinate, release, &t);
                            b.move("G0", clearX, release, &t);
                        }
                        b.move("G0", clearX, safeZ, &t);
                        if (inside && i + 1 == strokes.size())
                            b.move("G0", c.clearOut, safeZ, &t);
                        continue;
                    }
                    // Between plunges at one depth the insert is already outside the stock.
                    if (!groove || i + 1 == strokes.size() || strokes[i + 1].coordinate != coordinate)
                        b.move("G0", c.clearOut, safeZ, &t);
                }
                if (!face && !groove)
                {
                    // Across setups only the cylindrical portion swept by the rounded cutting edge
                    // is known to be clear. Leave the corner at the far end for a later approach.
                    const double clearedTo = roundTo(-t.zEnd - tool.noseRadius);
                    const double clearedFrom = finishLand ? nearEdge : 0.;
                    if (clearedTo > clearedFrom)
                        stock.remove(clearedFrom, clearedTo, to);
                    const auto deepest = std::max_element(strokes.cbegin(), strokes.cend(), [](const auto& a, const auto& b)
                                                         { return a.last < b.last; });
                    t.zEnd = -deepest->last;
                    if (toParting && t.zEnd == c.partingFrontZ)
                        t.title += ", до плоскости отрезки";
                }
                b.plan.transitions.append(t);
            }
        }
        b.end();
        plans.append(b.plan);
    }
    return plans;
}
QVector<Operation> profileOperations(const Project& project)
{
    const auto& p = project.parameters;
    const auto& c = project.calculations;
    const auto pr = profileOf(p);

    return {{"005", "Подготовка заготовки", "manual",
             (p.n("stockBore") > 0
                  ? QString("Полая заготовка Ø%1/Ø%2").arg(localized(p.n("stockDiameter")), localized(p.n("stockBore")))
                  : QString("Круглый пруток Ø%1").arg(localized(p.n("stockDiameter")))) +
                 " × " + localized(c.rawStockLength) + " мм. Вылет " + localized(c.stockOverhang) + " мм."},
            {"010", "Токарная, первая сторона", "nc",
             "Закрепить заготовку. G54 Z0 — " + pr.datumCaption(false) + ". Исходный торец Z+" +
                 localized(p.n("frontFacingAllowance")) + " мм. Обработать поверхности по УП " + operationNumber(p, "010") + "."},
            {"015", "Отрезка и ручная переустановка", "manual",
             "Отрезать за пределами детали от Z" + localized(c.partingFrontZ) + " до Z" + localized(c.partingBackZ) +
                 " мм, оставить " + localized(p.n("trimAllowance")) +
                 " мм на задний торец. Перевернуть, закрепить в мягких кулачках на поясе Ø" +
                 localized(c.softJawPocketDiameter) + ", " + localized(c.secondClampStart) + "…" +
                 localized(c.secondClampEnd) + " мм от первого торца."},
            {"020", "Токарная, вторая сторона", "nc",
             "G54 Z0 — " + pr.datumCaption(true) + ". Подрезать до общей длины " + localized(c.targetLength) +
                 " мм и выполнить переходы " + operationNumber(p, "020") + "."},
            {"030", "Контроль размеров", "manual",
             "Проверить наружные ступени, длину и размеры отверстия при его наличии по операционной карте."}};
}
} // namespace pf
