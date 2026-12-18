#include "machining_tree.h"
#include "route_list.h"
#include "core/turning_profile.h"
#include <QMouseEvent>
#include "inspection_view.h"
#include "tool_pages.h"
#include "theme.h"
#include <QPainter>
#include <QHeaderView>
#include <QResizeEvent>
#include <QScopedValueRollback>
#include <QStyle>
#include <QStyledItemDelegate>
#include <algorithm>

namespace pf::ui
{
namespace
{
enum Node { Operation = QTreeWidgetItem::UserType, Step, Detail, Passes, Stroke };
enum Role { SetupIndex = Qt::UserRole, StepIndex, StrokeStart, StrokeCount, Caption, Value, Stage, SpeedField };

// The tree has one column. Dimension and cutting values share a right edge,
// while the transition names and long tool descriptions may wrap.
class BranchDelegate final : public QStyledItemDelegate
{
  public:
    explicit BranchDelegate(QTreeWidget* owner) : QStyledItemDelegate(owner), tree(owner) {}
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const auto& fm = option.fontMetrics;
        int width = tree->viewport()->width() - tree->indentation();
        for (auto parent = index.parent(); parent.isValid(); parent = parent.parent())
            width -= tree->indentation();
        if (index.data(Caption).isValid())
        {
            const auto fit = valueLayout(fm, index, width);
            return {width, fit.y + fit.height + 8};
        }
        auto size = QStyledItemDelegate::sizeHint(option, index);
        if (index.data(Qt::DecorationRole).isValid())
            width -= tree->iconSize().width() + 4;
        const auto box = fm.boundingRect(QRect(0, 0, std::max(1, width - 12), QWIDGETSIZE_MAX),
                                         Qt::TextWordWrap, index.data().toString());
        size.setHeight(std::max(size.height(), box.height() + 6));
        return size;
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        if (!index.data(Caption).isValid())
            return QStyledItemDelegate::paint(painter, option, index);
        const auto label = index.data(Caption).toString();
        const auto value = index.data(Value).toString();
        const auto& fm = option.fontMetrics;
        const QRect rect = option.rect.adjusted(5, 3, -7, -3);
        const auto fit = valueLayout(fm, index, option.rect.width());
        painter->save();
        painter->setClipRect(option.rect);
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        painter->fillRect(option.rect, selected ? selection() : paper());
        painter->setPen(selected ? ink() : muted());
        painter->drawText(rect, Qt::AlignLeft | (fit.y ? Qt::AlignTop : Qt::AlignVCenter), label);
        const bool link = index.data(SpeedField).isValid();
        painter->setPen(link ? accentColor() : ink());
        if (link && option.state.testFlag(QStyle::State_MouseOver))
        {
            auto font = painter->font();
            font.setUnderline(true);
            painter->setFont(font);
        }
        painter->drawText(rect.adjusted(fit.x, fit.y, 0, 0), Qt::AlignRight | Qt::AlignVCenter | fit.wrap, value);
        painter->restore();
    }
  private:
    struct ValueLayout { int x, y, height, wrap; };
    ValueLayout valueLayout(const QFontMetrics& fm, const QModelIndex& index, int width) const
    {
        const auto value = index.data(Value).toString();
        const int col = std::max(fm.horizontalAdvance(tr("Обороты")),
                                 fm.horizontalAdvance(index.data(Caption).toString())) + 4;
        const int available = std::max(1, width - 12);
        if (fm.horizontalAdvance(value) <= available - col)
            return {col, 0, fm.height(), 0};
        // Keep values with their units and prefer complete words in tool names.
        const QRect bounds(0, 0, available, QWIDGETSIZE_MAX);
        int wrap = Qt::TextWordWrap;
        auto box = fm.boundingRect(bounds, wrap, value);
        if (box.width() > available)
        {
            wrap |= Qt::TextWrapAnywhere;
            box = fm.boundingRect(bounds, wrap, value);
        }
        return {0, fm.height() + 2, std::max(box.height(), fm.height()), wrap};
    }
    QTreeWidget* tree;
};

QTreeWidgetItem* branch(QTreeWidgetItem* parent, int type, const QString& text, int setup, int row)
{
    auto* node = new QTreeWidgetItem(parent, {text}, type);
    node->setData(0, SetupIndex, setup);
    node->setData(0, StepIndex, row);
    return node;
}
}

