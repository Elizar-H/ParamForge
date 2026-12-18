#include "shoulder_fillet.h"
#include "nc_circular_candidate.h"
#include "numerics.h"
#include "qualified_arc_plan.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace pf::compute
{
std::optional<ProfileGeometry> filletedShaftGeometry(const MeridianProfile& profile)
{
    if (profile.role() != MeridianProfileRole::Nominal || !qualified_job::productionArcEdgeId(profile))
        return {};
    const auto& arc = std::get<MeridianArc>(profile.outer()[1].curve);
    const auto& rear = std::get<MeridianLine>(profile.outer().back().curve);
    const double d1 = 2 * arc.from.r, d2 = 2 * rear.to.r, radius = arc.to.r - arc.from.r;
    const double l1 = -arc.to.z, l2 = profile.length() - l1;
    for (double size : {d1, d2, radius, l1, l2})
        if (!(size > 0) || std::abs(size - roundTo(size)) > 1.e-8)
            return {};
    ProfileGeometry result;
    result.outer = {{"od1", {roundTo(d1)}, {roundTo(l1)}, {}, {}, roundTo(radius)},
                    {"od2", {roundTo(d2)}, {roundTo(l2)}, {}, {}}};
    return result;
}

std::optional<MeridianProfile> filletedShaftMeridian(const ProfileGeometry& geometry, bool calculated)
{
    if (geometry.outer.size() != 2 || !geometry.inner.empty())
        return {};
    const auto& small = geometry.outer[0].shoulderRadius > 0 ? geometry.outer[0] : geometry.outer[1];
    const auto& large = &small == &geometry.outer[0] ? geometry.outer[1] : geometry.outer[0];
    const auto size = [calculated](const SizeSpec& s) { return calculated ? s.aim() : s.nominal; };
    const double radius = small.shoulderRadius, z = -size(small.length), length = axialTotal(geometry, calculated);
    const double r = size(small.diameter) / 2, big = size(large.diameter) / 2;
    if (large.shoulderRadius != 0 || !(radius > 0 && radius <= MaxShoulderFilletRadius) ||
        radius != roundTo(radius) || small.frontChamfer.present() || small.backChamfer.present() ||
        large.frontChamfer.present() || large.backChamfer.present())
        return {};

    // Add drawing coordinates in the same integer units as the exact NC
    // bridge. For example, -34 + 2.01 in binary need not equal -31.99.
    const auto corner = exactXzTickPoint(z, r);
    const auto offset = exactXzTickPoint(radius, radius);
    if (!corner || !offset)
        return {};
    const double tangentZ = static_cast<double>(corner->z + offset->z) / ArcPhysicalTicksPerMillimetre;
    const double wallR = static_cast<double>(corner->r + offset->r) / ArcPhysicalTicksPerMillimetre;
    if (tangentZ >= 0 || wallR >= big)
        return {};

    using Role = MeridianBoundaryRole;
    MeridianProfileInput input;
    input.length = length;
    input.role = calculated ? MeridianProfileRole::Aim : MeridianProfileRole::Nominal;
    input.vertices = {{"axis0", {0, 0}}, {"front", {0, r}}, {"tangent", {tangentZ, r}},
                      {"wall", {z, wallR}}, {"step", {z, big}}, {"rear", {-length, big}},
                      {"axis1", {-length, 0}}};
    const auto line = [&](const char* id, int from, int to, Role role)
    {
        const auto& a = input.vertices[from];
        const auto& b = input.vertices[to];
        return MeridianEdge{id, id, a.id, b.id, MeridianLine{a.point, b.point}, role};
    };
    input.frontFace = line("cad.end.front", 0, 1, Role::FrontFace);
    input.outer = {line("cad.od.1", 1, 2, Role::Outer),
                   {"cad.fillet.1", "cad.fillet.1", "tangent", "wall",
                    MeridianArc{input.vertices[2].point, input.vertices[3].point,
                                {tangentZ, wallR}, -std::numbers::pi / 2}, Role::Outer},
                   line("cad.shoulder.1", 3, 4, Role::Outer),
                   line("cad.od.2", 4, 5, Role::Outer)};
    input.backFace = line("cad.end.back", 5, 6, Role::BackFace);
    input.axis = line("cad.axis", 0, 6, Role::Axis);
    auto result = makeMeridianProfile(std::move(input));
    if (!result.profile || !qualified_job::productionArcEdgeId(*result.profile))
        return {};
    return std::move(result.profile);
}

FilletPass shoulderPass(double targetX, double shoulderZ, double radius, double nose,
                        double stageX, double stageZ)
{
    if (!std::isfinite(targetX) || !std::isfinite(shoulderZ) || !std::isfinite(stageX) || !std::isfinite(stageZ) ||
        !(radius > 0 && radius <= MaxShoulderFilletRadius) || targetX <= 0 || stageZ >= 0)
        throw std::domain_error("Проверьте размеры уступа и радиус галтели.");
    if (!(nose > 0 && nose < radius))
        throw std::domain_error("Радиус вершины резца должен быть меньше радиуса галтели. Выберите другой резец.");
    if (std::abs(nose - roundTo(nose)) > 1.e-9)
        throw std::domain_error("Для галтели задайте радиус вершины с точностью 0,001 мм.");
    const double allowance = std::min((stageX - targetX) / 2, stageZ - shoulderZ);
    if (allowance < -1.e-9)
        throw std::domain_error("Припуск галтели выходит за границу детали.");
    // The center of a circular insert is displaced by (nose, nose) from
    // the programmed virtual sharp tip. A large rough allowance may consume
    // the entire compensated arc, leaving a conservative square rough step.
    const double q = roundTo(std::max(0., radius - nose - allowance));
    return {roundTo(stageZ + q), roundTo(stageX + 2 * q), q};
}

double FilletPass::stopAt(double x) const
{
    const double dr = std::clamp((shoulderX - x) / 2, 0., radius);
    // Round toward the open end. Never cross the compensated boundary
    // between adjacent cylindrical roughing strokes.
    return roundTo(std::ceil((tangentZ - std::sqrt(std::max(0., radius * radius - dr * dr))) *
                             1000. - 1.e-7) / 1000.);
}
} // namespace pf::compute
