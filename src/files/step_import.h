#pragma once
#include "core/model.h"
#include <stdexcept>
#include <stop_token>

namespace pf
{
class StepGeometryError final : public std::runtime_error
{
  public:
    StepGeometryError(const QString& message, const QJsonArray& edges)
        : std::runtime_error(message.toStdString()), preview(edges)
    {
    }
    QJsonArray preview;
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
