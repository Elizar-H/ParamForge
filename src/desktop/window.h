#pragma once
#include "files/part_file.h"
#include "files/step_preview_protocol.h"
#include "inspection_view.h"
#include "part_view.h"
#include "process_view.h"
#include <QFrame>
#include <QFutureWatcher>
#include <QLabel>
#include <QMainWindow>
#include <QPushButton>
#include <QPointer>
#include <QTableWidget>
#include <QTimer>
#include <functional>
#include <memory>
#include <stop_token>

class QDialog;
class QProgressDialog;
namespace pf { class AnalyticMachiningGeometry; }

namespace pf::ui
{
class ProfileView;
class DocumentationView;
class NavigationSidebar;
class StepArcPreview;
class AnalyticStepView;
struct StepRead
{
    std::optional<PartFile> part;
    QString error;
    QJsonArray preview;
    std::optional<step_detail::StepAnalyticPreview> analyticPreview;
    std::optional<compute::MeridianProfile> analyticProfile;
    QByteArray analyticSourceStep;
    struct DraftEdit
    {
        compute::MeridianProfile profile;
        std::string filletId;
        double radius;
    };
    std::optional<DraftEdit> draftEdit;
    std::shared_ptr<const AnalyticMachiningGeometry> machiningGeometry;
};

// CAD verification can run while the widgets are being constructed.
struct InitialPart
{
    explicit InitialPart(const QString& file = {});
    QString path;
    std::stop_source stop;
    QFuture<StepRead> step;
};

class Window final : public QMainWindow
{
    Q_OBJECT
  public:
    explicit Window(QWidget* parent = nullptr);
    ~Window() override;
    const Parameters& parameters() const
    {
        return working;
    }
    const std::optional<Project>& currentProject() const
    {
        return project;
    }
    bool isReady() const
    {
        return documentOpen && rejectedStep.isEmpty() && project.has_value() &&
               invalidDraft.isEmpty() && project->parameters == working;
    }
    void setParameters(const Parameters&, bool modified = true);
    void editValue(const QString&, const QString&);
    void selectPage(int);
    void setController(const QString&);
    bool saveProject(const QString&);
    bool openProject(const QString&);
    bool openInitialPart(const InitialPart& part);
    bool openInitialPart(const QString& file = {}) { return openInitialPart(InitialPart(file)); }
    void selectMachiningSection(int);
    void selectDocumentationSection(int);
    bool exportTo(const QString&);
    void showExportResult();
    PartView* part;
    ProcessView* process;
    InspectionView* inspection;
    QPushButton* exportButton;
    ChoiceList* controller;
    QVector<QToolButton*> pageButtons;

