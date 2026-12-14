#include "inspection_view.h"
#include "machining_tree.h"
#include "nc_playback.h"
#include "part_3d.h"
#include "controls.h"
#include "core/engine.h"
#include "tool_pages.h"
#include "core/turning_profile.h"
#include "drawing.h"
#include "theme.h"
#include <QButtonGroup>
#include <QMenu>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmapCache>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollBar>
#include <QScopedValueRollback>
#include <QSplitter>
#include <QStyleOptionSlider>
#include <QTextBlock>
#include <QTextEdit>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace pf::ui
{
QVector<PathStage> pathStages(const Parameters& parameters, const QVector<Transition>& transitions)
{
    // A cut with no separate finish is plain turning. Its feed and its editable
    // title do not identify the machining stage.
    QSet<QString> plain;
    if (hasProfile(parameters))
    {
        const auto profile = profileOf(parameters);
        for (const auto& cut : profile.cuts)
            if (!cut.finishPass)
                plain.insert(cut.surface);
    }
    QVector<PathStage> result;
    result.reserve(transitions.size());
    for (const auto& t : transitions)
        result.append(t.kind == "drill" ? PathStage::Drill : t.finishing ? PathStage::Finish :
                      plain.contains(t.surface) ? PathStage::Turning : PathStage::Rough);
    return result;
}

QColor stageColor(PathStage stage)
{
    switch (stage)
    {
    case PathStage::Rough: return dark() ? QColor("#eeb65d") : QColor("#b48900");
    case PathStage::Finish: return feedColor();
    case PathStage::Drill: return dark() ? QColor("#c2a0ff") : QColor("#7945b3");
    case PathStage::Turning: return dark() ? QColor("#5dcad9") : QColor("#007386");
    }
    return ink();
}

QIcon strokeIcon(QColor color, bool dashed)
{
    const auto key = QStringLiteral("trajectory/") + color.name() + (dashed ? "/G0" : "/G1");
    QPixmap sample;
    if (!QPixmapCache::find(key, &sample))
    {
        sample = QPixmap(32, 32);
        sample.setDevicePixelRatio(2.);
        sample.fill(Qt::transparent);
        QPainter p(&sample);
        p.setPen(QPen(color, 2.5, Qt::SolidLine, Qt::FlatCap));
        if (dashed)
        {
            p.drawLine(0, 8, 6, 8);
            p.drawLine(10, 8, 16, 8);
        }
        else
            p.drawLine(0, 8, 16, 8);
        p.end();
        QPixmapCache::insert(key, sample);
    }
    QIcon result(sample);
    result.addPixmap(sample, QIcon::Selected);
    return result;
}

namespace
{
QString frameMeasure(const Program& program, int line)
{
    const auto& moves = program.verification.moves;
    const auto at = std::find_if(moves.cbegin(), moves.cend(), [line](const auto& m) { return m.line == line; });
    if (at == moves.cend())
        return {};
    if (at == moves.cbegin() || (at - 1)->tool != at->tool)
    {
        // The first known point of a tool is a destination, not a segment
        // from the last position of the previous tool.
        const auto tool = at->tool > 0 ? QString("   T%1").arg(at->tool) : QString{};
        return at->mode + tool + "   X " + localized(at->x, 3) + "   Z " + localized(at->z, 3);
    }
    const auto& from = *(at - 1);
    const double length = std::hypot((at->x - from.x) / 2., at->z - from.z);
    QString result = at->mode + "   Ход " + localized(length, 3) + " мм";
    if (at->mode != "G0" || at->x != from.x || at->z <= from.z)
        return result;

    // Measure against the preceding longitudinal cut of this stroke. Do not
    // label the travel above a blank, a tool change or a bore as a clearance.
    for (const auto& t : program.transitions)
    {
        if (t.kind != "outer" || t.finishing || t.endChamfer || !t.blocks.contains(line))
            continue;
        int end = 0;
        for (const auto& stroke : t.strokes)
        {
            end += stroke.moveCount;
            if (end >= t.blocks.size() || t.blocks.value(end - 1) != line)
                continue;
            for (auto m = at - 1; m > moves.cbegin() && at - m < stroke.moveCount; --m)
                if (m->mode == "G1" && m->x == (m - 1)->x && m->z < (m - 1)->z && at->x > m->x)
                    return result + "   Отвод " + localized((at->x - m->x) / 2.) + " мм на сторону";
        }
    }
    return result;
}

} // namespace

class TreeToggle final : public QToolButton
{
  public:
    explicit TreeToggle(QWidget* parent) : QToolButton(parent)
    {
        setObjectName("ncExpandAll");
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setFixedWidth(SidebarControlSize);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Ignored);
    }

    void sync(const MachiningTree* tree)
    {
        setEnabled(tree->topLevelItemCount() > 0);
        const bool open = tree->fullyExpanded();
        if (open == fold && !toolTip().isEmpty())
            return;
        fold = open;
        setToolTip(fold ? tr("Свернуть все") : tr("Развернуть все"));
        setAccessibleName(toolTip());
        update();
    }

  protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        if (isEnabled() && (isDown() || underMouse() || (hasFocus() && window()->testAttribute(Qt::WA_KeyboardFocusChange))))
            p.fillRect(rect(), selection());
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(QRectF(rect()).center());
        const bool hot = isEnabled() && (underMouse() || isDown());
        p.setPen(QPen(hot ? accentColor() : isEnabled() ? ink() : muted(), 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        if (fold)
            p.scale(1., -1.);
        for (int y : {-5, 1})
            p.drawPolyline(QPolygonF{{-4., double(y)}, {0., y + 4.}, {4., double(y)}});
    }
  private:
    bool fold = false;
};

// Each group stays above its own pane, including after a splitter drag.
// Only the filters wrap. The transport never changes position on a tick.
class InspectionBar final : public QWidget
{
  public:
    explicit InspectionBar(QWidget* parent) : QWidget(parent)
    {
        setObjectName("inspectionModes");
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        for (auto* box : {transport, scope, views})
        {
            box->setContentsMargins(0, 0, 0, 0);
            box->setSpacing(0);
        }
        programTitle->setObjectName("ncProgramTitle");
        programTitle->setTextFormat(Qt::PlainText);
        views->parentWidget()->setObjectName("trajectoryToolbar");
        stages->setObjectName("trajectoryStages");
        scope->parentWidget()->setObjectName("trajectoryScope");
    }

    QHBoxLayout* transport = new QHBoxLayout(new QWidget(this));
    QHBoxLayout* scope = new QHBoxLayout(new QWidget(this));
    QHBoxLayout* views = new QHBoxLayout(new QWidget(this));
    QWidget* stages = new QWidget(this);
    QList<QToolButton*> filters;

    void alignPanes(qreal left, qreal right)
    {
        treeEdge = left;
        codeEdge = right;
        arrange();
    }

    QLabel* programTitle = new QLabel(this);
    TreeToggle* branches = new TreeToggle(this);

    void arrange()
    {
        if (codeEdge <= treeEdge)
            return; // A hidden page has no splitter geometry yet.
        constexpr int gap = ToolbarGroupGap;
        constexpr int inset = SidebarControlInset;
        const int row = std::max(SidebarControlSize, fontMetrics().height() + 10);
        const int band = std::max(row, SidebarBandHeight) + 1;
        const int y = (band - 1 - row) / 2;
        const int player = transport->sizeHint().width();
        const int options = scope->sizeHint().width();
        const int tools = views->sizeHint().width();
        const int start = std::max(player + 2 * inset, qCeil(treeEdge)) + inset;
        const int end = qFloor(codeEdge) - inset;
        QList<QToolButton*> shown;
        int legend = 0;
        for (auto* button : filters)
            if (!button->isHidden())
            {
                legend += button->sizeHint().width();
                shown.append(button);
            }

        // Keep playback and camera controls adjacent to their respective panes.
        // On a narrow window move the filters together, independently of selection.
        const bool inlineFilters = start + tools + gap + options + gap + legend <= end;
        const int filtersY = inlineFilters ? y : band + y;
        const int optionsX = inlineFilters ? start + tools + gap :
                             start + options + gap + legend <= end ? start : inset;
        const int legendX = optionsX + options + gap;
        transport->parentWidget()->setGeometry(inset, y, player, row);
        views->parentWidget()->setGeometry(start, y, tools, row);
        scope->parentWidget()->setGeometry(optionsX, filtersY, options, row);
        const int titleX = std::max(qCeil(codeEdge) + PanelInset, start + tools + gap);
        programTitle->setGeometry(titleX, y, std::max(0, width() - titleX - inset), row);
        int x = 0, top = 0, span = 0;
        for (auto* button : shown)
        {
            const int size = button->sizeHint().width();
            if (x && legendX + x + size > width() - inset)
            {
                x = 0;
                top += band;
            }
            button->setGeometry(x, top, size, row);
            x += size;
            span = std::max(span, x);
        }
        stages->setGeometry(legendX, filtersY, span, top + row);
        const int height = (inlineFilters ? band : 2 * band) + top;
        if (minimumHeight() != height)
            setFixedHeight(height);
        update();
    }

  protected:
    bool event(QEvent* e) override
    {
        const bool result = QWidget::event(e);
        if (e->type() == QEvent::Resize || e->type() == QEvent::LayoutRequest || e->type() == QEvent::Show ||
            e->type() == QEvent::FontChange)
            arrange();
        return result;
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(QRectF(treeEdge, 0, codeEdge - treeEdge, height()), paper());
    }

  private:
    qreal treeEdge = 0, codeEdge = 0;
};
class CodeScrollBar final : public QScrollBar
{
  public:
    explicit CodeScrollBar(QWidget* parent) : QScrollBar(Qt::Vertical, parent) {}

    void setMarkedLines(const QList<QTextEdit::ExtraSelection>& lines, int total)
    {
        blockCount = total;
        ranges.clear();
        for (const auto& entry : lines)
        {
            const int row = entry.cursor.blockNumber();
            if (!ranges.isEmpty() && ranges.last().second == row)
                ranges.last().second = row + 1;
            else
                ranges.append({row, row + 1});
        }
        update();
    }

  protected:
    void paintEvent(QPaintEvent* event) override
    {
        QScrollBar::paintEvent(event);
        if (ranges.isEmpty() || blockCount <= 0)
            return;
        QStyleOptionSlider option;
        initStyleOption(&option);
        const auto track = style()->subControlRect(QStyle::CC_ScrollBar, &option, QStyle::SC_ScrollBarGroove, this);
        QPainter painter(this);
        painter.setClipRect(track);
        for (const auto& [first, end] : ranges)
        {
            const auto top = track.top() + qFloor(double(first) * track.height() / blockCount);
            const auto bottom = track.top() + qCeil(double(end) * track.height() / blockCount);
            painter.fillRect(track.right() - 1, top, 2, std::max(2, bottom - top), accentColor());
        }
    }

  private:
    int blockCount = 0;
    QVector<std::pair<int, int>> ranges;
};

InspectionView::InspectionView(QWidget* parent) : QWidget(parent)
{
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    navigation = new InspectionBar(this);
    playback = new NcPlayback(navigation);
    playback->setEnabled(false);
    navigation->transport->addWidget(playback);
    connect(playback, &NcPlayback::stepRequested, this, &InspectionView::stepPlayback);
    connect(playback, &NcPlayback::stopped, this, &InspectionView::stopPlayback);
    programNotice = new QLabel(this);
    programNotice->setObjectName("ncProgramNotice");
    programNotice->setTextFormat(Qt::RichText);
    programNotice->setTextInteractionFlags(Qt::TextBrowserInteraction);
    connect(programNotice, &QLabel::linkActivated, this, &InspectionView::problemRequested);
    programNotice->setContentsMargins(PanelInset, 4, PanelInset, 4);
    programNotice->setWordWrap(true);
    programNotice->hide();
    layout->addWidget(programNotice);
    layout->addWidget(navigation);
    workspace = new Splitter(Qt::Horizontal, this);
    workspace->setChildrenCollapsible(false);
    manager = new MachiningTree(workspace);
    editCut = addAction(tr("Изменить режимы резания"), QKeySequence(Qt::Key_F2), this, [this]
    {
        const auto* step = selectedStep();
        if (pending || !step || step->surface.isEmpty() || step->blocks.isEmpty())
            return;
        const QString field = manager->speedSelected() ? (step->kind == "drill" ? "drillRpm" : "speed")
                                                      : (step->finishing ? "finishFeed" : "feed");
        const int line = step->blocks.contains(activeFrame) ? activeFrame : step->blocks.first();
        resetPlayback();
        Q_EMIT cutRequested(programIds.at(loadedSetup), step->surface, line, field);
    });
    editCut->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    editCut->setEnabled(false);
    manager->addAction(editCut);
    manager->setContextMenuPolicy(Qt::ActionsContextMenu);
    connect(manager, &MachiningTree::editRequested, editCut, &QAction::trigger);
    rightPane = new Splitter(Qt::Horizontal, workspace);
    rightPane->setChildrenCollapsible(false);
    workspace->setCanvasSide(Qt::RightEdge);
    rightPane->setCanvasSide(Qt::LeftEdge);
    navigation->transport->addSpacing(SidebarControlInset);
    navigation->transport->addWidget(navigation->branches);
    const auto refreshBranches = [this] { navigation->branches->sync(manager); };
    connect(manager, &QTreeWidget::itemExpanded, this, refreshBranches);
    connect(manager, &QTreeWidget::itemCollapsed, this, refreshBranches);
    connect(navigation->branches, &QToolButton::clicked, this, [this, refreshBranches]
    {
        manager->setAllExpanded(!manager->fullyExpanded());
        refreshBranches();
    });
    refreshBranches();
    workspace->addWidget(manager);
    workspace->addWidget(rightPane);
    workspace->setStretchFactor(0, 0);
    workspace->setStretchFactor(1, 1);
    layout->addWidget(workspace, 1);
    auto trajectoryPanel = new QWidget(rightPane);
    trajectoryPanel->setMinimumWidth(180);
    trajectoryPanel->setObjectName("trajectoryPanel");
    auto trajectoryLayout = new QVBoxLayout(trajectoryPanel);
    trajectoryLayout->setContentsMargins(0, 0, 0, 0);
    trajectoryLayout->setSpacing(0);
    auto* drawingActions = navigation->views;
    auto* drawingToolbar = drawingActions->parentWidget();
    const auto addStroke = [&](const QString& name, const QString& text)
    {
        auto* button = new SelectionButton(navigation->stages);
        button->setText(text);
        button->setFocusPolicy(Qt::StrongFocus);
        button->setCursor(Qt::PointingHandCursor);
        button->setObjectName(name);
        button->setChecked(true);
        navigation->filters.append(button);
        return button;
    };
    const auto addStage = [&](PathStage stage, const QString& name, const QString& text)
    {
        auto* button = addStroke(name, text);
        button->hide();
        stageButtons.insert(stage, button);
        connect(button, &QToolButton::toggled, this, [this, stage](bool visible)
        {
            resetPlayback();
            trajectory->showStage(stage, visible);
            if (visible || !project || selected.isEmpty())
                return;
            auto remaining = selected;
            const auto& steps = project->programs[loadedSetup].transitions;
            for (int i = 0; i < steps.size(); ++i)
                if (stages[i] == stage)
                    remaining.remove(steps[i].id);
            if (remaining != selected)
                selectTransitions(remaining);
        });
    };
    addStage(PathStage::Rough, "showRoughing", tr("Черновые"));
    addStage(PathStage::Finish, "showFinishing", tr("Чистовые"));
    addStage(PathStage::Turning, "showTurning", tr("Без чистового"));
    addStage(PathStage::Drill, "showDrilling", tr("Сверление"));
    rapids = addStroke("showRapids", tr("Холостые"));
    updatePathIcons();
    auto* all = new SelectionButton(navigation);
    all->setText(tr("Все переходы"));
    all->setFocusPolicy(Qt::StrongFocus);
    all->setCursor(Qt::PointingHandCursor);
    all->setObjectName("showAllTransitions");
    all->setChecked(true);
    navigation->scope->addWidget(all);
    trajectory = new TrajectoryCanvas(trajectoryPanel);
    trajectory->setMinimumWidth(trajectoryPanel->minimumWidth());
    trajectoryLayout->addWidget(trajectory, 1);
    auto* fit = trajectory->fitButton(drawingToolbar, "fitTrajectory", false);
    drawingActions->addWidget(trajectory->fitButton(drawingToolbar, "fitSelection", true));
    drawingActions->addWidget(fit);
    drawingActions->addSpacing(ToolbarGroupGap);
    auto* model = trajectory->createModel();
    auto* options = modelViewOptions("trajectory", model, this);
    auto* viewModes = new QButtonGroup(this);
    for (int i = 0; i < 2; ++i)
    {
        auto* button = viewModeButton(drawingToolbar, i ? options : nullptr);
        button->setObjectName(i ? "trajectoryView3D" : "trajectoryView2D");
        button->setText(i ? "3D" : "2D");
        button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        button->setFocusPolicy(Qt::StrongFocus);
        viewModes->addButton(button, i);
        drawingActions->addWidget(button);
    }
    auto* solid = static_cast<QToolButton*>(viewModes->button(1));
    viewModes->button(0)->setChecked(true);
    auto* section = options->findChild<QAction*>("trajectorymodelSection");
    if (section)
        section->setChecked(true);
    connect(viewModes, &QButtonGroup::idClicked, this, [this, solid, options](int mode)
    {
        solid->setMenu(mode ? options : nullptr);
        trajectory->showModel(mode);
        trajectory->setFocus();
    });
    connect(manager, &MachiningTree::branchChosen, this, &InspectionView::chooseBranch);
    code = new QPlainTextEdit(rightPane);
    code->setObjectName("ncCode");
    codeScroll = new CodeScrollBar(code);
    code->setVerticalScrollBar(codeScroll);
    code->setMinimumHeight(220);
    code->setReadOnly(true);
    code->setLineWrapMode(QPlainTextEdit::NoWrap);
    code->setStyleSheet("QPlainTextEdit { font-family: 'Cascadia Mono', 'Consolas'; }");
    code->setMinimumWidth(194);
    rightPane->addWidget(trajectoryPanel);
    rightPane->addWidget(code);
    rightPane->setStretchFactor(0, 1);
    rightPane->setStretchFactor(1, 0);
    connect(workspace, &QSplitter::splitterMoved, this, [this](int position, int)
    {
        if (position == workspace->initialHandlePosition())
            treeWidth.reset();
        else
            treeWidth = manager->width();
        arrangePanels();
    });
    connect(rightPane, &QSplitter::splitterMoved, this, [this](int position, int)
    {
        if (position == rightPane->initialHandlePosition())
            codeWidth.reset();
        else
            codeWidth = code->width();
        arrangePanels();
    });
    workspace->installEventFilter(this);
    connect(rapids, &QToolButton::toggled, trajectory, &TrajectoryCanvas::showRapids);
    connect(rapids, &QToolButton::toggled, this, &InspectionView::resetPlayback);
    connect(all, &QToolButton::toggled, trajectory, &TrajectoryCanvas::showAll);
    connect(code, &QPlainTextEdit::cursorPositionChanged, this, &InspectionView::selectCodeFrame);
    connect(trajectory, &TrajectoryCanvas::blockClicked, this, [this](int line, Qt::KeyboardModifiers modifiers)
            { selectFrame(line, modifiers.testFlag(Qt::ControlModifier)); });
    connect(trajectory, &TrajectoryCanvas::clearSelectionRequested, this, &InspectionView::clearSelection);
    for (auto surface : {static_cast<QWidget*>(code), code->viewport(),
                         static_cast<QWidget*>(trajectory), static_cast<QWidget*>(fit),
                          static_cast<QWidget*>(rapids), static_cast<QWidget*>(all), static_cast<QWidget*>(model),
                          static_cast<QWidget*>(manager), manager->viewport()})
        surface->installEventFilter(this);
    for (auto* button : stageButtons)
        button->installEventFilter(this);
    setFocusProxy(manager);
}
void InspectionView::chooseBranch(int setup, int row, const QSet<int>& blocks, const QSet<QString>& group)
{
    if (!project || setup < 0 || setup >= project->programs.size())
        return;
    setSetup(setup);
    if (row < 0)
    {
        // Choosing the setup itself always means all of its transitions.
        clearSelection();
        return;
    }
    const auto& steps = project->programs[setup].transitions;
    if (row >= steps.size())
        return;
    const auto& step = steps[row];
    selectTransitions(group);
    if (group.size() != 1)
        return;
    passBlocks = blocks;
    const auto& moves = project->programs[setup].verification.moves;
    if (!blocks.isEmpty())
    {
        // Land on the working stroke, even when rapids are hidden.
        for (const auto& m : moves)
            if (blocks.contains(m.line) && m.mode != "G0")
            {
                selectFrame(m.line, false);
                return;
            }
    }
    for (const auto& m : moves)
        if (blocks.isEmpty() ? step.blocks.contains(m.line) : blocks.contains(m.line))
        {
            if (!blocks.isEmpty())
                selectFrame(m.line, false);
            else
            {
                moveCodeCursor(m.physicalLine);
            }
            return;
        }
}
void InspectionView::syncManager()
{
    if (project)
    {
        const bool scanning = advancing || !playbackRows.isEmpty();
        manager->follow(loadedSetup, selected, activeFrame,
                        scanning ? MachiningTree::Focus::Transition : MachiningTree::Focus::Pass);
        if (!scanning)
            navigation->branches->sync(manager);
    }
}
void InspectionView::updatePathIcons()
{
    for (auto it = stageButtons.cbegin(); it != stageButtons.cend(); ++it)
        it.value()->setIcon(strokeIcon(stageColor(it.key())));
    rapids->setIcon(strokeIcon(rapidColor(), true));
}
bool InspectionView::eventFilter(QObject* object, QEvent* event)
{
    if (event->type() == QEvent::Resize && (object == manager->viewport() || object == code->viewport()))
    {
        QTimer::singleShot(0, this, [this, object]
        {
            if (object == code->viewport() && (activeFrame || commandRow) && !code->textCursor().hasSelection())
                code->ensureCursorVisible();
            if (object == manager->viewport())
                manager->revealCurrent();
        });
    }
    if (event->type() == QEvent::KeyPress && !selected.isEmpty() &&
        (object == trajectory || (object->parent() == trajectory && trajectory->showingModel()) ||
         (object == code && !code->textCursor().hasSelection())))
    {
        const auto* key = static_cast<QKeyEvent*>(event);
        const bool horizontal = key->key() == Qt::Key_Left || key->key() == Qt::Key_Right;
        const bool vertical = key->key() == Qt::Key_Up || key->key() == Qt::Key_Down;
        if (key->modifiers() == Qt::NoModifier &&
            ((horizontal && object != code) || vertical))
        {
            if (const int line = trajectory->adjacentBlock(key->key() == Qt::Key_Right || key->key() == Qt::Key_Down))
            {
                resetPlayback();
                const QScopedValueRollback guard(advancing, true);
                selectFrame(line, true);
            }
            return true;
        }
    }
    if (object == code->viewport() && event->type() == QEvent::MouseButtonRelease &&
        static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton)
        selectCodeFrame(); // Clicking the same character after Escape doesn't move the text cursor.
    if (object == code && event->type() == QEvent::PaletteChange && !updating)
    {
        updatePathIcons();
        if (loadedSetup >= 0)
            highlightSelection();
    }
    if ((object == manager && event->type() == QEvent::FontChange) ||
        (object == workspace && event->type() == QEvent::Resize))
        QTimer::singleShot(0, this, &InspectionView::arrangePanels);
    if ((event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) ||
        (event->type() == QEvent::MouseButtonPress && static_cast<QMouseEvent*>(event)->button() == Qt::RightButton))
    {
        clearSelection();
        return true;
    }
    if (event->type() == QEvent::ContextMenu)
        return true;
    return QWidget::eventFilter(object, event);
}
void InspectionView::clearSelection()
{
    resetPlayback();
    commandRow = 0;
    updating = true;
    selected.clear();
    passBlocks.clear();
    activeFrame = 0;
    auto cursor = code->textCursor();
    if (cursor.hasSelection())
    {
        cursor.clearSelection();
        code->setTextCursor(cursor);
    }
    code->setExtraSelections({});
    codeScroll->setMarkedLines({}, 0);
    trajectory->selectBlocks({}, 0);
    if (loadedSetup >= 0)
    {
        auto& state = stateBySetup[programIds[loadedSetup]];
        state.selected.clear();
        state.frame = 0;
        state.pass.clear();
        state.command = 0;
    }
    updating = false;
    syncManager();
    updateSummary();
}
void InspectionView::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    // Resolve the toolbar height before the first frame uses the canvas centre.
    arrangePanels();
    QTimer::singleShot(0, manager, &MachiningTree::revealCurrent);
}
void InspectionView::arrangePanels()
{
    if (!isVisible() || !workspace->isVisible())
        return;

    // Leave room for complete working blocks and a readable transition, not whole NC comments.
    const int room = workspace->width() - workspace->handleWidth() - rightPane->handleWidth();
    const int treeFloor = std::max(manager->minimumWidth(), navigation->transport->sizeHint().width() + 2 * SidebarControlInset);
    const int codeFloor = code->minimumWidth();
    const auto alignHeader = [this]
    {
        navigation->alignPanes(manager->width() + workspace->handleWidth() / 2,
                               workspace->width() - code->width() - (rightPane->handleWidth() + 1) / 2);
        if (workspace->y() != navigation->geometry().bottom() + 1)
            layout()->activate();
    };
    const int canvasFloor = std::clamp(room - treeFloor - codeFloor, trajectory->minimumWidth(), 280);
    if (room < treeFloor + codeFloor + canvasFloor)
    {
        alignHeader();
        return;
    }
    const int budget = std::max(treeFloor + codeFloor, room - std::max(255, room * 42 / 100));
    const int treeTarget = manager->fontMetrics().horizontalAdvance(tr("010.03   Передний торец — черновая")) + 74;
    const int codeTarget = code->fontMetrics().horizontalAdvance("N12345 G1 X123.456 Z-123.456 F0.1234") + 32;
    const int leftAuto = std::clamp(budget * 47 / 100, treeFloor, std::min(budget - codeFloor, treeTarget));
    const int rightAuto = std::clamp(budget - leftAuto, codeFloor, codeTarget);
    const int left = std::clamp(treeWidth.value_or(leftAuto), treeFloor, room - codeFloor - canvasFloor);
    const int right = std::clamp(codeWidth.value_or(rightAuto), codeFloor, room - left - canvasFloor);
    workspace->setSnapPosition(leftAuto);
    rightPane->setSnapPosition(room - left - rightAuto);
    if (workspace->sizes().first() != left)
        workspace->setSizes({left, room - left + rightPane->handleWidth()});
    if (rightPane->sizes().last() != right)
        rightPane->setSizes({room - left - right, right});
    alignHeader();
}
void InspectionView::rememberSetup()
{
    if (loadedSetup >= 0)
    {
        stateBySetup[programIds[loadedSetup]] = {selected, activeFrame, passBlocks, commandRow,
            QPoint(code->horizontalScrollBar()->value(), code->verticalScrollBar()->value())};
    }
}
void InspectionView::setProject(const Project& value)
{
    if (value.programs.isEmpty())
    {
        resetDocument();
        return;
    }
    rememberSetup();
    const auto previousIds = programIds;
    programIds.clear();
    for (const auto& program : value.programs)
        programIds.append(program.setupId);
    const bool renumbered = previousIds.size() == programIds.size() &&
        std::any_of(previousIds.cbegin(), previousIds.cend(), [this](const QString& id) { return !programIds.contains(id); });
    if (renumbered)
    {
        // A newly assigned number can equal the other setup's former number.
        // Match by physical side, and transfer the selection by transition suffix.
        const auto previousState = std::exchange(stateBySetup, {});
        for (qsizetype i = 0; i < std::min(previousIds.size(), programIds.size()); ++i)
        {
            if (!previousState.contains(previousIds[i]))
                continue;
            auto state = previousState.value(previousIds[i]);
            const auto prior = std::exchange(state.selected, {});
            for (const auto& step : prior)
                state.selected.insert(programIds[i] + step.mid(previousIds[i].size()));
            stateBySetup.insert(programIds[i], state);
        }
    }
    else if (project)
    {
        // If the programs moved, the current program and its selected blocks move with it.
        const auto nextIndex = programIds.indexOf(previousIds.value(loadedSetup));
        if (nextIndex >= 0)
            loadedSetup = int(nextIndex);
        for (const auto& old : project->programs)
        {
            const auto next = programIds.indexOf(old.setupId);
            if (next < 0)
                stateBySetup.remove(old.setupId);
            else if (old.text != value.programs[next].text && stateBySetup.contains(old.setupId))
            {
                auto& state = stateBySetup[old.setupId];
                state.frame = 0;
                state.pass.clear();
                state.command = 0;
                state.codeScrollPosition.reset();
            }
        }
    }
    project = value;
    pending = false;
    loadedSetup = std::clamp(loadedSetup, 0, int(programIds.size()) - 1);
    manager->rebuild(*project, loadedSetup);
    navigation->branches->sync(manager);
    QSet<PathStage> available;
    for (const auto& program : value.programs)
        for (auto stage : pathStages(value.parameters, program.transitions))
            available.insert(stage);
    for (auto it = stageButtons.cbegin(); it != stageButtons.cend(); ++it)
        it.value()->setVisible(available.contains(it.key()));
    loadSetup();
    Q_EMIT programsChanged(programIds, loadedSetup);
}
void InspectionView::setSetup(int index)
{
    if (index < 0 || index >= programIds.size() || index == loadedSetup)
        return;
    rememberSetup();
    loadedSetup = index;
    loadSetup();
    Q_EMIT programsChanged(programIds, loadedSetup);
}
void InspectionView::selectSurface(const QString& setup, const QString& surface, int line)
{
    const auto index = programIds.indexOf(setup);
    if (pending || !project || index < 0)
        return;
    setSetup(int(index));
    const auto& steps = project->programs[index].transitions;
    QSet<QString> rows;
    int first = -1;
    for (int i = 0; i < steps.size(); ++i)
        if (steps[i].surface == surface && !steps[i].blocks.isEmpty() && (!line || steps[i].blocks.contains(line)))
        {
            rows.insert(steps[i].id);
            if (first < 0)
                first = i;
        }
    if (first < 0)
        return;
    selectTransitions(rows);
    selectFrame(line ? line : steps[first].blocks.first(), true);
}
void InspectionView::resetDocument()
{
    resetPlayback();
    commandRow = 0;
    project.reset();
    selected.clear();
    passBlocks.clear();
    manager->rebuild({}, -1);
    navigation->branches->sync(manager);
    stateBySetup.clear();
    activeFrame = 0;
    loadedSetup = -1;
    trajectory->resetDocument();
    stages.clear();
    for (auto* button : stageButtons)
    {
        button->setChecked(true);
        button->hide();
    }
    QTimer::singleShot(0, this, &InspectionView::arrangePanels);
    code->clear();
    navigation->programTitle->clear();
    navigation->programTitle->setToolTip({});
    codeScroll->setMarkedLines({}, 0);
    programIds.clear();
    setPending();
    Q_EMIT programsChanged(programIds, loadedSetup);
}
void InspectionView::setPending(const QString& problem)
{
    blockingProblem = problem;
    resetPlayback();
    playback->setEnabled(false);
    pending = true;
    editCut->setEnabled(false);
    trajectory->setEnabled(project.has_value());
    manager->setEnabled(project.has_value());
    code->setEnabled(true);
    updateSummary();
}
void InspectionView::loadSetup()
{
    if (!project)
        return;
    resetPlayback();
    commandRow = 0;
    manager->setEnabled(true);
    code->setEnabled(true);
    trajectory->setEnabled(true);
    const auto& id = programIds[loadedSetup];
    const auto state = stateBySetup.value(id);
    selected.clear();
    updating = true;
    activeFrame = 0;
    const auto& p = project->programs[loadedSetup];
    playback->setEnabled(!pending && !p.verification.moves.isEmpty());
    stages = pathStages(project->parameters, p.transitions);
    for (auto it = stageButtons.cbegin(); it != stageButtons.cend(); ++it)
        it.value()->setEnabled(stages.contains(it.key()));
    navigation->programTitle->setText(tr("УП %1").arg(id));
    navigation->programTitle->setToolTip(p.fileName);
    navigation->arrange();
    code->setPlainText(p.text);
    trajectory->setProgram(project->parameters, p);
    updating = false;
    selectTransitions(state.selected);
    passBlocks = state.pass;
    if (state.frame)
        selectFrame(state.frame, true);
    else if (state.command)
    {
        moveCodeCursor(state.command);
        selectCodeFrame();
    }
    else if (!passBlocks.isEmpty())
        highlightSelection();
    if (state.codeScrollPosition)
    {
        code->horizontalScrollBar()->setValue(state.codeScrollPosition->x());
        code->verticalScrollBar()->setValue(state.codeScrollPosition->y());
    }
    QTimer::singleShot(0, this, &InspectionView::arrangePanels);
}
const Transition* InspectionView::selectedStep() const
{
    if (project && loadedSetup >= 0 && selected.size() == 1)
        for (const auto& step : project->programs.at(loadedSetup).transitions)
            if (selected.contains(step.id))
                return &step;
    return nullptr;
}

