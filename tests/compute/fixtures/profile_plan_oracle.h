#pragma once

#include "compute/planned_setup.h"
#include "compute/sha256.h"
#include <array>
#include <bit>
#include <climits>
#include <cstdint>
#include <limits>
#include <string_view>

namespace pf::fixture
{
namespace detail
{
class PlanDigest
{
    static_assert(CHAR_BIT == 8 && sizeof(double) == sizeof(std::uint64_t) &&
                  std::numeric_limits<double>::is_iec559);

  public:
    void whole(std::uint64_t value)
    {
        std::array<char, 8> bytes{};
        for (auto& byte : bytes)
        {
            byte = static_cast<char>(value & 0xffU);
            value >>= 8;
        }
        hash.update(std::string_view(bytes.data(), bytes.size()));
    }

    void number(double value)
    {
        whole(std::bit_cast<std::uint64_t>(value));
    }

    void text(std::string_view value)
    {
        whole(value.size());
        hash.update(value);
    }

    std::string result() const { return compute::sha256Hex(hash.digest()); }

  private:
    compute::Sha256 hash;
};
} // namespace detail

// Private regression fingerprint, not a persisted format. Hash exact binary64
// bits and length-prefixed UTF-8, no padding, representation of containers or Qt.
// Match with the same compiler/CRT for bit-exact cut time; NC SHA is octet-exact.
inline std::string profilePreWireSha256(const compute::PlannedSetup& plan)
{
    detail::PlanDigest f;
    f.text("PF-PTP-OLD-01");
    const auto& n = plan.nc;
    f.text(n.setup.id);
    f.whole(n.setup.flipped);
    for (const auto x : {n.setup.stockFrontZ, n.setup.jawsFrontZ, n.setup.gripLength, n.setup.gripDiameter, n.setup.rearZ})
        f.number(x);
    f.whole(n.blank.has_value());
    if (n.blank)
        for (const auto x : {n.blank->frontZ, n.blank->rearZ, n.blank->jawsZ, n.blank->outerDiameter, n.blank->innerDiameter})
            f.number(x);
    f.text(n.profileSummary);
    f.whole(n.transitionIds.size());
    for (const auto& id : n.transitionIds)
        f.text(id);

    f.whole(plan.transitions.size());
    for (const auto& t : plan.transitions)
    {
        for (const auto* name : {&t.id, &t.title, &t.tool, &t.kind, &t.surface, &t.toolName, &t.templateRow})
            f.text(*name);
        for (const auto v : {t.diameter, t.startDiameter, t.rpm, t.feed, t.depth, t.referenceDiameter,
                             t.zStart, t.zEnd, t.cutMinutes, t.axialAllowance})
            f.number(v);
        f.whole(t.corrector);
        for (const auto b : {t.finishing, t.finishesShoulder, t.splitBore, t.endChamfer})
            f.whole(b);
        f.whole(t.passes.size());
        for (const auto v : t.passes)
            f.number(v);
        f.whole(t.strokes.size());
        for (const auto& s : t.strokes)
        {
            f.number(s.coordinate);
            f.whole(s.moveCount);
            f.number(s.cutMinutes);
        }
    }

    f.whole(n.instructions.size());
    for (const auto& i : n.instructions)
    {
        f.whole(static_cast<std::uint64_t>(i.kind));
        f.whole(i.tool);
        f.number(i.value);
        f.text(i.text);
        f.whole(i.corrector);
        if (i.kind == compute::NcInstructionKind::Motion)
        {
            f.whole(static_cast<std::uint64_t>(i.motion.mode));
            f.number(i.motion.x);
            f.number(i.motion.z);
            f.text(i.motion.transition);
            f.whole(i.motion.feed.has_value());
            if (i.motion.feed)
                f.number(*i.motion.feed);
            f.number(i.motion.rpm);
        }
    }
    return f.result();
}
} // namespace pf::fixture
