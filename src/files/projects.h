#pragma once
#include "core/model.h"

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
} // namespace pf
