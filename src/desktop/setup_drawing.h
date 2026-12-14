#pragma once
#include "core/model.h"
#include <QLineF>
#include <QPointF>
#include <QRectF>
#include <QVector>
#include <optional>

class QPainter;

namespace pf::ui
{
inline constexpr double SetupTopMargin = 44, SetupBottomMargin = 60;
enum class SetupView { Fixture, FullPath };

struct SetupMapping
{
    double scale = 1;
    double zDirection = 1, zOffset = 0;
    QPointF origin;
    QRectF jawLabel;
    QLineF parameterIndicator;
    QRectF parameterLabel;
    QVector<QLineF> extensionLines;
    QVector<QLineF> cuttingPasses;
    QVector<QPair<QString, QLineF>> selectableEdges;
    QPointF map(double z, double radius) const
    {
        return origin + QPointF((zOffset + zDirection * z) * scale, -radius * scale);
    }
};
SetupMapping drawSetup(QPainter&, const QRectF&, const Parameters&, const Setup&, const QString& highlight = {},
                       SetupView mode = SetupView::Fixture, std::optional<SetupMapping> viewport = {},
                       const QStringList& surfaces = {}, const Calculations* result = nullptr);
SetupMapping fitSetup(const QRectF&, const Parameters&, const Setup&, SetupView mode = SetupView::Fixture,
                      bool commonFrame = false, const SetupMapping* previous = nullptr, const Calculations* result = nullptr);
} // namespace pf::ui
