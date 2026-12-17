#include "qualified_arc_post.h"
#include "qualified_arc_identity.h"

#include <limits>
#include <stdexcept>
#include <string_view>

namespace pf::compute::qualified_job
{
namespace
{
constexpr auto tickLimit = ArcPhysicalCoordinateLimit;
constexpr auto ticksPerWord = ArcWireTicksPerMillimetre;
constexpr std::size_t movementLimit = 4096;

[[noreturn]] void reject(std::string_view setup, std::size_t move, std::string_view reason)
{
    std::string diagnostic = "qualified-arc-post";
    if (!setup.empty())
        diagnostic += " " + std::string(setup);
    if (move != 0)
        diagnostic += " move " + std::to_string(move);
    throw std::invalid_argument(diagnostic + ": " + std::string(reason));
}

bool bounded(std::int64_t ticks) noexcept
{
    return ticks >= -tickLimit && ticks <= tickLimit;
}

bool gridPoint(XzTickPoint p) noexcept
{
    return bounded(p.z) && p.z % 2 == 0 && p.r >= 0 && bounded(p.r);
}

bool includes(const Bounds& b, XzTickPoint p) noexcept
{
    return p.z >= b.minZ && p.z <= b.maxZ && p.r >= b.minR && p.r <= b.maxR;
}

bool validBounds(const Bounds& b) noexcept
{
    return bounded(b.minZ) && bounded(b.maxZ) && b.minZ <= b.maxZ &&
           b.minR >= 0 && b.minR <= b.maxR && bounded(b.maxR);
}

bool validTransition(std::string_view setup, std::string_view transition) noexcept
{
    const auto digit = [](char ch) { return ch >= '0' && ch <= '9'; };
    return transition.size() == setup.size() + 3 && transition.starts_with(setup) &&
           transition[setup.size()] == '.' && digit(transition[setup.size() + 1]) &&
           digit(transition[setup.size() + 2]) && transition.substr(setup.size() + 1) != "00";
}

// Every caller has checked the bounded decimal integer values.
std::string word(std::int64_t ticks)
{
    const auto magnitude = ticks < 0 ? -ticks : ticks;
    std::string text = std::to_string(magnitude / ticksPerWord);
    if (ticks < 0)
        text.insert(0, 1, '-');
    const auto remainder = magnitude % ticksPerWord;
    if (remainder != 0)
    {
        auto fraction = std::to_string(ticksPerWord + remainder).substr(1);
        while (fraction.back() == '0')
            fraction.pop_back();
        text += '.';
        text += fraction;
    }
    return text;
}

std::string axes(XzTickPoint p)
{
    return " X" + word(p.r) + " Z" + word(p.z / 2);
}

bool circular(MotionKind kind) noexcept
{
    return kind == MotionKind::CircularCw || kind == MotionKind::CircularCcw;
}

void textLine(std::string& text, std::string_view line)
{
    text += line;
    text += "\r\n";
}

void comment(std::string& text, std::string_view value, bool axioma)
{
    text += axioma ? "(" : "; ";
    text += value;
    if (axioma)
        text += ')';
    text += "\r\n";
}

std::string programBody(const Setup& setup, std::size_t setupIndex, XzArcContract contract, bool project)
{
    const bool axioma = contract == XzArcContract::Axioma67014RelativeIK;
    const auto setupName = setupIndex == 0 ? "010" : "020";
    if (setup.id != setupName || !validTransition(setupName, setup.transition))
        reject(setupName, 0, "invalid-setup-or-transition");
    if (setup.tool <= 0 || setup.corrector <= 0 || setup.rpm <= 0 || setup.maxRpm < setup.rpm ||
        (project && (setup.tool > 99 || setup.corrector > (axioma ? 4 : 99))))
        reject(setupName, 0, "invalid-tool-or-spindle");
    if (!validBounds(setup.travel) || !gridPoint(setup.park) || !includes(setup.travel, setup.park))
        reject(setupName, 0, "invalid-park-or-envelope");
    if (setup.moves.size() < 3 || setup.moves.size() > movementLimit)
        reject(setupName, 0, "invalid-movement-count");
    const auto& anchor = setup.moves.front();
    const auto& terminal = setup.moves.back();
    if (anchor.kind != MotionKind::Rapid || anchor.passage != Passage::Park ||
        anchor.from != setup.park || anchor.to != setup.park ||
        terminal.kind != MotionKind::Rapid || terminal.passage != Passage::Park || terminal.to != setup.park)
        reject(setupName, 0, "missing-park-anchor-or-return");

    std::string body;
    comment(body, project ? "NOT VERIFIED ON A MACHINE" : "OFFLINE QUALIFICATION ONLY - NOT VERIFIED ON A MACHINE", axioma);
    comment(body, "TR " + setup.transition, axioma);
    int n = 0;
    const auto block = [&](std::string_view cmd)
    {
        n += 10; // Fixed prefix/suffix plus at most movementLimit blocks.
        textLine(body, "N" + std::to_string(n) + " " + std::string(cmd));
    };
    block(axioma ? "G21 G18 G90 G97 G40 G49 G80 G54" : "G710 G18 G90 G97 G40 G54");
    block(axioma ? "G10 X1" : "DIAMON");
    block("G94");
    block("M9");
    block("M5");
    block("T" + std::to_string(setup.tool) + " D" + std::to_string(setup.corrector) + (axioma ? " M66" : ""));
    if (axioma)
        block("G43");
    // After T/D, this first block knows Z only; the following typed full
    // anchor is the first position visible to the movement comparison.
    block("G0 Z" + word(setup.park.z / 2));

    const ArcPostEpoch epoch{setup.id, setupIndex + 1, setup.tool, setup.corrector, setup.rpm};
    auto previous = setup.park;
    std::size_t arcCount = 0, cutCount = 0;
    for (std::size_t index = 0; index < setup.moves.size(); ++index)
    {
        const auto& motion = setup.moves[index];
        const auto move = index + 1;
        const bool atPark = index == 0 || move == setup.moves.size();
        if (!gridPoint(motion.from) || !gridPoint(motion.to) ||
            !includes(setup.travel, motion.from) || !includes(setup.travel, motion.to))
            reject(setupName, move, "position-outside-grid-or-envelope");
        if (motion.from != previous || (index != 0 && motion.to == motion.from))
            reject(setupName, move, "discontinuous-or-zero-move");
        if (motion.passage != Passage::Park && motion.passage != Passage::Air && motion.passage != Passage::Cut)
            reject(setupName, move, "unknown-passage");
        if (atPark != (motion.passage == Passage::Park))
            reject(setupName, move, "misplaced-park");
        if (!circular(motion.kind) && motion.center != XzTickPoint{})
            reject(setupName, move, "unexpected-center");
        if (motion.kind == MotionKind::Rapid)
        {
            if (motion.passage == Passage::Cut || motion.feedQTicks != 0 ||
                (motion.from.z != motion.to.z && motion.from.r != motion.to.r))
                reject(setupName, move, "rapid-not-axis-separated-in-air");
            block("G0" + axes(motion.to));
        }
        else
        {
            if (motion.feedQTicks <= 0 || !bounded(motion.feedQTicks))
                reject(setupName, move, "invalid-feed");
            if (motion.passage == Passage::Cut)
                ++cutCount;
            if (motion.kind == MotionKind::Line)
                block("G1" + axes(motion.to) + " F" + word(motion.feedQTicks));
            else if (circular(motion.kind))
            {
                if (setupIndex != 0 || motion.passage != Passage::Cut || ++arcCount != 1)
                    reject(setupName, move, "unexpected-circular-cut");
                if (!bounded(motion.center.z) || !bounded(motion.center.r))
                    reject(setupName, move, "center-outside-grid");
                const auto uz = motion.from.z - motion.center.z;
                const auto ur = motion.from.r - motion.center.r;
                const auto vz = motion.to.z - motion.center.z;
                const auto vr = motion.to.r - motion.center.r;
                // With bounded physical coordinates the exact dot remains
                // within 8e18. This recipe admits a quarter only.
                static_assert(tickLimit <= (std::numeric_limits<std::int64_t>::max() / 8) / tickLimit);
                if (uz * vz + ur * vr != 0)
                    reject(setupName, move, "not-a-quarter-arc");
                const QualifiedArcPostState state{contract, epoch, ArcPostStart{previous, motion.from, epoch}};
                const NcCircularCut cut{motion.from, motion.to, motion.center,
                    motion.kind == MotionKind::CircularCw ? ArcSense::Cw : ArcSense::Ccw,
                    ArcExtent::Minor, setup.transition, static_cast<double>(motion.feedQTicks) / ticksPerWord, setup.rpm};
                const auto encoded = encodeCandidateCircularBlock(state, cut);
                if (const auto* failure = std::get_if<ArcWireFailure>(&encoded))
                    reject(setupName, move, arcWireErrorCode(failure->reason));
                block(std::get<ArcCandidateBlock>(encoded).words);
            }
            else
                reject(setupName, move, "unknown-motion");
        }
        previous = motion.to;
        if (index == 0)
        {
            block("S" + std::to_string(setup.rpm) + " M3");
            block("G95");
            block("M8");
        }
    }
    if (cutCount == 0 || (setupIndex == 0 && arcCount != 1))
        reject(setupName, 0, "missing-qualified-cut");
    block("G94");
    block("M9");
    block("M5");
    block("M30");
    return body;
}
Programs postPair(const Plan& plan, bool project)
{
    const bool axioma = plan.controller == XzArcContract::Axioma67014RelativeIK;
    if (!axioma && plan.controller != XzArcContract::Siemens840Dsl491RelativeIK)
        reject({}, 0, "unsupported-controller");
    if (project ? !hasProjectIdentity(plan) : !hasQualificationIdentity(plan))
        reject({}, 0, project ? "missing-project-identity" : "missing-qualification-identity");
    const auto first = programBody(plan.setups[0], 0, plan.controller, project);
    const auto second = programBody(plan.setups[1], 1, plan.controller, project);
    Programs result;
    result.revision = project ? projectRevisionFor(plan, {first, second}) : revisionFor(plan, {first, second});
    for (std::size_t index = 0; index < result.text.size(); ++index)
    {
        const auto setup = index == 0 ? "010" : "020";
        auto& text = result.text[index];
        if (axioma)
            textLine(text, (project ? "% PF_" : "% PF_QARC_") + result.revision + "_" + setup);
        comment(text, (project ? "PF ARC V1 - NC REV " : "PF QARC V1 - NC REV ") + result.revision + " - SETUP " + setup,
                axioma);
        text += index == 0 ? first : second;
    }
    return result;
}
} // namespace

Programs post(const Plan& plan)
{
    return postPair(plan, false);
}

Programs postProject(const Plan& plan)
{
    return postPair(plan, true);
}
} // namespace pf::compute::qualified_job
