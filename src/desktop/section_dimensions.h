#pragma once
#include "drawing.h"
#include <QPainterPath>
#include <QSize>
#include <limits>

namespace pf::ui
{
enum class SectionMeasure { OuterDiameter, BoreDiameter, OuterLength, BoreLength, TotalLength, Chamfer, ChamferRadial, Pitch };

// Endpoints are in model millimetres, with X increasing to the right of the sheet
// and positive radius above the centreline. A diameter spans its cylindrical land.
struct SectionDimension
{
    QString id;
    SectionMeasure kind;
    QPointF first, last;
    double nominal, lower, upper;
    bool visible = true; // Hidden diameters still participate in calculating the extension lines.
    QString callout = {}; // Optional text in place of the nominal value, before its deviations.
};
struct PlacedDimension
{
    QString id;
    DimensionLabel text;
    QRectF caption;
    QLineF line;
    QVector<QLineF> extensions;
    bool boreDepth = false;
    bool radialLength = false;
    bool insideArrows() const { return line.length() >= (radialLength ? 24 : 12); }
    // Include the continuation under an offset number and the tails of outside arrows.
    QLineF stroke() const;
};
struct SectionFrame
{
    double factor = 1, scale = 1;
    QPointF origin;
};
// The normal view keeps labels at UI size. In overview mode the entire
// sheet, including the hit areas, uses the same transform.
struct SectionPan
{
    QPointF offset, heldAt;
    QRectF page, extent;
    QSize controls;
    bool held = false, fitAll = false;
    double arrange(QRectF standard, QRectF aboveAxes, const QVector<PlacedDimension>& marks,
                   QSize viewport = {}, QRectF notes = {});
    void constrain();
    void reveal(QRectF caption);
    bool available() const;
};
class SectionDimensions
{
  public:
    SectionDimensions(const QVector<SectionDimension>&, const QFontMetrics&, bool tolerances,
                      const QVector<QPointF>& halfOutline = {}, QVector<QLineF> projectedEdges = {}, bool local = false);
    SectionFrame fit(QRectF available, double maxScale = std::numeric_limits<double>::infinity(),
                     bool centerContour = false, QSize viewport = {}) const;
    bool fits(const SectionFrame&, QRectF available) const;
    QVector<PlacedDimension> place(const SectionFrame&, QRectF* extent = nullptr, QSize viewport = {},
                                   double dragStartLength = 0) const;
  private:
    struct Entry
    {
        SectionDimension dimension;
        DimensionLabel text;
        QSizeF caption;
        bool leftOpen = true, rightOpen = true;
        int marginSide = -1; // Hollow sections place each diameter in a specific margin.
    };
    QVector<Entry> entries;
    QVector<qsizetype> diameterOrder;
    QVector<QPointF> boreSection;
    QVector<QLineF> boreProjections;
    QRectF model;
    double labelHeight;
};
struct SectionLinework
{
    QPainterPath contour, projections, hovered, selected;
    double contourWidth = 1.5, projectionWidth = 1.3;
};
void paintSectionDimensions(QPainter&, const QVector<PlacedDimension>&, const QPainterPath& material,
                            const SectionLinework&, QLineF axis, double scale);
} // namespace pf::ui
