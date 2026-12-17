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
#include <QSignalBlocker>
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
PathStage pathStage(const Transition& step)
{
    if (step.kind == "drill")
        return PathStage::Drill;
    return step.finishing ? PathStage::Finish : PathStage::Rough;
}

QString stageLabel(PathStage stage, bool chamfer)
{
    switch (stage)
    {
    case PathStage::Rough: return chamfer ? QObject::tr("Черн. фаска") : QObject::tr("Черновой");
    case PathStage::Finish: return chamfer ? QObject::tr("Чист. фаска") : QObject::tr("Чистовой");
    case PathStage::Drill: return QObject::tr("Сверление");
    }
    return {};
}

QColor stageColor(PathStage stage)
{
    switch (stage)
    {
    case PathStage::Rough: return dark() ? QColor("#eeb65d") : QColor("#b48900");
    case PathStage::Finish: return feedColor();
    case PathStage::Drill: return dark() ? QColor("#c2a0ff") : QColor("#7945b3");
    }
    return ink();
}

QIcon allItemsIcon()
{
    QPixmap lines(32, 32);
    lines.setDevicePixelRatio(2.);
    lines.fill(Qt::transparent);
    QPainter painter(&lines);
    painter.setPen(QPen(ink(), 1.5, Qt::SolidLine, Qt::FlatCap));
    for (int y : {4, 8, 12})
        painter.drawLine(0, y, 16, y);
    painter.end();
    return QIcon(lines);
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

QString groovePassHint(const Program& program, const Transition& step, int firstLine, int lastLine, double clearanceX)
{
    const auto& moves = program.verification.moves;
    const auto cut = std::find_if(moves.cbegin(), moves.cend(), [&](const auto& m)
                                  { return m.line >= firstLine && m.line <= lastLine && m.mode == "G1"; });
    if (cut == moves.cend() || cut == moves.cbegin())
        return {};
    const auto layer = step.passes.indexOf(cut->x);
    if (layer < 0)
        return {};
    const double from = (cut - 1)->x;
    const double previous = layer ? step.passes[layer - 1] : step.startDiameter;
    const double lead = (from - previous) / 2.;
    const auto note = lead > clearanceX + .0005
        ? QObject::tr("Подача от X%1 с учётом высоты стенки у края пластины.").arg(localized(from))
        : QObject::tr("Подвод на G1 от X%1 до X%2 (%3 мм по радиусу).")
              .arg(localized(from), localized(previous), localized(lead, 4));
    return note + QObject::tr("\nСлой по дну %1 мм на сторону (Ø%2 → Ø%3).")
                      .arg(localized((previous - cut->x) / 2., 4), localized(previous), localized(cut->x));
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
    if (at->mode == "G1" && at->x == from.x && at->z < from.z && from.z <= 0)
        for (const auto& t : program.transitions)
            if (t.kind == "outer" && t.finishing && !t.endChamfer && t.blocks.contains(line) &&
                from.z > t.zStart && at->z < t.zStart)
                return result + "   До начала шейки по Z " + localized(from.z - t.zStart) + " мм";
    if (at->mode != "G0" || at->x != from.x || at->z <= from.z)
        return result;

    // Measure against the preceding longitudinal cut of this stroke. Do not
    // label the travel above a blank, a tool change or a bore as a clearance.
    for (const auto& t : program.transitions)
    {
        if (t.kind != "outer" || t.finishing || t.endChamfer)
            continue;
        auto offset = t.blocks.indexOf(line);
        if (offset < 0)
            continue;
        for (const auto& stroke : t.strokes)
        {
            if (offset >= stroke.moveCount)
            {
                offset -= stroke.moveCount;
                continue;
            }
            for (auto m = at - 1; m > moves.cbegin() && at - m <= offset; --m)
                if (m->mode == "G1" && m->x == (m - 1)->x && m->z < (m - 1)->z && at->x > m->x)
                    return result + "   Возврат после Ø" + localized(m->x, 3) + " на X" + localized(at->x, 3) +
                           "   Отвод " + localized((at->x - m->x) / 2.) + " мм на сторону";
            break;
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
        setToolTip(fold ? tr("Свернуть до списка переходов") : tr("Развернуть все переходы и проходы"));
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

TrajectoryFilters::TrajectoryFilters(Scope mode, QWidget* parent) : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    const bool nc = mode == AllTransitions;
    const QString prefix = nc ? "show" : "cutPreview";
    stages->setObjectName(nc ? "trajectoryStages" : "cutPreviewStages");
    dropdown->setObjectName(nc ? "trajectoryFilters" : "cutPreviewFilters");
    dropdown->setProperty("toolbarAction", true);
    dropdown->setCursor(Qt::PointingHandCursor);
    dropdown->setToolTip(tr("Фильтры траектории"));
    dropdown->setAccessibleName(dropdown->toolTip());
    auto* menu = dropdown->menu();
    menu->setObjectName("trajectoryFilterMenu");
    const auto add = [&](QWidget* group, const QString& name, const QString& text)
    {
        auto* button = new SelectionButton(group);
        button->setObjectName(prefix + name);
        button->setAccessibleName(text);
        button->setToolTip(text);
        button->setFocusPolicy(Qt::StrongFocus);
        button->setCursor(Qt::PointingHandCursor);
        button->setChecked(true);

        auto* action = menu->addAction(text);
        action->setObjectName(button->objectName() + "Action");
        action->setCheckable(true);
        action->setChecked(button->isChecked());
        connect(action, &QAction::triggered, button, &QToolButton::setChecked);
        connect(button, &QToolButton::toggled, action, &QAction::setChecked);
        connect(menu, &QMenu::aboutToShow, action, [button, action]
        {
            // The whole group can be hidden when only the menu fits.
            action->setVisible(!button->isHidden());
            action->setEnabled(button->isEnabled());
            action->setProperty("trailingIcon", button->icon());
        });
        return button;
    };
    if (nc)
    {
        scope = new QWidget(this);
        scope->setObjectName("trajectoryScope");
        all = add(scope, "AllTransitions", tr("Все переходы"));
        menu->addSeparator();
    }
    const auto addStage = [&](PathStage stage, const QString& name)
    {
        stageButtons.insert(stage, add(stages, name, stageLabel(stage)));
    };
    addStage(PathStage::Rough, "Roughing");
    addStage(PathStage::Finish, "Finishing");
    addStage(PathStage::Drill, "Drilling");
    rapids = add(stages, "Rapids", tr("Холостой"));
    for (auto* button : stageButtons)
        button->hide();
    updateSymbols();
}

void TrajectoryFilters::bindCanvas(TrajectoryCanvas* path)
{
    connect(rapids, &QToolButton::toggled, path, &TrajectoryCanvas::showRapids);
    auto* menu = dropdown->menu();
    auto* divider = menu->addSeparator();
    tip = menu->addAction(tr("Фаски по координатам УП"));
    tip->setObjectName(all ? "showProgrammedTip" : "cutPreviewProgrammedTip");
    tip->setCheckable(true);
    tip->setToolTip(tr("Показать путь условной вершины вместо контура по режущей кромке."));
    connect(menu, &QMenu::aboutToShow, path, [path, divider, tip = tip]
    {
        const bool available = path->hasChamferPath();
        divider->setVisible(available);
        tip->setVisible(available);
    });
    connect(tip, &QAction::toggled, path, &TrajectoryCanvas::showProgrammedTip);
}

void TrajectoryFilters::setStages(const QSet<PathStage>& available)
{
    for (auto it = stageButtons.cbegin(); it != stageButtons.cend(); ++it)
        it.value()->setVisible(available.contains(it.key()));
    updateGeometry();
    arrange();
}

int TrajectoryFilters::sampleCount() const
{
    const int visible = int(std::count_if(stageButtons.cbegin(), stageButtons.cend(),
                                         [](auto* button) { return !button->isHidden(); }));
    return visible + 1 + int(all != nullptr); // Rapid moves and optional scope.
}

int TrajectoryFilters::inlineWidth(bool minimum) const
{
    return (all ? ToolbarGroupGap : 0) + sampleCount() * (minimum ? minimumSample : sampleWidth) + arrowWidth;
}

QSize TrajectoryFilters::sizeHint() const
{
    return {inlineWidth(false), std::max(SidebarControlSize, fontMetrics().height() + 10)};
}

QSize TrajectoryFilters::minimumSizeHint() const
{
    return {stackedWidth, sizeHint().height()};
}

void TrajectoryFilters::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    arrange();
}

void TrajectoryFilters::arrange()
{
    const bool samples = width() >= inlineWidth(true);
    int x = 0;
    if (scope)
        scope->setVisible(samples);
    stages->setVisible(samples);
    if (samples)
    {
        const int gap = all ? ToolbarGroupGap : 0;
        const int sample = std::min(sampleWidth, (width() - arrowWidth - gap) / sampleCount());
        if (scope)
        {
            scope->setGeometry(0, 0, sample, height());
            all->setGeometry(scope->rect());
            x = sample + gap;
        }
        // Only the coloured stage samples share a continuous active stripe.
        const int start = x;
        for (auto* button : stageButtons)
            if (!button->isHidden())
            {
                button->setGeometry(x - start, 0, sample, height());
                x += sample;
            }
        rapids->setGeometry(x - start, 0, sample, height());
        x += sample;
        stages->setGeometry(start, 0, x - start, height());
    }
    if (dropdown->icon().isNull() != samples)
        dropdown->setIcon(samples ? QIcon{} : filterStack);
    dropdown->setGeometry(x, 0, samples ? arrowWidth : stackedWidth, height());
}

void TrajectoryFilters::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::PaletteChange)
        updateSymbols();
}

