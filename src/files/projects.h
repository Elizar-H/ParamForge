#pragma once
#include "core/model.h"
#include <stop_token>

namespace pf
{
QJsonObject storedParameters(const Parameters&);
QJsonObject profileDocument(const Parameters&);
Parameters decodeParameters(const QByteArray&);
Parameters importParameters(const QString& path);
void saveParameters(const Project&, const QString& path);
void saveProfileParameters(const Parameters&, const QString& path);
QStringList exportProject(const Project&, const QString& folder);
QByteArray routeCard(const Project&);
QByteArray technologyCard(const Project&);

namespace detail
{
// The caller supplies complete, freshly verified artifacts. This helper
// commits the set as one directory and does not interpret CNC or CAD data.
QStringList writeVerifiedKit(const QString& folder, const QVector<QPair<QString, QByteArray>>& artifacts,
                             std::stop_token stop = {});
} // namespace detail
} // namespace pf