void InspectionView::selectTransitions(const QSet<QString>& ids)
{
    if (!project || loadedSetup < 0)
        return;
    resetPlayback();
    commandRow = 0;
    passBlocks.clear();
    activeFrame = 0;
    selected.clear();
    const auto& steps = project->programs[loadedSetup].transitions;
    for (int i = 0; i < steps.size(); ++i)
        if (ids.contains(steps[i].id))
        {
            stageButtons.value(stages[i])->setChecked(true);
            selected.insert(steps[i].id);
        }
    highlightSelection();
}
void InspectionView::highlightSelection()
{
    if (!project)
        return;
    const auto& p = project->programs[setupIndex()];
    QSet<int> blocks;
    int passCount = 0;
    for (const auto& t : p.transitions)
        if (selected.contains(t.id))
        {
            for (auto block : t.blocks)
                blocks.insert(block);
            passCount += t.passCount();
        }
    if (!passBlocks.isEmpty())
    {
        blocks.intersect(passBlocks);
        passCount = 1;
    }
    QList<QTextEdit::ExtraSelection> selections;
    if (commandRow)
    {
        QTextEdit::ExtraSelection item;
        item.cursor = QTextCursor(code->document()->findBlockByNumber(commandRow - 1));
        item.format.setBackground(selection());
        item.format.setProperty(QTextFormat::FullWidthSelection, true);
        selections.append(item);
    }
    for (const auto& m : p.verification.moves)
        if (blocks.contains(m.line) || m.line == activeFrame)
        {
            const auto source = code->document()->findBlockByNumber(m.physicalLine - 1);
            if (!source.isValid())
                continue;
            QTextEdit::ExtraSelection item;
            item.cursor = QTextCursor(source);
            auto background = selection();
            if (m.line == activeFrame)
            {
                const auto tint = accentColor();
                background = QColor::fromRgbF(std::lerp(background.redF(), tint.redF(), .45f),
                                              std::lerp(background.greenF(), tint.greenF(), .45f),
                                              std::lerp(background.blueF(), tint.blueF(), .45f));
            }
            item.format.setBackground(background);
            item.format.setProperty(QTextFormat::FullWidthSelection, true);
            selections.append(item);
        }
    code->setExtraSelections(selections);
    codeScroll->setMarkedLines(selections, code->blockCount());
    trajectory->selectBlocks(blocks, activeFrame, passCount == 1);
    const auto* step = selectedStep();
    editCut->setEnabled(!pending && step && !step->surface.isEmpty() && !step->blocks.isEmpty() &&
                        p.verification.ok && hasProfile(project->parameters));
    syncManager();
    updateSummary();
}
void InspectionView::updateSummary()
{
    const auto measure = activeFrame && project && loadedSetup >= 0
                             ? frameMeasure(project->programs[loadedSetup], activeFrame) : QString{};
    const auto frame = activeFrame ? QString("N%1   ").arg(activeFrame) + (measure.isEmpty() ? QString{} : measure + "   ")
                                  : QString{};
    QString text = frame.trimmed();
    if (pending)
        text = project ? "Показана предыдущая УП: параметры изменены." : "УП ещё не сформирована";
    else if (commandRow)
    {
        const auto line = code->document()->findBlockByNumber(commandRow - 1).text();
        const auto word = line.section(' ', 1, 1);
        text = line.section(' ', 0, 0) + "   ";
        if (word.startsWith('T'))
            text += tr("Выбор инструмента") + "   ";
        else if (word.startsWith('S'))
            text += tr("Обороты шпинделя") + "   ";
        else if (word == "M5")
            text += tr("Останов шпинделя") + "   ";
        else if (word == "M30")
            text += tr("Конец программы") + "   ";
        text += line.section(' ', 1);
    }
    else if (selected.size() == 1)
    {
        if (const auto* step = selectedStep())
        {
            const auto& t = *step;
            const auto name = t.toolName.isEmpty() ? toolLabels(project->parameters).value(t.tool).name : t.toolName;
            const auto tool = t.tool + " D" + QString::number(t.corrector) + " — " + name;
            auto id = frame + t.id;
            if (activeFrame && t.strokes.size() > 1)
            {
                const auto at = t.blocks.indexOf(activeFrame);
                int end = 0;
                for (int i = 0; at >= 0 && i < t.strokes.size(); ++i)
                {
                    end += t.strokes[i].moveCount;
                    if (at < end)
                    {
                        id += tr("   Проход %1/%2").arg(i + 1).arg(t.strokes.size());
                        break;
                    }
                }
            }
            text = id + "  " + t.title + "\n" + tool + "\n" +
                   "f " + localized(t.feed) + " мм/об   n " + localized(t.rpm) +
                   " об/мин   G1 " + localized(t.cutMinutes, 3) + " мин";
        }
    }
    else if (!selected.isEmpty())
    {
        double minutes = 0;
        int passes = 0;
        for (const auto& t : project->programs.at(loadedSetup).transitions)
            if (selected.contains(t.id))
            {
                minutes += t.cutMinutes;
                passes += t.passCount();
            }
        text = frame + "Переходов: " + QString::number(selected.size()) + "   Проходов: " +
               QString::number(passes) + "   G1 " + localized(minutes, 3) + " мин";
    }
    programNotice->setVisible(pending);
    if (pending)
    {
        if (blockingProblem.isEmpty())
            programNotice->setText(text.toHtmlEscaped());
        else
        {
            text = (project ? tr("Показана предыдущая УП. ") : QString{}) +
                   tr("Запуск недоступен. ") + blockingProblem;
            programNotice->setText(tr("%1 &nbsp; <a href=\"fix\" style=\"color:%2\">Перейти к ошибке</a>")
                .arg(text.toHtmlEscaped().replace('\n', "<br>"), accentColor().name()));
        }
    }
    const auto file = project && loadedSetup >= 0 ? project->programs[loadedSetup].fileName : QString{};
    navigation->programTitle->setToolTip(text.isEmpty() ? file : text + "\n" + file);
    code->setAccessibleDescription(text);
}
void InspectionView::selectCodeFrame()
{
    if (updating || !project || loadedSetup < 0 || code->textCursor().hasSelection())
        return;
    resetPlayback();
    const int physical = code->textCursor().blockNumber() + 1;
    for (const auto& m : project->programs[setupIndex()].verification.moves)
        if (m.physicalLine == physical)
        {
            if (m.line != activeFrame)
                selectFrame(m.line, false, true);
            return;
        }
    if (code->textCursor().block().text().startsWith('N'))
    {
        if (commandRow != physical)
        {
            clearSelection();
            commandRow = physical;
            highlightSelection();
        }
        return;
    }
    if (activeFrame || commandRow)
    {
        activeFrame = 0;
        commandRow = 0;
        highlightSelection();
    }
}
void InspectionView::selectFrame(int line, bool keepSelection, bool fromCode)
{
    if (!project)
        return;
    resetPlayback();
    commandRow = 0;
    const auto& p = project->programs[setupIndex()];
    int row = -1;
    for (int i = 0; i < p.transitions.size(); ++i)
        if (p.transitions[i].blocks.contains(line))
        {
            row = i;
            break;
        }
    const auto& moves = p.verification.moves;
    const auto move = std::find_if(moves.cbegin(), moves.cend(), [line](const auto& m) { return m.line == line; });
    if (move == moves.cend())
        return;
    if (move->mode == "G0")
        rapids->setChecked(true);
    if (!passBlocks.contains(line) || (keepSelection && row >= 0 && !selected.contains(p.transitions[row].id)))
        passBlocks.clear();
    updating = true;
    // Keep an explicit group while reading its frames. Moving through the program must not grow it.
    const bool inGroup = fromCode && row >= 0 && selected.contains(p.transitions.at(row).id);
    if (!keepSelection && !inGroup)
        selected.clear();
    if (row >= 0)
    {
        stageButtons.value(stages[row])->setChecked(true);
        selected.insert(p.transitions[row].id);
    }
    activeFrame = line;
    if (!fromCode)
        moveCodeCursor(move->physicalLine);
    updating = false;
    highlightSelection();
}
} // namespace pf::ui