void TrajectoryFilters::updateSymbols()
{
    for (auto it = stageButtons.cbegin(); it != stageButtons.cend(); ++it)
        it.value()->setIcon(strokeIcon(stageColor(it.key())));
    rapids->setIcon(strokeIcon(rapidColor(), true));

    QPixmap stack(32, 32);
    stack.setDevicePixelRatio(2.);
    stack.fill(Qt::transparent);
    if (all)
        all->setIcon(allItemsIcon());
    QPainter painter(&stack);
    strokeIcon(stageColor(PathStage::Rough)).paint(&painter, 0, -5, 16, 16);
    strokeIcon(stageColor(PathStage::Finish)).paint(&painter, 0, 0, 16, 16);
    strokeIcon(rapidColor(), true).paint(&painter, 0, 5, 16, 16);
    painter.end();
    filterStack = QIcon(stack);
    if (!dropdown->icon().isNull())
        dropdown->setIcon(filterStack);
}

// Each group stays above its own pane, including after a splitter drag.
// Changing the legend must never move the tree, drawing or code vertically.
class InspectionBar final : public QWidget
{
  public:
    explicit InspectionBar(QWidget* parent) : QWidget(parent)
    {
        setObjectName("inspectionModes");
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        for (auto* box : {transport, views})
        {
            box->setContentsMargins(0, 0, 0, 0);
            box->setSpacing(0);
        }
        programTitle->setObjectName("ncProgramTitle");
        programTitle->setTextFormat(Qt::PlainText);
        views->parentWidget()->setObjectName("trajectoryToolbar");
    }

