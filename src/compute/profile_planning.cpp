#include "profile_planning.h"
#include "axial_stock.h"
#include "bore_arc.h"
#include "native_plan_builder.h"
#include "passes.h"
#include "shoulder_fillet.h"
#include "wire_number.h"
#include <algorithm>
#include <cmath>
#include <ranges>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace pf::compute
{
namespace
{
using detail::NativePlanBuilder;

std::string localized(double value)
{
    auto text = number(value);
    std::ranges::replace(text, '.', ',');
    return text;
}

const AxialLand* adjacentLand(const std::vector<AxialLand>& lands, std::string_view surface, bool flipped)
{
    for (std::size_t i = 0; i < lands.size(); ++i)
        if (lands[i].id == surface)
        {
            if ((flipped && i == 0) || (!flipped && i + 1 == lands.size()))
                return nullptr;
            return &lands[flipped ? i - 1 : i + 1];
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
    std::size_t cutIndex = 0;
    bool finishing = false;
    bool inside = false;
    std::vector<std::string> sharedSurfaces = {};
};

std::vector<ProfileTask> setupTasks(const ProfilePlanModel& pr, std::string_view setup, bool drill)
{
    std::vector<ProfileTask> tasks;
    for (bool inside : {false, true})
    {
        if (inside && drill)
            tasks.push_back({ProfileTask::Drill});
        std::vector<ProfileTask> rough, finish, grooveRough, grooveFinish;
        for (std::size_t i = 0; i < pr.cuts.size(); ++i)
        {
            const auto& cut = pr.cuts[i];
            if (cut.setup != setup)
                continue;
            const auto& tool = *pr.tool(cut.tool);
            if (tool.internal != inside)
                continue;
            // orderCuts already puts the roughing diameters in stock-removal order.
            const bool groove = tool.grooveWidth > 0;
            ProfileTask task{ProfileTask::Surface, i};
            // A common OD interrupted by grooves only needs one roughing envelope.
            // Separate finish feeds and surface identifiers are retained.
            if (!inside && !groove && cut.finishPass && !rough.empty() && pr.land(cut.surface))
            {
                const auto& prev = pr.cuts[rough.back().cutIndex];
                const auto* land = pr.land(prev.surface);
                if (land && prev.finishPass && prev.tool == cut.tool && prev.depth == cut.depth &&
                    prev.feed == cut.feed && prev.sameSpindleMode(cut) &&
                    land->diameter.aim() == pr.land(cut.surface)->diameter.aim())
                {
                    task.sharedSurfaces = std::move(rough.back().sharedSurfaces);
                    task.sharedSurfaces.push_back(prev.surface);
                    rough.pop_back();
                }
            }
            (groove ? grooveRough : rough).push_back(std::move(task));
            if (cut.finishPass)
                (groove ? grooveFinish : finish).push_back({ProfileTask::Surface, i, true});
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
        tasks.insert(tasks.end(), rough.cbegin(), rough.cend());
        tasks.push_back({ProfileTask::Chamfer, 0, false, inside});
        tasks.insert(tasks.end(), grooveRough.cbegin(), grooveRough.cend());
        tasks.insert(tasks.end(), grooveFinish.cbegin(), grooveFinish.cend());
        // The chamfer starts the longitudinal finish contour at the faced end.
        if (!finish.empty() && !pr.land(pr.cuts[finish.front().cutIndex].surface))
        {
            tasks.push_back(finish.front());
            finish.erase(finish.begin());
        }
        tasks.push_back({ProfileTask::Chamfer, 0, true, inside});
        tasks.insert(tasks.end(), finish.cbegin(), finish.cend());
    }
    return tasks;
}

std::vector<ProfilePassStage> profilePassStages(const ProfilePlanInput& input, const ProfilePlanCut& cut, double start,
                                                   double end, bool face, bool shoulder)
{
    const auto scale = face ? 1. : 2.;
    const auto stock = std::min(std::abs(start - end), input.finishAllowance * scale);
    const auto split = cut.finishPass ? roundTo(end + (start > end ? stock : -stock)) : end;
    std::vector<ProfilePassStage> stages;
    if (std::abs(start - split) >= .00001)
        stages.push_back({start, split, cut.depth, false});
    if (cut.finishPass && std::abs(split - end) >= .00001)
        stages.push_back({split, end, std::abs(split - end) / scale, true});
    if (stages.empty() && shoulder)
        stages.push_back({end, end, cut.depth, cut.finishPass});
    return stages;
}

// Each roughing pass translates the same compensated contour radially.
// Keep the two possible shapes (crown only and full flank) per tool/stage.
void innerContour(NativePlanBuilder& builder, PlannedTransition& t, const BoreArcPath& path,
                  double diameter, double target, double clearIn, const ProfilePlanTool& tool)
{
    const auto x = [&](Point p) { return roundTo(2 * p.r + (diameter - target), 4); };
    if (-path.exit.z > tool.reach + 1.e-8)
        throw std::domain_error("Для выхода на конец внутренней дуги не хватает рабочей глубины оправки.");
    const double approach = std::max(diameter, clearIn);
    if (std::min({approach, x(path.entry), x(path.exit), clearIn}) < tool.minBore - 1.e-8)
        throw std::domain_error("Для первого прохода внутренней дуги нужна оправка с меньшим входным диаметром.");

    // Engage the lip radially, then cut the arc including any short end
    // chords. Retract radially at the actual end before traversing the bore.
    const auto feed = [&](Point p) { builder.moveOnGrid(MotionMode::Linear, x(p), p.z, &t); };
    builder.moveOnGrid(MotionMode::Linear, approach, path.entry.z, &t);
    if (x(path.entry) != approach)
        feed(path.entry);
    if (path.entry != path.from)
        feed(path.from);
    builder.moveOnGrid(MotionMode::BoreArc, x(path.to), path.to.z, &t,
                       NcArcCenter{path.center.z, x(path.center) / 2});
    if (path.to != path.exit)
        feed(path.exit);
    if (x(path.exit) != clearIn)
        builder.moveOnGrid(MotionMode::Linear, clearIn, path.exit.z, &t);
    t.zEnd = path.exit.z;
}

struct ProfileStroke
{
    double coordinate, first, last;
    double plungeStock = 0;
};

// A pass across another land can remove its entire finishing allowance before its assigned tool arrives.
void checkFinishingRoute(const ProfilePlanModel& pr, std::size_t cutIndex, bool flipped, double length,
                                const PlannedTransition& transition, const std::vector<ProfileStroke>& strokes)
{
    const auto& cut = pr.cuts[cutIndex];
    const auto& tool = *pr.tool(cut.toolFor(transition.finishing));
    for (std::size_t i = cutIndex + 1; i < pr.cuts.size(); ++i)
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
                const auto pendingLabel = pr.label(pending.surface);
                throw std::domain_error("Переход «" + pr.label(cut.surface) + "» снимает чистовой припуск с поверхности «" +
                                        pendingLabel + "» до её обработки заданным резцом и режимом. Поставьте «" +
                                        pendingLabel + "» раньше в доступном установе или согласуйте чистовой инструмент, "
                                        "подачу и режим вращения обеих поверхностей.");
            }
    }
}

// Each insert footprint may meet a different remaining diameter. Search only columns whose
// cutting edge can touch a remaining band (a narrow insert can give thousands of theoretical columns).
void grooveStrokes(AxialStock& stock, const ProfilePlanTool& tool, double begin, double end, double coordinate,
                          std::vector<ProfileStroke>& strokes, int& totalPasses)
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
            // Strokes are planned before any motions are emitted. Keep the
            // envelope seen by this insert BEFORE removing its own material.
            const double incoming = stock.startingDiameter(front, rear, coordinate, AxialStock::Bounds::IncludeWalls);
            strokes.push_back({coordinate, front, rear, incoming});
            // The flat reaches the bottom. The two rounded corners leave at
            // most one nose radius above it. Round the bound outwards.
            const double r = std::ceil(tool.noseRadius * 1000 - 1.e-8) / 1000;
            stock.remove(front, rear, roundTo(coordinate + 2 * r));
            const double flatBegin = roundTo(front + r), flatEnd = roundTo(rear - r);
            if (flatBegin < flatEnd)
                stock.remove(flatBegin, flatEnd, coordinate);
        }
    }
}

