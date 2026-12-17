#include "profile_route.h"
#include <algorithm>
#include <cstddef>
#include <string>
#include <tuple>
#include <unordered_map>

namespace pf::compute
{
namespace
{
constexpr double DiameterTolerance = .00001;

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
    for (std::size_t i = 1; i + 1 < outer.size(); ++i)
        if (outer[i].id == surface)
            return outer[i].diameter.aim() <
                   std::min(outer[i - 1].diameter.aim(), outer[i + 1].diameter.aim()) - DiameterTolerance;
    return false;
}

bool canApproach(const ProfileGeometry& geometry, std::string_view surface, std::string_view setup)
{
    if (setup != "010" && setup != "020")
        return false;
    if (surface == "front" || externalGroove(geometry, surface))
        return setup == "010";
    if (surface == "back")
        return setup == "020";
    for (const auto* chain : {&geometry.outer, &geometry.inner})
        for (std::size_t i = 0; i < chain->size(); ++i)
        {
            const auto& land = (*chain)[i];
            if (land.id != surface)
                continue;
            const auto obstructs = [&](const AxialLand& other)
            {
                return chain == &geometry.outer ? other.diameter.aim() > land.diameter.aim() + DiameterTolerance
                                                : other.diameter.aim() < land.diameter.aim() - DiameterTolerance;
            };
            const auto center = chain->cbegin() + static_cast<std::ptrdiff_t>(i);
            return setup == "010" ? std::none_of(chain->cbegin(), center, obstructs)
                                  : std::none_of(center + 1, chain->cend(), obstructs);
        }
    return false;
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
    if (cut.setup != "010" || outer.empty())
        return false;
    if (outer.back().id == cut.surface)
        return true;
    for (std::size_t i = 0; i + 1 < outer.size(); ++i)
        if (outer[i].id == cut.surface)
        {
            // The remaining blank must fit inside this diameter before the cut can be extended.
            if (!canApproach(profile.geometry, cut.surface, "020"))
                return false;
            return std::ranges::any_of(profile.cuts, [&](const auto& next)
            {
                return next.surface == outer[i + 1].id && next.setup == "020";
            });
        }
    return false;
}
} // namespace pf::compute
