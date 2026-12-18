#include "profile_route.h"
#include "profile_route_math.h"
#include <algorithm>
#include <cstddef>
#include <string>
#include <tuple>
#include <unordered_map>

namespace pf::compute
{
namespace
{

std::u16string utf16(const std::string_view text)
{
    std::u16string result;
    result.reserve(text.size());
    for (std::size_t i = 0; i < text.size();)
    {
        const auto lead = static_cast<unsigned char>(text[i]);
        if (lead < 0x80)
        {
            result.push_back(static_cast<char16_t>(lead));
            ++i;
            continue;
        }
        const std::size_t width = lead >= 0xc2 && lead <= 0xdf ? 2 :
                                  lead >= 0xe0 && lead <= 0xef ? 3 :
                                  lead >= 0xf0 && lead <= 0xf4 ? 4 : 0;
        bool valid = width && text.size() - i >= width;
        char32_t scalar = valid ? lead & ((1u << (7 - width)) - 1) : 0;
        for (std::size_t byte = 1; valid && byte < width; ++byte)
        {
            const auto continuation = static_cast<unsigned char>(text[i + byte]);
            valid = (continuation & 0xc0u) == 0x80u;
            scalar = (scalar << 6) | (continuation & 0x3fu);
        }
        const char32_t minScalar = width == 2 ? 0x80 : width == 3 ? 0x800 : 0x10000;
        if (!valid || scalar < minScalar || scalar > 0x10ffff || (scalar >= 0xd800 && scalar <= 0xdfff))
        {
            result.push_back(u'\ufffd');
            ++i;
            continue;
        }
        if (scalar <= 0xffff)
            result.push_back(static_cast<char16_t>(scalar));
        else
        {
            scalar -= 0x10000;
            result.push_back(static_cast<char16_t>(0xd800 + (scalar >> 10)));
            result.push_back(static_cast<char16_t>(0xdc00 + (scalar & 0x3ff)));
        }
        i += width;
    }
    return result;
}

int compareIdentifiers(std::string_view a, std::string_view b)
{
    if (a == b)
        return 0;
    const auto order = utf16(a).compare(utf16(b));
    // If a native-only caller supplies invalid UTF-8, keep a strict total order
    // even when different byte strings decode to the same replacement character.
    return order != 0 ? order : a.compare(b);
}

struct SurfaceRank
{
    int group;
    double diameter;
    std::ptrdiff_t index;
};
} // namespace

bool externalGroove(const ProfileGeometry& geometry, std::string_view surface)
{
    const auto& outer = geometry.outer;
    return detail::externalGrooveAt(outer.size(), [&](std::size_t i) { return outer[i].id == surface; },
        [&](std::size_t i) { return outer[i].diameter.aim(); });
}

bool canApproach(const ProfileGeometry& geometry, std::string_view surface, std::string_view setup)
{
    if (geometry.blind && (setup == "020") != geometry.firstEndLeft &&
        std::ranges::any_of(geometry.inner, [&](const auto& land) { return land.id == surface; }))
        return false;
    const auto chain = [&](bool inside) -> const auto& { return inside ? geometry.inner : geometry.outer; };
    return detail::canApproachAt(setup == "010", setup == "020", surface == "front", surface == "back",
        [&] { return externalGroove(geometry, surface); },
        [&](bool inside) { return chain(inside).size(); },
        [&](bool inside, std::size_t i) { return chain(inside)[i].id == surface; },
        [&](bool inside, std::size_t i) { return chain(inside)[i].diameter.aim(); });
}

std::string_view accessibleSetup(const ProfileGeometry& geometry, std::string_view surface)
{
    if (canApproach(geometry, surface, "010"))
        return "010";
    if (canApproach(geometry, surface, "020"))
        return "020";
    return {};
}

void orderProfileCuts(ProfilePlanModel& profile)
{
    const auto& geometry = profile.geometry;
    for (auto& cut : profile.cuts)
        if (profile.land(cut.surface) && !canApproach(geometry, cut.surface, cut.setup))
        {
            const auto reachable = accessibleSetup(geometry, cut.surface);
            if (!reachable.empty())
                cut.setup = reachable;
        }

    // Last matching geometry entry wins in the legacy ranking table, unlike
    // the first matching land used to check access above.
    std::unordered_map<std::string_view, SurfaceRank> ranks;
    ranks.reserve(geometry.outer.size() + geometry.inner.size() + 2);
    ranks.insert_or_assign("front", SurfaceRank{0, 0, 0});
    ranks.insert_or_assign("back", SurfaceRank{0, 0, 0});
    for (const auto* chain : {&geometry.outer, &geometry.inner})
        for (std::size_t i = 0; i < chain->size(); ++i)
        {
            const auto& land = (*chain)[i];
            const bool inside = chain == &geometry.inner;
            ranks.insert_or_assign(land.id, SurfaceRank{inside ? 2 : 1, (inside ? 1 : -1) * land.diameter.aim(),
                                                        static_cast<std::ptrdiff_t>(i)});
        }
    const auto rank = [&](const ProfilePlanCut& c)
    {
        const auto found = ranks.find(c.surface);
        const auto r = found == ranks.end() ? SurfaceRank{3, 0, 0} : found->second;
        return std::tuple(r.group, r.diameter, c.setup == "020" ? -r.index : r.index);
    };
    std::stable_sort(profile.cuts.begin(), profile.cuts.end(), [&](const auto& a, const auto& b)
    {
        const int setupOrder = compareIdentifiers(a.setup, b.setup);
        if (setupOrder != 0)
            return setupOrder < 0;
        const auto aRank = rank(a);
        const auto bRank = rank(b);
        if (aRank != bRank)
            return aRank < bRank;
        return compareIdentifiers(a.surface, b.surface) < 0;
    });
}

bool continuesToPartingPlane(const ProfilePlanModel& profile, const ProfilePlanCut& cut)
{
    const auto& outer = profile.geometry.outer;
    return detail::continuesToPartingAt(cut.setup == "010", outer.size(),
        [&](std::size_t i) { return outer[i].id == cut.surface; },
        [&] { return canApproach(profile.geometry, cut.surface, "020"); },
        [&](std::size_t i) {
            return std::ranges::any_of(profile.cuts, [&](const auto& next) {
                return next.surface == outer[i].id && next.setup == "020";
            });
        });
}
} // namespace pf::compute