void parkOutside(NativePlanBuilder& b, double safeZ, double clearOut)
{
    // A roughing stroke may have returned to the front at its local diameter.
    // Restore the full parking radius there, before a tool change or program end.
    if (b.currentPosition() && b.currentPosition()->second == safeZ && b.currentPosition()->first != clearOut)
        b.move(MotionMode::Rapid, clearOut, safeZ, &b.plan.transitions.back());
}

void selectProfileTool(NativePlanBuilder& b, std::string& active, const ProfilePlanTool& tool, double safeZ, double clearOut)
{
    if (active == tool.id)
        return;
    if (!active.empty())
    {
        parkOutside(b, safeZ, clearOut);
        b.add(NcInstructionKind::FeedPerMinute);
        b.add(NcInstructionKind::CoolantOff);
        b.add(NcInstructionKind::Stop);
    }
    b.selectTool(tool.number, tool.corrector);
    b.add(NcInstructionKind::GeometryOffset);
    b.add(NcInstructionKind::ApproachFront, safeZ);
    b.add(NcInstructionKind::CoolantOn);
    b.move(MotionMode::Rapid, clearOut, safeZ, nullptr);
    active = tool.id;
}

void drillFromFront(NativePlanBuilder& b, std::string& active, const ProfilePlanModel& pr,
                           const ProfileSetup& c, double safeZ, double rpmMax)
{
    const auto& tool = *pr.tool(pr.drilling.tool);
    PlannedTransition t;
    t.id = b.nextId();
    t.surface = t.kind = "drill";
    t.title = pr.label(t.surface) + " Ø" + localized(c.boreEntryDiameter);
    t.tool = "T" + std::to_string(tool.number);
    t.toolName = tool.name;
    t.corrector = tool.corrector;
    t.diameter = t.referenceDiameter = c.boreEntryDiameter;
    t.depth = t.diameter / 2;
    t.feed = pr.drilling.feed;
    t.rpm = pr.drilling.asCut().spindleRpm(t.referenceDiameter, rpmMax);
    t.zEnd = -c.drillDepth;
    t.passes.push_back(t.diameter);
    t.strokes.push_back({t.zEnd});
    selectProfileTool(b, active, tool, safeZ, c.clearOut);
    b.add(NcInstructionKind::Comment, 0, "TR " + t.id + " DRILL - Z AT TIP");
    b.add(NcInstructionKind::Speed, t.rpm);
    b.add(NcInstructionKind::FeedPerRevolution);
    b.move(MotionMode::Rapid, 0., safeZ, &t);
    b.move(MotionMode::Linear, 0., t.zEnd, &t);
    b.move(MotionMode::Rapid, 0., safeZ, &t);
    b.move(MotionMode::Rapid, c.clearOut, safeZ, &t);
    b.appendTransition(std::move(t));
}

