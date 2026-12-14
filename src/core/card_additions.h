#pragma once
#include "model.h"

namespace pf
{
// A manual route operation owns its instructions. An OK instruction belongs
// to one setup and follows a generated row. Neither introduces machine moves.
struct CardAddition
{
    QString id, after, setup, title, workplace;
    QStringList steps;
    bool route() const { return setup.isEmpty(); }
    QString key() const;
    QString content() const;
    bool operator==(const CardAddition&) const = default;
};

using CardAdditions = QVector<CardAddition>;
CardAdditions cardAdditions(const Parameters&);
QJsonArray encodeCardAdditions(const CardAdditions&);
QString checkCardAdditions(const QJsonValue& value);
// Codes in saved anchors and SurfaceCut are stable. Printed numbers shift by five
// for each preceding insertion, including in the setup and transition identifiers.
QString operationNumber(const Parameters&, const QString& base);
void updateOperations(Project&);
} // namespace pf