MachiningTree::MachiningTree(QWidget* parent) : QTreeWidget(parent)
{
    setObjectName("machiningTree");
    setAccessibleName(tr("Менеджер обработок"));
    setHeaderHidden(true);
    setMouseTracking(true);
    setIndentation(12);
    setSelectionMode(ExtendedSelection);
    setIconSize({16, 16});
    setItemDelegate(new BranchDelegate(this));
    setWordWrap(true);
    setMinimumWidth(180);
    setHorizontalScrollMode(ScrollPerPixel);
    setVerticalScrollMode(ScrollPerPixel);
    header()->setStretchLastSection(false);
    header()->setSectionResizeMode(0, QHeaderView::Stretch);
    connect(this, &QTreeWidget::itemExpanded, this, &MachiningTree::addPasses);
    connect(this, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* node)
    {
        // follow() blocks signals. A manual fold returns control of this branch to the user.
        const auto index = indexFromItem(node);
        if (openedStep == index || openedGroup == index)
        {
            openedStep = QPersistentModelIndex();
            openedGroup = QPersistentModelIndex();
        }
    });
    const auto choose = [this](QTreeWidgetItem* node)
    {
        if (!node || navigating)
            return;
        followingFrame = false;
        const QScopedValueRollback guard(navigating, true);
        const int setup = node->data(0, SetupIndex).toInt(), row = node->data(0, StepIndex).toInt();
        QSet<int> blocks;
        if (node->type() == Stroke)
        {
            const auto& step = steps[setup][row];
            const auto start = node->data(0, StrokeStart).toInt();
            const auto count = node->data(0, StrokeCount).toInt();
            for (int i = start; i < start + count; ++i)
                blocks.insert(step.blocks[i]);
        }
        QSet<QString> ids;
        for (auto* item : selectedItems())
        {
            const auto index = item->data(0, StepIndex).toInt();
            const bool sameSetup = item->data(0, SetupIndex).toInt() == setup;
            if (item != node && (!sameSetup || node->type() != Step || item->type() != Step))
            {
                const QSignalBlocker blockSelection(this);
                item->setSelected(false);
                if (!sameSetup || node->type() != Step || index < 0)
                    continue;
                // A code click follows a pass. Ctrl-selecting another transition
                // compares both transitions, without dropping the first one.
                topLevelItem(setup)->child(index)->setSelected(true);
            }
            if (index >= 0)
                ids.insert(steps.at(setup).at(index).id);
        }
        if (row < 0)
            node->setExpanded(true);
        Q_EMIT branchChosen(setup, row, blocks, ids);
    };
    connect(this, &QTreeWidget::itemSelectionChanged, this, [this, choose]
    {
        chosenOnPress = true;
        auto* current = currentItem();
        if (current && !current->isSelected() && !selectedItems().isEmpty())
            current = selectedItems().first();
        choose(current);
    });
    connect(this, &QTreeWidget::itemClicked, this, [this, choose](QTreeWidgetItem* node)
    {
        // A linked NC line can already point at this pass, without restricting
        // the cursor or the drawing to its blocks. A direct click restricts it.
        // Re-selecting the current setup also restores its overview after it was hidden.
        if (followingFrame || (node->type() == Operation && !chosenOnPress))
            choose(node);
    });
}

bool MachiningTree::speedSelected() const
{
    return currentItem() && currentItem()->data(0, SpeedField).toBool();
}

bool MachiningTree::onValue(QPoint position) const
{
    auto* node = itemAt(position);
    if (!node || !node->data(0, SpeedField).isValid())
        return false;
    const auto rect = visualItemRect(node);
    const auto width = fontMetrics().horizontalAdvance(node->data(0, Value).toString());
    return position.x() >= rect.right() - width - 10 &&
           position.y() >= rect.bottom() - fontMetrics().height() - 7;
}

void MachiningTree::mousePressEvent(QMouseEvent* e)
{
    chosenOnPress = false;
    QTreeWidget::mousePressEvent(e);
}

