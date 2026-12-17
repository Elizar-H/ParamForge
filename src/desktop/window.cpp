#include "window.h"
#include "navigation_sidebar.h"
#include "dimension_panel.h"
#include "controls.h"
#include "core/engine.h"
#include "core/geometry.h"
#include "core/tolerances.h"
#include "dimension_pane.h"
#include "documentation_view.h"
#include "core/documentation.h"
#include "core/card_additions.h"
#include "files/projects.h"
#include "files/step_import.h"
#include "numeric_edit.h"
#include "profile_view.h"
#include "part_3d.h"
#include "tool_pages.h"
#include "tool_catalog.h"
#include "theme.h"
#include <QActionGroup>
#include <QApplication>
#include <QAbstractSpinBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainterPath>
#include <QPixmap>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QScreen>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStyle>
#include <QStyleHints>
#include <QStylePainter>
#include <QVBoxLayout>
#include <QWindow>
#include <QtConcurrent>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif
#include <algorithm>
#include <cmath>

namespace pf::ui
{
namespace
{
QIcon statusIcon(bool error, bool pending)
{
    const auto makeIcon = [](const QColor& color, bool error, bool pending = false)
    {
        QIcon icon;
        for (const double scale : {1., 1.25, 1.5, 2., 3., 4.})
        {
            QPixmap pixmap(qRound(18 * scale), qRound(18 * scale));
            pixmap.setDevicePixelRatio(scale);
            pixmap.fill(Qt::transparent);
            QPainter painter(&pixmap);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            if (!error)
            {
                painter.drawEllipse(QPointF(9, 9), 7, 7);
                if (pending)
                    painter.drawPolyline(QPolygonF{{9, 5}, {9, 9}, {12, 10.5}});
                else
                    painter.drawPolyline(QPolygonF{{5.5, 9}, {8, 11.5}, {12.5, 6.5}});
                painter.end();
                icon.addPixmap(pixmap);
                continue;
            }
            QPainterPath outline;
            outline.moveTo(9, 2);
            outline.lineTo(16.3, 15.4);
            outline.lineTo(1.7, 15.4);
            outline.closeSubpath();
            painter.drawPath(outline);
            painter.drawLine(QPointF(9, 6.5), QPointF(9, 10.5));
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            painter.drawEllipse(QPointF(9, 12.8), .8, .8);
            painter.end();
            icon.addPixmap(pixmap);
        }
        return icon;
    };
    static const QIcon light = makeIcon(QColor("#d32f2f"), true);
    static const QIcon night = makeIcon(QColor("#ef4444"), true);
    static const QIcon ok = makeIcon(QColor("#626262"), false);
    static const QIcon okNight = makeIcon(QColor("#aaaaaa"), false);
    static const QIcon clock = makeIcon(QColor("#626262"), false, true);
    static const QIcon clockNight = makeIcon(QColor("#aaaaaa"), false, true);
    if (error)
        return dark() ? night : light;
    return pending ? (dark() ? clockNight : clock) : (dark() ? okNight : ok);
}
class AccentMenu final : public QMenu
{
  public:
    explicit AccentMenu(QWidget* parent) : QMenu("Цвет выделения", parent)
    {
        setObjectName("accentMenu");
        auto* options = new QActionGroup(this);
        for (const auto accent : {Accent::Navi, Accent::Orange})
        {
            auto* action = addAction(accent == Accent::Navi ? tr("Синий") : tr("Оранжевый"));
            action->setData(static_cast<int>(accent));
            action->setCheckable(true);
            action->setChecked(accent == accentPreference());
            options->addAction(action);
        }
        connect(options, &QActionGroup::triggered, this, [](QAction* action)
                { setAccentPreference(static_cast<Accent>(action->data().toInt())); });
        connect(this, &QMenu::aboutToShow, this, [this]
        {
            for (auto* action : actions())
                action->setChecked(action->data().toInt() == static_cast<int>(accentPreference()));
        });
    }

  protected:
    void paintEvent(QPaintEvent* event) override
    {
        QMenu::paintEvent(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        for (auto* action : actions())
        {
            const auto row = actionGeometry(action);
            painter.setBrush(accentSwatch(static_cast<Accent>(action->data().toInt()), dark()));
            painter.drawEllipse(QPointF(row.right() - 13, QRectF(row).center().y()), 4.5, 4.5);
        }
    }
};
class StatusToggle final : public QToolButton
{
  public:
    using QToolButton::QToolButton;

    QSize sizeHint() const override
    {
        const int rail = SidebarRailWidth + 1 - 2 * SidebarControlInset;
        return {std::max(rail, contentWidth() + 2), SidebarControlSize};
    }

  protected:
    void paintEvent(QPaintEvent* event) override
    {
        if (icon().isNull())
            return QToolButton::paintEvent(event);
        QStyleOptionToolButton option;
        initStyleOption(&option);
        option.icon = {};
        option.text.clear();
        QStylePainter painter(this);
        painter.drawComplexControl(QStyle::CC_ToolButton, option);
        // Centre the icon and the count together under the navigation rail.
        const int left = (width() - contentWidth()) / 2;
        const int side = iconSide();
        icon().paint(&painter, QRect(left, (height() - side) / 2, side, side));
        painter.drawItemText(rect().adjusted(left + side + Gap, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter,
                             option.palette, isEnabled(), text(), QPalette::ButtonText);
    }

  private:
    static constexpr int Gap = 2;
    int iconSide() const { return text().size() > 1 ? 14 : iconSize().width(); }
    int contentWidth() const
    {
        return iconSide() + (text().isEmpty() ? 0 : Gap + fontMetrics().horizontalAdvance(text()));
    }
};

// The split between the document and its drawing must not move when the list opens.
class CardDrawingPane final : public QWidget
{
  public:
    using QWidget::QWidget;

    QToolButton* attach(QWidget* view, DimensionPanel* list)
    {
        panel = list;
        auto* host = new QHBoxLayout(this);
        host->setContentsMargins(0, 0, 0, 0);
        host->addWidget(view);
        columns = static_cast<QBoxLayout*>(view->layout());
        columns->setSpacing(0);
        tab = new SelectionButton(this);
        tab->setText(tr("Размеры"));
        tab->setAccessibleName(tr("Размеры детали, мм"));
        tab->setObjectName("cardDimensionsTab");
        tab->setProperty("persistentText", true);
        tab->setCursor(Qt::PointingHandCursor);
        setMinimumWidth(panel->minimumWidth());
        return tab;
    }

  protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        if (!tab)
            return;
        const bool stacked = width() < panel->minimumWidth() + 260;
        columns->setDirection(stacked ? QBoxLayout::BottomToTop : QBoxLayout::LeftToRight);
        columns->setStretchFactor(panel, stacked ? 1 : 0);
        tab->setGeometry(QRect(QPoint(PanelInset, PanelInset), tab->sizeHint()));
        panel->useCardLayout(stacked, tab->height());
        tab->raise();
    }