    QHBoxLayout* transport = new QHBoxLayout(new QWidget(this));
    QHBoxLayout* views = new QHBoxLayout(new QWidget(this));
    TrajectoryFilters* filters = new TrajectoryFilters(TrajectoryFilters::AllTransitions, this);

    void alignPanes(qreal left, qreal right)
    {
        treeEdge = left;
        codeEdge = right;
        arrange();
    }

    QLabel* programTitle = new QLabel(this);
    TreeToggle* branches = new TreeToggle(this);

    int toolbarWidth(bool minimum) const
    {
        const int tools = minimum ? views->minimumSize().width() : views->sizeHint().width();
        return tools + ToolbarGroupGap + filters->inlineWidth(minimum) + 2 * SidebarControlInset;
    }

    void arrange()
    {
        if (codeEdge <= treeEdge)
            return; // A hidden page has no splitter geometry yet.
        constexpr int gap = ToolbarGroupGap;
        constexpr int inset = SidebarControlInset;
        const int row = std::max(SidebarControlSize, fontMetrics().height() + 10);
        const int band = std::max(row, SidebarBandHeight) + 1;
        const int y = (band - 1 - row) / 2;
        const int edge = std::max(transport->sizeHint().width() + 2 * inset, qCeil(treeEdge));
        const int start = edge + inset;
        const int space = qFloor(codeEdge) - start - inset;
        const int natural = views->sizeHint().width();
        const int minimum = views->minimumSize().width();
        const bool samples = minimum + gap + filters->inlineWidth(true) <= space;
        const int offset = samples ? gap : inset;
        const int legendWidth = samples ? std::min(space - minimum - offset, filters->inlineWidth(false))
                                        : filters->minimumSizeHint().width();
        const int tools = std::clamp(space - offset - legendWidth, minimum, natural);
        transport->parentWidget()->setGeometry(inset, y, edge - 2 * inset, row);
        views->parentWidget()->setGeometry(start, y, tools, row);
        filters->setGeometry(start + tools + offset, y, legendWidth, row);
        const int x = filters->geometry().right() + 1;
        const int titleX = std::max(qCeil(codeEdge) + PanelInset, x + inset);
        programTitle->setGeometry(titleX, y, std::max(0, width() - titleX - inset), row);
        if (minimumHeight() != band)
            setFixedHeight(band);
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
        const QString field = manager->speedSelected() ? "speed" : (step->finishing ? "finishFeed" : "feed");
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
    navigation->transport->addSpacing(ToolbarGroupGap);
    navigation->transport->addStretch();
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
    filters = navigation->filters;
    auto* all = filters->all;
    auto* rapids = filters->rapids;
    for (auto it = filters->stageButtons.cbegin(); it != filters->stageButtons.cend(); ++it)
    {
        const auto stage = it.key();
        connect(it.value(), &QToolButton::toggled, this, [this, stage](bool visible)
        {
            resetPlayback();
            trajectory->showStage(stage, visible);
        });
    }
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
        button->setMinimumWidth(i ? 46 : 30);
        button->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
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
    // The splitter uses this hard minimum immediately during a resize,
    // before arrangePanels can restore the preferred width.
    code->setMinimumWidth(80);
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
    filters->bindCanvas(trajectory);
    connect(rapids, &QToolButton::toggled, this, &InspectionView::resetPlayback);
    connect(all, &QToolButton::toggled, this, [this](bool on)
    {
        pathScope() = on;
        trajectory->showAll(on);
    });
    connect(code, &QPlainTextEdit::cursorPositionChanged, this, &InspectionView::selectCodeFrame);
    connect(trajectory, &TrajectoryCanvas::blockClicked, this, [this](int line, Qt::KeyboardModifiers modifiers)
            { selectFrame(line, modifiers.testFlag(Qt::ControlModifier)); });
    connect(trajectory, &TrajectoryCanvas::clearSelectionRequested, this, &InspectionView::clearSelection);
    for (auto surface : {static_cast<QWidget*>(code), code->viewport(),
                         static_cast<QWidget*>(trajectory), static_cast<QWidget*>(fit),
                          static_cast<QWidget*>(rapids), static_cast<QWidget*>(all), static_cast<QWidget*>(model),
                          static_cast<QWidget*>(manager), manager->viewport()})
        surface->installEventFilter(this);
    for (auto* button : filters->stageButtons)
        button->installEventFilter(this);
    setFocusProxy(manager);
}
void InspectionView::setCircularTrial(const AnalyticNcTrial& trial)
{
    bool ok = false;
    const auto arcWords = QString::fromStdString(trial.arcWords);
    const auto line = arcWords.section(' ', 0, 0).mid(1).toInt(&ok);
    if (!ok || line <= 0)
        return;
    resetDocument();
    circularTrialLine = line;
    if (auto* solid = navigation->findChild<QToolButton*>("trajectoryView3D"))
        solid->setEnabled(false); // No associated verified solid has been supplied.
    programNotice->hide();
    const QSignalBlocker guard(code);
    code->setPlainText(QString::fromStdString(trial.leadWords) + "\n" + arcWords);
    trajectory->setCircularTrial(trial, line);
    // The usual pending state disables a canvas without a Project. This
    // independently verified view may be inspected but is still not a Project.
    trajectory->setEnabled(true);
}

void InspectionView::selectCircularTrial(bool selectedArc)
{
    QTextEdit::ExtraSelection arc;
    arc.cursor = QTextCursor(code->document()->findBlockByNumber(1));
    auto fill = selection();
    const auto accent = accentColor();
    fill = QColor::fromRgbF(std::lerp(fill.redF(), accent.redF(), .45f),
                           std::lerp(fill.greenF(), accent.greenF(), .45f),
                           std::lerp(fill.blueF(), accent.blueF(), .45f));
    arc.format.setBackground(fill);
    arc.format.setProperty(QTextFormat::FullWidthSelection, true);
    const QList<QTextEdit::ExtraSelection> marks = selectedArc ? QList<QTextEdit::ExtraSelection>{arc}
                                                              : QList<QTextEdit::ExtraSelection>{};
    code->setExtraSelections(marks);
    codeScroll->setMarkedLines(marks, code->blockCount());
    trajectory->selectBlocks(selectedArc ? QSet<int>{circularTrialLine} : QSet<int>{},
                             selectedArc ? circularTrialLine : 0, selectedArc);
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
        filters->all->setChecked(true);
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
bool& InspectionView::pathScope()
{
    // Following the cursor during whole-program playback is not a manual selection.
    const bool overview = selected.isEmpty() || (!playbackRows.isEmpty() && !playSelection);
    return overview ? showSetupPaths : showOtherPaths;
}
void InspectionView::clearSelection()
{
    if (circularTrialLine)
    {
        selectCircularTrial(false);
        return;
    }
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
    filters->all->setChecked(pathScope());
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
    const int fullTree = std::max(manager->minimumWidth(), navigation->transport->sizeHint().width() + 2 * SidebarControlInset);
    // Let long lines scroll horizontally before the code pane can overlap the drawing.
    const int sides = room - trajectory->minimumWidth();
    const int treeFloor = std::clamp(sides - 120, manager->minimumWidth(), fullTree);
    const int codeFloor = std::clamp(sides - treeFloor, code->minimumWidth(), 145);
    const auto alignHeader = [this]
    {
        navigation->alignPanes(manager->width() + workspace->handleWidth() / 2,
                               workspace->width() - code->width() - (rightPane->handleWidth() + 1) / 2);
        if (workspace->y() != navigation->geometry().bottom() + 1)
            layout()->activate();
    };
    // Reserve room for the separate icons even with both splitters moved.
    // The header extends to the centre of each handle, the drawing does not.
    const int margins = (workspace->handleWidth() + 1) / 2 + rightPane->handleWidth() / 2;
    const int canvasFloor = std::clamp(room - treeFloor - codeFloor, trajectory->minimumWidth(),
                                       std::max(280, navigation->toolbarWidth(true) - margins));
    if (room < treeFloor + codeFloor + canvasFloor)
    {
        alignHeader();
        return;
    }
    const int treeTarget = manager->overviewWidth();
    const int codeTarget = code->fontMetrics().horizontalAdvance("N12345 G1 X123.456 Z-123.456 F0.1234") + 32;
    const int drawing = std::max(canvasFloor, qCeil(workspace->width() * .38));
    const int leftAuto = std::max(treeFloor, std::min(treeTarget, room - codeFloor - drawing));
    const int toolbar = navigation->toolbarWidth(false) - margins;
    const int rightAuto = std::clamp(room - leftAuto - std::max(toolbar, room * 42 / 100), codeFloor, codeTarget);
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
    if (circularTrialLine)
        resetDocument();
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
        for (const auto& step : program.transitions)
            available.insert(pathStage(step));
    filters->setStages(available);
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
    if (circularTrialLine)
    {
        circularTrialLine = 0;
        if (auto* solid = navigation->findChild<QToolButton*>("trajectoryView3D"))
            solid->setEnabled(true);
    }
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
    filters->tip->setChecked(false);
    filters->all->setChecked(pathScope());
    for (auto* button : filters->stageButtons)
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
    QSet<PathStage> stages;
    for (const auto& step : p.transitions)
        stages.insert(pathStage(step));
    for (auto it = filters->stageButtons.cbegin(); it != filters->stageButtons.cend(); ++it)
        it.value()->setEnabled(stages.contains(it.key()));
    navigation->programTitle->setText(tr("УП %1").arg(id));
    navigation->programTitle->setToolTip(p.fileName);
    navigation->arrange();
    code->setPlainText(p.text);
    trajectory->setProgram(project->parameters, p);
    updating = false;
    selectTransitions(state.selected, false);
    passBlocks = state.pass;
    if (state.frame)
        selectFrame(state.frame, true, FrameSource::Restore);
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

void InspectionView::selectTransitions(const QSet<QString>& ids, bool reveal)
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
            if (reveal)
                filters->stageButtons.value(pathStage(steps[i]))->setChecked(true);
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
    filters->all->setChecked(pathScope());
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
            if (activeFrame && t.kind == "groove")
            {
                const auto hint = groovePassHint(project->programs[loadedSetup], t, activeFrame, activeFrame,
                                                 project->parameters.n("clearanceX"));
                if (!hint.isEmpty())
                    text += "\n" + hint;
            }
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
    if (!pending && activeFrame)
    {
        const auto marker = trajectory->toolMarkerHint(activeFrame);
        if (!marker.isEmpty())
            text += "\n" + marker;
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
    if (circularTrialLine)
    {
        if (!updating && !code->textCursor().hasSelection())
            selectCircularTrial(code->textCursor().blockNumber() == 1);
        return;
    }
    if (updating || !project || loadedSetup < 0 || code->textCursor().hasSelection())
        return;
    resetPlayback();
    const int physical = code->textCursor().blockNumber() + 1;
    for (const auto& m : project->programs[setupIndex()].verification.moves)
        if (m.physicalLine == physical)
        {
            if (m.line != activeFrame)
                selectFrame(m.line, false, FrameSource::Code);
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
void InspectionView::selectFrame(int line, bool keepSelection, FrameSource source)
{
    if (circularTrialLine)
    {
        if (line == circularTrialLine)
        {
            moveCodeCursor(2);
            selectCircularTrial(true);
        }
        return;
    }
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
    if (source != FrameSource::Restore)
    {
        if (move->mode == "G0")
            filters->rapids->setChecked(true);
        else if (row >= 0)
            filters->stageButtons.value(pathStage(p.transitions[row]))->setChecked(true);
    }
    if (!passBlocks.contains(line) || (keepSelection && row >= 0 && !selected.contains(p.transitions[row].id)))
        passBlocks.clear();
    updating = true;
    // Keep an explicit group while reading its frames. Moving through the program must not grow it.
    const bool inGroup = source == FrameSource::Code && row >= 0 && selected.contains(p.transitions.at(row).id);
    if (!keepSelection && !inGroup)
        selected.clear();
    if (row >= 0)
        selected.insert(p.transitions[row].id);
    activeFrame = line;
    if (source != FrameSource::Code)
        moveCodeCursor(move->physicalLine);
    updating = false;
    highlightSelection();
}
} // namespace pf::ui
