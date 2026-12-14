#pragma once
#include "model.h"

namespace pf
{
struct CardBinding
{
    QString key, label, value;
    QString sizeId = {}; // Drawing dimension (profile surface or sleeve parameter).
    bool diameter = false;
    QString surfaceId = {}; // Physical surface that owns the display name.
};
struct CardFragment
{
    QString text, key, prefix, suffix;
    QString source() const;
};
QVector<CardFragment> cardFragments(const QString& source);
struct CardRow
{
    QString key, card, operation, label, defaultText, source, text, error;
    bool edited = false, needsReview = false;
    QString transition, bindingPrefix;
    QString additionId, workplace;
    QString setupKey; // Stable side for instructions attached to an OK row.
};
struct CardDocument
{
    QVector<CardRow> rows;
    QVector<CardBinding> bindings;
};
CardDocument cardDocument(const Project&);
QJsonObject cardOverrides(const Parameters&);
void setCardOverride(Parameters&, const QString& key, const QString& source);
void resetCardOverride(Parameters&, const QString& key);
QString cardDimensionKey(const QString& surfaceOrKey, bool diameter, bool profile);
} // namespace pf
