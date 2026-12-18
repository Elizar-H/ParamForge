#pragma once
#include "compute/meridian_profile.h"
#include "core/model.h"
#include "core/turning_profile.h"
#include "controls.h"
#include "setup_drawing.h"
#include <QPointer>
#include <QLabel>
#include <QPlainTextEdit>
#include <QSet>
#include <QSplitter>
#include <memory>

namespace pf::ui
{
class CodeScrollBar;
class InspectionBar;
class MachiningTree;
class NcPlayback;
class TrajectoryCanvas;
enum class PathStage { Rough, Finish, Drill };
PathStage pathStage(const Transition&);
QString stageLabel(PathStage, bool chamfer = false);
QString groovePassHint(const Program&, const Transition&, int firstLine, int lastLine, double clearanceX);
QColor stageColor(PathStage);
QIcon strokeIcon(QColor color, bool dashed = false);
QIcon allItemsIcon();

// Both previews filter the same stages. Only the NC view can extend the scope
// beyond the selection to every transition in the setup.
class TrajectoryFilters final : public QWidget
{
  public:
    enum Scope { SelectedSurfaces, AllTransitions };
    TrajectoryFilters(Scope, QWidget* parent);
    void setStages(const QSet<PathStage>&);
    void bindCanvas(TrajectoryCanvas*);
    int inlineWidth(bool minimum) const;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

    QToolButton* all = nullptr;
    QMap<PathStage, QToolButton*> stageButtons;
    QToolButton* rapids;
    QAction* tip = nullptr;

  protected:
    void resizeEvent(QResizeEvent*) override;
    void changeEvent(QEvent*) override;

  private:
    static constexpr int minimumSample = 22, sampleWidth = 24, arrowWidth = 24, stackedWidth = 38;
    QWidget* scope = nullptr;
    QWidget* stages = new QWidget(this);
    MenuButton* dropdown = new MenuButton({}, this, MenuButton::KeepOpen);
    QIcon filterStack;
    int sampleCount() const;
    void arrange();
    void updateSymbols();
};

class TrajectoryCanvas final : public QWidget
{
    Q_OBJECT
  public:
    explicit TrajectoryCanvas(QWidget* parent = nullptr, WheelZoom = WheelZoom::WithCtrl);
    void setProgram(const Parameters&, const Program&,
                    std::shared_ptr<const compute::MeridianProfile> analyticNominal = {});
    void selectBlocks(const QSet<int>&, int activeFrame = 0, bool singlePass = false);
    bool hasContactPath() const;
    QString toolMarkerHint(int line) const;
    void showProgrammedTip(bool);
    void showRapids(bool);
    void showStage(PathStage, bool visible);
    int adjacentBlock(bool forward) const;
    bool visibleMove(const ParsedMove&) const;
    void showAll(bool);
    Part3D* createModel();
    void showModel(bool enabled);
    bool showingModel() const { return solid; }
    void fitSelection();
    FitButton* fitButton(QWidget* parent, const QString& name, bool selectionOnly);
    void clear();
    void resetDocument()
    {
        if (model)
            resetModel();
        resetView();
        clear();
    }
    void resetView();
    QPointF projectPoint(double z, double radius) const;
  Q_SIGNALS:
    void blockClicked(int line, Qt::KeyboardModifiers);
    void clearSelectionRequested();
    void surfacePicked(const QString& surface);