void MachiningTree::mouseDoubleClickEvent(QMouseEvent* e)
{
    // Qt delivers the second quick press as a double click. On a branch
    // arrow it must follow the same path as the first press.
    if (e->button() == Qt::LeftButton)
    {
        if (auto* node = itemAt(e->pos()))
        {
            const int offset = visualItemRect(node).left() - e->pos().x();
            if (offset > 0 && offset <= indentation())
                return mousePressEvent(e);
        }
    }
    QTreeWidget::mouseDoubleClickEvent(e);
}

void MachiningTree::mouseMoveEvent(QMouseEvent* e)
{
    QTreeWidget::mouseMoveEvent(e);
    viewport()->setCursor(onValue(e->pos()) ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

void MachiningTree::mouseReleaseEvent(QMouseEvent* e)
{
    const bool edit = e->button() == Qt::LeftButton && !e->modifiers() && onValue(e->pos()) &&
                      itemAt(e->pos()) == currentItem() && state() != DraggingState;
    QTreeWidget::mouseReleaseEvent(e);
    if (edit)
        Q_EMIT editRequested();
}

void MachiningTree::rebuild(const Project& project, int setup)
{
    const QSignalBlocker guard(this);
    clear();
    followingFrame = false;
    steps.clear();
    const auto tools = toolLabels(project.parameters);
    const bool profile = hasProfile(project.parameters);
    const auto shape = profile ? profileOf(project.parameters) : TurningProfile{};
    for (int i = 0; i < project.programs.size(); ++i)
    {
        const auto& program = project.programs[i];
        steps.append(program.transitions);
        const auto name = program.setup.flipped ? tr("После переворота") : tr("Первый установ");
        auto* operation = branch(invisibleRootItem(), Operation, program.setupId + "   " + name, i, -1);
        auto font = this->font();
        font.setBold(true);
        operation->setFont(0, font);
        operation->setExpanded(i == setup);
        for (int row = 0; row < program.transitions.size(); ++row)
        {
            const auto& t = program.transitions[row];
            // Keep the stage in the overview and the cutting limits with its parameters.
            const auto stage = t.title.indexOf(" — ");
            const auto suffix = stage < 0 ? -1 : t.title.indexOf(", ", stage + 3);
            auto* step = branch(operation, Step, t.id + "   " + t.title.left(suffix), i, row);
            if (suffix >= 0)
                step->setData(0, Qt::AccessibleTextRole, t.id + "   " + t.title);
            const auto type = pathStage(t);
            step->setData(0, Stage, int(type));
            step->setIcon(0, strokeIcon(stageColor(type)));
            const auto tool = tools.constFind(t.tool);
            const auto title = !t.toolName.isEmpty() || tool == tools.cend() ? t.toolName : tool->name;
            const auto detail = [&](const QString& name, const QString& value)
            {
                auto* item = branch(step, Detail, name + "  " + value, i, row);
                item->setData(0, Caption, name);
                item->setData(0, Value, value);
                return item;
            };
            detail(t.tool + " D" + QString::number(t.corrector), title);
            auto* feed = detail(tr("Подача"), tr("%1 мм/об").arg(localized(t.feed)));
            auto* rpm = detail(tr("Обороты"), tr("%1 об/мин").arg(localized(t.rpm)));
            if (profile && program.verification.ok && !t.surface.isEmpty() && !t.blocks.isEmpty())
            {
                step->setToolTip(0, t.title + tr("\nF2 — изменить режимы резания"));
                feed->setData(0, SpeedField, false);
                rpm->setData(0, SpeedField, true);
                feed->setToolTip(0, t.finishing ? tr("Изменить чистовую подачу") : tr("Изменить подачу"));
                rpm->setToolTip(0, spindleHint(shape, t, project.parameters.n("rpmMax")) +
                                   tr("\nНажмите, чтобы изменить режим в «Обработке»."));
            }
            if (t.kind != "face" && t.diameter > 0)
                detail(tr("Диаметр"), tr("%1 мм").arg(localized(t.diameter)));
            detail("Z", t.kind == "face" ? tr("%1 мм").arg(localized(t.zEnd))
                                        : tr("%1 → %2 мм").arg(localized(t.zStart), localized(t.zEnd)));
            if (suffix >= 0)
                detail(tr("Контур"), t.title.mid(suffix + 2));
            detail(project.analyticMachining || shape.hasShoulderFillet() ? tr("Время рабочей подачи") : tr("Время G1"),
                   tr("%1 мин").arg(localized(t.cutMinutes, 3)));
            if (t.blocks.isEmpty())
                continue;
            const auto caption = t.strokes.isEmpty() ? tr("Кадры УП (%1)").arg(t.blocks.size())
                                                       : tr("Проходы (%1)").arg(t.strokes.size());
            auto* group = branch(step, Passes, caption, i, row);
            group->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
        }
    }
    measureTitles();
}

void MachiningTree::measureTitles()
{
    // Measure both setups once, including collapsed rows. Expanding passes
    // or switching programs must not move the splitter or the toolbar.
    const auto fm = fontMetrics();
    int widest = 0;
    for (int i = 0; i < topLevelItemCount(); ++i)
    {
        const auto* operation = topLevelItem(i);
        for (int j = 0; j < operation->childCount(); ++j)
            widest = std::max(widest, fm.horizontalAdvance(operation->child(j)->text(0)));
    }
    // Allow two branch indents, the stage icon, text margins and a scrollbar.
    // Exceptionally long custom names may wrap instead of squeezing the drawing.
    const int padding = 2 * indentation() + iconSize().width() + 16 +
                        style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, this) + 2;
    const int normal = fm.horizontalAdvance(tr("010.03   Передний торец — черновая")) + 74;
    titleWidth = std::clamp(widest + padding, normal, normal + 4 * fm.height());
}

void MachiningTree::changeEvent(QEvent* event)
{
    QTreeWidget::changeEvent(event);
    if (event->type() != QEvent::PaletteChange && event->type() != QEvent::FontChange)
        return;
    if (event->type() == QEvent::FontChange)
        measureTitles();
    // Rebuilding the tree would discard open passes, the current frame and multi-selection.
    auto heading = font();
    heading.setBold(true);
    for (int i = 0; i < topLevelItemCount(); ++i)
    {
        auto* operation = topLevelItem(i);
        operation->setFont(0, heading);
        if (event->type() == QEvent::PaletteChange)
            for (int j = 0; j < operation->childCount(); ++j)
            {
                auto* step = operation->child(j);
                step->setIcon(0, strokeIcon(stageColor(PathStage(step->data(0, Stage).toInt()))));
            }
    }
}

void MachiningTree::resizeEvent(QResizeEvent* e)
{
    QTreeWidget::resizeEvent(e);
    if (e->size().width() != e->oldSize().width())
        scheduleDelayedItemsLayout();
}

void MachiningTree::addPasses(QTreeWidgetItem* group)
{
    if (group->type() != Passes || group->childCount())
        return;
    const int setup = group->data(0, SetupIndex).toInt(), row = group->data(0, StepIndex).toInt();
    const auto& step = steps[setup][row];
    const auto axis = step.kind == "face" || step.kind == "drill" ? "Z " : "X ";
    int start = 0;
    for (int i = 0; start < step.blocks.size(); ++i)
    {
        const bool known = i < step.strokes.size();
        const int count = known ? step.strokes[i].moveCount : 1;
        if (count < 1 || start + count > step.blocks.size())
            break;
        QString label;
        if (known)
            label = QString::number(i + 1) + "    " + axis + localized(step.strokes[i].coordinate) + "    ";
        label += "N" + QString::number(step.blocks[start]);
        if (count > 1)
            label += "–N" + QString::number(step.blocks[start + count - 1]);
        auto* node = branch(group, Stroke, label, setup, row);
        node->setData(0, StrokeStart, start);
        node->setData(0, StrokeCount, count);
        start += count;
    }
}

void MachiningTree::follow(int setup, const QSet<QString>& selection, int frame, Focus focus)
{
    // During a scan, service blocks have no transition. Leave the last row
    // in place while the code and the canvas clear the previous motion.
    const bool scanning = focus == Focus::Transition;
    if (navigating || (scanning && selection.isEmpty()))
        return;
    const QSignalBlocker guard(this);
    auto* operation = topLevelItem(setup);
    clearSelection();
    followingFrame = false;
    if (!operation)
    {
        setCurrentItem(nullptr);
        return;
    }
    if (!scanning)
        operation->setExpanded(true);
    QTreeWidgetItem* target = nullptr;
    for (int row = 0; operation->isExpanded() && row < operation->childCount(); ++row)
    {
        const auto& step = steps.at(setup).at(row);
        if (!selection.contains(step.id))
            continue;
        auto* item = operation->child(row);
        const auto at = frame ? step.blocks.indexOf(frame) : -1;
        if (!scanning && at >= 0)
        {
            auto* group = item->child(item->childCount() - 1);
            if (group && group->type() == Passes)
            {
                addPasses(group);
                for (int i = 0; i < group->childCount(); ++i)
                {
                    auto* node = group->child(i);
                    const auto first = node->data(0, StrokeStart).toInt();
                    if (at >= first && at < first + node->data(0, StrokeCount).toInt())
                    {
                        item = node;
                        break;
                    }
                }
            }
        }
        item->setSelected(true);
        if (!target || at >= 0)
            target = item;
    }
    if (!target)
    {
        target = operation;
        operation->setSelected(true);
    }
    if (!scanning && (target->type() == Stroke || target == operation))
        followPass(target->type() == Stroke ? target : nullptr);
    const bool changed = currentItem() != target;
    setCurrentItem(target, 0, QItemSelectionModel::NoUpdate);
    followingFrame = frame != 0;
    if (changed || !scanning)
        revealCurrent();
}

void MachiningTree::followPass(QTreeWidgetItem* pass)
{
    // Close only branches revealed by a direct link from a block or a tool.
    // Playback and manually opened branches are independent.
    const auto followNode = [this](QPersistentModelIndex& opened, QTreeWidgetItem* next)
    {
        if (auto* previous = itemFromIndex(opened); previous && previous != next)
        {
            previous->setExpanded(false);
            opened = QPersistentModelIndex();
        }
        if (next && !next->isExpanded())
        {
            next->setExpanded(true);
            opened = indexFromItem(next);
        }
    };
    auto* group = pass ? pass->parent() : nullptr;
    followNode(openedStep, group ? group->parent() : nullptr);
    followNode(openedGroup, group);
}

bool MachiningTree::fullyExpanded() const
{
    for (int i = 0; i < topLevelItemCount(); ++i)
    {
        const auto* operation = topLevelItem(i);
        if (!operation->isExpanded())
            return false;
        for (int row = 0; row < operation->childCount(); ++row)
        {
            const auto* step = operation->child(row);
            const auto* last = step->child(step->childCount() - 1);
            if (!step->isExpanded() || (last && last->type() == Passes && !last->isExpanded()))
                return false;
        }
    }
    return topLevelItemCount() > 0;
}

void MachiningTree::setAllExpanded(bool expand)
{
    // An explicit choice takes ownership of branches previously opened by a code link.
    const QSignalBlocker guard(this);
    openedStep = openedGroup = QPersistentModelIndex();
    if (!expand)
    {
        expandToDepth(0);
        auto* current = currentItem();
        while (current && current->parent() && current->parent()->parent())
            current = current->parent();
        if (current)
            scrollToItem(current, EnsureVisible);
        return;
    }
    for (int i = 0; i < topLevelItemCount(); ++i)
    {
        auto* operation = topLevelItem(i);
        for (int row = 0; row < operation->childCount(); ++row)
        {
            auto* step = operation->child(row);
            if (auto* last = step->child(step->childCount() - 1))
                addPasses(last);
        }
    }
    expandAll();
    revealCurrent();
}

void MachiningTree::revealCurrent()
{
    auto* target = currentItem();
    if (!target || !isVisible() || !visualItemRect(target).isValid())
        return;
    scrollToItem(target, EnsureVisible);
    if (target->type() != Stroke)
        return;
    // A link from a tool or from the NC text should identify the operation as
    // well as the pass. Keep the pass in view first when space is limited.
    const int top = visualItemRect(target).bottom() + 1 - viewport()->height();
    auto* step = target->parent()->parent();
    const auto heading = visualItemRect(step);
    if (heading.isValid() && heading.top() < 0 && heading.top() >= top)
        scrollToItem(step, EnsureVisible);
}
} // namespace pf::ui
