#include "step_full_profile_protocol.h"
#include <QJsonArray>
#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <exception>
#include <numbers>
#include <string_view>
#include <utility>

namespace pf::step_detail
{
namespace
{
std::optional<compute::Point> readPoint(const QJsonValue& value)
{
    if (!value.isArray())
        return {};
    const auto coordinates = value.toArray();
    if (coordinates.size() != 2 || !coordinates[0].isDouble() || !coordinates[1].isDouble())
        return {};
    const compute::Point result{coordinates[0].toDouble(), coordinates[1].toDouble()};
    if (!std::isfinite(result.z) || !std::isfinite(result.r))
        return {};
    return result;
}

bool validId(std::string_view id)
{
    return !id.empty() && id.size() <= 64 && std::ranges::all_of(id, [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '-' || c == '_' || c == '.' || c == ':' || c == '/';
    });
}

struct EncodedEdge
{
    compute::MeridianEdge edge;
    compute::Point from, to;
};

std::optional<EncodedEdge> readEdge(const QJsonValue& item)
{
    using compute::MeridianBoundaryRole;
    if (!item.isObject())
        return {};
    const auto data = item.toObject();
    auto id = data.value("id").toString().toStdString();
    const auto from = readPoint(data.value("from"));
    const auto to = readPoint(data.value("to"));
    if (!validId(id) || !from || !to)
        return {};
    const auto surface = data.value("surface").toString();
    const bool arc = surface == "outer-fillet";
    auto role = MeridianBoundaryRole::Outer;
    if (surface == "front-end")
        role = MeridianBoundaryRole::FrontFace;
    else if (surface == "back-end")
        role = MeridianBoundaryRole::BackFace;
    else if (surface == "solid-axis")
        role = MeridianBoundaryRole::Axis;
    else if (!arc && surface != "outer-cylinder" && surface != "outer-shoulder")
        return {};

    compute::MeridianCurve curve = compute::MeridianLine{*from, *to};
    if (arc)
    {
        const auto center = readPoint(data.value("center"));
        const auto sweep = data.value("sweepRadians");
        if (!center || !sweep.isDouble() ||
            !(std::abs(std::abs(sweep.toDouble()) - std::numbers::pi / 2.) <= 1.e-12))
            return {};
        curve = compute::MeridianArc{*from, *to, *center, sweep.toDouble()};
    }
    else
    {
        if (data.contains("center") || data.contains("sweepRadians"))
            return {}; // A line must never silently discard a circular description.
        if (surface == "outer-cylinder" && !(from->r == to->r && from->z > to->z))
            return {};
        if (surface == "outer-shoulder" && from->z != to->z)
            return {};
    }
    return EncodedEdge{{id, id, {}, {}, std::move(curve), role}, *from, *to};
}
} // namespace

std::optional<compute::MeridianProfile> decodeAnalyticProfile(const QJsonValue& value)
{
    using compute::MeridianBoundaryRole;
    if (!value.isObject())
        return {};
    const auto data = value.toObject();
    if (data.value("version").toInt(-1) != 1 || data.value("units").toString() != "mm" ||
        data.value("scope").toString() != "full-meridian" || data.value("datum").toString() != "cad-end" ||
        !data.value("motionAllowed").isBool() || data.value("motionAllowed").toBool())
        return {};
    const auto length = data.value("lengthMm").toDouble(-1.);
    const auto volume = data.value("volumeMm3").toDouble(-1.);
    if (!std::isfinite(length) || !(length > 0.) || !std::isfinite(volume) || !(volume > 0.))
        return {};
    const auto raw = data.value("outline").toArray();
    if (raw.size() < 5 || raw.size() > 256)
        return {};
    std::vector<EncodedEdge> edges;
    edges.reserve(static_cast<std::size_t>(raw.size()));
    std::optional<std::size_t> front;
    for (const auto& item : raw)
    {
        auto encoded = readEdge(item);
        if (!encoded)
            return {};
        if (encoded->edge.role == MeridianBoundaryRole::FrontFace)
        {
            if (front)
                return {};
            front = edges.size();
        }
        edges.push_back(std::move(*encoded));
    }
    if (!front)
        return {};
    std::rotate(edges.begin(), edges.begin() + static_cast<std::ptrdiff_t>(*front), edges.end());

    // The worker's order is a proven closed boundary. Never make a new
    // connecting line or use a near match to heal a damaged transport.
    compute::MeridianProfileInput input;
    input.length = length;
    input.role = compute::MeridianProfileRole::Nominal;
    const auto last = edges.size() - 1;
    std::size_t arcs = 0;
    const auto vertex = [](std::size_t index) { return "vertex-" + std::to_string(index); };
    for (std::size_t i = 0; i != edges.size(); ++i)
    {
        const auto next = i == last ? 0 : i + 1;
        auto& record = edges[i];
        auto& edge = record.edge;
        if (record.to != edges[next].from)
            return {};
        input.vertices.push_back({vertex(i), record.from});
        edge.fromVertexId = vertex(i);
        edge.toVertexId = vertex(next);
        const auto role = i == 0 ? MeridianBoundaryRole::FrontFace
                        : i == last ? MeridianBoundaryRole::Axis
                        : i + 1 == last ? MeridianBoundaryRole::BackFace : MeridianBoundaryRole::Outer;
        if (edge.role != role)
            return {};
        if (role == MeridianBoundaryRole::FrontFace)
            input.frontFace = std::move(edge);
        else if (role == MeridianBoundaryRole::BackFace)
            input.backFace = std::move(edge);
        else if (role == MeridianBoundaryRole::Axis)
        {
            // Closed boundary traverses the axis in the opposite direction
            // from the canonical support chains. The physical edge ID stays.
            std::swap(edge.fromVertexId, edge.toVertexId);
            edge.curve = compute::reverseMeridianCurve(edge.curve);
            input.axis = std::move(edge);
        }
        else
        {
            arcs += std::holds_alternative<compute::MeridianArc>(edge.curve);
            input.outer.push_back(std::move(edge));
        }
    }
    if (arcs != 1)
        return {};
    auto result = compute::makeMeridianProfile(std::move(input));
    if (!result.profile || result.profile->capability() != compute::MeridianProfileCapability::CertifiedMonotoneSection)
        return {};
    const auto outer = result.profile->outer();
    const auto fillet = std::ranges::find_if(outer, [](const compute::MeridianEdge& edge) {
        return std::holds_alternative<compute::MeridianArc>(edge.curve);
    });
    if (fillet == outer.end() || fillet == outer.begin() || fillet + 1 == outer.end() ||
        compute::meridianJoin(*(fillet - 1), *fillet) != compute::MeridianJoinKind::Tangent ||
        compute::meridianJoin(*fillet, *(fillet + 1)) != compute::MeridianJoinKind::Tangent)
        return {}; // The v1 CAD subset proves a true shoulder fillet, not an arbitrary junction.
    // The worker's analytic integral has already been compared to OCCT's
    // mass property. Check it again using the received/native closed contour;
    // this compares two analytic integrals, not a shop tolerance.
    try
    {
        const auto recomputed = compute::meridianVolume(*result.profile);
        if (!std::isfinite(recomputed) || std::abs(recomputed - volume) > std::max(1.e-6, recomputed * 1.e-10))
            return {};
    }
    catch (const std::exception&)
    {
        return {}; // A missing proof falls back to the old rejection.
    }
    return std::move(result.profile);
}
} // namespace pf::step_detail
