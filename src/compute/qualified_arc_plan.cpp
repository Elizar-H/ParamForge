#include "qualified_arc_plan.h"
#include "meridian_finish_trial.h"
#include "qualified_arc_identity.h"
#include <algorithm>
#include <numbers>
#include <utility>

namespace pf::compute::qualified_job
{
namespace
{
using Tick = std::int64_t;
using Error = ArcPlanningIssueCode;
constexpr Tick coordinateLimit = ArcPhysicalCoordinateLimit;
constexpr Tick perMm = ArcPhysicalTicksPerMillimetre;

ArcPlanningResult refused(Error issue, std::string setup = {}, std::string transition = {})
{
    return {std::nullopt, ArcPlanningIssue{issue, std::move(setup), std::move(transition)}};
}

bool bounded(Tick n) { return n >= -coordinateLimit && n <= coordinateLimit; }
bool positive(Tick n) { return n > 0 && bounded(n); }
bool coordinate(XzTickPoint p) { return bounded(p.z) && bounded(p.r); }
bool wirePoint(XzTickPoint p) { return coordinate(p) && p.z % 2 == 0 && p.r >= 0; }
bool valid(const Bounds& b)
{
    return bounded(b.minZ) && bounded(b.maxZ) && bounded(b.minR) && bounded(b.maxR) &&
           b.minZ < b.maxZ && b.minR < b.maxR;
}
bool within(const Bounds& b, XzTickPoint p)
{
    return p.z >= b.minZ && p.z <= b.maxZ && p.r >= b.minR && p.r <= b.maxR;
}
XzTickPoint add(XzTickPoint a, XzTickPoint b) { return {a.z + b.z, a.r + b.r}; }
XzTickPoint subtract(XzTickPoint a, XzTickPoint b) { return {a.z - b.z, a.r - b.r}; }
std::optional<XzTickPoint> ticks(Point p) { return exactXzTickPoint(p.z, p.r); }
double mm(Tick t) { return static_cast<double>(t) / perMm; }

std::optional<ArcAimGeometry> resolveGeometry(const MeridianProfile& profile)
{
    const auto outer = profile.outer();
    if (profile.capability() != MeridianProfileCapability::CertifiedMonotoneSection ||
        !profile.inner().empty() || !profile.axis() || !profile.frontFace() || !profile.backFace() || outer.size() != 4)
        return {};
    // This proof relies on exactly these four monotone boundaries. Nearby
    // cylinders, reverse shoulders, freeform and additional arcs are not admitted.
    const auto* small = std::get_if<MeridianLine>(&outer[0].curve);
    const auto* fillet = std::get_if<MeridianArc>(&outer[1].curve);
    const auto* shoulder = std::get_if<MeridianLine>(&outer[2].curve);
    const auto* large = std::get_if<MeridianLine>(&outer[3].curve);
    if (!small || !fillet || !shoulder || !large || fillet->signedSweepRadians != -std::numbers::pi / 2. ||
        small->from.z != 0. || small->to != fillet->from || shoulder->from != fillet->to ||
        shoulder->to != large->from || small->from.r != small->to.r || large->from.r != large->to.r ||
        shoulder->from.z != shoulder->to.z || large->to.z != -profile.length() ||
        small->from.r <= 0. || small->to.z >= 0. || shoulder->from.r >= shoulder->to.r || large->from.z <= large->to.z)
        return {};
    // The certified meridian already proved exact vertex closure of the
    // radial faces on these outer cylinders and the axis.
    const auto start = ticks(fillet->from), end = ticks(fillet->to), center = ticks(fillet->center),
               rear = ticks(large->to);
    if (!start || !end || !center || !rear)
        return {};
    const auto radius = center->r - start->r;
    if (start->z != center->z || end->r != center->r || center->z - end->z != radius ||
        radius <= 0 || radius > ArcMaximumQualifiedRadius)
        return {};
    return ArcAimGeometry{-rear->z, end->z, start->r, rear->r, radius, *start, *end, *center};
}

bool safeId(std::string_view text)
{
    return !text.empty() && text.size() <= 64 && std::ranges::all_of(text, [](unsigned char ch)
    {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
               ch == '.' || ch == '-' || ch == '_';
    });
}

std::optional<Error> checkSetup(const ArcSetupEvidence& setup, bool front, const ArcAimGeometry& shape)
{
    if (setup.datum != (front ? ArcSetupDatum::FrontAimAtZZero : ArcSetupDatum::ReflectedRearAimAtZZero))
        return Error::InvalidDatum;
    const auto& tool = setup.tool;
    if (!safeId(tool.installationId) || tool.station <= 0 || tool.corrector <= 0 || tool.rpm <= 0 || tool.rpm > tool.maxRpm ||
        !positive(tool.feedQTicks) || !positive(tool.maxFeedQTicks) || tool.feedQTicks > tool.maxFeedQTicks ||
        !positive(tool.maxFinishDepth) || tool.noseRadius <= 0 || tool.noseRadius > ArcMaximumQualifiedRadius ||
        !tool.centerToCommanded || !coordinate(*tool.centerToCommanded) || !tool.holderFromCenter ||
        !valid(*tool.holderFromCenter) || tool.holderFromCenter->minZ < 0 || tool.holderFromCenter->minR < 0 ||
        tool.cuttingSector != (front ? ArcNoseSector::OdSouthWest210Degrees : ArcNoseSector::FacingNegativeZHalf) ||
        (!front && tool.centerToCommanded->r != 0))
        return Error::UnsupportedTool;
    // Jaw slab includes the entire declared grip until its rear edge. The
    // rear setup is reflected around the original Aim length, not offset
    // by raw-tail thickness or assumed to inherit the front fixture.
    const Tick landFront = front ? shape.arcTo.z : -shape.length - shape.arcFrom.z;
    if (!positive(setup.gripLength) || !positive(setup.minimumGrip) || setup.gripLength < setup.minimumGrip ||
        !bounded(setup.jawFrontZ) || setup.jawFrontZ > landFront || setup.jawFrontZ - setup.gripLength < -shape.length ||
        setup.gripRadius != (front ? shape.largeRadius : shape.smallRadius))
        return Error::InsufficientGrip;
    if (!positive(setup.clearance) || !setup.park || !setup.knownStart || !wirePoint(*setup.park) ||
        *setup.park != *setup.knownStart || !valid(setup.travel) || setup.travel.minR < 0 ||
        !within(setup.travel, *setup.park) || !setup.clearEnvelope || !valid(*setup.clearEnvelope) ||
        (front && setup.clearEnvelope->minR < 0))
        return Error::InvalidStartOrTravel;
    return {};
}

bool toolWithinFixture(const ArcSetupEvidence& setup, XzTickPoint center)
{
    const auto nose = setup.tool.noseRadius;
    const auto body = *setup.tool.holderFromCenter;
    const auto box = *setup.clearEnvelope;
    // Circle, conservative rectangular holder, and jaw slab are all covered.
    // These are affine axis-extreme bounds; every admitted straight move or
    // monotone quarter stays between its endpoint extrema in both axes.
    const XzTickPoint low{center.z - nose, center.r - nose};
    const XzTickPoint high{center.z + std::max(nose, body.maxZ), center.r + std::max(nose, body.maxR)};
    return within(box, low) && within(box, high) && low.z >= setup.jawFrontZ + setup.clearance;
}

struct Builder
{
    Setup setup;
    const ArcSetupEvidence& evidence;
    XzTickPoint previous;

