#pragma once
#include <QColor>
#include <QLineF>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>

class QPainter;
class QPainterPath;
class QFontMetrics;
class QWheelEvent;

namespace pf::ui
{
enum class WheelZoom { WithCtrl, Direct };
double wheelZoomSteps(const QWheelEvent&, WheelZoom = WheelZoom::WithCtrl);

// Screen drawing at Qt's reference 96 logical pixels per inch (10 mm and 7 mm on paper).
inline constexpr double DimensionContourGap = 38;
inline constexpr double DimensionRowGap = 27;
inline constexpr double WorkOriginArm = 13;
inline constexpr double DimensionTextGap = 6;
enum class DimensionMode { Automatic, Always, Hidden };
enum class DeviationLayout { Stacked, Range, Drawing };
QString toleranceText(double lower, double upper, DeviationLayout layout = DeviationLayout::Stacked);
void drawWorkOrigin(QPainter&, QPointF);
void drawAxisArrow(QPainter&, QPointF from, QPointF end, QColor);
QRectF drawCoordinateAxes(QPainter&, QSize viewport, double zDirection = 1);
QPointF partAxesOrigin(QSize viewport, double zDirection = 1);
QRectF dimensionSheetArea(QSize viewport, double sheetScale, const QFontMetrics&, double zDirection = 1,
                          int toolbarHeight = 0, bool aboveAxes = false);
QRectF drawingViewport(const QPainter&);
double sectionHatchPitch(QSizeF projectedSection);
void drawHatching(QPainter&, const QPainterPath&, QPointF origin, double pitch, const QColor& color = {},
                  double width = .7);
enum class DimensionEmphasis { Normal, Hovered, Selected };
constexpr DimensionEmphasis dimensionEmphasis(bool selected, bool hovered)
{
    return selected ? DimensionEmphasis::Selected : hovered ? DimensionEmphasis::Hovered : DimensionEmphasis::Normal;
}
struct DimensionLabel
{
    QRectF bounds;
    QString nominal;
    double lower, upper, deviationWidth;
    bool diameter;
    DimensionEmphasis emphasis = DimensionEmphasis::Normal;
};
DimensionLabel measureDimensionLabel(const QFontMetrics&, double nominal, double lower, double upper, bool diameter,
                                     bool showTolerances);
QLineF fullDiameterLine(QLineF measured, const QRectF& label);
void drawDimensionLabel(QPainter&, const DimensionLabel&);
void drawCenterLine(QPainter&, QPointF, QPointF, double scale);
void drawDeviation(QPainter&, const QRectF&, double lower, double upper, const QColor&, bool onDrawing = false);
void drawDimensionArrow(QPainter&, QPointF from, QPointF to, bool bothEnds = true, double headLength = 10,
                        bool inside = false);
} // namespace pf::ui