  private:
    DimensionPanel* panel = nullptr;
    QBoxLayout* columns = nullptr;
    QToolButton* tab = nullptr;
};

} // namespace
Window::Window(QWidget* parent) : QMainWindow(parent)
{
    setObjectName("ParamForgeMainWindow");
    setAcceptDrops(true);
    setWindowTitle("ParamForge");
    setWindowIcon(QIcon(":/paramforge/paramforge.ico"));

    auto root = new QWidget(this);
    auto layout = new QGridLayout(root);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    setCentralWidget(root);
    sidebar = new NavigationSidebar(root);
    layout->addWidget(sidebar, 0, 0, 2, 1);
    layout->addWidget(sidebar->dimensionHost(), 0, 1);
    layout->setRowStretch(0, 1);
    layout->setColumnStretch(2, 1);
    pageButtons = sidebar->pageButtons;
    auto* fileButton = sidebar->fileButton;
    fileButton->setFocusPolicy(Qt::StrongFocus);
    fileButton->installEventFilter(this);
    fileButton->setPopupMode(QToolButton::InstantPopup);
    auto fileMenu = new QMenu(fileButton);
    fileMenu->setObjectName("fileMenu");
    fileMenu->installEventFilter(this);
    fileButton->setMenu(fileMenu);
    auto* create = fileMenu->addAction("Новая деталь из STEP…");
    auto* open = fileMenu->addAction("Открыть деталь…");
    create->setShortcut(QKeySequence::New);
    open->setShortcut(QKeySequence::Open);
    connect(create, &QAction::triggered, this, [this] { openDialog(true); });
    connect(open, &QAction::triggered, this, [this] { openDialog(false); });
    installRecentMenu(fileMenu);
    fileMenu->addSeparator();
    saveAction = fileMenu->addAction("Сохранить");
    saveAsAction = fileMenu->addAction("Сохранить как…");
    saveAction->setObjectName("saveProject");
    saveAsAction->setObjectName("saveProjectAs");
    saveAction->setShortcut(QKeySequence::Save);
    saveAsAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S));
    addActions({create, open, saveAction, saveAsAction});
    connect(saveAction, &QAction::triggered, this, [this] { saveDialog(); });
    connect(saveAsAction, &QAction::triggered, this, [this] { saveDialog(true); });
    fileMenu->addSeparator();
    stepExportAction = fileMenu->addAction("Экспорт модели в STEP…");
    stepExportAction->setObjectName("exportStep");
    connect(stepExportAction, &QAction::triggered, this, &Window::exportStepDialog);
    auto exportFolder = fileMenu->addAction("Папка комплектов…");
    exportFolder->setObjectName("exportDirectory");
    connect(exportFolder, &QAction::triggered, this, [this] { chooseExportDirectory(); });
    fileMenu->addSeparator();

    controller = new ChoiceList(this);
    controller->setObjectName("controller");
    controller->setProperty("popupAbove", true);
    controller->addItem("AxiOMA", "axioma");
    controller->addItem("SINUMERIK", "sinumerik840dsl");
    controller->setAccessibleName("Система ЧПУ");
    controller->setToolTip("Система ЧПУ");
    controller->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    const auto describeController = [this] {
        controller->setToolTip(tr("Система ЧПУ · %1").arg(controller->currentText()));
    };
    connect(controller, &ChoiceList::currentTextChanged, this, describeController);
    describeController();

    exportButton = new QPushButton("Выпустить комплект", this);
    exportButton->setObjectName("export");
    exportButton->setToolTip("Выпустить документы и управляющие программы");