void retractFromChamfer(NativePlanBuilder& b, PlannedTransition& t, double diameter, double safeZ)
{
    // Toward the faced end the OD gets smaller and the bore opens up.
    b.move(MotionMode::Linear, diameter, 0., &t);
    b.move(MotionMode::Rapid, diameter, safeZ, &t);
}

// Work in outward radius q: on an OD q = X/2, in a bore q = -X/2.
// A virtual sharp tip is offset from the nose centre by (-R, -R) in (q, Z).
// Intersect its compensated cone with the faced plane and the cut cylinder.
bool cutEndChamfer(NativePlanBuilder& b, std::string& active, int& totalPasses, const ProfilePlanModel& pr,
                             const AxialLand& land, const AxialStock& stock, const ProfilePlanInput& input, const ProfileSetup& c,
                             bool finishing)
{
    const bool flipped = b.plan.nc.setup.flipped;
    const auto& chamfer = flipped ? land.backChamfer : land.frontChamfer;
    if (!chamfer.present())
        return false;
    const auto cut = std::find_if(pr.cuts.cbegin(), pr.cuts.cend(), [&](const auto& item) { return item.surface == land.id; });
    if (cut == pr.cuts.cend() || !pr.tool(cut->toolFor(finishing)))
        throw std::domain_error(pr.label(land.id) + ": для обработки фаски нужен назначенный инструмент.");
    const auto& tool = *pr.tool(cut->toolFor(finishing));
    const std::string side = (flipped != pr.geometry.firstEndLeft) ? "левый торец" : "правый торец";
    const std::string title = tool.internal ? "Фаска отверстия" : "Наружная фаска";
    const auto fail = [&](const std::string& text) { throw std::domain_error(title + " — " + side + ". " + text); };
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
        fail("Вершине резца нужен ход " + localized(roundTo(depth)) + " мм от торца, до следующей кромки " +
             localized(roundTo(cylinderDepth)) + " мм.");
    const double jawGap = -b.plan.nc.setup.jawsFrontZ - depth;
    if (jawGap < 2. - 1.e-8)
        fail("До кулачков при выходе с фаски остаётся " + localized(roundTo(jawGap)) + " мм, требуется не менее 2 мм.");
    if (tool.internal && depth > tool.reach + 1.e-8)
        fail("Глубина фаски с поправкой на вершину " + localized(roundTo(depth)) +
             " мм превышает рабочую глубину оправки " + localized(tool.reach) + " мм.");
    if (tool.grooveWidth > 0 || faceX < 0 || faceX > c.clearOut)
        fail("Назначенным резцом нельзя пройти профиль фаски с заданным радиусом вершины.");
    const double initial = stock.startingDiameter(0., depth, target);
    const double safeZ = roundTo(b.plan.nc.setup.stockFrontZ + input.clearanceZ);
    for (const auto& stage : profilePassStages(input, *cut, initial, faceX, false, false))
    {
        if (stage.finishing != finishing)
            continue;
        if (passCount(stage.start, stage.end, stage.depth, PassAxis::Diameter) + totalPasses > 400)
            throw std::length_error("Для выбранной глубины потребуется более 400 проходов.");
        PlannedTransition t;
        t.surface = land.id;
        t.endChamfer = true;
        t.finishing = stage.finishing;
        t.kind = tool.internal ? "inner" : "outer";
        t.id = b.nextId();
        t.title = title + " — " + (stage.finishing ? "чистовая" : "черновая") + ", " + side;
        t.tool = "T" + std::to_string(tool.number);
        t.corrector = tool.corrector;
        t.toolName = tool.name;
        t.startDiameter = stage.start;
        t.diameter = target;
        t.referenceDiameter = std::max(target, faceX);
        t.depth = stage.depth;
        t.feed = stage.finishing ? cut->finishFeed : cut->feed;
        t.rpm = cut->spindleRpm(t.referenceDiameter, input.rpmMax);
        t.passes = passes(stage.start, stage.end, stage.depth, PassAxis::Diameter);
        totalPasses += int(t.passes.size());
        selectProfileTool(b, active, tool, safeZ, c.clearOut);
        b.add(NcInstructionKind::Comment, 0, "TR " + t.id + (tool.internal ? " BORE CHAMFER" : " OD CHAMFER"));
        b.add(NcInstructionKind::Speed, t.rpm);
        b.add(NcInstructionKind::FeedPerRevolution);
        for (const double x : t.passes)
        {
            t.strokes.push_back(PlannedTransition::Stroke{x});
            // Parallel roughing cuts start in front of the faced blank. Clip each cut to the
            // remaining stock envelope, including when the cylinder is assigned to the other setup.
            const bool finalContour = x == faceX;
            const double advance = finalContour ? depth : std::min(depth, sign * (initial - x) * .5 * axial / radial);
            const double endX = finalContour ? target : roundTo(x + 2. * sign * advance * radial / axial);
            t.zEnd = -roundTo(advance);
            b.move(MotionMode::Rapid, x, safeZ, &t);
            b.move(MotionMode::Linear, x, 0., &t);
            b.move(MotionMode::Linear, endX, t.zEnd, &t);
            if (finishing && finalContour)
            {
                // Decide whether to retract only when the next real stroke is known.
                b.appendTransition(std::move(t));
                return true;
            }
            retractFromChamfer(b, t, endX, safeZ);
        }
        b.move(MotionMode::Rapid, c.clearOut, safeZ, &t);
        b.appendTransition(std::move(t));
    }
    return false;
}

} // namespace