  protected:
    void showEvent(QShowEvent*) override;
    void closeEvent(QCloseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void resizeEvent(QResizeEvent*) override;
#ifdef Q_OS_WIN
    bool nativeEvent(const QByteArray&, void*, qintptr*) override;
#endif
    bool eventFilter(QObject*, QEvent*) override;

  private:
    void updateMinimumSize();
    bool initialPositionSet = false;
    bool restoreSidebar = false;
    Parameters working;
    QList<Parameters> undoHistory, redoHistory;
    Parameters dragStart;
    QPointer<QWidget> typingIn;
    void recordEdit(const Parameters& before, bool liveInput = false);
    void replayEdit(bool redo);
    std::optional<Project> project;
    struct InvalidDraft
    {
        QString text, message;
    };
    QMap<QString, InvalidDraft> invalidDraft;
    QVector<Error> errors;
    QStackedWidget* pages;
    QWidget* startPage = nullptr;
    QLabel* startMessage = nullptr;
    QFrame* stepDropArea = nullptr;
    QLabel* dropTitle = nullptr;
    QLabel* stepDropFile = nullptr;
    bool handleFileDrop(QEvent*);
    bool openChosenFile(const QString& path, const QString& replacedRecent = {});
    void startStepImport(const InitialPart& input, const QString& replacedRecent = {});
    void finishStepImport(const QString& path, StepRead result, const QString& replacedRecent);
    bool acceptAnalyticDraft(const QString& path, const StepRead&);
    void showFileProgress(const QString& name, const QString& title, const QString& label);
    void startAnalyticCopy(const QString& title, const QString& path, const QString& success,
                           bool remember, std::function<void(std::stop_token)>);
    void cancelStepImport();
    void acceptStep(const QString& path, const Parameters& parameters, QByteArray source);
    QProgressDialog* stepProgress = nullptr;
    std::stop_source stepStop;
    QAction *saveAction = nullptr, *saveAsAction = nullptr, *stepExportAction = nullptr;
    bool documentOpen = false;
    void createStartPage(QAction* create, QAction* open);
    void showStartPage(const QString& message = {});
    bool hasUnsavedChanges() const;
    void updateDocumentActions();
    void setPartFile(const QString& path);
    NavigationSidebar* sidebar;
    int currentPage = 0, machiningSection = 0, documentationSection = 0;
    QList<int> sectionHistory;
    void followMachiningLink(int section);
    DocumentationView* documentation = nullptr;
    QWidget* dimensionsPane = nullptr;
    ProfileView* cardProfile = nullptr;
    PartView* cardPart = nullptr;
    void connectProfileEdits(ProfileView*);
    void connectPartEdits(PartView*);
    void openCardDimensions(const QString& sizeId, bool diameter);
    void closeCardDimensions();
    void renameCardSurface(const QString& surfaceId, const QString& name);
    QWidget *legacyMetadata, *profileMetadata = nullptr;
    void showSection();
    ProfileView *profilePart = nullptr, *profileProcess = nullptr;
    void createProfileViews();
    void selectPartSection(bool chamfers);
    bool chamferSection = false;
    QString rejectedStep;
    QWidget* rejectedPage = nullptr;
    QLabel* rejectedMessage = nullptr;
    void rejectStep(const QString& file, const StepRead& result);
    void dismissStepError();
    QWidget* rejectedPictures = nullptr;
    QLabel* rejectedGeometry = nullptr;
    StepArcPreview* rejectedAnalytic = nullptr;
    AnalyticStepView* rejectedProfile = nullptr;
    QToolButton* rejectedDiagnosticToggle = nullptr;
    QByteArray rejectedAnalyticSource;
    QString rejectedAnalyticPath;
    bool canSaveAnalyticDraft() const;
    bool canCopyAnalyticStep() const;
    struct AnalyticMachiningSession;
    std::shared_ptr<AnalyticMachiningSession> analyticMachining;
    QPointer<QDialog> analyticSettings;
    QPushButton* analyticSetupButton = nullptr;
    QPushButton* analyticInspectionButton = nullptr;
    QToolButton* analyticBackButton = nullptr;
    void beginAnalyticMachining(std::shared_ptr<const AnalyticMachiningGeometry>);
    void clearAnalyticMachining();
    void invalidateAnalyticMachining();
    void analyticGeometryChanged();
    void selectAnalyticController(const QString&);
    const Project* analyticMachiningProject() const;
    void openAnalyticSettings();
    void showAnalyticInspection();
    void returnToAnalyticModel();
    bool exportCurrentAnalyticMachining(const QString&);
    Parameters savedBase;
    QByteArray sourceStep;
    QMenu* recentMenu = nullptr;
    void installRecentMenu(QMenu* menu);
    void rememberPart(const QString& path);
    void openRecent(const QString& path);
    void showAllParts();
    void commitFocusedInput();
    bool storeProject(const QString& path);
    QString choosePartPath(bool variant);
    QPushButton* status = nullptr;
    QToolButton* statusToggle = nullptr;
    QFrame* statusDetails = nullptr;
    QLabel* statusDetailsTitle = nullptr;
    QTableWidget* statusDetailsTable = nullptr;
    QVector<Error> statusEntries;
    bool statusError = false;
    bool showingErrors = false;
    bool updatingStatusDetails = false;
    int statusOpenHeight = 0;
    QTimer generationTimer;
    QFutureWatcher<Generation> watcher;
    quint64 revision = 0, workerRevision = 0;
    bool loading = false, modified = false;
    bool interactiveDrag = false, modifiedBeforeDrag = false;
    QStringList exportedFiles;
    bool ensureReady();
    QString themePreference;
    void refresh();
    void schedule();
    void startGeneration();
    void generationFinished();
    void showErrors(const QVector<Error>&);
    void openProgramBlock(const QString& setup, const QString& surface, int line);
    void setStatusMessage(const QString&, bool error = false, const QVector<Error>& entries = {});
    void updateStatusDetails();
    void updateStatusLine();
    QVector<Error> currentErrors() const;
    void focusFirstProblem();
    void focusErrorField(const Error&);
    void editTolerance(const QString&, const QString&);
    void openDialog(bool stepOnly);
    void saveDialog(bool saveAs = false);
    void exportStepDialog();
    void exportDialog();
    bool chooseExportDirectory();
    bool confirmSave();
};
} // namespace pf::ui
