#include "qualified_arc_verify.h"

#include "nc_circular_verification.h"
#include "qualified_arc_identity.h"

#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

namespace pf::compute::qualified_job
{
namespace
{
namespace aq = arc_verify;
using Tick = std::int64_t;
constexpr Tick gridLimit = 1'000'000'000;
constexpr double physicalPerMm = 20'000.;
constexpr double wirePerMm = 10'000.;
constexpr std::size_t maximumMoves = 4096;
constexpr std::size_t maximumBytes = 1'000'000;
constexpr std::size_t maximumLine = 512;
static_assert(8 * gridLimit * gridLimit < std::numeric_limits<Tick>::max());

struct Block
{
    std::string_view raw, command;
    std::size_t physical = 0;
    int logical = 0;
};
struct Split
{
    std::vector<std::string_view> lines;
    std::size_t badPhysical = 0;
};

bool digit(char c) { return c >= '0' && c <= '9'; }
bool fits(Tick v) { return -gridLimit <= v && v <= gridLimit; }
bool metricPoint(XzTickPoint p) { return fits(p.z) && p.z % 2 == 0 && p.r >= 0 && fits(p.r); }
bool boxValid(const Bounds& b)
{
    return fits(b.minZ) && fits(b.maxZ) && fits(b.maxR) && b.minR >= 0 &&
           b.minZ <= b.maxZ && b.minR <= b.maxR;
}
bool inside(const Bounds& b, XzTickPoint p)
{
    return b.minZ <= p.z && p.z <= b.maxZ && b.minR <= p.r && p.r <= b.maxR;
}
bool revisionSpelling(std::string_view revision)
{
    if (revision.size() != 16)
        return false;
    for (const char c : revision)
        if (!digit(c) && !(c >= 'A' && c <= 'F'))
            return false;
    return true;
}
bool transitionSpelling(std::string_view setup, std::string_view id)
{
    return id.size() == 6 && id.substr(0, 3) == setup && id[3] == '.' &&
           digit(id[4]) && digit(id[5]) && id.substr(4) != "00";
}
bool circular(MotionKind kind)
{
    return kind == MotionKind::CircularCw || kind == MotionKind::CircularCcw;
}

Split physicalLines(std::string_view bytes)
{
    Split out;
    if (bytes.empty() || bytes.size() > maximumBytes)
    {
        out.badPhysical = 1;
        return out;
    }
    while (!bytes.empty())
    {
        const auto sep = bytes.find("\r\n");
        if (sep == std::string_view::npos || sep == 0 || sep > maximumLine ||
            out.lines.size() >= maximumMoves + 24)
        {
            out.badPhysical = out.lines.size() + 1;
            return out;
        }
        const auto line = bytes.substr(0, sep);
        for (const unsigned char c : line)
        {
            if (c < 0x20 || c > 0x7e)
            {
                out.badPhysical = out.lines.size() + 1;
                return out;
            }
        }
        out.lines.push_back(line);
        bytes.remove_prefix(sep + 2);
    }
    return out;
}
std::optional<int> unsignedInt(std::string_view text)
{
    if (text.empty())
        return {};
    for (char c : text)
        if (!digit(c))
            return {};
    int v = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), v);
    return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size()
        ? std::optional<int>{v} : std::nullopt;
}

// Independent exact decimal-to-grid parser for the linear portion of the wire.
// The circular subset separately reads the raw ASCII again.
std::optional<Tick> wordQ(std::string_view word, char address)
{
    if (word.size() < 2 || word.front() != address)
        return {};
    word.remove_prefix(1);
    bool minus = false;
    if (word.front() == '+' || word.front() == '-')
    {
        minus = word.front() == '-';
        word.remove_prefix(1);
    }
    Tick value = 0;
    int decimals = 0;
    bool decimalPoint = false, consumedDigit = false;
    for (char c : word)
    {
        if (c == '.' && !decimalPoint)
        {
            decimalPoint = true;
            continue;
        }
        if (!digit(c) || (decimalPoint && ++decimals > 4))
            return {};
        const Tick add = c - '0';
        if (value > (gridLimit - add) / 10)
            return {};
        value = value * 10 + add;
        consumedDigit = true;
    }
    if (!consumedDigit)
        return {};
    for (; decimals < 4; ++decimals)
    {
        if (value > gridLimit / 10)
            return {};
        value *= 10;
    }
    return minus ? -value : value;
}