    auto* settingsMenu = fileMenu->addMenu("Настройки");
    settingsMenu->setObjectName("settingsMenu");
    auto* fontMenu = settingsMenu->addMenu("Размер текста");
    fontMenu->setObjectName("fontSizeMenu");
    auto* sizes = new QActionGroup(fontMenu);
    const int currentFontSize = interfaceFontSize();
    for (const auto& [points, label] : QVector<std::pair<int, QString>>{
             {9, "Мелкий (9 пт)"}, {10, "Средний (10 пт)"}, {11, "Крупный (11 пт)"}})
    {
        auto* action = fontMenu->addAction(label);
        action->setObjectName("interfaceFont" + QString::number(points));
        action->setData(points);
        action->setCheckable(true);
        action->setChecked(points == currentFontSize);
        sizes->addAction(action);
    }
    connect(sizes, &QActionGroup::triggered, this, [](QAction* action) { setInterfaceFontSize(action->data().toInt()); });
    connect(fontMenu, &QMenu::aboutToShow, this, [sizes]
    {
        const int points = interfaceFontSize();
        for (auto* action : sizes->actions())
            action->setChecked(action->data().toInt() == points);
    });
    auto theme = settingsMenu->addMenu("Тема");
    theme->setObjectName("themeMenu");
    theme->installEventFilter(this);
    settingsMenu->addMenu(new AccentMenu(settingsMenu));
    settingsMenu->addSeparator();
    auto* libraryAction = settingsMenu->addAction(tr("Библиотека инструментов…"));
    libraryAction->setObjectName("manageToolLibrary");
    connect(libraryAction, &QAction::triggered, this, [this]
    {
        const auto tools = documentOpen && hasProfile(working) ? profileOf(working).tools : QList<ProfileTool>{};
        ToolCatalog::manage(this, tools);
        for (auto* catalog : findChildren<ToolCatalog*>())
            catalog->reload();
    });
    fileMenu->addSeparator();
    connect(fileMenu->addAction("Выход"), &QAction::triggered, this, &QWidget::close);
    themePreference = QSettings().value("appearance/theme", "system").toString();
    auto themes = new QActionGroup(this);
    for (const auto& option :
         QVector<std::pair<QString, QString>>{{"Как в системе", "system"}, {"Светлая", "light"}, {"Тёмная", "dark"}})
    {
        auto action = theme->addAction(option.first);
        action->setCheckable(true);
        action->setChecked(themePreference == option.second);
        themes->addAction(action);
        connect(action, &QAction::triggered, this,
                [this, value = option.second]
                {
                    themePreference = value;
                    applyTheme(value);
                    for (auto widget : findChildren<QWidget*>())
                        widget->update();
                });
    }
    pages = new QStackedWidget(root);
    // Hidden process and documentation pages can have a wider size hint than the current drawing.
    pages->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    pages->setMinimumSize(0, 0);
    part = new PartView(pages);
    sidebar->mountDimensions(part->dimensionPanel());
    process = new ProcessView(pages);
    inspection = new InspectionView(pages);
    connect(process->programTools, &ProgramTools::programRequested, this, &Window::openProgramBlock);
    connect(inspection, &InspectionView::programsChanged, this, [this](const QStringList& ids, int index)
    {
        if (analyticMachining || hasProfile(working) || index < 0)
            return;
        if (index < ids.size())
            process->setupChoice->setCurrentIndex(index);
    });
    connect(process->setupChoice, &SetupSelector::currentIndexChanged, this, [this](int choice)
    {
        if (!analyticMachining && !hasProfile(working))
            inspection->setSetup(choice);
    });
    pages->addWidget(part);
    pages->addWidget(process);
    pages->addWidget(inspection);
    legacyMetadata = process->takeMetadataPage();
    pages->addWidget(legacyMetadata);
    documentation = new DocumentationView(pages);
    pages->addWidget(documentation);
    connect(documentation, &DocumentationView::dimensionsRequested, this, &Window::openCardDimensions);
    connect(documentation, &DocumentationView::surfacesChanged, this, [this](const QStringList& surfaces)
    {
        if (cardProfile)
            cardProfile->showCardSurfaces(surfaces);
        if (cardPart)
        {
            cardPart->canvas->setSelection({}, surfaces);
            cardPart->model->setHighlightedSurfaces(surfaces);
        }
    });
    connect(inspection, &InspectionView::problemRequested, this, &Window::focusFirstProblem);
    connect(documentation, &DocumentationView::problemsRequested, this, [this]
    {
        if (errors.isEmpty())
            return;
        statusToggle->setChecked(true);
        statusDetailsTable->setCurrentCell(0, 1);
        if (errors.size() == 1 && !errors.first().field.isEmpty())
            focusErrorField(errors.first());
        else
            statusDetailsTable->setFocus(Qt::OtherFocusReason);
    });
    connect(documentation, &DocumentationView::draftChanged, this, &Window::updateDocumentActions);
    connect(documentation, &DocumentationView::renameRequested, this, &Window::renameCardSurface);
    const auto refreshCards = [this]
    {
        modified = true;
        updateDocumentActions();
        if (project)
        {
            project->parameters = working;
            documentation->setProject(*project);
        }
    };
    connect(documentation, &DocumentationView::additionsEdited, this, [this, refreshCards](const QJsonArray& additions)
    {
        const auto previous = working;
        working.set("cardAdditions", additions);
        recordEdit(previous);
        // Changing a setup number affects both program names and all transition
        // references. Publish those and the cards together, before selecting the new row.
        if (project && (operationNumber(working, "010") != project->programs.first().setupId ||
                        operationNumber(working, "020") != project->programs.last().setupId))
        {
            ++revision;
            modified = true;
            refresh();
            updateDocumentActions();
            ensureReady();
            return;
        }
        if (project)
        {
            project->parameters = working;
            updateOperations(*project);
        }
        refreshCards();
    });
    connect(documentation, &DocumentationView::overrideEdited, this,
            [this, refreshCards](const QString& key, const QString& source)
            {
                const auto previous = working;
                setCardOverride(working, key, source);
                recordEdit(previous);
                refreshCards();
            });
    connect(documentation, &DocumentationView::overrideReset, this, [this, refreshCards](const QString& key)
    {
        const auto previous = working;
        resetCardOverride(working, key);
        recordEdit(previous);
        refreshCards();
    });
    connect(documentation, &DocumentationView::overridesReset, this, [this, refreshCards](const QStringList& keys) {
        const auto previous = working;
        for (const auto& key : keys) resetCardOverride(working, key);
        recordEdit(previous);
        refreshCards();
    });
    createStartPage(create, open);
    layout->addWidget(pages, 0, 2);
    // Overlay the return arrow on the drawing so a closed list takes no space.
    layout->addWidget(sidebar->expandDimensions, 0, 2, Qt::AlignLeft | Qt::AlignTop);
    sidebar->expandDimensions->raise();
    layout->addWidget(stepDropArea, 0, 2);
    auto messageBar = new QWidget(this);
    messageBar->setObjectName("statusRow");
    messageBar->setAttribute(Qt::WA_StyledBackground);
    messageBar->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    messageBar->setMinimumWidth(0);
    messageBar->setFixedHeight(SidebarBandHeight);
    auto messageLayout = new QHBoxLayout(messageBar);
    messageLayout->setContentsMargins(SidebarControlInset, SidebarControlInset, 21, SidebarControlInset);
    messageLayout->setSpacing(6);
    statusToggle = new StatusToggle(messageBar);
    statusToggle->setObjectName("statusDetailsToggle");
    statusToggle->setCheckable(true);
    statusToggle->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    statusToggle->setIconSize(QSize(18, 18));
    statusToggle->setCursor(Qt::PointingHandCursor);
    messageLayout->addWidget(statusToggle);
    status = new ElidedButton(messageBar);
    status->setFlat(true);
    status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    status->setMinimumWidth(0);
    status->setObjectName("validationStatus");
    messageLayout->addWidget(status, 1);
    messageLayout->addStretch();
    messageLayout->addWidget(sidebar->backButton);
    analyticBackButton = new QToolButton(messageBar);
    analyticBackButton->setObjectName("arcMachiningBack");
    analyticBackButton->setText(tr("←  К модели STEP"));
    analyticBackButton->setToolTip(tr("К модели STEP (Alt+←)"));
    analyticBackButton->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Left));
    analyticBackButton->hide();
    messageLayout->addWidget(analyticBackButton);
    connect(analyticBackButton, &QToolButton::clicked, this, &Window::returnToAnalyticModel);
    messageLayout->addWidget(controller);
    messageLayout->addWidget(exportButton);
    connect(status, &QPushButton::clicked, statusToggle, &QToolButton::click);
    layout->addWidget(messageBar, 2, 0, 1, 3);
    addPanelDivider(messageBar, Qt::TopEdge);
    statusDetails = new QFrame(root);
    statusDetails->setObjectName("statusDetails");
    auto detailsLayout = new QVBoxLayout(statusDetails);
    detailsLayout->setContentsMargins(8, 8, 16, 8);
    detailsLayout->setSpacing(6);
    statusDetailsTitle = new QLabel(statusDetails);
    statusDetailsTitle->setObjectName("statusDetailsTitle");
    statusDetailsTitle->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto titleFont = statusDetailsTitle->font();
    titleFont.setBold(true);
    statusDetailsTitle->setFont(titleFont);
    detailsLayout->addWidget(statusDetailsTitle);
    statusDetailsTable = new QTableWidget(0, 3, statusDetails);
    statusDetailsTable->setObjectName("statusDetailsTable");
    statusDetailsTable->setItemDelegate(new ItemDelegate(statusDetailsTable));
    statusDetailsTable->setAccessibleName("Сообщения");
    statusDetailsTable->setFrameShape(QFrame::NoFrame);
    statusDetailsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    statusDetailsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    statusDetailsTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    statusDetailsTable->setWordWrap(true);
    statusDetailsTable->setTextElideMode(Qt::ElideNone);
    statusDetailsTable->setShowGrid(false);
    statusDetailsTable->setAlternatingRowColors(true);
    statusDetailsTable->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    statusDetailsTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    statusDetailsTable->verticalHeader()->setMinimumSectionSize(1);
    statusDetailsTable->verticalHeader()->hide();
    statusDetailsTable->horizontalHeader()->hide();
    statusDetailsTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    statusDetailsTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    statusDetailsTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
    statusDetailsTable->setColumnWidth(0, 36);
    detailsLayout->addWidget(statusDetailsTable, 1);
    layout->addWidget(statusDetails, 1, 1, 1, 2);
    addPanelDivider(statusDetails, Qt::TopEdge);
    statusDetails->hide();
    root->installEventFilter(this);
    messageBar->installEventFilter(this);
    status->installEventFilter(this);
    statusToggle->installEventFilter(this);
    statusDetailsTable->installEventFilter(this);
    connect(statusToggle, &QToolButton::toggled, this, &Window::updateStatusDetails);
    const auto activateStatusRow = [this](int row, int)
    {
        if (!statusDetails->isVisible() || row < 0 || row >= statusEntries.size())
            return;
        const auto entry = statusEntries[row];
        if (!entry.field.isEmpty())
            focusErrorField(entry);
    };
    connect(statusDetailsTable, &QTableWidget::cellClicked, this, activateStatusRow);
    connect(statusDetailsTable, &QTableWidget::cellActivated, this, activateStatusRow);
    auto* grip = new ResizeGrip(root);
    grip->setObjectName("windowResizeGrip");
    layout->addWidget(grip, 0, 2, 3, 1, Qt::AlignBottom | Qt::AlignRight);
    connect(sidebar, &NavigationSidebar::sectionRequested, this, [this](NavigationSidebar::Group group, int section)
    {
        switch (group)
        {
        case NavigationSidebar::Part:
            selectPartSection(section == 1);
            break;
        case NavigationSidebar::Technology:
            selectMachiningSection(section + 1);
            break;
        case NavigationSidebar::Programs:
            selectMachiningSection(0);
            break;
        case NavigationSidebar::Documents:
            selectDocumentationSection(section);
            break;
        }
    });
    connect(sidebar->backButton, &QToolButton::clicked, this, [this]
    {
        if (!sectionHistory.isEmpty())
            followMachiningLink(sectionHistory.constLast());
    });
    connect(sidebar, &NavigationSidebar::layoutChanged, this, &Window::updateStatusDetails);
    connect(controller, &ChoiceList::currentIndexChanged, this,
            [this]
            {
                if (!loading)
                    setController(controller->currentData().toString());
            });
    connect(exportButton, &QPushButton::clicked, this, &Window::exportDialog);
    connectPartEdits(part);
    connect(process, &ProcessView::valueEdited, this, &Window::editValue);
    connect(process, &ProcessView::stockResetRequested, this,
            [this]
            {
                if (loading)
                    return;
                const auto previous = working;
                working.set("autoStock", true);
                working.set("autoBlankLength", true);
                working.set("autoBlankOverhang", true);
                for (const auto& key : {"stockDiameter", "stockBore", "blankLength", "blankOverhang", "trimAllowance",
                                        "frontFacingAllowance", "cutoffWidth"})
                {
                    invalidDraft.remove(key);
                    if (QString(key).endsWith("Allowance"))
                        working.set(key, Parameters().n(key));
                }
                modified = true;
                try
                {
                    working = resolveStock(working);
                }
                catch (const std::exception&)
                {
                }
                recordEdit(previous);
                refresh();
                schedule();
            });
    generationTimer.setSingleShot(true);
    generationTimer.setInterval(120);
    connect(&generationTimer, &QTimer::timeout, this, &Window::startGeneration);
    connect(&watcher, &QFutureWatcher<Generation>::finished, this, &Window::generationFinished);
    connect(qApp->styleHints(), &QStyleHints::colorSchemeChanged, this,
            [this]
            {
                if (themePreference == "system")
                    QTimer::singleShot(0, this,
                                       [this]
                                       {
                                           applyTheme(themePreference);
                                           update();
                                       });
            });
    auto* undo = new QShortcut(QKeySequence::Undo, this);
    auto* redo = new QShortcut(QKeySequence::Redo, this);
    redo->setKeys({QKeySequence(Qt::CTRL | Qt::Key_Y), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z)});
    connect(undo, &QShortcut::activated, this, [this] { replayEdit(false); });
    connect(redo, &QShortcut::activated, this, [this] { replayEdit(true); });
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget* previous, QWidget* current)
    {
        if (previous == typingIn)
            typingIn.clear();
        // Qt editors claim Undo even after Enter cleared their own text history.
        if (current && current->window() == this &&
            (qobject_cast<QAbstractSpinBox*>(current) || qobject_cast<QLineEdit*>(current)))
            current->installEventFilter(this);
    });
    auto exportShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_E), this);
    connect(exportShortcut, &QShortcut::activated, this, &Window::exportDialog);
    const auto available = screen()->availableGeometry();
    resize(std::min(1280, available.width() - 40), std::min(820, available.height() - 60));
    showStartPage();
}
void Window::updateMinimumSize()
{
    if (auto* display = screen())
    {
        const auto available = display->availableGeometry().size();
        // Windows counts invisible resize borders as well as the frame Qt
        // reports. Leave room for them on either half of the work area.
        constexpr int borderAllowance = 24;
        const int half = available.width() / 2 - borderAllowance;
        const int unit = std::clamp(half / 16, 608 / 16, 1280 / 16);
        // On scaled displays a half-width window is tall and narrow. Keep
        // enough height for the pass list and the editors below the toolbar.
        const QSize outer(16 * unit, std::max(522, 9 * unit));
        const auto frame = windowHandle() ? windowHandle()->frameMargins() : QMargins{};
        const QSize chrome(frame.left() + frame.right(), frame.top() + frame.bottom());
        setMinimumSize(outer.boundedTo(available) - chrome);
    }
}
void Window::showEvent(QShowEvent* event)
{
    QMainWindow::showEvent(event);
    updateMinimumSize();
    if (!initialPositionSet)
    {
        initialPositionSet = true;
        // A window opened on the other monitor can still have the primary
        // screen's title bar metrics until Windows finishes showing it.
        QTimer::singleShot(0, this, [this]
        {
            updateMinimumSize();
            if (isMaximized() || isFullScreen() || isMinimized())
                return;
            const auto room = screen()->availableGeometry();
            const auto frame = frameGeometry();
            const auto origin = frame.topLeft();
            const QPoint fitted(std::clamp(origin.x(), room.left(), room.left() + std::max(0, room.width() - frame.width())),
                                std::clamp(origin.y(), room.top(), room.top() + std::max(0, room.height() - frame.height())));
            if (origin != fitted)
                move(fitted);
        });
    }
    // Handle Explorer drops before a text editor or list under the pointer can consume the URL.
    windowHandle()->installEventFilter(this);
    // The new monitor's caption height is available after the DPI change.
    connect(windowHandle(), &QWindow::screenChanged, this, &Window::updateMinimumSize,
            Qt::ConnectionType(Qt::QueuedConnection | Qt::UniqueConnection));
}
Window::~Window()
{
    // QWidget releases the focused number field after the undo history has been destroyed.
    QObject::disconnect(qApp, &QApplication::focusChanged, this, nullptr);
    closeCardDimensions();
    cancelStepImport();
    clearAnalyticMachining();
    // QWidget hides its children after the document and generation state are gone.
    // Releasing focus or a drag grab at that point can still emit edits from a child.
    for (auto* child : findChildren<QObject*>())
        QObject::disconnect(child, nullptr, this, nullptr);
    generationTimer.stop();
    watcher.waitForFinished();
}
void Window::connectPartEdits(PartView* view)
{
    connect(view, &PartView::numberEdited, this, &Window::editValue);
    connect(view, &PartView::designationEdited, this, &Window::editTolerance);
    connect(view, &PartView::dimensionOpened, this, &Window::refresh);
    connect(view, &PartView::dragStarted, this,
            [this]
            {
                dragStart = working;
                interactiveDrag = true;
                modifiedBeforeDrag = modified;
                generationTimer.stop();
                // Discard any result for the pre-drag geometry before the
                // first mouse move can be overwritten by its worker.
                ++revision;
                project.reset();
                inspection->setPending();
                documentation->setPending();
            });
    connect(view, &PartView::nominalDragged, this,
            [this, view](const QString& key, double value)
            {
                working.set(key, value);
                working = resolveTolerances(working);
                modified = true;
                view->canvas->setParameters(working);
                auto* panel = view->dimensionPanel();
                if (auto* row = panel->row(key))
                {
                    row->setParameters(working);
                    if (panel->editingRow() == row && panel->editor())
                        panel->editor()->nominal->setText(localized(value));
                }
            });
    connect(view, &PartView::dragFinished, this,
            [this]
            {
                interactiveDrag = false;
                working = resolveStock(working);
                recordEdit(dragStart);
                refresh();
                schedule();
                if (generationTimer.isActive())
                {
                    generationTimer.stop();
                    startGeneration();
                }
            });
    connect(view, &PartView::dragCancelled, this,
            [this](const Parameters& p)
            {
                interactiveDrag = false;
                working = p;
                modified = modifiedBeforeDrag;
                refresh();
                schedule();
            });
}

