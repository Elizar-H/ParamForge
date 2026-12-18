#pragma once
#include "controls.h"
#include "dimension_panel.h"
#include "parameter_row.h"
#include "part_3d.h"
#include "section_dimensions.h"
#include <QMap>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace pf::ui
{
class PartCanvas final : public QWidget
{
    Q_OBJECT
  public:
    explicit PartCanvas(QWidget* parent = nullptr);
    void setParameters(const Parameters&);
    QRectF dimensionBounds(const QString& key) const;
    QPointF projectPoint(double z, double radius) const;
    void setShowTolerances(bool);
    void setDimensionMode(DimensionMode);
    void setSelection(const QString& key, const QStringList& surfaces);
    void resetView();
    void setToolbarSize(QSize controls)
    {
        pan.controls = controls;
        setContentsMargins(0, controls.height(), 0, 0);
        layoutDirty = true;
        update();
    }
    void fitDimensions()
    {
        resetView();
        pan.fitAll = pan.dimensions != DimensionMode::Hidden;
    }
    QPointF edgePoint(const QString&, int side = 1) const;
    void setDragAllowed(bool allowed)
    {
        dragAllowed = allowed;
    }
    bool isDragging() const
    {
        return dragging && moved;
    }
  Q_SIGNALS:
    void fitAvailabilityChanged(bool needed);
    void dragStarted();
    void nominalDragged(const QString&, double);
    void editRequested(const QString&);
    void backgroundClicked();
    void dragFinished();
    void dragCancelled(const pf::Parameters&);

  protected:
    bool event(QEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;

  private:
    Parameters parameters, baseline;
    QMap<QString, QRectF> hits;
    QMap<QString, QLineF> dimensionLines;
    QPointF sheetPoint(double z, double radius) const;
    QString dimensionAt(QPointF) const;
    QString dragKey, pressedDimension;
    QString selectedSize, hoveredSize;
    QStringList highlightedSurfaces;
    QPointF down, lastDragPos;
    QSize fittedViewport;
    QVector<std::pair<QString, int>> candidates;
    QVector<std::pair<QString, int>> edgesAt(QPointF) const;
    double constrainedValue(const QString&, double, double) const;
    void dragTo(QPointF, Qt::KeyboardModifiers);
    int dragSide = 1;
    void keepView(bool centerLength = false);
    double scale = 1, originX = 0, originY = 0;
    double dragPixelsPerMm = 1;
    QVector<PlacedDimension> layoutMarks;
    SectionPan pan;
    bool layoutDirty = true, revealSelection = false;
    bool showTolerances = true;
    bool dragging = false, moved = false;
    bool dragAllowed = true;
};
class PartView final : public QWidget
{
    Q_OBJECT
  public:
    explicit PartView(QWidget* parent = nullptr);
    void setParameters(const Parameters&);
    void setErrors(const QVector<Error>&);
    void focusField(const QString&);
    void openDimension(const QString&);
    DimensionPanel* dimensionPanel() const { return sizePanel; }
    void closeDimension(bool restoreFocus = true)
    {
        sizePanel->closeEditor(restoreFocus);
    }
    const QVector<ParameterRow*>& rows() const
    {
        return sizePanel->rows();
    }
    DimensionPane* dimensionPane() const
    {
        return sizePanel->editor();
    }
    PartCanvas* canvas;
    Part3D* model;
    QStackedWidget* views;
  Q_SIGNALS:
    void dragStarted();
    void numberEdited(const QString&, const QString&);
    void designationEdited(const QString&, const QString&);
    void nominalDragged(const QString&, double);
    void dragFinished();
    void dragCancelled(const pf::Parameters&);
    void dimensionOpened();

  private:
    Parameters parameters, validParameters;
    DimensionPanel* sizePanel;
    DrawingToolbar* toolbar;
};
} // namespace pf::ui
