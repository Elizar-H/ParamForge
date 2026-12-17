#include "nc_circular_verification.h"

#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace pf::compute::arc_verify
{
namespace
{
using Tick = std::int64_t;
constexpr Tick qPerMm = 10'000;
constexpr Tick toolTicksPerMm = 20'000;
constexpr Tick limit = 1'000'000'000;
constexpr std::size_t maxLineBytes = 256;
constexpr std::size_t maxBlockCount = 25'000;
static_assert(8 * limit * limit < std::numeric_limits<Tick>::max());

Result reject(Error reason, const WireLine& line, std::optional<int> logical = {})
{
    return {Failure{reason, line.physicalLine, logical}, {}, 0.};
}

bool digit(char c) { return c >= '0' && c <= '9'; }
bool horizontal(char c) { return c == ' ' || c == '\t'; }

std::optional<int> nLabel(std::string_view word)
{
    if (word.size() < 2 || word.front() != 'N')
        return {};
    int value = 0;
    for (char c : word.substr(1))
    {
        if (!digit(c) || value > (std::numeric_limits<int>::max() - (c - '0')) / 10)
            return {};
        value = value * 10 + (c - '0');
    }
    return value;
}

struct Words
{
    std::array<std::string_view, 9> text{};
    std::size_t count = 0;
    bool valid = true;
    std::optional<int> n;
};
Words split(std::string_view raw)
{
    Words out;
    if (raw.empty() || raw.size() > maxLineBytes)
    {
        out.valid = false;
        return out;
    }
    while (!raw.empty())
    {
        if (horizontal(raw.front()))
        {
            raw.remove_prefix(1);
            continue;
        }
        const auto firstSpace = raw.find_first_of(" \t");
        const auto word = raw.substr(0, firstSpace);
        if (out.count == 0)
            out.n = nLabel(word);
        if (out.count == out.text.size())
        {
            out.valid = false;
            return out;
        }
        for (const unsigned char c : word)
            if (c < 0x21 || c >= 0x7f)
                out.valid = false;
        out.text[out.count++] = word;
        raw.remove_prefix(word.size());
    }
    out.valid &= out.count != 0;
    return out;
}

struct Decimal
{
    Tick value = 0;
    std::optional<Error> error;
};
Decimal decimal(std::string_view value)
{
    bool negative = false;
    if (!value.empty() && (value.front() == '-' || value.front() == '+'))
    {
        negative = value.front() == '-';
        value.remove_prefix(1);
    }
    // Scan all bytes first. Unsupported spelling is never an alternate value.
    Tick integral = 0, fractional = 0;
    int places = 0;
    bool point = false, haveDigit = false, range = false;
    for (char c : value)
    {
        if (c == '.' && !point)
        {
            point = true;
            continue;
        }
        if (!digit(c))
            return {0, Error::InvalidDecimal};
        haveDigit = true;
        const Tick v = c - '0';
        if (point)
        {
            if (++places > 4)
                return {0, Error::InvalidDecimal};
            fractional = fractional * 10 + v;
        }
        else if (!range)
        {
            if (integral > (limit / qPerMm - v) / 10)
                range = true;
            else
                integral = integral * 10 + v;
        }
    }
    if (!haveDigit)
        return {0, Error::InvalidDecimal};
    if (range)
        return {0, Error::CoordinateOutOfRange};
    while (places++ < 4)
        fractional *= 10;
    const Tick expanded = integral * qPerMm + fractional;
    if (expanded > limit)
        return {0, Error::CoordinateOutOfRange};
    return {negative ? -expanded : expanded, {}};
}

constexpr std::size_t xIndex = 0, zIndex = 1, iIndex = 2, kIndex = 3, fIndex = 4;
constexpr std::string_view address = "XZIKF";
constexpr unsigned bit(std::size_t index) { return 1u << index; }

struct Values
{
    std::array<Tick, 5> word{};
    std::optional<Error> error;
};
Values scalars(const Words& words, std::size_t first, unsigned required)
{
    Values result;
    unsigned arrived = 0;
    for (auto index = first; index < words.count; ++index)
    {
        const auto token = words.text[index];
        const auto field = address.find(token.front());
        if (field == std::string_view::npos || !(required & bit(field)) || (arrived & bit(field)))
        {
            result.error = Error::InvalidBlock;
            return result;
        }
        const auto value = decimal(token.substr(1));
        if (value.error)
        {
            result.error = value.error;
            return result;
        }
        result.word[field] = value.value;
        arrived |= bit(field);
    }
    if (arrived != required)
        result.error = Error::InvalidBlock;
    return result;
}

bool bounded(Tick x) { return -limit <= x && x <= limit; }
bool bounded(Point p) { return bounded(p.z) && bounded(p.r); }
bool inEnvelope(const Envelope& b, Point p)
{
    return b.minZ <= p.z && p.z <= b.maxZ && b.minR <= p.r && p.r <= b.maxR;
}
bool envelopeValid(const Envelope& b)
{
    return bounded({b.minZ, b.minR}) && bounded({b.maxZ, b.maxR}) &&
           b.minZ <= b.maxZ && b.minR >= 0 && b.minR <= b.maxR;
}

bool setupValid(std::string_view id)
{
    return id.size() == 3 && id != "000" && digit(id[0]) && digit(id[1]) && digit(id[2]);
}
bool epochValid(const Epoch& e)
{
    return setupValid(e.setupId) && e.coordinateEpoch != 0 && e.tool > 0 && e.corrector > 0;
}
bool modesValid(const Modes& m)
{
    return m.metric && m.g18 && m.g90 && m.diameterX && m.g54 && m.g40 && m.g95 && m.m3 && m.m8;
}
bool referenceValid(const Reference& r, const Epoch& active)
{
    return r.epoch == active && r.logicalN >= 0 && !r.transition.empty() && r.transition.size() <= 64 &&
           bounded(r.from) && bounded(r.to) && bounded(r.center) && r.feedQTicks > 0 && r.feedQTicks <= limit &&
           (r.sense == Sense::Cw || r.sense == Sense::Ccw) &&
           (r.extent == Extent::Minor || r.extent == Extent::Semicircle || r.extent == Extent::Major);
}

Point endpoint(const Values& words)
{
    // At most |1e9| X and at most |1e9| Z parsed above, so doubling cannot overflow.
    return {2 * words.word[zIndex], words.word[xIndex]};
}
Point displacement(Point a, Point b) { return {a.z - b.z, a.r - b.r}; }
Tick squared(Tick a) { return a * a; }
Tick lengthSquared(Point a) { return squared(a.z) + squared(a.r); }
Tick dot(Point a, Point b) { return a.z * b.z + a.r * b.r; }
Tick determinant(Point a, Point b) { return a.z * b.r - a.r * b.z; }
Tick directed(Point a, Point b, Sense sense)
{
    const Tick v = determinant(a, b);
    return sense == Sense::Ccw ? v : -v;
}
int half(Point from, Point ray, Sense sense)
{
    const Tick side = directed(from, ray, sense);
    // Directed angles [0, pi) are early; [pi, 2pi) are late.
    return side > 0 || (side == 0 && dot(from, ray) > 0) ? 0 : 1;
}
bool activeCardinal(Point from, Point to, Point cardinal, Sense sense)
{
    const auto midHalf = half(from, cardinal, sense), endHalf = half(from, to, sense);
    if (midHalf != endHalf)
        return midHalf < endHalf;
    // In one half the cross-product order is unambiguous. End rays included.
    return directed(cardinal, to, sense) >= 0;
}
bool reachesWithin(Tick signedDistance, Tick radiusSquared)
{
    return signedDistance >= 0 && radiusSquared <= squared(signedDistance);
}
std::optional<Error> sweptError(Point from, Point to, Point center, Tick radiusSquared, Sense sense, const Envelope& b)
{
    if (from.r < 0 || to.r < 0)
        return Error::AxisCrossing;
    const auto u = displacement(from, center), v = displacement(to, center);
    const bool minR = activeCardinal(u, v, {0, -1}, sense);
    if (minR && !reachesWithin(center.r, radiusSquared))
        return Error::AxisCrossing;
    if (!inEnvelope(b, from) || !inEnvelope(b, to) ||
        (minR && !reachesWithin(center.r - b.minR, radiusSquared)) ||
        (activeCardinal(u, v, {0, 1}, sense) && !reachesWithin(b.maxR - center.r, radiusSquared)) ||
        (activeCardinal(u, v, {-1, 0}, sense) && !reachesWithin(center.z - b.minZ, radiusSquared)) ||
        (activeCardinal(u, v, {1, 0}, sense) && !reachesWithin(b.maxZ - center.z, radiusSquared)))
        return Error::EnvelopeExceeded;
    return {};
}
} // namespace

Result verifyCandidateArcs(const Context& context, const WireLine& prior,
                           std::span<const WireLine> blocks, std::span<const Reference> reference)
{
    const auto initial = split(prior.raw);
    const auto onPrior = [&](Error error) { return reject(error, prior, initial.n); };
    const auto dialect = context.dialect;
    if (dialect != Dialect::Axioma67014RelativeIK && dialect != Dialect::Siemens840Dsl491RelativeIK)
        return onPrior(Error::UnsupportedDialect);
    if (!modesValid(context.modes))
        return onPrior(Error::UnqualifiedModes);
    if (!epochValid(context.active))
        return onPrior(Error::InvalidEpoch);
    if (context.maxRpm <= 0 || context.active.rpm <= 0 || context.active.rpm > context.maxRpm)
        return onPrior(Error::InvalidSpindle);
    if (!envelopeValid(context.envelope))
        return onPrior(Error::InvalidEnvelope);
    if (blocks.empty() || blocks.size() != reference.size() || blocks.size() > maxBlockCount)
        return onPrior(Error::InvalidSequence);
    if (!prior.physicalLine)
        return onPrior(Error::InvalidPhysicalLine);
    if (prior.observed != context.active)
        return onPrior(Error::StaleEpoch);
    if (!initial.valid || initial.count < 2)
        return onPrior(Error::InvalidBlock);
    if (!initial.n)
        return onPrior(Error::InvalidLogicalNumber);
    if (initial.text[1] != "G0" && initial.text[1] != "G1")
        return onPrior(Error::WrongControllerForm);
    const bool feedPosition = initial.text[1] == "G1";
    const auto priorValues = scalars(initial, 2, bit(xIndex) | bit(zIndex) | (feedPosition ? bit(fIndex) : 0));
    if (priorValues.error)
        return onPrior(*priorValues.error);
    if (feedPosition && priorValues.word[fIndex] <= 0)
        return onPrior(Error::UnexpectedFeed);
    auto start = endpoint(priorValues);
    if (!bounded(start))
        return onPrior(Error::CoordinateOutOfRange);
    if (start.r < 0)
        return onPrior(Error::AxisCrossing);
    if (!inEnvelope(context.envelope, start))
        return onPrior(Error::EnvelopeExceeded);

    Result result;
    result.arcs.reserve(blocks.size());
    int lastN = *initial.n;
    std::size_t lastPhysical = prior.physicalLine;
    constexpr unsigned arcFields = bit(xIndex) | bit(zIndex) | bit(iIndex) | bit(kIndex) | bit(fIndex);

    for (std::size_t n = 0; n < blocks.size(); ++n)
    {
        const auto& line = blocks[n];
        const auto decoded = split(line.raw);
        const auto fail = [&](Error error) { return reject(error, line, decoded.n); };
        if (line.physicalLine <= lastPhysical || line.physicalLine - lastPhysical != 1)
            return fail(Error::InvalidPhysicalLine);
        if (line.observed != context.active)
            return fail(Error::StaleEpoch);
        if (!decoded.valid || decoded.count < 2)
            return fail(Error::InvalidBlock);
        if (!decoded.n || *decoded.n <= lastN)
            return fail(Error::InvalidLogicalNumber);

        const bool axioma = dialect == Dialect::Axioma67014RelativeIK;
        const std::size_t opcode = axioma ? 2 : 1;
        if (decoded.count <= opcode || (axioma && decoded.text[1] != "G191"))
            return fail(Error::WrongControllerForm);
        Sense sense;
        if (decoded.text[opcode] == (axioma ? "G02" : "G2"))
            sense = Sense::Cw;
        else if (decoded.text[opcode] == (axioma ? "G03" : "G3"))
            sense = Sense::Ccw;
        else
            return fail(Error::WrongControllerForm);
        const auto words = scalars(decoded, opcode + 1, arcFields);
        if (words.error)
            return fail(*words.error);
        const Tick feed = words.word[fIndex];
        if (feed <= 0)
            return fail(Error::UnexpectedFeed);
        const Point end = endpoint(words);
        // I and K express signed radial and axial increments at the known prior
        // actual tip; unlike end X, I is not expressed as a diameter.
        const Point center{start.z + 2 * words.word[kIndex], start.r + 2 * words.word[iIndex]};
        if (!bounded(end) || !bounded(center))
            return fail(Error::CoordinateOutOfRange);
        if (start == end)
            return fail(Error::CoincidentEndpoints);
        const Point u = displacement(start, center), v = displacement(end, center);
        const Tick radiusSquared = lengthSquared(u);
        if (radiusSquared == 0)
            return fail(Error::ZeroRadius);
        if (radiusSquared != lengthSquared(v))
            return fail(Error::InconsistentRadius);

        const Tick side = directed(u, v, sense), along = dot(u, v);
        if (!side && along >= 0)
            return fail(Error::CoincidentEndpoints);
        const Extent extent = side > 0 ? Extent::Minor : side < 0 ? Extent::Major : Extent::Semicircle;
        if (const auto error = sweptError(start, end, center, radiusSquared, sense, context.envelope))
            return fail(*error);
        const auto& expected = reference[n];
        if (!referenceValid(expected, context.active))
            return fail(Error::InvalidReference);
        if (expected.logicalN != *decoded.n || expected.from != start || expected.to != end ||
            expected.center != center || expected.sense != sense || expected.extent != extent ||
            expected.feedQTicks != feed)
            return fail(Error::DifferentToolPath);

        constexpr double pi = std::numbers::pi_v<double>;
        const double unsignedPrincipal = std::atan2(static_cast<double>(side < 0 ? -side : side),
                                                    static_cast<double>(along));
        const double magnitude = extent == Extent::Major ? 2. * pi - unsignedPrincipal
                            : extent == Extent::Semicircle ? pi : unsignedPrincipal;
        const double length = std::sqrt(static_cast<double>(radiusSquared)) * magnitude / toolTicksPerMm;
        const double minutes = length / (static_cast<double>(feed) / qPerMm * context.active.rpm);
        if (!std::isfinite(length) || !(length > 0.) || !std::isfinite(minutes) || !(minutes > 0.) ||
            !std::isfinite(result.cutMinutes + minutes))
            return fail(Error::InvalidTiming);

        VerifiedArc arc;
        arc.from = start;
        arc.to = end;
        arc.center = center;
        arc.sense = sense;
        arc.extent = extent;
        arc.radiusSquaredTicks = radiusSquared;
        arc.feedQTicks = feed;
        arc.physicalLine = line.physicalLine;
        arc.logicalN = *decoded.n;
        arc.tool = context.active.tool;
        arc.corrector = context.active.corrector;
        arc.rpm = context.active.rpm;
        arc.coordinateEpoch = context.active.coordinateEpoch;
        arc.setupId = context.active.setupId;
        arc.transition = expected.transition;
        arc.signedSweepRadians = sense == Sense::Ccw ? magnitude : -magnitude;
        arc.lengthMm = length;
        arc.cutMinutes = minutes;
        result.arcs.push_back(std::move(arc));
        result.cutMinutes += minutes;
        start = end;
        lastN = *decoded.n;
        lastPhysical = line.physicalLine;
    }
    return result;
}
} // namespace pf::compute::arc_verify