void Window::closeCardDimensions()
{
    if (!dimensionsPane)
        return;
    if (cardProfile)
        disconnect(cardProfile, nullptr, this, nullptr);
    if (cardPart)
        disconnect(cardPart, nullptr, this, nullptr);
    cardPart = nullptr;
    cardProfile = nullptr;
    documentation->setDimensionsWidget(nullptr);
    dimensionsPane->deleteLater();
    dimensionsPane = nullptr;
}

void Window::openCardDimensions(const QString& sizeId, bool diameter)
{
    if (dimensionsPane && sizeId.isEmpty())
    {
        closeCardDimensions();
        return;
    }
    if (!dimensionsPane)
    {
        auto* pane = new CardDrawingPane(documentation);
        dimensionsPane = pane;
        pane->setObjectName("cardDimensionsPane");
        if (hasProfile(working))
        {
            cardProfile = new ProfileView(false, pane);
            cardProfile->setObjectName("cardProfile");
            cardProfile->setParameters(working);
            for (auto it = invalidDraft.cbegin(); it != invalidDraft.cend(); ++it)
                cardProfile->setDimensionDraft(it.key(), it->text, true);
            connectProfileEdits(cardProfile);
        }
        else
        {
            cardPart = new PartView(pane);
            connectPartEdits(cardPart);
            refresh();
            cardPart->setErrors(errors);
        }
        auto* panel = cardProfile ? cardProfile->dimensionPanel() : cardPart->dimensionPanel();
        auto* view = cardProfile ? static_cast<QWidget*>(cardProfile) : cardPart;
        auto* tab = pane->attach(view, panel);
        const auto sync = [panel, tab](bool visible)
        {
            panel->setVisible(visible);
            tab->setChecked(visible);
            tab->setToolTip(visible ? tr("Скрыть размеры") : tr("Показать размеры"));
        };
        sync(false);
        connect(panel, &DimensionPanel::visibilityRequested, pane, sync);
        if (cardProfile)
            connect(cardProfile, &ProfileView::partSectionRequested, pane, [sync](bool chamfers) { sync(!chamfers); });
        connect(tab, &QToolButton::clicked, pane, [profile = cardProfile, panel](bool checked) {
            if (profile)
                profile->showChamfers(false);
            Q_EMIT panel->visibilityRequested(checked);
        });
        documentation->setDimensionsWidget(pane);
    }
    if (!sizeId.isEmpty())
    {
        auto* panel = cardProfile ? cardProfile->dimensionPanel() : cardPart->dimensionPanel();
        Q_EMIT panel->visibilityRequested(true);
        if (cardProfile)
            cardProfile->showDrawingSize(sizeId, diameter);
        else
        {
            cardPart->views->setCurrentIndex(0);
            cardPart->openDimension(sizeId);
        }
    }
}

void Window::renameCardSurface(const QString& id, const QString& name)
{
    const auto previous = working;
    if (hasProfile(working))
    {
        auto profile = profileOf(working);
        if (id == "face.left")
            profile.leftFaceName = name;
        else if (id == "face.right")
            profile.rightFaceName = name;
        else
        {
            for (auto* chain : {&profile.outer, &profile.inner})
                for (auto& land : *chain)
                    if (land.id == id)
                        land.name = name;
        }
        working.set("turning", profile.json());
    }
    else
    {
        auto names = working.json().value("surfaceNames").toObject();
        if (name.isEmpty())
            names.remove(id);
        else
            names.insert(id, name);
        working.set("surfaceNames", names);
    }
    recordEdit(previous);
    modified = true;
    refresh();
    schedule();
}

