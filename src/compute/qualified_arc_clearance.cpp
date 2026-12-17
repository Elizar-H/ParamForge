#include "qualified_arc_clearance.h"
#include <algorithm>
#include <limits>
#include <span>

namespace pf::compute::qualified_job
{
namespace
{
using Tick = std::int64_t;
using Error = ArcClearanceError;
using M = MotionKind;
using P = Passage;
constexpr Tick mm = ArcPhysicalTicksPerMillimetre;
constexpr Tick tenth = mm / 10;
constexpr Tick half = mm / 2;
constexpr Tick arithmeticLimit = ArcPhysicalCoordinateLimit;
static_assert(mm == 20000);
static_assert(arithmeticLimit <= (std::numeric_limits<Tick>::max() / 8) / arithmeticLimit);

Tick square(Tick value) { return value * value; }
bool coordinate(Tick value) { return -arithmeticLimit <= value && value <= arithmeticLimit; }
bool positive(Tick value) { return value > 0 && coordinate(value); }
bool coordinates(XzTickPoint p) { return coordinate(p.z) && coordinate(p.r); }
bool wirePoint(XzTickPoint p) { return coordinates(p) && p.z % 2 == 0 && p.r >= 0; }
bool valid(const Bounds& b)
{
    return coordinate(b.minZ) && coordinate(b.maxZ) && coordinate(b.minR) && coordinate(b.maxR) &&
           b.minZ <= b.maxZ && b.minR <= b.maxR;
}
bool contains(const Bounds& b, XzTickPoint p)
{
    return b.minZ <= p.z && p.z <= b.maxZ && b.minR <= p.r && p.r <= b.maxR;
}
bool containsBox(const Bounds& a, const Bounds& b)
{
    return contains(a, {b.minZ, b.minR}) && contains(a, {b.maxZ, b.maxR});
}
XzTickPoint translate(XzTickPoint point, XzTickPoint offset)
{
    return {point.z + offset.z, point.r + offset.r};
}
Bounds boundingBox(XzTickPoint a, XzTickPoint b)
{
    return {std::min(a.z, b.z), std::max(a.z, b.z), std::min(a.r, b.r), std::max(a.r, b.r)};
}
Bounds minkowskiBox(const Bounds& trace, const Bounds& solid)
{
    return {trace.minZ + solid.minZ, trace.maxZ + solid.maxZ,
            trace.minR + solid.minR, trace.maxR + solid.maxR};
}
Bounds unite(const Bounds& a, const Bounds& b)
{
    return {std::min(a.minZ, b.minZ), std::max(a.maxZ, b.maxZ),
            std::min(a.minR, b.minR), std::max(a.maxR, b.maxR)};
}
bool fixedShape(const ArcClearanceFixture& f)
{
    return f.length == 70 * mm && f.shoulderZ == -34 * mm && f.smallRadius == 18 * mm &&
           f.largeRadius == 27 * mm && f.filletRadius == 15 * tenth &&
           f.programmedLeadBefore == mm && f.programmedLeadAfter == 2 * mm &&
           f.stock.preparation == ArcStockPreparation::LocalizedNormalShellAndRearTail &&
           f.stock.handling == ArcHandling::ManualPartAndTurnOverWithRearTail &&
           f.stock.normalAllowance == tenth && f.stock.coatedBefore == half &&
           f.stock.coatedAfter == 15 * tenth && f.stock.rearTail == 2 * tenth;
}

bool stockDeclaration(const ArcClearanceFixture& f)
{
    const auto& stock = f.stock;
    return stock.preparation == ArcStockPreparation::LocalizedNormalShellAndRearTail &&
           stock.handling == ArcHandling::ManualPartAndTurnOverWithRearTail &&
           positive(stock.normalAllowance) && stock.normalAllowance < f.filletRadius &&
           positive(stock.coatedBefore) && positive(stock.coatedAfter) && positive(stock.rearTail) &&
           positive(f.programmedLeadBefore) && positive(f.programmedLeadAfter) &&
           coordinate(f.length + stock.rearTail) &&
           f.shoulderZ + f.filletRadius + f.programmedLeadBefore < 0 &&
           f.smallRadius + f.filletRadius + f.programmedLeadAfter < f.largeRadius;
}

std::optional<Error> checkCalibration(const ArcClearanceFixture& f, const Setup& setup, std::size_t index)
{
    const bool front = index == 0;
    const auto& evidence = f.evidence[index];
    const auto& tool = evidence.tool;
    const auto datum = front ? ArcSetupDatum::FrontAimAtZZero : ArcSetupDatum::ReflectedRearAimAtZZero;
    const auto sector = front ? ArcNoseSector::OdSouthWest210Degrees : ArcNoseSector::FacingNegativeZHalf;
    if (evidence.datum != datum || tool.cuttingSector != sector || !tool.centerToCommanded ||
        !coordinates(*tool.centerToCommanded) || (!front && tool.centerToCommanded->r != 0) ||
        tool.noseRadius <= 0 || tool.noseRadius > ArcMaximumQualifiedRadius ||
        tool.installationId.empty() || tool.station <= 0 || tool.corrector <= 0 ||
        tool.station != setup.tool || tool.corrector != setup.corrector ||
        tool.rpm <= 0 || tool.rpm > tool.maxRpm || tool.rpm != setup.rpm || tool.maxRpm != setup.maxRpm ||
        !positive(tool.feedQTicks) || !positive(tool.maxFeedQTicks) || tool.feedQTicks > tool.maxFeedQTicks ||
        !positive(tool.maxFinishDepth) || (front ? f.stock.normalAllowance : f.stock.rearTail) > tool.maxFinishDepth ||
        !tool.holderFromCenter || !valid(*tool.holderFromCenter) ||
        tool.holderFromCenter->minZ < 0 || tool.holderFromCenter->minR < 0 ||
        tool.holderFromCenter->minZ == tool.holderFromCenter->maxZ ||
        tool.holderFromCenter->minR == tool.holderFromCenter->maxR ||
        !evidence.clearEnvelope || !valid(*evidence.clearEnvelope) || (front && evidence.clearEnvelope->minR < 0) ||
        !evidence.park || !evidence.knownStart || *evidence.park != setup.park || *evidence.knownStart != setup.park ||
        !wirePoint(setup.park) || !positive(evidence.clearance))
        return Error::MissingCalibration;

    if (!valid(evidence.travel) || evidence.travel != setup.travel || evidence.travel.minR < 0 ||
        evidence.travel.minZ == evidence.travel.maxZ || evidence.travel.minR == evidence.travel.maxR ||
        !contains(setup.travel, setup.park))
        return Error::TravelExceeded;

    // In 010 the cylindrical grip is between the shoulder and the finished
    // rear end. In 020 it is the first small cylinder, reflected about the
    // Aim length. Never claim contact on the torus or on the sacrificial tail.
    const Tick landFront = front ? f.shoulderZ : -f.length - (f.shoulderZ + f.filletRadius);
    if (!coordinate(evidence.jawFrontZ) || !positive(evidence.gripLength) || !positive(evidence.minimumGrip) ||
        evidence.jawFrontZ > landFront || evidence.gripLength < evidence.minimumGrip ||
        evidence.jawFrontZ - evidence.gripLength < -f.length ||
        evidence.gripRadius != (front ? f.largeRadius : f.smallRadius))
        return Error::InvalidGrip;

    if (!front && f.stock.rearTail + evidence.clearance > tool.noseRadius)
        return Error::UnprovedCut;
    return std::nullopt;
}

struct FrontWitness
{
    XzTickPoint nominalCenter, arcFrom, arcTo, approach, runout;
};

FrontWitness frontWitness(const ArcClearanceFixture& f)
{
    const Tick nose = f.evidence[0].tool.noseRadius;
    const XzTickPoint center{f.shoulderZ + f.filletRadius, f.smallRadius + f.filletRadius};
    const XzTickPoint from{center.z, f.smallRadius + nose};
    const XzTickPoint to{f.shoulderZ + nose, center.r};
    return {center, from, to, translate(from, {f.programmedLeadBefore, 0}),
            translate(to, {0, f.programmedLeadAfter})};
}

// Expected virtual-tip geometry calculated from the nominated physical lands,
// nominal fillet, and calibrated insert. No calls to the planner.
// Feed is checked separately against the supplied installation evidence.
std::array<Intent, 9> frontPassages(const ArcClearanceFixture& f, ArcTraversal traversal)
{
    const auto& evidence = f.evidence[0];
    const auto shift = *evidence.tool.centerToCommanded;
    const auto physical = frontWitness(f);
    const auto park = *evidence.park;
    const auto firstCut = translate(physical.approach, shift);
    const auto from = translate(physical.arcFrom, shift);
    const auto to = translate(physical.arcTo, shift);
    const auto lastCut = translate(physical.runout, shift);
    const XzTickPoint upper{firstCut.z, park.r}, lift{firstCut.z, lastCut.r};
    // Reconstruct from the declared physical geometry, not by reversing
    // producer motions. On the way in to the shoulder the axial tangent
    // approach is still a feed; radial rapid stops out in the air corridor.
    if (traversal == ArcTraversal::ShoulderToCylinder)
        return {{
            {M::Rapid, P::Park, park, park, {}, 0},
            {M::Rapid, P::Air, park, upper, {}, 0},
            {M::Rapid, P::Air, upper, lift, {}, 0},
            {M::Line, P::Air, lift, lastCut, {}, 0},
            {M::Line, P::Cut, lastCut, to, {}, 0},
            {M::CircularCcw, P::Cut, to, from, translate(physical.nominalCenter, shift), 0},
            {M::Line, P::Cut, from, firstCut, {}, 0},
            {M::Line, P::Air, firstCut, upper, {}, 0},
            {M::Rapid, P::Park, upper, park, {}, 0},
        }};
    return {{
        {M::Rapid, P::Park, park, park, {}, 0},
        {M::Rapid, P::Air, park, upper, {}, 0},
        {M::Line, P::Air, upper, firstCut, {}, 0},
        {M::Line, P::Cut, firstCut, from, {}, 0},
        {M::CircularCw, P::Cut, from, to, translate(physical.nominalCenter, shift), 0},
        {M::Line, P::Cut, to, lastCut, {}, 0},
        {M::Line, P::Air, lastCut, lift, {}, 0},
        {M::Rapid, P::Air, lift, upper, {}, 0},
        {M::Rapid, P::Park, upper, park, {}, 0},
    }};
}
std::array<Intent, 5> rearPassages(const ArcClearanceFixture& f)
{
    const auto& evidence = f.evidence[1];
    const auto shift = *evidence.tool.centerToCommanded;
    const Tick faceZ = evidence.tool.noseRadius + shift.z;
    const auto park = *evidence.park;
    const XzTickPoint high{faceZ, park.r}, axis{faceZ, shift.r}, lift{park.z, shift.r};
    return {{
        {M::Rapid, P::Park, park, park, {}, 0},
        {M::Rapid, P::Air, park, high, {}, 0},
        {M::Line, P::Cut, high, axis, {}, 0},
        {M::Line, P::Air, axis, lift, {}, 0},
        {M::Rapid, P::Park, lift, park, {}, 0},
    }};
}

bool frontHolderClear(const ArcClearanceFixture& f, const FrontWitness& w, const Bounds& holder)
{
    if (holder.minZ > 0 || holder.minR > f.largeRadius)
        return true;
    const Tick capZ = f.shoulderZ + f.stock.normalAllowance;
    const Tick capR = w.nominalCenter.r + f.stock.coatedAfter;
    if (holder.minZ <= f.shoulderZ)
        return false; // full-height nominal body begins at the actual shoulder
    if (holder.minZ <= capZ)
        return holder.minR > capR; // only the explicitly bounded preturned cap
    if (holder.minZ < w.nominalCenter.z)
    {
        const Tick x = w.nominalCenter.z - holder.minZ;
        const Tick down = std::max<Tick>(0, w.nominalCenter.r - holder.minR);
        const Tick rawRadius = f.filletRadius - f.stock.normalAllowance;
        // R of the material increases monotonically towards the shoulder.
        // Compare the worst left/lower body corner to the lower circle branch.
        return square(x) + square(down) < square(rawRadius);
    }
    const Tick shellForwardEnd = w.nominalCenter.z + f.stock.coatedBefore;
    const Tick r = f.smallRadius + (holder.minZ <= shellForwardEnd ? f.stock.normalAllowance : 0);
    return holder.minR > r;
}

// For a holder/nose center in front of both caps, use circle-vs-nearest
// corner of a region {z <= zCap, r <= rCap}. Coordinates are integer ticks.
bool missesLowerLeftCap(XzTickPoint center, Tick nose, Tick zCap, Tick rCap)
{
    const Tick zGap = std::max<Tick>(0, center.z - zCap);
    const Tick rGap = std::max<Tick>(0, center.r - rCap);
    return square(zGap) + square(rGap) > square(nose);
}

bool frontAirClear(const ArcClearanceFixture& f, const FrontWitness& w, std::size_t index,
                   const Bounds& centers, const Bounds& noseBox)
{
    const Tick nose = f.evidence[0].tool.noseRadius;
    if (noseBox.minR > f.largeRadius || noseBox.minZ > 0)
        return true; // park and above-stock axial motion
    if (index == 2)
    {
        // The radial feed meets the exact uncoated cylinder tangency at one
        // endpoint only. Clearance from the original shell holds in either feed direction.
        return noseBox.minR == f.smallRadius && noseBox.minZ > w.nominalCenter.z &&
               missesLowerLeftCap({centers.minZ, centers.minR}, nose,
                                  w.nominalCenter.z + f.stock.coatedBefore,
                                  f.smallRadius + f.stock.normalAllowance);
    }
    if (index == 6)
    {
        // The axial feed meets shoulder tangency only at one endpoint;
        // the other points are strictly in front. The original truncated
        // cap is missed even when the approach has not cut anything yet.
        return noseBox.minZ == f.shoulderZ && noseBox.minR > w.nominalCenter.r &&
               missesLowerLeftCap({centers.minZ, centers.minR}, nose,
                                  f.shoulderZ + f.stock.normalAllowance,
                                  w.nominalCenter.r + f.stock.coatedAfter);
    }
    if (index == 7)
        return noseBox.minZ > w.nominalCenter.z && noseBox.minR > f.smallRadius + f.stock.normalAllowance;
    return false;
}

bool frontCutClear(const ArcClearanceFixture& f, const FrontWitness& w)
{
    const Tick nose = f.evidence[0].tool.noseRadius;
    const Tick stock = f.stock.normalAllowance;
    const Tick orbit = f.filletRadius - nose;
    const Tick raw = f.filletRadius - stock;
    // Contact vectors cover only the explicitly calibrated SW quarter.
    // For an inactive vector d in the complementary [330,120] sector,
    // min(dZ,dR) >= -nose/2 and dot(d,n) <= nose/2 for all SW unit normals.
    // Thus ||orbit*n + d||² is bounded continuously, not sampled.
    const Tick inactiveMaxSquared = square(orbit) + square(nose) + orbit * nose;
    if (!(0 < orbit && orbit + nose == f.filletRadius && 2 * stock < nose &&
          inactiveMaxSquared < square(raw)))
        return false;
    // At either tangent, carrying a nose point into the adjacent circle
    // interval shortens its corresponding axial/radial displacement.
    // Nose center + active radii [nose-stock,nose] covers the complete
    // raw shell; these leads likewise cover both bounded straight caps.
    return w.approach.z >= w.nominalCenter.z + f.stock.coatedBefore + nose &&
           w.runout.r >= w.nominalCenter.r + f.stock.coatedAfter + nose &&
           w.arcTo.z - nose == f.shoulderZ && w.arcFrom.r - nose == f.smallRadius;
}

std::optional<ArcClearanceFailure> checkSequence(const ArcClearanceFixture& f, const Setup& setup,
                                                 std::size_t j, std::span<const Intent> expected, ArcTraversal traversal,
                                                 ArcClearanceResult& result)
{
    const bool front = j == 0;
    const auto fail = [&](Error reason, std::size_t i = 0) -> std::optional<ArcClearanceFailure>
    {
        return ArcClearanceFailure{reason, j, i};
    };
    if (setup.id != (front ? "010" : "020") || setup.transition != (front ? "010.01" : "020.01") ||
        setup.moves.size() != expected.size())
        return fail(Error::InvalidMotion);

    const auto& evidence = f.evidence[j];
    const auto& tool = evidence.tool;
    const auto commandShift = *tool.centerToCommanded;
    const XzTickPoint backToCenter{-commandShift.z, -commandShift.r};
    const Tick nose = tool.noseRadius;
    const Bounds noseFromCenter{-nose, nose, -nose, nose};
    const auto witness = frontWitness(f);
    const bool frontCutProved = !front || frontCutClear(f, witness);
    bool rearFaceComplete = false;
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        const auto& m = setup.moves[i];
        const auto& wanted = expected[i];
        const auto feed = m.kind == M::Rapid ? Tick{0} : tool.feedQTicks;
        if (!wirePoint(m.from) || !wirePoint(m.to) ||
            !contains(setup.travel, m.from) || !contains(setup.travel, m.to) ||
            ((m.kind == M::CircularCw || m.kind == M::CircularCcw) &&
             (!wirePoint(m.center) || !contains(setup.travel, m.center))))
            return fail(Error::TravelExceeded, i);
        if ((i != 0 && m.from != setup.moves[i - 1].to) || m.feedQTicks != feed)
            return fail(Error::InvalidMotion, i);
        if (m.kind != wanted.kind || m.passage != wanted.passage || m.from != wanted.from ||
            m.to != wanted.to || m.center != wanted.center)
            return fail(Error::UnexpectedPassage, i);

        // For rapids cover the entire endpoint rectangle, avoiding any
        // interpolation/controller assumption. The only admitted circle is a
        // single SW quadrant of the *center* orbit, coordinate-monotone between
        // its exact cardinal ends, so this rectangle also contains that sweep.
        const auto centers = boundingBox(translate(m.from, backToCenter), translate(m.to, backToCenter));
        const auto noseBox = minkowskiBox(centers, noseFromCenter);
        const auto holderBox = minkowskiBox(centers, *tool.holderFromCenter);
        if (!containsBox(*evidence.clearEnvelope, noseBox) || !containsBox(*evidence.clearEnvelope, holderBox))
            return fail(Error::EnvelopeExceeded, i);
        const Tick jawGap = std::min(noseBox.minZ, holderBox.minZ) - evidence.jawFrontZ;
        if (jawGap < evidence.clearance)
            return fail(Error::JawOverlap, i);
        if (front)
        {
            if (!frontHolderClear(f, witness, holderBox))
                return fail(Error::HolderInterference, i);
            if (m.passage == P::Cut)
            {
                if (!frontCutProved)
                    return fail(Error::UnprovedCut, i);
            }
            else
            {
                // Both definitions use identical swept stock-clearance
                // corridors; only the endpoint at which a tangency occurs
                // changes. Index 0 is the unchanged park anchor.
                const auto corridor = i != 0 && traversal == ArcTraversal::ShoulderToCylinder ? expected.size() - i : i;
                if (!frontAirClear(f, witness, corridor, centers, noseBox))
                    return fail(Error::UnprovedAir, i);
            }
        }
        else
        {
            if (holderBox.minZ <= f.stock.rearTail && holderBox.minR <= f.largeRadius)
                return fail(Error::HolderInterference, i);
            if (m.passage == P::Cut)
            {
                // The separately calibrated face center goes to R=0. The
                // negative-Z half of the insert alone reaches the raw tail;
                // the inverse datum is Z'=-L-Z, not a shift by the rear tail.
                if (centers.minZ != nose || centers.maxZ != nose || centers.minR != 0 ||
                    centers.maxR < f.largeRadius || f.stock.rearTail >= nose || noseBox.minZ != 0)
                    return fail(Error::UnprovedCut, i);
                rearFaceComplete = true;
            }
            else if (!(noseBox.minR > f.largeRadius || noseBox.minZ > f.stock.rearTail ||
                       (i == 3 && rearFaceComplete && noseBox.minZ == 0 && centers.minR == 0 && centers.maxR == 0)))
                return fail(Error::UnprovedAir, i);
        }
        if (i == 0)
        {
            result.sweptNose[j] = noseBox;
            result.sweptHolder[j] = holderBox;
            result.minimumJawGap[j] = jawGap;
        }
        else
        {
            result.sweptNose[j] = unite(result.sweptNose[j], noseBox);
            result.sweptHolder[j] = unite(result.sweptHolder[j], holderBox);
            result.minimumJawGap[j] = std::min(result.minimumJawGap[j], jawGap);
        }
    }
    return std::nullopt;
}

ArcClearanceResult rejected(Error reason, std::size_t setup = 0)
{
    ArcClearanceResult result;
    result.failure = ArcClearanceFailure{reason, setup, 0};
    return result;
}

ArcClearanceResult verifyDeclared(const std::array<Setup, 2>& decoded, const ArcClearanceFixture& fixture,
                                  ArcTraversal traversal)
{
    if (!stockDeclaration(fixture))
        return rejected(Error::UnsupportedFixture);
    for (std::size_t i = 0; i < decoded.size(); ++i)
        if (const auto reason = checkCalibration(fixture, decoded[i], i))
            return rejected(*reason, i);

    const auto& frontTool = fixture.evidence[0].tool;
    const auto& rearTool = fixture.evidence[1].tool;
    if (frontTool.installationId == rearTool.installationId ||
        (frontTool.station == rearTool.station && frontTool.corrector == rearTool.corrector))
        return rejected(Error::MissingCalibration, 1);

    // From here the formulas use only bounded declared evidence, and compare
    // independently constructed continuous motion with the decoded pair.
    ArcClearanceResult result;
    const auto front = frontPassages(fixture, traversal);
    const auto rear = rearPassages(fixture);
    if (const auto failure = checkSequence(fixture, decoded[0], 0, front, traversal, result))
        return ArcClearanceResult{failure};
    // Only after the whole 010 contour has removed the shell may the piece
    // be manually separated/turned over and the finished small land gripped.
    if (const auto failure = checkSequence(fixture, decoded[1], 1, rear, ArcTraversal::CylinderToShoulder, result))
        return ArcClearanceResult{failure};

    // Check the separately requested stock corridors also at the approach
    // and parking anchors, after the complete jaw and material sweep checks.
    const auto& frontSetup = fixture.evidence[0];
    const auto& rearSetup = fixture.evidence[1];
    const auto frontShift = *frontTool.centerToCommanded, rearShift = *rearTool.centerToCommanded;
    const auto frontPark = translate(decoded[0].park, {-frontShift.z, -frontShift.r});
    const auto rearPark = translate(decoded[1].park, {-rearShift.z, -rearShift.r});
    const auto retainedNose = frontWitness(fixture).runout.r - frontTool.noseRadius;
    if (frontPark.z - frontTool.noseRadius < frontSetup.clearance ||
        frontPark.r - frontTool.noseRadius < fixture.largeRadius + fixture.stock.normalAllowance + frontSetup.clearance ||
        retainedNose < fixture.smallRadius + fixture.stock.normalAllowance + frontSetup.clearance)
        return rejected(Error::UnprovedAir, 0);
    if (rearPark.z - rearTool.noseRadius < fixture.stock.rearTail + rearSetup.clearance ||
        rearPark.r - rearTool.noseRadius < fixture.largeRadius + rearSetup.clearance)
        return rejected(Error::UnprovedAir, 1);
    return result;
}
} // namespace