    Builder(bool front, const ArcSetupEvidence& e, XzTickPoint parkCenter)
        : setup{front ? "010" : "020", front ? "010.01" : "020.01", *e.park, e.travel,
                e.tool.station, e.tool.corrector, e.tool.rpm, e.tool.maxRpm, {}}, evidence(e), previous(parkCenter)
    {
        setup.moves.push_back({MotionKind::Rapid, Passage::Park, setup.park, setup.park, {}, 0});
    }

    bool move(MotionKind kind, Passage passage, XzTickPoint next, XzTickPoint center = {})
    {
        const auto shift = *evidence.tool.centerToCommanded;
        const auto from = add(previous, shift), to = add(next, shift);
        const bool arc = kind == MotionKind::CircularCw;
        const auto programmedCenter = arc ? add(center, shift) : XzTickPoint{};
        if (from == to || !wirePoint(from) || !wirePoint(to) || !within(setup.travel, from) || !within(setup.travel, to) ||
            (!arc && from.z != to.z && from.r != to.r))
            return false;
        if (arc && (!wirePoint(programmedCenter) || programmedCenter.z != from.z || programmedCenter.r != to.r ||
                    programmedCenter.r - from.r != programmedCenter.z - to.z || (programmedCenter.r - from.r) % 2 != 0 ||
                    to.z >= from.z || to.r <= from.r))
            return false;
        setup.moves.push_back({kind, passage, from, to, programmedCenter,
                               kind == MotionKind::Rapid ? 0 : evidence.tool.feedQTicks});
        previous = next;
        return true;
    }
};
} // namespace

std::optional<std::string_view> productionArcEdgeId(const MeridianProfile& profile)
{
    if ((profile.role() != MeridianProfileRole::Nominal && profile.role() != MeridianProfileRole::Aim) ||
        !resolveGeometry(profile))
        return {};
    return profile.outer()[1].id;
}

std::optional<ArcAimGeometry> resolveProductionArcAim(const MeridianProfile& aim, std::string_view edgeId)
{
    if (aim.role() != MeridianProfileRole::Aim || aim.outer().size() != 4 || aim.outer()[1].id != edgeId)
        return {};
    return resolveGeometry(aim);
}

namespace
{
// Keep the original park anchor, then traverse each physically checked segment
// backwards. Only the return is Park; neither lead becomes a rapid.
void reverseContour(Setup& setup)
{
    auto& moves = setup.moves;
    std::reverse(moves.begin() + 1, moves.end());
    for (std::size_t i = 1; i < moves.size(); ++i)
    {
        auto& move = moves[i];
        std::swap(move.from, move.to);
        if (move.kind == MotionKind::CircularCw)
            move.kind = MotionKind::CircularCcw;
        if (move.passage == Passage::Park)
            move.passage = Passage::Air;
        if (i + 1 == moves.size())
            move.passage = Passage::Park;
    }
}

ArcPlanningResult planArc(const MeridianProfile& aim, const ArcPlanningInput& input, bool project)
{
    Plan result{input.controller, input.sourceSha256, input.evidenceSha256, input.qualificationId, {}};
    if (input.controller != XzArcContract::Axioma67014RelativeIK && input.controller != XzArcContract::Siemens840Dsl491RelativeIK)
        return refused(Error::UnsupportedController);
    if (project ? !hasProjectIdentity(result) : !hasQualificationIdentity(result))
        return refused(Error::MissingQualificationIdentity);
    const bool reverse = input.traversal == ArcTraversal::ShoulderToCylinder;
    if (input.traversal != ArcTraversal::CylinderToShoulder && (!reverse || !project || !input.front.tool.bidirectionalFeed))
        return refused(Error::UnsupportedTraversal, "010", "010.01");
    const auto resolved = resolveProductionArcAim(aim, input.outerEdgeId);
    if (!resolved)
        return refused(Error::UnsupportedAim, "010", "010.01");
    const auto& shape = *resolved;
    const auto& stock = input.stock;
    if (stock.preparation != ArcStockPreparation::LocalizedNormalShellAndRearTail ||
        stock.handling != ArcHandling::ManualPartAndTurnOverWithRearTail || !positive(stock.normalAllowance) ||
        !positive(stock.coatedBefore) || !positive(stock.coatedAfter) || !positive(stock.rearTail) ||
        !bounded(shape.length + stock.rearTail))
        return refused(Error::MissingStockOrTransfer);
    if (const auto issue = checkSetup(input.front, true, shape))
        return refused(*issue, "010", "010.01");
    if (const auto issue = checkSetup(input.rear, false, shape))
        return refused(*issue, "020", "020.01");
    const auto& front = input.front;
    const auto& rear = input.rear;
    if (front.tool.installationId == rear.tool.installationId ||
        (front.tool.station == rear.tool.station && (project || front.tool.corrector == rear.tool.corrector)))
        return refused(Error::UnsupportedTool, "020", "020.01");
    const auto nose = front.tool.noseRadius, faceNose = rear.tool.noseRadius;
    const auto a = stock.normalAllowance, rawFillet = shape.filletRadius - a, offsetR = shape.filletRadius - nose;
    if (a > front.tool.maxFinishDepth || rawFillet <= 0)
        return refused(Error::UnsupportedStockAmount, "010", "010.01");
    if (stock.rearTail > rear.tool.maxFinishDepth)
        return refused(Error::UnsupportedStockAmount, "020", "020.01");
    // The inactive sector [330deg, 120deg] crosses +Z and +R. Each of its
    // vectors has components >= -nose/2, and its dot product with any unit
    // southwest quarter normal is <= nose/2. Apply this bound to BOTH
    // straight supports and the raw concentric fillet. At tangent joins,
    // crossing into the other interval only shortens the corresponding
    // component of the offset vector, so the same inequalities still hold.
    if (offsetR <= 0 || 2 * a >= nose || offsetR * offsetR + offsetR * nose + nose * nose >= rawFillet * rawFillet)
        return refused(Error::UnprovedNoseSector, "010", "010.01");
    // The rear face's entire inactive sector and +Z/+R holder lie behind
    // its center, beyond uncut tail. Only the nose can pass across R=0;
    // the commanded reference and face contact never use negative X.
    if (stock.rearTail + rear.clearance > faceNose)
        return refused(Error::UnprovedNoseSector, "020", "020.01");
    if (!positive(input.leadBefore) || !positive(input.leadAfter) ||
        input.leadBefore < stock.coatedBefore + nose || input.leadAfter < stock.coatedAfter + nose ||
        shape.arcFrom.z + input.leadBefore >= 0 || shape.arcTo.r + input.leadAfter >= shape.largeRadius)
        return refused(Error::InsufficientLeads, "010", "010.01");

    const auto offset = trialMeridianFinish(aim, {input.outerEdgeId, mm(nose), mm(input.leadBefore), mm(input.leadAfter),
                                                 MeridianFinishDatum::CadEndToolCenter});
    if (!offset.trace)
        return refused(Error::UnrepresentableGeometry, "010", "010.01");
    const auto approach = ticks(offset.trace->leadIn.from), start = ticks(offset.trace->fillet.from),
               end = ticks(offset.trace->fillet.to), leadEnd = ticks(offset.trace->leadOut.to),
               center = ticks(offset.trace->fillet.center);
    if (!approach || !start || !end || !leadEnd || !center || *center != shape.arcCenter ||
        *start != add(shape.arcFrom, {0, nose}) || *end != add(shape.arcTo, {nose, 0}) ||
        *approach != add(*start, {input.leadBefore, 0}) || *leadEnd != add(*end, {0, input.leadAfter}))
        return refused(Error::UnrepresentableGeometry, "010", "010.01");

    // Above-OD axial rapids, then a radial feed at the uncoated front ledge.
    // Depart along the shoulder's normal to the same axial air corridor;
    // here the whole nose is above the small OD before radial rapid.
    const auto park = subtract(*front.park, *front.tool.centerToCommanded);
    const XzTickPoint approachAtParkR{approach->z, park.r};
    const XzTickPoint withdrawn{approach->z, leadEnd->r};
    if (park.z - nose < front.clearance || park.r - nose < shape.largeRadius + a + front.clearance ||
        withdrawn.r - nose < shape.smallRadius + a + front.clearance ||
        withdrawn.z <= leadEnd->z || withdrawn.z - nose < shape.arcFrom.z + stock.coatedBefore ||
        leadEnd->r - nose < shape.arcTo.r + stock.coatedAfter ||
        !std::ranges::all_of(std::array{park, approachAtParkR, *approach, *start, *end, *leadEnd, withdrawn},
                            [&](auto p) { return toolWithinFixture(front, p); }))
        return refused(Error::UnprovedClearance, "010", "010.01");
    Builder first{true, front, park};
    if (!first.move(MotionKind::Rapid, Passage::Air, approachAtParkR) ||
        !first.move(MotionKind::Line, Passage::Air, *approach) || !first.move(MotionKind::Line, Passage::Cut, *start) ||
        !first.move(MotionKind::CircularCw, Passage::Cut, *end, *center) ||
        !first.move(MotionKind::Line, Passage::Cut, *leadEnd) || !first.move(MotionKind::Line, Passage::Air, withdrawn) ||
        !first.move(MotionKind::Rapid, Passage::Air, approachAtParkR) || !first.move(MotionKind::Rapid, Passage::Park, park))
        return refused(Error::OffGridOrOutOfTravel, "010", "010.01");

    // Opposite CAD datum and independent grip. This full radial feed at
    // calibrated Z=nose covers the entire exposed linear rear face to R=0.
    // Axial withdrawal occurs before the radial return; at park Z the
    // entire nose is beyond even the original uncut stock face.
    const auto rearPark = subtract(*rear.park, *rear.tool.centerToCommanded);
    const XzTickPoint faceAtParkR{faceNose, rearPark.r}, faceAtAxis{faceNose, 0}, faceWithdrawn{rearPark.z, 0};
    if (rearPark.z - faceNose < stock.rearTail + rear.clearance ||
        rearPark.r - faceNose < shape.largeRadius + rear.clearance ||
        !std::ranges::all_of(std::array{rearPark, faceAtParkR, faceAtAxis, faceWithdrawn},
                            [&](auto p) { return toolWithinFixture(rear, p); }))
        return refused(Error::UnprovedClearance, "020", "020.01");
    Builder second{false, rear, rearPark};
    if (!second.move(MotionKind::Rapid, Passage::Air, faceAtParkR) ||
        !second.move(MotionKind::Line, Passage::Cut, faceAtAxis) || !second.move(MotionKind::Line, Passage::Air, faceWithdrawn) ||
        !second.move(MotionKind::Rapid, Passage::Park, rearPark))
        return refused(Error::OffGridOrOutOfTravel, "020", "020.01");

    if (reverse)
        reverseContour(first.setup);
    result.setups = {std::move(first.setup), std::move(second.setup)};
    return {std::move(result), std::nullopt};
}
} // namespace

ArcPlanningResult planProductionArc(const MeridianProfile& aim, const ArcPlanningInput& input)
{
    return planArc(aim, input, true);
}

ArcPlanningResult planOfflineQualifiedArc(const MeridianProfile& aim, const ArcPlanningInput& input)
{
    return planArc(aim, input, false);
}
} // namespace pf::compute::qualified_job