void Window::openProgramBlock(const QString& setup, const QString& surface, int line)
{
    if (!isReady())
        return;
    inspection->selectSurface(setup, surface, line);
    followMachiningLink(0);
    inspection->setFocus(Qt::OtherFocusReason);
}

void Window::createProfileViews()
{
    if (profilePart)
        return;
    profilePart = new ProfileView(false, pages);
    connect(profilePart, &ProfileView::partSectionRequested, this, &Window::selectPartSection);
    sidebar->mountDimensions(profilePart->dimensionPanel());
    profileProcess = new ProfileView(true, pages);
    profileProcess->bindSurfaceEdits(profilePart);
    connect(profileProcess, &ProfileView::toolsRequested, this, [this] { followMachiningLink(2); });
    connect(profileProcess, &ProfileView::drillingRequested, this, [this]
    {
        followMachiningLink(3);
        profileProcess->selectCut("drill");
    });
    connect(profileProcess, &ProfileView::problemRequested, this, &Window::focusFirstProblem);
    connect(profileProcess, &ProfileView::programRequested, this, &Window::openProgramBlock);
    connect(inspection, &InspectionView::cutRequested, this,
            [this](const QString& setup, const QString& surface, int line, const QString& field)
            {
                if (!isReady() || !hasProfile(working))
                    return;
                followMachiningLink(3);
                profileProcess->editCut(setup, surface, line, field);
            });
    profileMetadata = profileProcess->takeMetadataPage();
    pages->addWidget(profileMetadata);
    for (auto* view : {profilePart, profileProcess})
    {
        pages->addWidget(view);
        connectProfileEdits(view);
    }
}