struct Words
{
    std::array<std::string_view, 8> list{};
    std::size_t count = 0;
};
std::optional<Words> splitWords(std::string_view command)
{
    Words w;
    while (!command.empty())
    {
        const auto space = command.find(' ');
        const auto word = command.substr(0, space);
        if (word.empty() || w.count == w.list.size())
            return {};
        w.list[w.count++] = word;
        if (space == std::string_view::npos)
            return w;
        command.remove_prefix(space + 1);
    }
    return {}; // Empty and trailing separators are not in the fixed grammar.
}

struct Reader
{
    std::string_view setup;
    const std::vector<std::string_view>& lines;
    std::size_t index = 0;
    int lastN = 0;
    std::string failure;

    void error(std::size_t physical, std::optional<int> n, std::string_view why)
    {
        if (!failure.empty())
            return;
        failure = "qualified-arc-verify setup " + std::string(setup) +
                  " line " + std::to_string(physical);
        if (n)
            failure += " N" + std::to_string(*n);
        failure += ": ";
        failure += why;
    }
    std::optional<std::string_view> next()
    {
        if (index >= lines.size())
        {
            error(index + 1, {}, "missing-physical-line");
            return {};
        }
        return lines[index++];
    }
    bool text(std::string_view expected, std::string_view mismatch)
    {
        const auto raw = next();
        if (!raw)
            return false;
        if (*raw != expected)
        {
            error(index, {}, mismatch);
            return false;
        }
        return true;
    }
    std::optional<Block> numbered()
    {
        const auto raw = next();
        if (!raw)
            return {};
        const auto separation = raw->find(' ');
        const auto mark = raw->substr(0, separation);
        const auto n = !mark.empty() && mark.front() == 'N'
            ? unsignedInt(mark.substr(1)) : std::nullopt;
        if (!n || *n != lastN + 10 || separation == std::string_view::npos || separation + 1 == raw->size())
        {
            error(index, n, "invalid-numbered-block");
            return {};
        }
        lastN = *n;
        return Block{*raw, raw->substr(separation + 1), index, *n};
    }
    bool command(std::string_view expected, std::string_view mismatch)
    {
        const auto b = numbered();
        if (!b)
            return false;
        if (b->command != expected)
        {
            error(b->physical, b->logical, mismatch);
            return false;
        }
        return true;
    }
};

std::string note(std::string_view word, bool axioma)
{
    return axioma ? "(" + std::string(word) + ")" : "; " + std::string(word);
}

bool readTool(Reader& reader, const Setup& setup, bool axioma, int& tool, int& corrector)
{
    const auto b = reader.numbered();
    if (!b)
        return false;
    const auto w = splitWords(b->command);
    if (w && w->count == (axioma ? 3u : 2u) && w->list[0].starts_with('T') &&
        w->list[1].starts_with('D') && (!axioma || w->list[2] == "M66"))
    {
        const auto t = unsignedInt(w->list[0].substr(1));
        const auto d = unsignedInt(w->list[1].substr(1));
        if (t && d && *t == setup.tool && *d == setup.corrector)
        {
            tool = *t;
            corrector = *d;
            return true;
        }
    }
    reader.error(b->physical, b->logical, "wrong-tool-corrector-or-toolchange");
    return false;
}

bool readSpindle(Reader& reader, const Setup& setup, int& rpm)
{
    const auto b = reader.numbered();
    if (!b)
        return false;
    const auto w = splitWords(b->command);
    if (w && w->count == 2 && w->list[0].starts_with('S') && w->list[1] == "M3")
    {
        const auto speed = unsignedInt(w->list[0].substr(1));
        if (speed && *speed > 0 && *speed <= setup.maxRpm && *speed == setup.rpm)
        {
            rpm = *speed;
            return true;
        }
    }
    reader.error(b->physical, b->logical, "wrong-fixed-spindle-start");
    return false;
}

struct Linear
{
    XzTickPoint point;
    Tick feedQ = 0;
};
std::optional<Linear> linear(const Block& b, MotionKind wanted)
{
    const auto w = splitWords(b.command);
    const bool feed = wanted == MotionKind::Line;
    if (!w || w->count != (feed ? 4u : 3u) || w->list[0] != (feed ? "G1" : "G0"))
        return {};
    const auto x = wordQ(w->list[1], 'X'), z = wordQ(w->list[2], 'Z');
    const auto f = feed ? wordQ(w->list[3], 'F') : std::optional<Tick>{0};
    if (!x || !z || !f || (feed && *f <= 0))
        return {};
    const Linear value{{2 * *z, *x}, *f};
    return metricPoint(value.point) ? std::optional<Linear>{value} : std::nullopt;
}

