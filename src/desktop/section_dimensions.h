#pragma once
#include "drawing.h"
#include <QPainterPath>
#include <QSize>
#include <algorithm>
#include <limits>
#include <optional>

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
    // Extension lines may start at another segment of this same dimension.
    // Keep first/last on the original land for arrows inside the contour.
    struct Ends { double left, right; };
    std::optional<Ends> sharedEnds = {};
    double witnessX(bool right) const
    {
        if (sharedEnds)
            return right ? sharedEnds->right : sharedEnds->left;
        return right ? std::max(first.x(), last.x()) : std::min(first.x(), last.x());
    }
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
// Keep lettering at screen size unless the user requested the complete sheet.
// The sheet factor applies to the part, labels and hit areas together.
struct SectionPan
{
    QPointF offset;
    double factor = 1;
    QRectF page, extent;
    QSize controls;
    bool held = false, fitAll = false;
    DimensionMode dimensions = DimensionMode::Automatic;
    bool showAllDimensions() const { return fitAll || dimensions == DimensionMode::Always; }
    bool setDimensionMode(DimensionMode value)
    {
        if (dimensions == value)
            return false;
        dimensions = value;
        fitAll = false;
        return true;
    }
    static QRectF initialArea(QRectF area);
    bool manual() const { return referenceScale > 0.; }
    bool zoomedOut(double scale) const { return scale < referenceScale && !qFuzzyCompare(scale, referenceScale); }
    void reset();
    void recenter(QSize before, QSize after);
    static constexpr double readableSpan(int lineHeight) { return 15. * lineHeight; }
    QPointF toView(QPointF p) const { return p * factor + offset; }
    QPointF toSheet(QPointF p) const { return (p - offset) / factor; }
    QRectF toView(QRectF box) const { return {toView(box.topLeft()), box.size() * factor}; }
    void prepareZoom(QPointF origin, double& scale, double minimum);
    bool startPan(QPointF position);
    bool panTo(QPointF position, double scale);
    bool zoomAt(const QWheelEvent&, QPointF origin, double& scale);
    void apply(QPainter&) const;
    bool contains(QPointF point) const;
    void arrange(QRectF standard, QRectF aboveAxes, const QVector<PlacedDimension>& marks,
                 QSize viewport = {}, QRectF notes = {});
    void constrain();
    void reveal(QRectF caption);
    bool available() const;
  private:
    double referenceScale = 0;
    QPointF axesLimit, heldAt;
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
