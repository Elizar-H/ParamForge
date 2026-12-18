#pragma once
#include "profile_measures.h"
#include <QLineF>
#include <QPainterPath>
#include <QWidget>
#include <limits>

namespace pf::ui
{
class ProfileSection final : public QWidget
{
    Q_OBJECT
  public:
    explicit ProfileSection(QWidget* parent = nullptr);
    void resetFit();
    void setDimensionMode(DimensionMode);
    void setToolbarSize(QSize controls)
    {
        pan.controls = controls;
        setContentsMargins(0, controls.height(), 0, 0);
        fitDirty = true;
        update();
    }
    void fitDimensions()
    {
        resetFit();
        pan.fitAll = pan.dimensions != DimensionMode::Hidden;
    }
    void setSurfacePicking(bool enabled);
    void setSurfaceTable(bool visible)
    {
        if (surfaceTable == visible)
            return;
        surfaceTable = visible;
        resetFit();
    }
    void showProfile(const TurningProfile&);
    bool selectionOnly() const { return detail == Detail::Compact || detail == Detail::ZoomedOut; }
    bool movingEdge() const { return dragging; }
    void setSelection(const QStringList& surfaces, const QString& sizeId = {}, bool diameter = false)
    {
        if (highlightedSurfaces != surfaces || selectedSize != sizeId || selectedDiameter != diameter)
        {
            highlightedSurfaces = surfaces;
            revealSelection |= selectedSize != sizeId || selectedDiameter != diameter;
            selectedSize = sizeId;
            selectedDiameter = diameter;
            selectionDirty = true;
            update();
        }
    }
    void showFixture(const Parameters& values, int setup, const QString& field = {},
                     const std::optional<Calculations>& preview = {})
    {
        if (setup != fixtureSide || (fixture && fixture->json().value("turning") != values.json().value("turning")))
        {
            hoveredFace.reset();
            pressedFace.reset();
        }
        fixture = setup >= 0 && hasProfile(values) ? std::optional<Parameters>(values) : std::nullopt;
        fixturePreview = preview;
        fixtureSide = setup;
        fixtureField = field;
        update();
    }
    void setFaceHints(const QString& left, const QString& right)
    {
        faceHints[0] = right;
        faceHints[1] = left;
    }
    void setShowTolerances(bool value)
    {
        if (tolerances == value)
            return;
        fitDirty = true;
        tolerances = value;
        update();
    }
    void setDragAllowed(bool allow)
    {
        dragAllowed = allow;
        if (!allow)
            cancelDrag();
    }
    QPointF projectPoint(double z, double r) const
    {
        return pan.toView(sheetPoint(z, r));
    }
    void chooseLengthLand(bool on, bool inner = false)
    {
        choosingLengthLand = on;
        choosingBore = inner;
        cancelDrag();
    }
    QLineF dimensionLine(const QString& id, bool diameter) const;
    QRectF dimensionBounds(const QString& id, bool diameter) const;
    double annotationScale() const { return pan.factor; }
  Q_SIGNALS:
    void fitAvailabilityChanged(bool needed);
    void firstEndPicked(bool left);
    void lengthLandPicked(const QString&);
    void surfacePicked(const QString& id, Qt::KeyboardModifiers modifiers = Qt::NoModifier);
    void dimensionRequested(const QString&, bool diameter);
    void backgroundClicked();
    void sizePreviewed(const TurningProfile&);
    void sizeCommitted(const QString&, bool diameter, double value);

  protected:
    bool event(QEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;

  private:
    struct Target
    {
        QString id;
        bool diameter = false;
        QLineF line;
        QRectF label;
        int side = 1;
        QLineF stroke{};
    };
    QString editTarget(const Target&) const;
    void layoutDimensions(const QFontMetrics&, const QVector<QPointF>& points, double span);
    void drawDetailHint(QPainter&) const;
    struct RadiusCallout
    {
        QString id, label;
        QPointF tip, elbow, end;
        QRectF box;
    };
    bool radiusFits(QRectF area) const;
    void layoutFillet(QVector<RadiusCallout>&, const QFontMetrics&, const QVector<PlacedDimension>&) const;
    void layoutBoreRadius(QVector<RadiusCallout>&, const QFontMetrics&, const QVector<PlacedDimension>&) const;
    QVector<SectionDimension> selectedMeasures(const QString& id, bool diameter) const;
    void layoutSelected(const QFontMetrics& fm, const QVector<QPointF>& points, bool keepFrame = false);
    TurningProfile profile, baseline;
    std::optional<Parameters> fixture;
    std::optional<Calculations> fixturePreview;
    int fixtureSide = 0;
    QString fixtureField, faceHints[2];
    QVector<QPair<bool, QLineF>> fixtureFaces;
    std::optional<bool> hoveredFace, pressedFace;
    std::optional<bool> fixtureFaceAt(QPointF p) const;
    QString pressedLand;
    QStringList highlightedSurfaces;
    QString selectedSize, hoveredSize;
    bool hoveredDiameter = false;
    bool selectedDiameter = false;
    QVector<Target> dimensions, edges;
    QVector<QPair<QString, QLineF>> selectableEdges;
    std::optional<Target> pressedDimension, edge;
    QPointF origin, down, lastDragPos;
    QSize fittedViewport;
    QVector<QPointF> fittedOutline;
    QVector<PlacedDimension> layoutMarks;
    QVector<DimensionLabel> commonLimits;
    enum class Detail { All, Nominals, Compact, ZoomedOut };
    Detail detail = Detail::All;
    QRectF hintArea;
    bool selectionDirty = false;
    MeasureGroups shared;
    SectionPan pan;
    bool revealSelection = false;
    double scale = 1;
    double dragPixelsPerMm = 1, zoomLimit = std::numeric_limits<double>::infinity();
    QPointF sheetPoint(double z, double r) const
    {
        return origin + QPointF(z * scale, -r * scale);
    }
    bool choosingLengthLand = false, choosingBore = false;
    bool pickingSurface = false;
    bool surfaceTable = false;
    bool dragging = false, retainView = false, fitDirty = true, dragAllowed = true, tolerances = true;
    QString landAt(QPointF, bool forLength = false) const;
    QString detailAt(QPointF, const std::optional<Target>&) const;
    QString surfaceAt(QPointF) const;
    std::optional<Target> dimensionAt(QPointF) const;
    std::optional<Target> edgeAt(QPointF) const;
    void dragTo(QPointF, Qt::KeyboardModifiers);
    void cancelDrag();
};
} // namespace pf::ui