bool quarter(XzTickPoint from, XzTickPoint to, XzTickPoint center)
{
    if (!metricPoint(from) || !metricPoint(to) || !fits(center.z) || !fits(center.r))
        return false;
    const Tick uZ = from.z - center.z, uR = from.r - center.r;
    const Tick vZ = to.z - center.z, vR = to.r - center.r;
    return uZ * vZ + uR * vR == 0;
}

aq::Point arcPoint(XzTickPoint p) { return {p.z, p.r}; }
XzTickPoint jobPoint(aq::Point p) { return {p.z, p.r}; }
std::string_view arcFailure(aq::Error error)
{
    switch (error)
    {
    case aq::Error::InconsistentRadius: return "circular-radius-mismatch";
    case aq::Error::AxisCrossing: return "circular-axis-crossing";
    case aq::Error::EnvelopeExceeded: return "circular-sweep-outside-envelope";
    case aq::Error::DifferentToolPath: return "circular-toolpath-mismatch";
    case aq::Error::WrongControllerForm: return "wrong-circular-controller-form";
    default: return "invalid-circular-block";
    }
}

std::string checkSetup(std::size_t which, bool axioma, bool project, const Setup& setup, std::string_view revision,
                       std::string_view program, std::vector<Intent>& decoded, std::vector<VerifiedFrame>& frames, double& cutting,
                       std::string_view& rawBody)
{
    constexpr std::array ids{std::string_view{"010"}, std::string_view{"020"}};
    const auto id = ids[which];
    if (setup.id != id || !transitionSpelling(id, setup.transition) || !boxValid(setup.travel) ||
        !metricPoint(setup.park) || !inside(setup.travel, setup.park) || setup.tool <= 0 ||
        setup.corrector <= 0 || setup.rpm <= 0 || setup.rpm > setup.maxRpm ||
        (project && (setup.tool > 99 || setup.corrector > (axioma ? 4 : 99))) ||
        setup.moves.size() < 3 || setup.moves.size() > maximumMoves)
        return "qualified-arc-verify setup " + std::string(id) + ": invalid-independent-setup";

    const auto split = physicalLines(program);
    Reader r{id, split.lines, 0, 0, {}};
    if (split.badPhysical)
    {
        r.error(split.badPhysical, {}, "invalid-ASCII-or-CRLF");
        return r.failure;
    }
    if (axioma && !r.text((project ? "% PF_" : "% PF_QARC_") + std::string(revision) + "_" + std::string(id),
                         "wrong-program-name"))
        return r.failure;
    if (!r.text(note((project ? "PF ARC V1 - NC REV " : "PF QARC V1 - NC REV ") + std::string(revision) +
                     " - SETUP " + std::string(id), axioma),
                "wrong-setup-revision"))
        return r.failure;
    if (r.index >= split.lines.size())
    {
        r.error(r.index + 1, {}, "missing-body");
        return r.failure;
    }
    rawBody = program.substr(static_cast<std::size_t>(split.lines[r.index].data() - program.data()));
    if (!r.text(note(project ? "NOT VERIFIED ON A MACHINE" : "OFFLINE QUALIFICATION ONLY - NOT VERIFIED ON A MACHINE",
                     axioma), project ? "missing-project-status" : "missing-offline-label") ||
        !r.text(note("TR " + setup.transition, axioma), "wrong-transition") ||
        !r.command(axioma ? "G21 G18 G90 G97 G40 G49 G80 G54" : "G710 G18 G90 G97 G40 G54",
                   "wrong-preparation-unit-plane-datum") ||
        !r.command(axioma ? "G10 X1" : "DIAMON", "missing-diameter-mode") ||
        !r.command("G94", "missing-initial-feed-mode") ||
        !r.command("M9", "missing-initial-coolant-stop") ||
        !r.command("M5", "missing-initial-spindle-stop"))
        return r.failure;

    int tool = 0, corrector = 0, rpm = 0;
    if (!readTool(r, setup, axioma, tool, corrector) || (axioma && !r.command("G43", "missing-geometry-offset")))
        return r.failure;
    // The epoch is created from the inspected tool/coordinate activation here,
    // not inherited from the intended plan or supplied by the caller.
    const std::uint64_t coordinateEpoch = r.index;
    const auto retreat = r.numbered();
    if (!retreat)
        return r.failure;
    const auto approach = splitWords(retreat->command);
    const auto approachZ = approach && approach->count == 2 && approach->list[0] == "G0"
        ? wordQ(approach->list[1], 'Z') : std::nullopt;
    if (!approachZ || 2 * *approachZ != setup.park.z)
    {
        r.error(retreat->physical, retreat->logical, "missing-axial-park-approach");
        return r.failure;
    }
    const auto first = r.numbered();
    if (!first)
        return r.failure;
    const auto init = linear(*first, MotionKind::Rapid);
    const Intent anchor{MotionKind::Rapid, Passage::Park, setup.park, setup.park, {}, 0};
    // A full explicit park establishes known position. The preceding G0 Z is
    // validated as prescribed syntax, not as a swept move from an unknown home.
    if (!init || init->point != setup.park || setup.moves.front() != anchor)
    {
        r.error(first->physical, first->logical, "wrong-full-park-anchor");
        return r.failure;
    }
    if (!readSpindle(r, setup, rpm) || !r.command("G95", "missing-feed-per-turn") ||
        !r.command("M8", "missing-coolant-start"))
        return r.failure;

    // The preceding exact blocks established each of these modes. All later
    // blocks in the movement loop must be literal movements, not modal edits.
    const aq::Epoch e{id, coordinateEpoch, tool, corrector, rpm};
    const auto& b = setup.travel;
    const aq::Context arcContext{axioma ? aq::Dialect::Axioma67014RelativeIK : aq::Dialect::Siemens840Dsl491RelativeIK,
                                 e, {true,true,true,true,true,true,true,true,true},
                                 {b.minZ,b.maxZ,b.minR,b.maxR}, setup.maxRpm};
    decoded.reserve(setup.moves.size());
    frames.reserve(setup.moves.size());
    decoded.push_back(anchor);
    frames.push_back({static_cast<int>(first->physical), first->logical});
    auto previous = init->point;
    auto lastKnownLinear = *first;
    bool previousWasArc = false;
    std::size_t arcCount = 0, cuts = 0;
    for (std::size_t i = 1; i < setup.moves.size(); ++i)
    {
        const auto raw = r.numbered();
        if (!raw)
            return r.failure;
        const auto fail = [&](std::string_view why) { r.error(raw->physical, raw->logical, why); };
        const auto& wanted = setup.moves[i];
        const bool last = i + 1 == setup.moves.size();
        if (wanted.from != previous || wanted.to == previous || !metricPoint(wanted.to) ||
            !inside(setup.travel, wanted.to))
        {
            fail("independent-route-continuity-or-envelope");
            return r.failure;
        }
        if ((last && (wanted.kind != MotionKind::Rapid || wanted.passage != Passage::Park ||
                      wanted.to != setup.park)) ||
            (!last && wanted.passage != Passage::Air && wanted.passage != Passage::Cut))
        {
            fail("misplaced-or-wrong-terminal-park");
            return r.failure;
        }

        Intent actual{};
        double minutes = 0.;
        double signedSweep = 0.;
        if (circular(wanted.kind))
        {
            if (which != 0 || ++arcCount != 1 || previousWasArc || wanted.passage != Passage::Cut ||
                !quarter(wanted.from, wanted.to, wanted.center))
            {
                fail("only-one-qualified-quarter-in-010");
                return r.failure;
            }
            const auto sense = wanted.kind == MotionKind::CircularCw ? aq::Sense::Cw : aq::Sense::Ccw;
            // Local indices for the independent pair decoder. Original physical
            // and N diagnostics are mapped back through raw above. The only
            // nonmovement rows that can intervene are fixed S/G95/M8 directly
            // after the full park anchor. None changes position or epoch.
            const aq::WireLine prior{lastKnownLinear.raw,1,e};
            const std::array blocks{aq::WireLine{raw->raw,2,e}};
            const std::array refs{aq::Reference{arcPoint(wanted.from),arcPoint(wanted.to),arcPoint(wanted.center),
                                              sense,aq::Extent::Minor,wanted.feedQTicks,raw->logical,
                                              setup.transition,e}};
            const auto arc = aq::verifyCandidateArcs(arcContext, prior, blocks, refs);
            if (arc.failure || arc.arcs.size() != 1)
            {
                fail(arc.failure ? arcFailure(arc.failure->reason) : "invalid-circular-block");
                return r.failure;
            }
            const auto& a = arc.arcs.front();
            actual = {a.sense == aq::Sense::Cw ? MotionKind::CircularCw : MotionKind::CircularCcw,
                      Passage::Cut,jobPoint(a.from),jobPoint(a.to),jobPoint(a.center),a.feedQTicks};
            if (!quarter(actual.from, actual.to, actual.center))
            {
                fail("wire-is-not-an-exact-quarter");
                return r.failure;
            }
            minutes = a.cutMinutes;
            signedSweep = a.signedSweepRadians;
            previousWasArc = true;
        }
        else
        {
            if (wanted.kind != MotionKind::Rapid && wanted.kind != MotionKind::Line)
            {
                fail("unknown-independent-motion-kind");
                return r.failure;
            }
            const auto move = linear(*raw, wanted.kind);
            if (!move || !inside(setup.travel, move->point))
            {
                fail("invalid-linear-words-or-envelope");
                return r.failure;
            }
            actual = {wanted.kind, wanted.passage, previous, move->point, {}, move->feedQ};
            if (actual.kind == MotionKind::Rapid &&
                (actual.passage == Passage::Cut || (actual.from.z != actual.to.z && actual.from.r != actual.to.r)))
            {
                fail("rapid-is-not-axis-separated-in-air");
                return r.failure;
            }
            if (actual.kind == MotionKind::Line && actual.passage == Passage::Cut)
            {
                const double dz = static_cast<double>(actual.to.z - actual.from.z);
                const double dr = static_cast<double>(actual.to.r - actual.from.r);
                minutes = std::hypot(dz, dr) / physicalPerMm /
                          (static_cast<double>(actual.feedQTicks) / wirePerMm * rpm);
            }
            lastKnownLinear = *raw;
            previousWasArc = false;
        }
        if (actual != wanted)
        {
            fail("motion-does-not-match-independent-route");
            return r.failure;
        }
        if (actual.passage == Passage::Cut)
        {
            if (!(minutes > 0.) || !std::isfinite(cutting + minutes))
            {
                fail("invalid-cutting-time");
                return r.failure;
            }
            ++cuts;
            cutting += minutes;
        }
        previous = actual.to;
        decoded.push_back(actual);
        frames.push_back({static_cast<int>(raw->physical), raw->logical, signedSweep});
    }

    if (previous != setup.park || cuts == 0 || arcCount != (which == 0 ? 1u : 0u))
    {
        r.error(r.index, r.lastN, "incomplete-motion-coverage-or-park");
        return r.failure;
    }
    if (!r.command("G94", "missing-shutdown-feed-mode") || !r.command("M9", "missing-shutdown-coolant-stop") ||
        !r.command("M5", "missing-shutdown-spindle-stop") || !r.command("M30", "missing-program-end"))
        return r.failure;
    if (r.index != split.lines.size())
    {
        r.error(r.index + 1, {}, "trailing-content-after-M30");
        return r.failure;
    }
    return {};
}
Verification verifyPair(const Plan& plan, const Programs& programs, bool project)
{
    const bool axioma = plan.controller == XzArcContract::Axioma67014RelativeIK;
    if ((!axioma && plan.controller != XzArcContract::Siemens840Dsl491RelativeIK) ||
        (project ? !hasProjectIdentity(plan) : !hasQualificationIdentity(plan)) || !revisionSpelling(programs.revision))
        return {{}, {}, project ? "qualified-arc-verify: invalid-controller-or-project-identity" :
                                  "qualified-arc-verify: invalid-controller-or-qualification-identity", {}};

    Verification verified;
    std::array<std::string_view, 2> rawBodies;
    for (std::size_t i = 0; i < plan.setups.size(); ++i)
    {
        const auto error = checkSetup(i, axioma, project, plan.setups[i], programs.revision, programs.text[i],
                                      verified.moves[i], verified.frames[i], verified.cuttingMinutes[i], rawBodies[i]);
        if (!error.empty())
            return {{}, {}, error, {}};
    }
    const auto revision = project ? projectRevisionFor(plan, rawBodies) : revisionFor(plan, rawBodies);
    if (revision != programs.revision)
        return {{}, {}, "qualified-arc-verify: revision-does-not-bind-both-bodies-and-plan", {}};
    return verified;
}
} // namespace

Verification verify(const Plan& plan, const Programs& programs)
{
    return verifyPair(plan, programs, false);
}

Verification verifyProject(const Plan& plan, const Programs& programs)
{
    return verifyPair(plan, programs, true);
}
} // namespace pf::compute::qualified_job
