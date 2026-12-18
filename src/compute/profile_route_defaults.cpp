#include "profile_route_defaults.h"
#include "profile_dimensions.h"
#include "profile_preparation.h"
#include "profile_route.h"
#include "profile_route_math.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

namespace pf::compute
{
void proposeProfileRoute(ProfilePlanModel& model, const ProfileRouteDefaults& settings)
{
    const auto& geometry = model.geometry;
    // One tool per kind. A later project assignment may use different finishing tools.
    model.tools = {{"outside", "Наружный проходной резец", false, 1, 1, 0, 0}};
    if (!geometry.inner.empty())
        model.tools.push_back({"boring", "Расточная оправка Ø32", true, 2, 1, 40, 125});
    if (std::ranges::any_of(geometry.outer, [&](const auto& land) { return externalGroove(geometry, land.id); }))
        model.tools.push_back({"grooving", "Наружный канавочный резец", false, 4, 1, 0, 12, .2, 3});

    model.cuts.clear();
    const auto add = [&](const std::string& id, bool internal)
    {
        auto side = accessibleSetup(geometry, id);
        if (internal && side == "010" && canApproach(geometry, id, "020"))
        {
            const auto& boring = *model.tool("boring");
            const auto fits = [&](bool flipped)
            {
                const auto pass = model.borePassEnd(id, flipped, boring.noseRadius, settings.trimAllowance);
                return pass.depth <= boring.reach + 1.e-8 && pass.runout <= pass.availableRunout + 1.e-8;
            };
            if (!fits(false) && fits(true))
                side = "020";
        }
        model.cuts.push_back({id, std::string(side),
                              internal ? "boring" : externalGroove(geometry, id) ? "grooving" : "outside",
                              true, internal ? settings.depthInside : settings.depthOutside,
                              settings.feedRough, settings.feedFinish, settings.cuttingSpeed});
    };
    add("front", false);
    for (const auto* chain : {&geometry.outer, &geometry.inner})
        for (const auto& land : *chain)
            add(land.id, chain == &geometry.inner);
    add("back", false);
    orderProfileCuts(model);
}

void reverseProfileGeometry(ProfileGeometry& geometry)
{
    for (auto* lands : {&geometry.outer, &geometry.inner})
        detail::reverseAxialChain(*lands);
}

void restoreProfileRouteAfterReversal(ProfilePlanModel& model, const ProfileRouteDefaults& settings)
{
    auto tools = model.tools;
    const auto cuts = model.cuts;
    proposeProfileRoute(model, settings);
    model.tools = std::move(tools);

    for (auto& cut : model.cuts)
    {
        const std::string_view physical = cut.surface == "front" ? std::string_view("back")
                                        : cut.surface == "back" ? std::string_view("front") : std::string_view(cut.surface);
        const auto previous = std::ranges::find_if(cuts, [&](const auto& old) { return old.surface == physical; });
        if (previous != cuts.cend())
        {
            auto surface = std::move(cut.surface);
            auto setup = std::move(cut.setup);
            cut = *previous;
            cut.surface = std::move(surface);
            cut.setup = std::move(setup);
        }
    }
    orderProfileCuts(model);
}

void changeProfileFirstEnd(ProfilePlanModel& model, const ProfileRouteDefaults& settings,
                           const ProfileDatumGeometryResolver& resolve)
{
    model.geometry.firstEndLeft = !model.geometry.firstEndLeft;
    reverseProfileGeometry(model.geometry);
    if (resolve)
        resolve(model.geometry);
    else
        resolveProfileDimensions(model.geometry);
    restoreProfileRouteAfterReversal(model, settings);
}

ProfileInitialStock initialProfileStock(const ProfileGeometry& geometry) noexcept
{
    return {true, geometry.inner.empty(), 0.};
}

std::optional<double> largestStandardProfileDrill(double maximumOpening)
{
    constexpr std::array diameters{6., 8., 10., 12., 16., 20., 25., 28., 32., 40., 44., 45.};
    const auto next = std::ranges::upper_bound(diameters, maximumOpening);
    return next != diameters.begin() ? std::optional(*std::prev(next)) : std::nullopt;
}

std::optional<ProfileInitialDrill> profileInitialDrill(const ProfileGeometry& geometry)
{
    if (geometry.inner.empty())
        return std::nullopt;
    if (geometry.blind)
        return ProfileInitialDrill{
            {"axial", {}, false, 3, 1, 0, 150, .4, 0, geometry.blind},
            {"axial", .12, 340},
        };
    const auto opening = std::max(0., std::floor(smallestBoreTarget(geometry) - ProfileBoreStockAllowance));
    if (const auto diameter = largestStandardProfileDrill(opening))
        return ProfileInitialDrill{
            {"axial", {}, false, 3, 1, 0, 150, .4, 0, ProfileDrillPoint{*diameter, 118}},
            {"axial", .12, 340},
        };
    return std::nullopt;
}
} // namespace pf::compute
