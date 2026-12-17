#include "qualified_arc_identity.h"
#include "sha256.h"
#include <algorithm>
#include <stdexcept>

namespace pf::compute::qualified_job
{
namespace
{
std::string_view name(XzArcContract type) noexcept
{
    if (type == XzArcContract::Axioma67014RelativeIK)
        return "axioma-6.7.014-g18-relative-ik";
    if (type == XzArcContract::Siemens840Dsl491RelativeIK)
        return "sinumerik-840dsl-4.91-g18-relative-ik";
    return {};
}
bool digest(std::string_view value) noexcept
{
    return value.size() == 64 && std::ranges::all_of(value, [](unsigned char ch)
    {
        return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
    });
}
} // namespace

bool hasQualificationIdentity(const Plan& plan) noexcept
{
    return !name(plan.controller).empty() && digest(plan.sourceSha256) && digest(plan.evidenceSha256) &&
        !plan.qualificationId.empty() && plan.qualificationId.size() <= 64 &&
        std::ranges::all_of(plan.qualificationId, [](unsigned char ch)
        {
            return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || ch == '-' || ch == '.';
        });
}

std::string revisionFor(const Plan& plan, std::array<std::string_view, 2> rawBodies)
{
    if (!hasQualificationIdentity(plan))
        throw std::invalid_argument("Offline arc qualification identity is missing.");
    Sha256 hash;
    const auto frame = [&](std::string_view value)
    {
        hash.update(std::to_string(value.size()));
        hash.update(":");
        hash.update(value);
    };
    const auto number = [&](auto value) { frame(std::to_string(value)); };
    const auto point = [&](XzTickPoint value) { number(value.z); number(value.r); };
    frame("PF-QARC-V1");
    frame(name(plan.controller));
    frame(plan.sourceSha256);
    frame(plan.evidenceSha256);
    frame(plan.qualificationId);
    for (const auto& setup : plan.setups)
    {
        frame(setup.id);
        frame(setup.transition);
        point(setup.park);
        number(setup.travel.minZ);
        number(setup.travel.maxZ);
        number(setup.travel.minR);
        number(setup.travel.maxR);
        number(setup.tool);
        number(setup.corrector);
        number(setup.rpm);
        number(setup.maxRpm);
        number(setup.moves.size());
        for (const auto& move : setup.moves)
        {
            number(static_cast<unsigned>(move.kind));
            number(static_cast<unsigned>(move.passage));
            point(move.from);
            point(move.to);
            point(move.center);
            number(move.feedQTicks);
        }
    }
    frame(rawBodies[0]);
    frame(rawBodies[1]);
    return sha256Hex(hash.digest()).substr(0, 16);
}
} // namespace pf::compute::qualified_job
