#include "step_preview_protocol.h"
#include "step_full_profile_protocol.h"
#include <utility>

namespace pf::step_detail
{
namespace
{
std::optional<compute::Point> point(const QJsonValue& value)
{
    if (!value.isArray())
        return std::nullopt;
    const auto coords = value.toArray();
    if (coords.size() != 2 || !coords[0].isDouble() || !coords[1].isDouble())
        return std::nullopt;
    return compute::Point{coords[0].toDouble(), coords[1].toDouble()};
}

std::optional<StepAnalyticPreview> decode(const QJsonValue& value)
{
    if (!value.isObject())
        return std::nullopt;
    const auto object = value.toObject();
    if (object.value("version").toInt(-1) != 1 || object.value("units").toString() != "mm" ||
        object.value("scope").toString() != "fillet-detail" ||
        !object.value("motionAllowed").isBool() || object.value("motionAllowed").toBool())
        return std::nullopt;

    const auto raw = object.value("curves").toArray();
    constexpr auto minimum = 1, maximum = 16;
    if (raw.size() < minimum || raw.size() > maximum)
        return std::nullopt;
    StepAnalyticPreview preview;
    preview.curves.reserve(static_cast<std::size_t>(raw.size()));
    for (const auto& curveValue : raw)
    {
        const auto record = curveValue.toObject();
        const auto from = point(record.value("from"));
        const auto to = point(record.value("to"));
        const auto center = point(record.value("center"));
        const auto sweep = record.value("sweepRadians");
        if (record.value("type").toString() != "arc" || !from || !to || !center || !sweep.isDouble())
            return std::nullopt;
        const compute::MeridianArc curve{*from, *to, *center, sweep.toDouble()};
        if (compute::validateMeridianCurve(curve))
            return std::nullopt;
        preview.curves.push_back(curve);
    }
    return preview;
}
} // namespace

StepReply classifyStepReply(const QJsonObject& data)
{
    if (data.contains("analyticPreview") || data.contains("analyticProfile"))
    {
        auto preview = decode(data.value("analyticPreview"));
        auto profile = decodeAnalyticProfile(data.value("analyticProfile"));
        auto rejection = data.value("error").toString();
        rejection.replace(QChar(u'\0'), QChar(u' ')); // runtime_error transport is NUL-terminated.
        if (rejection.trimmed().isEmpty())
            rejection = preview || profile ? QStringLiteral("В STEP распознана дуга. Доступен только просмотр; УП и карты не формируются.")
                                : QStringLiteral("Модуль STEP вернул некорректный предпросмотр дуги. УП не сформирована.");
        return {{}, std::move(rejection), data.value("preview").toArray(), std::move(preview), std::move(profile)};
    }
    if (data.contains("error"))
    {
        auto rejection = data.value("error").toString();
        rejection.replace(QChar(u'\0'), QChar(u' ')); // runtime_error transport is NUL-terminated.
        if (rejection.trimmed().isEmpty())
            rejection = QStringLiteral("Модуль STEP не распознал геометрию. УП не сформирована.");
        return {{}, std::move(rejection), data.value("preview").toArray(), {}, {}};
    }
    return {data, {}, {}, {}, {}};
}
} // namespace pf::step_detail