ArcClearanceFixture fixedOfflineArcClearanceFixture()
{
    ArcClearanceFixture f;
    f.length = 70 * mm;
    f.shoulderZ = -34 * mm;
    f.smallRadius = 18 * mm;
    f.largeRadius = 27 * mm;
    f.filletRadius = 15 * tenth;
    f.programmedLeadBefore = mm;
    f.programmedLeadAfter = 2 * mm;
    f.stock = {ArcStockPreparation::LocalizedNormalShellAndRearTail, ArcHandling::ManualPartAndTurnOverWithRearTail,
               tenth, half, 15 * tenth, 2 * tenth};
    for (std::size_t i = 0; i < f.evidence.size(); ++i)
    {
        auto& e = f.evidence[i];
        const bool front = i == 0;
        e.datum = front ? ArcSetupDatum::FrontAimAtZZero : ArcSetupDatum::ReflectedRearAimAtZZero;
        e.park = e.knownStart = XzTickPoint{5 * mm, 40 * mm};
        e.travel = {-75 * mm, 10 * mm, 0, 45 * mm};
        e.clearEnvelope = Bounds{-75 * mm, 10 * mm, front ? 0 : -mm, 45 * mm};
        e.jawFrontZ = front ? -445 * tenth : -45 * mm;
        e.gripLength = e.minimumGrip = 25 * mm;
        e.gripRadius = front ? f.largeRadius : f.smallRadius;
        e.clearance = tenth;
        e.tool.installationId = front ? "offline-od-insert" : "offline-rear-facing-insert";
        e.tool.station = front ? 2 : 4;
        e.tool.corrector = 1;
        e.tool.rpm = front ? 1000 : 800;
        e.tool.maxRpm = 1200;
        e.tool.feedQTicks = front ? 2000 : 1500;
        e.tool.maxFeedQTicks = 3000;
        e.tool.maxFinishDepth = half;
        e.tool.noseRadius = half;
        e.tool.cuttingSector = front ? ArcNoseSector::OdSouthWest210Degrees : ArcNoseSector::FacingNegativeZHalf;
        e.tool.centerToCommanded = XzTickPoint{-half, front ? -half : 0};
        e.tool.holderFromCenter = Bounds{8 * tenth, 3 * mm, 7 * tenth, 3 * mm};
    }
    return f;
}