std::array<NcSetup, 2> profileSetupFixtures(const ProfilePlanInput& input)
{
    const auto& c = input.stock;
    return {{
        {input.firstSetupId, false, input.frontFacingAllowance, c.jawsFrontZ,
         c.gripLength, input.stockDiameter, -c.stockLength},
        {input.secondSetupId, true, input.trimAllowance, roundTo(-c.targetLength + c.secondClampEnd),
         c.secondClampEnd - c.secondClampStart, c.softJawPocketDiameter, -c.targetLength},
    }};
}

std::vector<PlannedSetup> planProfile(const ProfilePlanInput& input)
{
    // The boundary has already validated the route and expanded/sorted split-bore cuts.
    const auto& pr = input.model;
    const auto& c = input.stock;
    const auto& split = input.split;
    AxialStock outsideStock(c.cutLength, input.stockDiameter, false);
    AxialStock boreStock(c.cutLength, input.stockBore, true);
    int totalPasses = 0;
    std::vector<PlannedSetup> plans;
    plans.reserve(2);
    auto fixtures = profileSetupFixtures(input);
    for (auto& fixture : fixtures)
    {
        const bool flipped = fixture.flipped;
        if (flipped)
        {
            outsideStock.flip(c.targetLength);
            boreStock.flip(c.targetLength);
        }
        const std::string_view setup = flipped ? "020" : "010";
        const auto allowance = fixture.stockFrontZ;
        const double safeZ = roundTo(allowance + input.clearanceZ);
        NativePlanBuilder b(std::move(fixture));
        b.plan.nc.profileSummary = "STEPPED PROFILE - L " + number(c.targetLength) + " MM - Z0 " +
                                   ((flipped != pr.geometry.firstEndLeft) ? "LEFT" : "RIGHT") + " DRAWING END D" +
                                   number((flipped ? pr.geometry.outer.back() : pr.geometry.outer.front()).diameter.nominal);
        if (!flipped && input.simulationBlank)
            b.plan.nc.blank = NcBlank{allowance, -c.stockLength, c.jawsFrontZ, input.stockDiameter, input.stockBore};
        b.prepare();
        std::string active;
        double frontStock = allowance;
        const auto liftOutside = [&](PlannedTransition& t, double diameter, double stop, bool cutFromFront)
        {
            // Separate from the cut on feed, including at the parting plane.
            const double radius = pr.tool(active)->noseRadius;
            const double lift = std::min({radius, input.clearanceX, input.clearanceZ});
            const double releaseX = roundTo(diameter + 2 * lift);
            double releaseZ = roundTo(stop + lift);
            b.move(MotionMode::Linear, releaseX, releaseZ, &t);
            // The nose leaves a rounded corner. Do not start a local rapid until
            // the entire return lies over the cylinder actually swept on this stroke.
            const double tangentZ = std::min(frontStock, roundTo(stop + std::ceil(radius * 1000 - 1.e-8) / 1000));
            if (cutFromFront && releaseZ < tangentZ)
            {
                releaseZ = tangentZ;
                b.move(MotionMode::Linear, releaseX, releaseZ, &t);
            }
            const double returnX = cutFromFront ? roundTo(diameter + 2 * input.clearanceX) : c.clearOut;
            if (returnX != releaseX)
                b.move(MotionMode::Rapid, returnX, releaseZ, &t);
            return returnX;
        };
        // Wait for the next actual stroke. A nominal neighbour may be empty, assigned
        // to the other setup, or require another tool. Never link across such a gap.
        bool onContour = false;
        const auto leaveContour = [&](PlannedTransition* next = nullptr, double start = 0., ProfileStroke stroke = {})
        {
            if (!onContour)
                return false;
            onContour = false;
            auto& prev = b.plan.transitions.back();
            const bool continues = next && prev.finishing && next->finishing && prev.kind == next->kind &&
                                   -stroke.last < prev.zEnd;
            if (prev.endChamfer)
            {
                if (continues && next->surface == prev.surface && stroke.first == 0. && stroke.coordinate == prev.diameter)
                {
                    next->zStart = prev.zEnd;
                    return true;
                }
                retractFromChamfer(b, prev, prev.diameter, safeZ);
                b.move(MotionMode::Rapid, c.clearOut, safeZ, &prev);
                return false;
            }
            const bool inside = prev.kind == "inner";
            if (continues && !next->splitBore && prev.zEnd == -start &&
                std::abs(next->zStart - prev.zEnd) <= pr.tool(active)->noseRadius + .0005 &&
                (inside ? prev.diameter > next->diameter : prev.diameter < next->diameter))
            {
                b.move(MotionMode::Linear, next->diameter, prev.zEnd, &prev);
                next->zStart = prev.zEnd;
                return true;
            }
            const auto* outgoing = pr.land(prev.surface);
            if (outgoing && outgoing->shoulderRadius > 0)
            {
                // A separate tool/setup must leave along the wall. Returning
                // to the small cylinder at this Z would cut through the fillet.
                const auto* neighbour = adjacentLand(pr.geometry.outer, prev.surface, flipped);
                if (!neighbour)
                    throw std::domain_error("Со стороны галтели нет смежной шейки.");
                const double rim = neighbour->diameter.aim();
                b.move(MotionMode::Linear, rim, prev.zEnd, &prev);
                liftOutside(prev, rim, prev.zEnd, false);
            }
            else if (inside)
            {
                b.move(MotionMode::Linear, c.clearIn, prev.zEnd, &prev);
                b.move(MotionMode::Rapid, c.clearIn, safeZ, &prev);
            }
            else
            {
                liftOutside(prev, prev.diameter, prev.zEnd, false);
                // Approach the separate facing stroke from outside the remaining stock.
                const double outer = outsideStock.startingDiameter(0., -prev.zEnd, prev.diameter);
                const double approach = roundTo(outer + 2 * input.clearanceX);
                b.move(MotionMode::Rapid, c.clearOut, safeZ, &prev);
                if (approach < c.clearOut)
                    b.move(MotionMode::Rapid, approach, safeZ, &prev);
                b.move(MotionMode::Rapid, approach, prev.zEnd, &prev);
                b.move(MotionMode::Linear, prev.diameter, prev.zEnd, &prev);
                liftOutside(prev, prev.diameter, prev.zEnd, false);
            }
            b.move(MotionMode::Rapid, c.clearOut, safeZ, &prev);
            return false;
        };
        for (const auto& task : setupTasks(pr, setup, !flipped && c.drillDepth > 0))
        {
            if (task.action == ProfileTask::Drill)
            {
                leaveContour();
                drillFromFront(b, active, pr, c, safeZ, input.rpmMax);
                const double fullDepth = pr.geometry.blind ? boreDepth(pr.geometry, true) : c.cutLength;
                boreStock.remove(0., fullDepth, c.boreEntryDiameter);
                ++totalPasses;
                continue;
            }
            if (task.action == ProfileTask::Chamfer)
            {
                leaveContour();
                const auto& chain = task.inside ? pr.geometry.inner : pr.geometry.outer;
                if (!chain.empty())
                    onContour = cutEndChamfer(b, active, totalPasses, pr, flipped ? chain.back() : chain.front(),
                                              task.inside ? boreStock : outsideStock, input, c, task.finishing);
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
            const auto joint = split.find(cut.surface);
            const bool partial = joint != split.cend();
            const auto* next = adjacentLand(inside ? pr.geometry.inner : pr.geometry.outer, cut.surface, flipped);
            const bool floor = inside && !next && pr.geometry.blind && !flipped;
            const bool shoulder = floor || (next && !partial && tool.grooveWidth == 0 &&
                (inside ? next->diameter.aim() < land->diameter.aim() : next->diameter.aim() > land->diameter.aim()));
            const double fillet = land ? land->shoulderRadius : 0.;
            if (fillet && (!shoulder || inside || (!boreArcGeometry(pr.geometry, true) && !filletedShaftMeridian(pr.geometry, true))))
                throw std::domain_error("Галтель можно точить со стороны малой шейки вала.");
            const bool recess = land && land->boreArc.present();
            const auto arc = recess ? boreArcGeometry(pr.geometry, true) : std::nullopt;
            if (recess && (!arc || !inside || !shoulder || partial || (flipped ? end != c.targetLength : begin != 0)))
                throw std::domain_error("Растачивайте внутреннюю дугу целиком со стороны широкого входа.");
            const double nearEdge = flipped ? roundTo(c.targetLength - end) : begin;
            const double farEdge = flipped ? roundTo(c.targetLength - begin) : end;
            const bool toParting = pr.continuesToPartingPlane(cut);
            // A longitudinal pass may traverse preceding lands, whose material envelope admits this diameter.
            double zEnd = -farEdge;
            if (partial)
                zEnd = -(flipped ? joint->second.backDepth : joint->second.frontDepth);
            else if (inside)
                zEnd = -pr.borePassEnd(cut.surface, flipped, tool.noseRadius, input.trimAllowance).depth;
            else if (toParting)
                zEnd = c.partingFrontZ;
            const bool groove = tool.grooveWidth > 0;
            const auto target = face ? 0. : land->diameter.aim();
            const auto initial = face ? allowance : stock.startingDiameter(groove ? begin : 0., groove ? end : -zEnd, target);
            const double crown = arc ? roundTo(2 * (arc->peak() - arc->entryR)) : 0.;
            for (const auto& stage : profilePassStages(input, cut, roundTo(initial - crown), target, face, shoulder))
            {
                if (task.finishing != stage.finishing)
                    continue;
                const auto from = stage.start, to = stage.end;
                PlannedTransition t;
                t.surface = cut.surface;
                t.sharedSurfaces = task.sharedSurfaces;
                t.finishing = stage.finishing;
                t.splitBore = partial;
                t.id = b.nextId();
                t.title = pr.label(cut.surface) +
                          (cut.finishPass ? (stage.finishing ? " — чистовая" : " — черновая") : " — точение");
                if (partial)
                    t.title += flipped ? ", со второго торца" : ", с первого торца";
                t.kind = face ? "face" : tool.grooveWidth > 0 ? "groove" : inside ? "inner" : "outer";
                t.tool = "T" + std::to_string(tool.number);
                t.toolName = tool.name;
                t.corrector = tool.corrector;
                t.diameter = face ? (flipped ? pr.geometry.outer.back() : pr.geometry.outer.front()).diameter.aim() : to;
                t.depth = stage.depth;
                t.feed = stage.finishing ? cut.finishFeed : cut.feed;
                t.referenceDiameter = face ? (stage.finishing ? outsideStock.startingDiameter(0., .001, t.diameter)
                                                               : input.stockDiameter)
                                           : roundTo(std::max(from, to) + crown);
                t.rpm = cut.spindleRpm(t.referenceDiameter, input.rpmMax);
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
                        if (next->length.aim() < runout || limit > -b.plan.nc.setup.jawsFrontZ - 2. + 1.e-8)
                            throw std::domain_error(pr.label(cut.surface) + ": для выхода вершины за кромку нужно " +
                                                    localized(runout) + " мм.");
                        t.zEnd = -limit;
                    }
                    else
                        t.zEnd = std::max(t.zEnd, -limit);
                }
                const bool finishShoulder = shoulder && !arc && (stage.finishing || !cut.finishPass);
                if (shoulder && !finishShoulder && !arc)
                {
                    t.zEnd = roundTo(zEnd + std::min({input.finishAllowance, cut.depth, (end - begin) / 2}));
                    t.axialAllowance = roundTo(t.zEnd - zEnd);
                }
                t.finishesShoulder = finishShoulder;
                std::optional<FilletPass> rounded;
                if (fillet)
                {
                    rounded = shoulderPass(target, zEnd, fillet, tool.noseRadius, to, t.zEnd);
                    t.title += ", галтель R" + localized(fillet);
                }
                else if (arc)
                {
                    t.title += ", внутренняя дуга R" + localized(arc->radius);
                    t.zEnd = -arc->end;
                }
                else if (finishShoulder)
                    t.title += floor ? ", с подрезкой дна" : ", с подрезкой уступа";
                if (groove)
                {
                    t.zStart = -begin;
                    t.zEnd = -end;
                }
                // Roughing can stop short of the shoulder. Use the stock within this stage's actual reach.
                const double stageStart = face ? from : groove ? initial : stock.startingDiameter(0, -t.zEnd, to);
                const double radialStart = (stage.finishing || arc) ? from : stageStart;
                t.startDiameter = face ? t.referenceDiameter : roundTo(radialStart + crown);
                const auto axis = face ? PassAxis::Z : PassAxis::Diameter;
                auto limit = [] { throw std::length_error("Для выбранной глубины потребуется более 400 проходов."); };
                if (passCount(radialStart, to, t.depth, axis) + totalPasses > 400)
                    limit();
                auto levels = passes(radialStart, to, t.depth, axis);
                if (levels.empty() && finishShoulder)
                    levels.push_back(to);
                std::vector<ProfileStroke> strokes;
                const double grooveTransferX = groove
                    ? roundTo(stock.startingDiameter(begin, end, to, AxialStock::Bounds::IncludeWalls) +
                              2 * input.clearanceX)
                    : 0.;
                const auto addStroke = [&](double coordinate, double first, double last)
                {
                    if (++totalPasses > 400)
                        limit();
                    strokes.push_back({coordinate, first, last});
                    // Layer depths use the widest diameter of a recess. The stroke
                    // label still identifies the actual X on the straight entry.
                    t.passes.push_back(roundTo(coordinate + crown));
                };
                for (double coordinate : levels)
                {
                    if (groove)
                    {
                        const auto before = strokes.size();
                        grooveStrokes(stock, tool, begin, end, coordinate, strokes, totalPasses);
                        if (strokes.size() != before)
                            t.passes.push_back(coordinate);
                        continue;
                    }
                    if (face)
                    {
                        addStroke(coordinate, begin, end);
                        continue;
                    }
                    if (arc)
                    {
                        addStroke(coordinate, 0., arc->end);
                        continue;
                    }
                    auto work = stock.remaining(-t.zEnd, coordinate);
                    if (finishShoulder && coordinate == levels.back() &&
                        (work.empty() || work.back().end < -t.zEnd))
                        work.push_back({-t.zEnd, -t.zEnd});
                    for (const auto& span : work)
                    {
                        if (finishLand && span.end <= nearEdge)
                            continue;
                        // The cylindrical tangency trails the tip by R. Carry it across the joint with a
                        // previously cut cylinder, within the validated limits of this transition.
                        double stop = std::min(-t.zEnd, roundTo(span.end + tool.noseRadius));
                        if (partial && flipped && to == target && coordinate == target &&
                            stop >= roundTo(-t.zEnd - joint->second.overlap))
                            stop = -t.zEnd;
                        addStroke(coordinate, finishLand ? std::max(span.begin, nearEdge) : span.begin, stop);
                    }
                }
                if (strokes.empty())
                    continue;
                if (!face && !groove)
                {
                    if (to == target)
                        checkFinishingRoute(pr, cutIndex, flipped, c.targetLength, t, strokes);
                    const auto nearest = std::min_element(strokes.cbegin(), strokes.cend(), [](const auto& a, const auto& b)
                                                         { return a.first < b.first; });
                    t.zStart = -nearest->first;
                }
                const bool adjacent = !face && !groove && active == tool.id && strokes.size() == 1;
                const bool linked = leaveContour(adjacent ? &t : nullptr, nearEdge, strokes.front());
                selectProfileTool(b, active, tool, safeZ, c.clearOut);
                b.add(NcInstructionKind::Comment, 0,
                       "TR " + t.id + " " +
                           (face                   ? "FACE"
                            : tool.grooveWidth > 0 ? "GROOVE"
                            : inside               ? "BORE"
                                                   : "OD"));
                b.add(NcInstructionKind::Speed, t.rpm);
                b.add(NcInstructionKind::FeedPerRevolution);
                std::optional<BoreArcPath> crownPath, fullPath;
                for (std::size_t i = 0; i < strokes.size(); ++i)
                {
                    const auto& stroke = strokes[i];
                    const double coordinate = stroke.coordinate;
                    t.strokes.push_back(PlannedTransition::Stroke{coordinate});
                    if (face)
                    {
                        const auto insideX = (flipped && pr.geometry.blind) || (!flipped && c.drillDepth > 0) ? 0. : std::max(0., c.clearIn);
                        const double approach = roundTo(t.startDiameter + 2 * input.clearanceX);
                        if (b.currentPosition()->first != approach)
                            b.move(MotionMode::Rapid, approach, safeZ, &t);
                        b.move(MotionMode::Rapid, approach, coordinate, &t);
                        b.move(MotionMode::Linear, insideX, coordinate, &t);
                        frontStock = coordinate;
                        b.move(MotionMode::Rapid, insideX, safeZ, &t);
                    }
                    else if (groove)
                    {
                        // Travel along Z above both lips. Only approach a lower
                        // local layer radially, with the entire insert in place.
                        if (b.currentPosition()->second != -stroke.first)
                            b.move(MotionMode::Rapid, b.currentPosition()->first, -stroke.first, &t);
                        const double approach = roundTo(stroke.plungeStock + 2 * input.clearanceX);
                        if (b.currentPosition()->first != approach)
                            b.move(MotionMode::Rapid, approach, -stroke.first, &t);
                        b.move(MotionMode::Linear, coordinate, -stroke.first, &t);
                        b.move(MotionMode::Rapid, i + 1 == strokes.size() ? c.clearOut : grooveTransferX, -stroke.first, &t);
                    }
                    else
                    {
                        double stop = -stroke.last;
                        const bool lastAtShoulder = rounded && stop == t.zEnd && i + 1 == strokes.size();
                        if (rounded)
                            stop = std::max(stop, lastAtShoulder ? rounded->tangentZ : rounded->stopAt(coordinate));
                        double clearX = inside ? c.clearIn : c.clearOut;
                        if (!linked)
                        {
                            const double entry = stroke.first == 0 ? roundTo(frontStock + input.clearanceZ) :
                                roundTo(-stroke.first + std::max(tool.noseRadius, input.clearanceZ));
                            const double entryX = arc ? std::max(coordinate, c.clearIn) : coordinate;
                            double approach = entry > 0 ? entryX : clearX;
                            if (entry <= 0 && t.finishing)
                            {
                                // Approach a separate land over the entire remaining prefix.
                                // Equal ODs across a groove still require radial clearance.
                                const double margin = 2 * input.clearanceX;
                                if (!inside)
                                    approach = std::max(coordinate, roundTo(stock.startingDiameter(
                                        0., -entry, 0., AxialStock::Bounds::IncludeWalls) + margin));
                                else
                                {
                                    const double gap = roundTo(coordinate + margin);
                                    if (stock.startingDiameter(0., -entry, gap) == gap)
                                        approach = coordinate;
                                }
                            }
                            if (b.currentPosition()->first != approach)
                                b.move(MotionMode::Rapid, approach, safeZ, &t);
                            if (entry < safeZ)
                                b.move(MotionMode::Rapid, approach, entry, &t);
                            if (approach != entryX)
                                b.move(MotionMode::Linear, entryX, entry, &t);
                        }
                        if (arc)
                        {
                            const bool crownOnly = coordinate <= initial;
                            auto& path = crownOnly ? crownPath : fullPath;
                            if (!path)
                                path = boreArcPath(*arc, tool.noseRadius, crownOnly ? arc->entryR : arc->exitR);
                            if (coordinate < c.clearIn || 2 * path->exit.r + coordinate - target < c.clearIn - 1.e-8)
                            {
                                // Do not chase an empty flank towards the axis and then
                                // feed back out to the return diameter. Cut up to the
                                // existing bore, retaining the whole flank in material.
                                const auto clipped = boreArcPath(*arc, tool.noseRadius, (initial + target - coordinate) / 2);
                                innerContour(b, t, clipped, coordinate, target, c.clearIn, tool);
                            }
                            else
                                innerContour(b, t, *path, coordinate, target, c.clearIn, tool);
                            b.move(MotionMode::Rapid, c.clearIn, safeZ, &t);
                            if (i + 1 == strokes.size())
                                b.move(MotionMode::Rapid, c.clearOut, safeZ, &t);
                            continue;
                        }
                        b.move(MotionMode::Linear, coordinate, stop, &t);
                        if (lastAtShoulder && rounded->radius > 0)
                        {
                            b.move(MotionMode::ShoulderFillet, rounded->shoulderX, t.zEnd, &t);
                            if (!finishShoulder)
                            {
                                const double rim = stock.startingDiameter(farEdge, farEdge + .001, next->diameter.aim());
                                b.move(MotionMode::Linear, rim, t.zEnd, &t);
                                const double out = liftOutside(t, rim, t.zEnd, false);
                                b.move(MotionMode::Rapid, out, safeZ, &t);
                                continue;
                            }
                        }
                        if (finishShoulder && (stop == t.zEnd || lastAtShoulder) && i + 1 == strokes.size())
                        {
                            onContour = true;
                            continue;
                        }
                        // A continuous OD cut from the faced end clears its own return
                        // corridor, regardless of pass number or the next land's length.
                        const bool cutFromFront = !inside && !t.finishing && !linked && stroke.first == 0;
                        if (cutFromFront || (shoulder && !inside && stop == t.zEnd))
                            clearX = liftOutside(t, coordinate, stop, cutFromFront);
                        else
                        {
                            // Back away along the cut before retracting radially beside a shoulder.
                            const double release = std::min(0., roundTo(stop + .2));
                            b.move(MotionMode::Linear, coordinate, release, &t);
                            b.move(MotionMode::Rapid, clearX, release, &t);
                        }
                        b.move(MotionMode::Rapid, clearX, safeZ, &t);
                        if (inside && i + 1 == strokes.size())
                            b.move(MotionMode::Rapid, c.clearOut, safeZ, &t);
                        continue;
                    }
                    // Return to the front only when the entire groove stage is done.
                    if (!groove || i + 1 == strokes.size())
                        b.move(MotionMode::Rapid, c.clearOut, safeZ, &t);
                }
                if (!face && !groove)
                {
                    // Across setups only the cylindrical portion swept by the rounded cutting edge
                    // is known to be clear. Leave the corner at the far end for a later approach.
                    const double clearedTo = arc ? arc->start : roundTo(-t.zEnd - tool.noseRadius - (rounded ? rounded->radius : 0.));
                    double clearedFrom = finishLand ? nearEdge : 0.;
                    if (finishLand && linked && !inside && nearEdge > 0)
                    {
                        // After facing the preceding shoulder the same nose starts
                        // its cylindrical sweep one radius before the tip on Z.
                        const double overlap = std::floor(tool.noseRadius * 1000 + 1.e-8) / 1000;
                        clearedFrom = std::max(0., roundTo(nearEdge - overlap));
                    }
                    if (clearedTo > clearedFrom)
                        stock.remove(clearedFrom, clearedTo, to);
                    const auto deepest = std::max_element(strokes.cbegin(), strokes.cend(), [](const auto& a, const auto& b)
                                                         { return a.last < b.last; });
                    if (!arc)
                        t.zEnd = -deepest->last;
                    if (toParting && t.zEnd == c.partingFrontZ)
                        t.title += ", до плоскости отрезки";
                }
                b.appendTransition(std::move(t));
            }
        }
        leaveContour();
        parkOutside(b, safeZ, c.clearOut);
        b.end();
        plans.push_back(std::move(b.plan));
    }
    return plans;
}
} // namespace pf::compute
