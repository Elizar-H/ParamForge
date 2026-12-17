#pragma once
#include "core/model.h"
#include "step_preview_protocol.h"
#include <stdexcept>
#include <stop_token>
#include <utility>

namespace pf
{
class StepGeometryError final : public std::runtime_error
{
  public:
    StepGeometryError(const QString& message, QJsonArray edges,
                      std::optional<step_detail::StepAnalyticPreview> analytic = {},
                      std::optional<compute::MeridianProfile> profile = {})
        : std::runtime_error(message.toStdString()), preview(std::move(edges)), analyticPreview(std::move(analytic)),
          analyticProfile(std::move(profile))
    {
    }
    QJsonArray preview;
    std::optional<step_detail::StepAnalyticPreview> analyticPreview;
    std::optional<compute::MeridianProfile> analyticProfile;
};
Parameters importStep(const QString& path, QByteArray* source = nullptr, std::stop_token stop = {});
class StepDimensionError final : public std::runtime_error
{
  public:
    StepDimensionError(const QString& key, const QString& message)
        : std::runtime_error(message.toStdString()), field(key)
    {
    }
    QString field;
};
void exportStep(const Parameters& parameters, const QString& path);
} // namespace pf