ArcClearanceFixture fixedOfflineArcClearanceFixture(const ArcPlanningInput& declared)
{
    auto f = fixedOfflineArcClearanceFixture();
    f.programmedLeadBefore = declared.leadBefore;
    f.programmedLeadAfter = declared.leadAfter;
    f.stock = declared.stock;
    f.evidence = {declared.front, declared.rear};
    return f;
}

ArcClearanceResult verifyOfflineArcClearance(const std::array<Setup, 2>& setups, const ArcClearanceFixture& fixture)
{
    if (!fixedShape(fixture))
        return rejected(Error::UnsupportedFixture);
    // Keep the historical offline receipt's even narrower declaration. This
    // fixed calibration is not part of the production admission rules.
    for (std::size_t i = 0; i < setups.size(); ++i)
    {
        const auto& e = fixture.evidence[i];
        const bool front = i == 0;
        if (e.tool.centerToCommanded != XzTickPoint{-half, front ? -half : 0} ||
            e.tool.noseRadius != half || setups[i].park != XzTickPoint{5 * mm, 40 * mm})
            return rejected(Error::MissingCalibration, i);
        const Tick latestJawFront = front ? -445 * tenth : -45 * mm;
        if (e.jawFrontZ > latestJawFront || e.minimumGrip < 25 * mm)
            return rejected(Error::InvalidGrip, i);
    }
    return verifyDeclared(setups, fixture, ArcTraversal::CylinderToShoulder);
}

ArcClearanceResult verifyProductionArcClearance(const MeridianProfile& aim, const ArcPlanningInput& input,
                                                const std::array<Setup, 2>& decoded)
{
    if (input.controller != XzArcContract::Axioma67014RelativeIK &&
        input.controller != XzArcContract::Siemens840Dsl491RelativeIK)
        return rejected(Error::UnsupportedController);
    if (input.traversal != ArcTraversal::CylinderToShoulder &&
        (input.traversal != ArcTraversal::ShoulderToCylinder || !input.front.tool.bidirectionalFeed))
        return rejected(Error::UnsupportedTraversal);
    const auto shape = resolveProductionArcAim(aim, input.outerEdgeId);
    if (!shape)
        return rejected(Error::UnsupportedAim);
    if (input.front.tool.station == input.rear.tool.station)
        return rejected(Error::MissingCalibration, 1);
    const ArcClearanceFixture fixture{shape->length, shape->shoulderZ, shape->smallRadius, shape->largeRadius,
        shape->filletRadius, input.leadBefore, input.leadAfter, input.stock, {input.front, input.rear}};
    return verifyDeclared(decoded, fixture, input.traversal);
}
} // namespace pf::compute::qualified_job