void Window::connectProfileEdits(ProfileView* view)
{
    connect(view, &ProfileView::draftChanged, this,
            [this, view](const QString& key, const QString& text, const QString& message)
            {
                if (message.isEmpty())
                    invalidDraft.remove(key);
                else
                    invalidDraft[key] = {text, message};
                for (auto* other : {profilePart, profileProcess, cardProfile})
                    if (other && other != view)
                        other->setDimensionDraft(key, text, !message.isEmpty());
                modified = true;
                schedule();
            });
    connect(view, &ProfileView::changed, this,
            [this, view](const Parameters& p)
            {
                if (loading)
                    return;
                const auto previous = working;
                working = p;
                for (const auto* key : {"cardOverrides", "cardAdditions"})
                    working.set(key, previous.json().value(key));
                recordEdit(previous, true);
                modified = true;
                for (auto* other : {profilePart, profileProcess, cardProfile})
                    if (other && other != view)
                        other->setParameters(working);
                schedule();
            });
}
void Window::selectPage(int index)
{
    if (!documentOpen || !rejectedStep.isEmpty())
        return;
    if (index < 0 || index >= 3)
        return;
    sectionHistory.clear();
    if (index == 1)
        machiningSection = 0;
    if (index == 0)
        chamferSection = false;
    currentPage = index;
    showSection();
}
void Window::selectPartSection(bool chamfers)
{
    currentPage = 0;
    chamferSection = chamfers && profilePart && profilePart->hasChamfers();
    showSection();
    if (!chamferSection && profilePart && hasProfile(working))
        Q_EMIT profilePart->dimensionPanel()->visibilityRequested(true);
}
void Window::followMachiningLink(int section)
{
    if (currentPage != 1 || section == machiningSection)
        return;
    if (sectionHistory.contains(section))
        sectionHistory.resize(sectionHistory.indexOf(section));
    else
        sectionHistory.append(machiningSection);
    machiningSection = section;
    showSection();
}
void Window::selectMachiningSection(int section)
{
    if (section < 0 || section > 3 || !documentOpen || !rejectedStep.isEmpty())
        return;
    sectionHistory.clear();
    currentPage = 1;
    machiningSection = section;
    showSection();
}
void Window::selectDocumentationSection(int section)
{
    if (section < 0 || section > 2 || !documentOpen || !rejectedStep.isEmpty())
        return;
    currentPage = 2;
    documentationSection = section;
    showSection();
}
void Window::showSection()
{
    if (!documentOpen || !rejectedStep.isEmpty())
        return;
    if (currentPage == 0)
        closeCardDimensions();
    const bool profile = hasProfile(working);
    if (profile)
        createProfileViews();
    const bool nc = currentPage == 1, docs = currentPage == 2;
    if (!nc)
        sectionHistory.clear();
    sidebar->setReturnSection(sectionHistory.isEmpty() ? -1 : sectionHistory.constLast());
    const auto group = nc ? (machiningSection == 0 ? NavigationSidebar::Programs : NavigationSidebar::Technology)
                          : docs ? NavigationSidebar::Documents : NavigationSidebar::Part;
    const int section = nc ? (machiningSection == 0 ? inspection->setupIndex() : machiningSection - 1)
                           : docs ? documentationSection : int(chamferSection && profile);
    sidebar->setCurrent(group, section, profile ? profilePart->dimensionPanel() : part->dimensionPanel());
    if (nc)
    {
        if (machiningSection == 0)
            pages->setCurrentWidget(inspection);
        else if (profile)
        {
            profileProcess->setSection(section);
            pages->setCurrentWidget(profileProcess);
        }
        else
        {
            process->setSection(section);
            pages->setCurrentWidget(process);
        }
    }
    else if (docs && documentationSection == 2)
        pages->setCurrentWidget(profile ? profileMetadata : legacyMetadata);
    else if (docs)
    {
        documentation->setCard(documentationSection);
        pages->setCurrentWidget(documentation);
    }
    else
    {
        if (profile)
            profilePart->showChamfers(chamferSection);
        pages->setCurrentWidget(profile ? static_cast<QWidget*>(profilePart) : part);
    }
    updateStatusLine();
}
void Window::refresh()
{
    loading = true;
    if (hasProfile(working))
    {
        createProfileViews();
        profilePart->setParameters(working);
        sidebar->setChamfersAvailable(profilePart->hasChamfers());
        profileProcess->setParameters(working);
        if (cardProfile)
            cardProfile->setParameters(working);
        controller->setCurrentIndex(controller->findData(working.s("controller")));
        loading = false;
        return;
    }
    sidebar->setChamfersAvailable(false);
    if (cardPart)
        cardPart->setParameters(working);
    part->setParameters(working);
    if (!interactiveDrag)
        process->setParameters(working);
    controller->setCurrentIndex(controller->findData(working.s("controller")));
    for (auto row : process->rows)
        if (invalidDraft.contains(row->key) && row->input->text() != invalidDraft[row->key].text)
            row->input->setText(invalidDraft[row->key].text);
    for (auto* view : {part, cardPart})
    {
        if (!view)
            continue;
        for (auto row : view->rows())
            if (invalidDraft.contains(row->key))
                row->dimensionValue->setNominalText(invalidDraft[row->key].text);
        if (view->dimensionPane())
            for (auto i = invalidDraft.cbegin(); i != invalidDraft.cend(); ++i)
                view->dimensionPane()->setDraftText(i.key(), i.value().text);
        view->canvas->setDragAllowed(invalidDraft.isEmpty() && drawablePart(working));
    }
    loading = false;
}
void Window::setParameters(const Parameters& p, bool value)
{
    closeCardDimensions();
    documentation->clear();
    auto next = resolveStock(p);
    clearAnalyticMachining();
    rejectedStep.clear();
    documentOpen = true;
    updateDocumentActions();
    part->closeDimension(false);
    if (auto focused = QApplication::focusWidget(); focused && isAncestorOf(focused))
        focused->clearFocus();
    undoHistory.clear();
    redoHistory.clear();
    typingIn.clear();
    working = std::move(next);
    invalidDraft.clear();
    if (profilePart)
    {
        profilePart->clearDrafts();
        profileProcess->clearDrafts();
    }
    inspection->resetDocument();
    process->programTools->selectUse({}, {});
    process->setupChoice->setCurrentIndex(0);
    process->diagram->resetView();
    part->model->resetView();
    modified = value;
    refresh();
    selectPage(currentPage);
    sidebar->showDimensions(true);
    part->canvas->resetView();
    schedule();
}
void Window::editValue(const QString& key, const QString& text)
{
    if (loading)
        return;
    const auto previous = working;
    modified = true;
    if (key == "gripLength")
    {
        working.set("autoBlankLength", true);
        invalidDraft.remove("blankLength");
    }
    if (key == "chuckClearance")
    {
        working.set("autoBlankOverhang", true);
        invalidDraft.remove("blankOverhang");
    }
    for (const auto& dimension : dimensions())
        if (key == dimension.lower || key == dimension.upper)
            working.set(dimension.designation, "");
    const auto expected = schema()["defaults"].toObject().value(key);
    if (expected.isBool() || key == "autoStockDiameter" || key == "autoStockBore")
    {
        working.set(key, text == "true");
        invalidDraft.remove(key);
        if (text == "true")
            for (const QString& stockKey : {QStringLiteral("stockDiameter"), QStringLiteral("stockBore"),
                                            QStringLiteral("blankLength"), QStringLiteral("blankOverhang")})
                if (stockAutoFlag(stockKey) == key)
                    invalidDraft.remove(stockKey);
    }
    else if (expected.isString())
    {
        working.set(key, text);
        invalidDraft.remove(key);
        if (key == "boringTool" && text != "custom")
        {
            working.set("boringOverhang", text == "a40t" ? 140 : 125);
            working.set("boringClamp", text == "a40t" ? 160 : 128);
            invalidDraft.remove("boringOverhang");
            invalidDraft.remove("boringClamp");
            for (auto draft = invalidDraft.begin(); draft != invalidDraft.end();)
                if (draft.key().startsWith("customBoring"))
                    draft = invalidDraft.erase(draft);
                else
                    ++draft;
        }
    }
    else
    {
        const auto trimmed = text.trimmed();
        const auto normalized = QString(trimmed).replace(',', '.');
        bool parsed = false;
        const auto value = normalized.toDouble(&parsed);
        static const QRegularExpression pattern("^[+-]?(?:[0-9]+(?:[.,][0-9]+)?|[.,][0-9]+)$");
        const auto& f = field(key);
        const int precision = key.endsWith("Deviation") ? 4 : 3;
        QString problem;
        if (!pattern.match(trimmed).hasMatch() || !parsed || !std::isfinite(value))
            problem = f.label + ": введите число.";
        else if (value < f.minimum || value > f.maximum)
            problem = f.label + ": диапазон " + localized(f.minimum) + "…" + localized(f.maximum) + " " + f.unit + ".";
        else if (std::abs(value - roundTo(value, precision)) > 1e-10)
            problem = f.label + (precision == 4 ? ": не более четырёх знаков после запятой."
                                                : ": не более трёх знаков после запятой.");
        if (!problem.isEmpty())
        {
            invalidDraft[key] = {text, problem};
            refresh();
            schedule();
            return;
        }
        invalidDraft.remove(key);
        const auto autoMode = stockAutoFlag(key);
        if (!autoMode.isEmpty() && value != working.n(key))
            working.set(autoMode, false);
        working.set(key, value);
        for (const auto& d : dimensions())
            if (key == d.lower || key == d.upper)
                working.set(d.designation, "");
    }
    try
    {
        working = resolveStock(working);
    }
    catch (const std::exception&)
    {
    }
    recordEdit(previous, true);
    refresh();
    schedule();
}
void Window::editTolerance(const QString& key, const QString& designation)
{
    const auto& descriptor = dimension(key);
    if (working.s(descriptor.designation) == designation && !invalidDraft.contains(descriptor.lower) &&
        !invalidDraft.contains(descriptor.upper))
        return;
    try
    {
        const auto previous = working;
        working = setTolerance(working, key, designation);
        recordEdit(previous);
        invalidDraft.remove(descriptor.lower);
        invalidDraft.remove(descriptor.upper);
        modified = true;
        refresh();
        schedule();
    }
    catch (const std::exception& e)
    {
        showErrors({{key, QString::fromUtf8(e.what())}});
    }
}
void Window::setController(const QString& value)
{
    if (analyticMachining)
    {
        selectAnalyticController(value);
        return;
    }
    if (working.s("controller") == value)
        return;
    const auto previous = working;
    working.set("controller", value);
    recordEdit(previous);
    modified = true;
    refresh();
    schedule();
}
void Window::showErrors(const QVector<Error>& value)
{
    errors = value;
    process->programTools->setProject(errors.isEmpty() && isReady() && !hasProfile(working) ? &*project : nullptr,
                                   !errors.isEmpty());
    if (profileProcess)
        profileProcess->setPasses(errors.isEmpty() && isReady() && hasProfile(working) ? &*project : nullptr,
                                  errors.isEmpty() ? QString{} : errors.first().message);
    if (!errors.isEmpty())
    {
        inspection->setPending(errors.first().message);
        documentation->setPending(errors.size());
    }
    part->setErrors(errors);
    if (cardPart)
        cardPart->setErrors(errors);
    process->setErrors(errors);
    setStatusMessage(errors.isEmpty() ? QString() : errors.first().message, !errors.isEmpty(), errors);
}
void Window::setStatusMessage(const QString& message, bool error, const QVector<Error>& entries)
{
    statusError = error;
    statusEntries = entries;
    if (statusEntries.isEmpty() && !message.isEmpty())
        statusEntries.append(Error{{}, message});
    status->setText(message);
    status->setToolTip(message);
    status->setProperty("error", error);
    status->style()->unpolish(status);
    status->style()->polish(status);
    updateStatusDetails();
}
void Window::updateStatusLine()
{
    // Keep the count and the list available. Do not repeat the same diagnostic
    // under the drawing when it already has a direct link to the field.
    const bool shownAbove = statusError && !errors.isEmpty() && status->text() == errors.first().message &&
        (pages->currentWidget() == inspection ||
         (profileProcess && pages->currentWidget() == profileProcess && machiningSection == 3));
    status->setVisible(!status->text().isEmpty() && !shownAbove && !(statusError && statusToggle->isChecked()));
}
void Window::updateStatusDetails()
{
    if (!statusDetails || updatingStatusDetails)
        return;
    QScopedValueRollback updating(updatingStatusDetails, true);
    // An empty preliminary check is not a successful NC calculation.
    const bool pending = documentOpen && !statusError && rejectedStep.isEmpty() && !isReady();
    if (showingErrors && !statusError && !pending)
        statusToggle->setChecked(false);
    const bool expanded = statusToggle->isChecked();
    showingErrors = expanded && (statusError || (showingErrors && pending));
    const bool hasMessage = !status->text().isEmpty();
    status->parentWidget()->setVisible(documentOpen || analyticMachining || hasMessage);
    updateStatusLine();
    statusToggle->setVisible(analyticMachining ? (analyticMachiningProject() || hasMessage) : (documentOpen || hasMessage));
    statusToggle->setProperty("errorCount", statusError ? statusEntries.size() : 0);
    statusToggle->setText(pending || (!statusError && hasMessage)
                              ? QString{} : QString::number(statusError ? statusEntries.size() : 0));
    statusToggle->setIcon(statusIcon(statusError, pending));
    const auto title = statusError ? tr("Ошибки: %1").arg(statusEntries.size())
                       : pending ? tr("Идёт проверка") : tr("Ошибок нет");
    const auto action = title + (expanded ? tr(". Свернуть список") : tr(". Открыть список"));
    statusToggle->setAccessibleName(action);
    statusToggle->setToolTip(action);
    statusDetailsTitle->setText(title);
    statusDetailsTable->setVisible(hasMessage);
    statusDetailsTable->setColumnHidden(0, !statusError);
    const auto pick = tr("Выбрать оправку…");
    const bool holders = std::any_of(statusEntries.cbegin(), statusEntries.cend(),
                                     [](const Error& entry) { return !entry.affectedBores.isEmpty(); });
    statusDetailsTable->setColumnHidden(2, !holders);
    if (holders)
        statusDetailsTable->setColumnWidth(2, statusDetailsTable->fontMetrics().horizontalAdvance(pick) + 24);
    statusDetailsTable->setRowCount(statusEntries.size());
    for (int row = 0; row < statusEntries.size(); ++row)
    {
        const auto& entry = statusEntries[row];
        auto message = entry.message;
        QString label;
        for (const auto& f : fields())
            if (f.key == entry.field)
                label = f.label;
        for (const auto& item : schema()["cardFields"].toArray())
            if (item.toObject()["key"].toString() == entry.field)
                label = item.toObject()["label"].toString();
        if (!label.isEmpty() && !entry.message.startsWith(label))
            message = label + ": " + message;
        for (int column = 0; column < 3; ++column)
        {
            auto item = statusDetailsTable->item(row, column);
            if (!item)
            {
                item = new QTableWidgetItem;
                item->setTextAlignment((column == 0 ? Qt::AlignHCenter : Qt::AlignLeft) | Qt::AlignTop);
                statusDetailsTable->setItem(row, column, item);
            }
            const auto text = column == 0 ? QString::number(row + 1) : column == 1 ? message :
                              entry.affectedBores.isEmpty() ? QString{} : pick;
            if (column == 2)
                item->setForeground(accentColor());
            if (item->text() != text)
                item->setText(text);
            item->setToolTip(column == 2 ? text : message.toHtmlEscaped());
        }
    }
    statusDetails->setVisible(expanded);
    if (!expanded)
    {
        statusOpenHeight = 0;
        return;
    }
    const auto metrics = statusDetailsTable->fontMetrics();
    const int textMargin = 3 + statusDetailsTable->style()->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr,
                                                                        statusDetailsTable) + 1;
    const auto margins = statusDetails->layout()->contentsMargins() + statusDetails->contentsMargins();
    // During a sidebar toggle the table header still has the previous width until the next layout pass.
    const int textWidth = centralWidget()->contentsRect().width() - sidebar->width() - margins.left() -
                          margins.right() - statusDetailsTable->columnWidth(0) - statusDetailsTable->columnWidth(2) - 2 * textMargin;
    const auto fitRows = [&](int width)
    {
        for (int row = 0; row < statusDetailsTable->rowCount(); ++row)
        {
            const auto text = statusDetailsTable->item(row, 1)->text();
            int height = metrics.height();
            if (text.contains('\n') || metrics.horizontalAdvance(text) > width)
                height = metrics.boundingRect(QRect(0, 0, std::max(1, width), QWIDGETSIZE_MAX), Qt::TextWordWrap, text).height();
            statusDetailsTable->setRowHeight(row, height + 4);
        }
    };
    fitRows(textWidth);
    const int maximum = std::min(180, std::max(1, centralWidget()->height() / 3));
    const int header = statusDetailsTitle->sizeHint().height() + statusDetails->layout()->spacing() +
                       margins.top() + margins.bottom();
    // Keep the panel stable during input. A manually opened empty list needs only its title.
    if (!hasMessage && !showingErrors)
        statusOpenHeight = SidebarBandHeight;
    else if (!statusOpenHeight || statusOpenHeight <= header)
        statusOpenHeight = header + std::max(metrics.height() + 4, statusDetailsTable->verticalHeader()->length()) + 2;
    const int height = std::min(maximum, statusOpenHeight);
    if (statusDetailsTable->verticalHeader()->length() > height - header)
        fitRows(textWidth - statusDetailsTable->verticalScrollBar()->sizeHint().width());
    if (statusDetails->minimumHeight() != height)
    {
        statusDetails->setFixedHeight(height);
        centralWidget()->layout()->activate();
    }
}
QVector<Error> Window::currentErrors() const
{
    QVector<Error> value;
    for (auto i = invalidDraft.cbegin(); i != invalidDraft.cend(); ++i)
        value.append({i.key(), i.value().message});
    for (const auto& error : validate(working))
        if (!invalidDraft.contains(error.field))
            value.append(error);
    return value;
}
void Window::focusFirstProblem()
{
    if (errors.isEmpty())
        return;
    const auto first = errors.first();
    if (first.field.isEmpty())
        statusToggle->setChecked(true);
    else
        focusErrorField(first);
}