  protected:
    bool event(QEvent*) override;
    bool eventFilter(QObject*, QEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void resizeEvent(QResizeEvent*) override;

  private:
    struct Segment
    {
        QPointF a, b;
        int line, priority;
    };
    Parameters parameters;
    std::optional<Program> program;
    std::shared_ptr<const compute::MeridianProfile> analyticNominal;
    QRectF analyticArea() const;
    QTransform canvasProjection() const;
    void drawAnalyticSection(QPainter&, const QTransform&) const;
    int motionAt(QPointF) const;
    bool showMotionToolTip(QEvent*);
    QSet<int> selected;
    QVector<QPair<QString, QLineF>> selectableEdges;
    QHash<int, PathStage> blockStages;
    QSet<PathStage> hiddenStages;
    QVector<Segment> segments;
    Part3D* model = nullptr;
    bool solid = false;
    // Only vertices affected by the nose radius, keyed by their verified block.
    QHash<int, QPointF> contactPoints, contactCenters;
    std::optional<compute::MeridianArc> pathArc(const ParsedMove&, const ParsedMove&) const;
    QHash<int, ProfileTool> grooveTools; // T is unique within the project.
    const ProfileTool* grooveTool(int number) const;
    bool programmedTip = false;
    QPointF pathPoint(const ParsedMove&) const;
    void resetModel();
    void syncModel();
    QRectF zoomArea() const;
    QPointer<FitButton> focusPath;
    void refresh();
    void drawMoves(QPainter&, const QTransform&);
    void selectAt(QPointF, Qt::KeyboardModifiers);
    bool rapids = true, all = true, showDirections = false;
    int activeFrame = 0;
    const WheelZoom wheelZoom;
    std::optional<SetupMapping> view;
    QPointF lastMouse, pressPoint;
    Qt::MouseButton pressed = Qt::NoButton;
    bool panning = false;
    bool manualViewport = false;
    bool checkPartVisibility = false;
    bool partInView() const;
    SetupMapping fittedViewport() const;
    SetupMapping& viewport();
};
class InspectionView final : public QWidget
{
    Q_OBJECT
  public:
    explicit InspectionView(QWidget* parent = nullptr);
    void setProject(const Project&, std::shared_ptr<const compute::MeridianProfile> analyticNominal = {});
    void setPending(const QString& problem = {});
    void resetDocument();
    int setupIndex() const { return loadedSetup; }
    const QStringList& setupIds() const { return programIds; }
    void setSetup(int index);
    void selectSurface(const QString& setup, const QString& surface, int line = 0);
    void clearSelection();
    QSet<QString> selectedTransitions() const
    {
        return selected;
    }
    MachiningTree* manager;
    QPlainTextEdit* code;
    TrajectoryCanvas* trajectory;

  Q_SIGNALS:
    void cutRequested(const QString& setup, const QString& surface, int line, const QString& field);
    void programsChanged(const QStringList& ids, int index);
    void problemRequested();

  protected:
    void showEvent(QShowEvent*) override;
    bool eventFilter(QObject*, QEvent*) override;

  private:
    std::optional<Project> project;
    std::shared_ptr<const compute::MeridianProfile> analyticNominal;
    QSet<QString> selected;
    QLabel* programNotice;
    QString blockingProblem;
    InspectionBar* navigation;
    QAction* editCut;
    TrajectoryFilters* filters;
    bool showSetupPaths = true, showOtherPaths = false;
    bool& pathScope();
    QSet<int> passBlocks;
    NcPlayback* playback;
    QVector<int> playbackRows;
    bool advancing = false;
    bool playSelection = false;
    int commandRow = 0;
    void resetPlayback();
    void stepPlayback(bool forward);
    void stopPlayback();
    void moveCodeCursor(int physical);
    void chooseBranch(int setup, int row, const QSet<int>& blocks, const QSet<QString>& group);
    void syncManager();
    CodeScrollBar* codeScroll;
    bool updating = false, pending = true;
    int activeFrame = 0;
    int loadedSetup = -1;
    QStringList programIds;
    struct SetupState
    {
        QSet<QString> selected;
        int frame = 0;
        QSet<int> pass;
        int command = 0;
        std::optional<QPoint> codeScrollPosition;
    };
    QMap<QString, SetupState> stateBySetup;
    Splitter *workspace, *rightPane;
    std::optional<int> treeWidth, codeWidth;
    void arrangePanels();
    void rememberSetup();
    void loadSetup();
    const Transition* selectedStep() const;
    void selectTransitions(const QSet<QString>& ids, bool reveal = true);
    void highlightSelection();
    void updateSummary();
    void selectCodeFrame();
    enum class FrameSource { View, Code, Restore };
    void selectFrame(int line, bool keepSelection, FrameSource source = FrameSource::View);
};
} // namespace pf::ui
