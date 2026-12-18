#pragma once
#include "core/model.h"
#include "drawing.h"
#include <QHash>
#include <QOpenGLBuffer>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLWidget>
#include <QQuaternion>
#include <QTimer>
#include <QVector3D>
#include <array>
#include <chrono>
#include <memory>
#include <optional>
#include <utility>

namespace pf::compute
{
class MeridianProfile;
}

namespace pf::ui
{
class ViewAxes
{
  public:
    struct Target
    {
        Qt::Axis axis;
        bool face;
        bool reverse;
        bool operator==(const Target&) const = default;
    };
    static constexpr int extent = 116;
    explicit ViewAxes(const QQuaternion& rotation = {}) { turn(rotation); }
    void turn(const QQuaternion& rotation);
    QPointF tip(Qt::Axis axis) const;
    std::optional<Target> hit(QPointF offset) const;
    QImage image(qreal scale, std::optional<Target> hovered = {}) const;

  private:
    QPolygonF face(int axis) const;
    std::array<QVector3D, 3> directions;
    std::array<Qt::Axis, 3> depthOrder{Qt::XAxis, Qt::YAxis, Qt::ZAxis};
};

class Part3D final : public QOpenGLWidget, protected QOpenGLFunctions
{
    Q_OBJECT
  public:
    explicit Part3D(QWidget* parent = nullptr, WheelZoom = WheelZoom::WithCtrl);
    ~Part3D() override;
    void setParameters(const Parameters&);
    void setHighlightedSurfaces(const QStringList&, const std::optional<Calculations>& drillPreview = {});
    void setSurfacePicking(bool enabled, bool wholeLand = false);
    void setSection(bool);
    void setSetupFlipped(bool);
    // Machine coordinates are already measured from the setup's working face.
    void setMachiningSetup(const Parameters&, bool flipped, const QRectF& travel);
    bool setAnalyticMachiningSetup(std::shared_ptr<const compute::MeridianProfile>, const QRectF& travel,
                                   bool flipped);
    void clearAnalyticMachiningSetup();
    QTransform setupProjection() const;
    void resetView();
    void fitView();
    void zoomToSetupArea(const QRectF&);
    static QString planeName(Qt::Axis normal);
    void alignToPlane(Qt::Axis normal, bool reverse = false);
    void setSnapEnabled(bool enabled) { snapEnabled = enabled; }
    QQuaternion viewRotation() const { return orientation; }
    QImage axisImage() const { return axes.image(devicePixelRatioF(), hoveredAxis); }
    QString surfaceAt(QPointF position) const;
  Q_SIGNALS:
    void surfacePicked(const QString& id, Qt::KeyboardModifiers modifiers = Qt::NoModifier);
    void backgroundClicked();
    void viewClicked(QPointF position, Qt::KeyboardModifiers modifiers);
    void drawMachiningOverlay(QPainter& painter, const QTransform& projection);

  protected:
    void initializeGL() override;
    void paintGL() override;
    void resizeGL(int, int) override;
    bool event(QEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void leaveEvent(QEvent*) override;
    void wheelEvent(QWheelEvent*) override;

  private:
    struct Vertex
    {
        QVector3D position, normal;
        float along = .5f;
    };
    Parameters parameters;
    struct AnalyticOutline;
    std::unique_ptr<const AnalyticOutline> analyticOutline;
    QStringList highlightedSurfaces;
    QMultiHash<QString, std::pair<int, int>> surfaceVertices;
    QHash<QString, QVector<QVector3D>> endRims;
    QVector<Vertex> pickMesh;
    bool pickingSurface = false, pickingLand = false;
    QOpenGLBuffer buffer;
    QOpenGLShaderProgram shader;
    const WheelZoom wheelZoom;
    QPointF pressMouse, pan;
    std::optional<QPointF> panStart;
    void finishPan();
    QQuaternion orientation, pressOrientation;
    ViewAxes axes;
    using Clock = std::chrono::steady_clock;
    struct Alignment
    {
        QQuaternion from, to;
        Clock::time_point lastFrame;
        float duration, elapsed = 0;
    };
    std::optional<Alignment> alignment;
    void animateTo(const QQuaternion& target);
    void advanceAlignment();
    std::optional<ViewAxes::Target> hoveredAxis, pressedAxis;
    bool snapEnabled = true;
    Clock::time_point interactiveDeadline;
    QTimer nextInteractiveFrame;
    int meshCount = 0;
    bool rotated = false;
    float zoom = 1;
    QVector3D rotationCenter;
    std::optional<QRectF> machiningTravel;
    std::optional<QRectF> analyticFitAfterRebuild;
    std::optional<Calculations> previewStock;
    double centerDistance = 0;
    float modelScale = 1;
    bool setupFlipped = false;
    bool checkSetupVisibility = false;
    bool setupInView() const;
    bool section = false, dirty = true, ready = false;
    void rebuild();
    void setRotation(const QQuaternion& rotation);
    std::optional<ViewAxes::Target> axisAt(QPointF position) const;
    void hoverAxis(std::optional<ViewAxes::Target> axis);
    QMatrix4x4 viewProjection() const;
    void updateInteractiveView();
};
} // namespace pf::ui
