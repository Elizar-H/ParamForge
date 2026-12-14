#pragma once
#include "core/tooling.h"
#include "core/turning_profile.h"
#include <QHash>
#include <QLineF>
#include <QWidget>
#include <algorithm>
#include <optional>

namespace pf::ui
{
class ToolSketch final : public QWidget
{
  public:
    enum Measure
    {
        None,
        Nose,
        Opening,
        Reach,
        Width,
        Length,
        Overhang,
        Grip,
        Diameter,
        PointAngle,
        Offset
    };
    explicit ToolSketch(QWidget* parent, Qt::Orientation orientation = Qt::Horizontal);
    QSize sizeHint() const override
    {
        return vertical ? QSize(174, 324) : QSize(260, std::clamp(172, minimumHeight(), maximumHeight()));
    }
    void setTool(const ProfileTool&);
    void setMountedBar(const BoringTool&, double overhang, double grip);
    void watchField(QWidget*, Measure);
    QRectF labelRect(Measure measure) const
    {
        return positions.value(measure).label;
    }

  protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void leaveEvent(QEvent*) override;

  private:
    const bool vertical;
    ProfileTool tool{};
    struct Mount
    {
        BoringTool bar;
        double overhang, grip;
    };
    std::optional<Mount> mounting;
    QHash<QWidget*, Measure> measures;
    struct Position
    {
        QRectF label;
        QLineF line;
    };
    QHash<Measure, Position> positions;
    Measure active = None;
    Measure hovered = None;
    Measure measureAt(QPointF) const;
    void hover(Measure);
};
} // namespace pf::ui