void Window::focusErrorField(const Error& error)
{
    if (analyticMachining)
    {
        returnToAnalyticModel();
        openAnalyticSettings();
        return;
    }
    const auto& key = error.field;
    const auto& toolId = error.toolId;
    if (hasProfile(working) && key != "nc" && key != "controller")
    {
        if (!error.affectedBores.isEmpty())
        {
            profileProcess->chooseBoringTool(toolId);
            return;
        }
        if (profileProcess->focusActiveOperation(toolId, key))
            return;
        if (!toolId.isEmpty())
        {
            selectMachiningSection(2);
            profileProcess->focusToolField(toolId, key);
            return;
        }
        if (auto* field = profileMetadata->findChild<QLineEdit*>("profileCard_" + key))
        {
            selectDocumentationSection(2);
            field->setFocus();
            return;
        }
        if (key == "turning")
        {
            selectPage(0);
            return;
        }
        if (key == "firstSetupDatum")
        {
            selectMachiningSection(1);
            profileProcess->focusFirstEnd();
            return;
        }
        const auto address = key.split('/');
        if (address.size() == 3 && profileOf(working).land(address[0]))
        {
            selectPage(0);
            profilePart->focusSize(address[0], address[1] == "diameter", address[2]);
            return;
        }
        const auto shape = profileOf(working);
        if (key == "tools")
            selectMachiningSection(2);
        else if (key == "route" || key == "front" || key == "back" || key == "drill" ||
                 key == "drillFeed" || key == "drillRpm" || key == "drillSpeed" || shape.land(key))
        {
            selectMachiningSection(3);
            profileProcess->selectCut(key);
        }
        else
        {
            selectMachiningSection(profileProcess->isProcessingField(key) ? 3 : 1);
            profileProcess->focusStockField(key);
        }
        return;
    }
    if (key == "nc")
    {
        selectPage(1);
        inspection->setFocus();
        return;
    }
    if (key == "controller")
    {
        controller->setFocus();
        return;
    }
    for (const auto& d : dimensions())
        if (key == d.nominal || key == d.lower || key == d.upper)
        {
            selectPage(0);
            part->focusField(key);
            return;
        }
    const int section = process->sectionForField(key);
    if (section == ProcessView::Metadata)
        selectDocumentationSection(2);
    else
        selectMachiningSection(section + 1);
    process->focusField(key);
}
void Window::schedule()
{
    updateDocumentActions();
    documentation->setPending();
    ++revision;
    project.reset();
    inspection->setPending();
    const auto invalid = currentErrors();
    showErrors(invalid);
    if (!invalid.isEmpty())
    {
        generationTimer.stop();
        return;
    }
    if (!interactiveDrag)
        generationTimer.start();
}
void Window::startGeneration()
{
    if (!documentOpen || !rejectedStep.isEmpty() || interactiveDrag || watcher.isRunning() ||
        !invalidDraft.isEmpty() || !validate(working).isEmpty())
        return;
    workerRevision = revision;
    const auto snapshot = working;
    watcher.setFuture(QtConcurrent::run([snapshot] { return generate(snapshot); }));
}
void Window::generationFinished()
{
    // An immediate export may have already calculated this revision synchronously.
    // A queued worker result must not replace its status or start another calculation.
    if (!documentOpen || !rejectedStep.isEmpty() || isReady())
        return;
    if (workerRevision != revision)
    {
        if (!generationTimer.isActive())
            startGeneration();
        return;
    }
    const auto result = watcher.result();
    if (!result.ok())
    {
        showErrors(result.errors);
        return;
    }
    project = *result.project;
    project->parameters.set("cardOverrides", working.json().value("cardOverrides"));
    if (project->parameters.json().value("cardAdditions") != working.json().value("cardAdditions"))
    {
        if (operationNumber(working, "010") != project->programs.first().setupId ||
            operationNumber(working, "020") != project->programs.last().setupId)
        {
            project.reset();
            startGeneration();
            return;
        }
        project->parameters.set("cardAdditions", working.json().value("cardAdditions"));
        updateOperations(*project);
    }
    working = project->parameters;
    showErrors({});
    inspection->setProject(*project);
    documentation->setProject(*project);
}
void Window::commitFocusedInput()
{
    if (profileProcess)
        profileProcess->commitSurfaceEdit();
    auto* focused = QApplication::focusWidget();
    if (!focused || !isAncestorOf(focused)) return;
    for (auto* editor = focused; editor && editor != this; editor = editor->parentWidget())
    {
        // A save shortcut can run before focus leaves a tool or cutting field.
        if (auto* spin = qobject_cast<QAbstractSpinBox*>(editor))
        {
            spin->interpretText();
            return;
        }
        if (auto* input = qobject_cast<NumericEdit*>(editor); input && input->property("stockField").isValid())
        {
            if (input->isModified())
                Q_EMIT input->editingFinished();
            return;
        }
    }
}
bool Window::exportTo(const QString& folder)
{
    if (analyticMachining)
        return exportCurrentAnalyticMachining(folder);
    commitFocusedInput();
    documentation->commitEdit();
    if (!ensureReady())
        return false;
    try
    {
        exportedFiles = exportProject(*project, folder);
        QSettings().setValue("files/exportDirectory", QFileInfo(folder).absoluteFilePath());
        setStatusMessage("Комплект сохранён");
        return true;
    }
    catch (const std::exception& e)
    {
        setStatusMessage(QString::fromUtf8(e.what()), true);
        return false;
    }
}
bool Window::ensureReady()
{
    if (analyticMachining)
    {
        if (stepProgress)
        {
            setStatusMessage(tr("Дождитесь окончания операции с файлом."), true);
            return false;
        }
        if (analyticMachiningProject())
            return true;
        if (!statusError)
            setStatusMessage(tr("Сначала рассчитайте и проверьте оба установа."), true);
        return false;
    }
    if (!documentOpen)
        return false;
    if (!rejectedStep.isEmpty())
    {
        setStatusMessage(rejectedStep, true);
        return false;
    }
    if (isReady())
        return true;
    if (!invalidDraft.isEmpty())
    {
        showErrors(currentErrors());
        return false;
    }
    if (interactiveDrag)
    {
        setStatusMessage("Завершите ввод параметров.", true);
        return false;
    }
    generationTimer.stop();
    const auto result = generate(working);
    if (!result.ok())
    {
        showErrors(result.errors);
        return false;
    }
    project = *result.project;
    working = project->parameters;
    showErrors({});
    inspection->setProject(*project);
    documentation->setProject(*project);
    return true;
}
bool Window::confirmSave()
{
    commitFocusedInput();
    documentation->commitEdit();
    if (!hasUnsavedChanges())
        return true;
    // A minimized native window has off-screen coordinates; restore it before Qt positions the question.
    if (isMinimized())
        setWindowState(windowState() & ~Qt::WindowMinimized);
    QMessageBox dialog(QMessageBox::Question, "Сохранить изменения?", "Параметры детали изменены.",
                       QMessageBox::NoButton, this);
    auto save = dialog.addButton("Сохранить", QMessageBox::AcceptRole);
    auto discard = dialog.addButton("Не сохранять", QMessageBox::DestructiveRole);
    dialog.addButton("Отмена", QMessageBox::RejectRole);
    dialog.setDefaultButton(save);
    QTimer::singleShot(0, &dialog, [this, &dialog]
    {
        const auto room = screen()->availableGeometry();
        auto frame = dialog.frameGeometry();
        frame.moveCenter(frameGeometry().center());
        const int x = std::clamp(frame.left(), room.left(), std::max(room.left(), room.right() - frame.width() + 1));
        const int y = std::clamp(frame.top(), room.top(), std::max(room.top(), room.bottom() - frame.height() + 1));
        dialog.windowHandle()->setFramePosition({x, y});
    });
    dialog.exec();
    if (dialog.clickedButton() == save)
    {
        dismissStepError();
        saveDialog();
        return !hasUnsavedChanges();
    }
    return dialog.clickedButton() == discard;
}
#ifdef Q_OS_WIN
bool Window::nativeEvent(const QByteArray& type, void* message, qintptr* result)
{
    // Limit flattening only while dragging a horizontal edge. Windows Snap
    // can still place the window on either side of the screen.
    auto* msg = static_cast<MSG*>(message);
    if (msg->message == WM_SIZING && msg->wParam != WMSZ_LEFT && msg->wParam != WMSZ_RIGHT)
    {
        auto& rect = *reinterpret_cast<RECT*>(msg->lParam);
        const int height = qRound(std::min((rect.right - rect.left) * 9. / 16,
                                           std::min(720, screen()->availableGeometry().height()) * devicePixelRatioF()));
        if (rect.bottom - rect.top < height)
        {
            if (msg->wParam == WMSZ_TOP || msg->wParam == WMSZ_TOPLEFT || msg->wParam == WMSZ_TOPRIGHT)
                rect.top = rect.bottom - height;
            else
                rect.bottom = rect.top + height;
            *result = TRUE;
            return true;
        }
    }
    return QMainWindow::nativeEvent(type, message, result);
}
#endif
void Window::resizeEvent(QResizeEvent* e)
{
    QMainWindow::resizeEvent(e);
    constexpr int narrow = 800;
    if (e->size().width() < narrow && (e->oldSize().width() >= narrow || !e->oldSize().isValid()))
    {
        restoreSidebar = !sidebar->isCompact();
        sidebar->setCompact(true);
    }
    else if (e->size().width() >= narrow && restoreSidebar)
    {
        restoreSidebar = false;
        sidebar->setCompact(false);
    }
    sidebar->fitDimensions();
    centralWidget()->layout()->activate();
    updateStatusDetails();
}
void Window::closeEvent(QCloseEvent* e)
{
    if (confirmSave())
    {
        cancelStepImport();
        QSettings().setValue("window/size", size());
        e->accept();
    }
    else
        e->ignore();
}
void Window::keyPressEvent(QKeyEvent* event)
{
    auto* host = sidebar->dimensionHost();
    if (event->key() == Qt::Key_Escape && host->isVisible())
        if (auto* panel = qobject_cast<DimensionPanel*>(host->currentWidget()); panel && panel->editingRow())
        {
            panel->closeEditor();
            event->accept();
            return;
        }
    QMainWindow::keyPressEvent(event);
}
bool Window::eventFilter(QObject* object, QEvent* e)
{
    if (e->type() == QEvent::KeyPress && object == QApplication::focusWidget())
    {
        auto* key = static_cast<QKeyEvent*>(e);
        // Before the first edit is committed, the disabled Save action cannot handle Ctrl+S.
        if (key->matches(QKeySequence::Save) && !saveAction->isEnabled() && documentOpen && rejectedStep.isEmpty())
        {
            commitFocusedInput();
            saveDialog();
            key->accept();
            return true;
        }
        auto* spin = qobject_cast<QAbstractSpinBox*>(object);
        auto* line = spin ? spin->findChild<QLineEdit*>() : qobject_cast<QLineEdit*>(object);
        if (line && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter))
            typingIn.clear();
        const bool redo = key->matches(QKeySequence::Redo) ||
                          key->keyCombination() == (Qt::CTRL | Qt::SHIFT | Qt::Key_Z);
        if (line && (redo || key->matches(QKeySequence::Undo)) &&
            !line->isUndoAvailable() && !line->isRedoAvailable() && !line->isModified())
        {
            replayEdit(redo);
            key->accept();
            return true;
        }
    }
    if (object == windowHandle() && handleFileDrop(e))
        return true;
    if ((object == status || (status && object == status->parentWidget()) || object == centralWidget()) &&
        (e->type() == QEvent::Resize || e->type() == QEvent::FontChange ||
         e->type() == QEvent::PaletteChange))
        updateStatusDetails();
    if (object == statusDetailsTable && e->type() == QEvent::KeyPress &&
        static_cast<QKeyEvent*>(e)->matches(QKeySequence::Copy))
    {
        QStringList messages;
        for (int row = 0; row < statusDetailsTable->rowCount(); ++row)
            if (statusDetailsTable->selectionModel()->isRowSelected(row))
                messages.append((statusError ? QString::number(row + 1) + "\t" : QString()) +
                                statusDetailsTable->item(row, 1)->text());
        if (!messages.isEmpty())
            QApplication::clipboard()->setText(messages.join('\n'));
        return true;
    }
    if ((object == statusToggle || object == statusDetailsTable) && e->type() == QEvent::KeyPress &&
        static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape && statusToggle->isChecked())
    {
        statusToggle->setChecked(false);
        statusToggle->setFocus();
        return true;
    }
    return QMainWindow::eventFilter(object, e);
}
} // namespace pf::ui
