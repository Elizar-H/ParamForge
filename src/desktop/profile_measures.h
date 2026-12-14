#pragma once
#include "core/turning_profile.h"
#include "section_dimensions.h"
#include <QHash>

namespace pf::ui
{
// Only the drawing shares callouts. Each land remains independently editable.
struct MeasureGroups
{
    QHash<QString, QString> diameters, lengths;
    QString displayed(const QString& id, bool diameter) const
    {
        return (diameter ? diameters : lengths).value(id, id);
    }
    bool hasAliases(const QString& id, bool diameter) const
    {
        return !(diameter ? diameters : lengths).key(id).isEmpty();
    }
    bool empty() const { return diameters.isEmpty() && lengths.isEmpty(); }
};
QVector<SectionDimension> profileMeasures(const TurningProfile&, MeasureGroups&, const QString& focus = {});
QString surfaceDimensions(const TurningProfile&, const Land&, bool showLimits);
QVector<DimensionLabel> collectCommonLimits(QVector<SectionDimension>&, const QFontMetrics&, QRectF header);
} // namespace pf::ui
