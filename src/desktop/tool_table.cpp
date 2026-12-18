#include "tool_table.h"
#include "controls.h"
#include "inspection_view.h"
#include "tool_pages.h"
#include "profile_length_editor.h"
#include "theme.h"
#include <QMenu>
#include <QScrollBar>
#include <QStyle>
#include <QGridLayout>
#include <QAbstractSpinBox>
#include <QDoubleSpinBox>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QVBoxLayout>
#include <algorithm>

namespace pf::ui
{
namespace
{
enum SurfaceColumn { SetupColumn, SurfaceName, Diameter, Length, Actions, ColumnCount };

// Align each number with its own group of links for a through bore.
class SetupDelegate final : public ItemDelegate
{
  public:
    using ItemDelegate::ItemDelegate;
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const auto text = index.data().toString();
        if ((index.column() != SetupColumn && index.column() != Actions) || !text.contains('\n'))
            return ItemDelegate::paint(painter, option, index);
        QStyleOptionViewItem line(option);
        initStyleOption(&line, index);
        line.state &= ~QStyle::State_HasFocus;
        const auto parts = text.split('\n');
        for (int i = 0; i < parts.size(); ++i)
        {
            line.rect.setTop(option.rect.top() + i * option.rect.height() / int(parts.size()));
            line.rect.setBottom(option.rect.top() + (i + 1) * option.rect.height() / int(parts.size()) - 1);
            line.text = parts.at(i);
            option.widget->style()->drawControl(QStyle::CE_ItemViewItem, &line, painter, option.widget);
        }
        paintKeyboardFocus(painter, option, option.rect);
    }
};
} // namespace

ToolAssignments::ToolAssignments(QWidget* parent) : QWidget(parent)
{
    setObjectName("toolAssignments");
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    addPanelDivider(this, Qt::TopEdge);
    auto* layout = new QVBoxLayout(this);
    layout->setVerticalSizeConstraint(QLayout::SetMinAndMaxSize);
    layout->setContentsMargins(0, 3, 0, 0);
    layout->setSpacing(2);
    auto* header = new QHBoxLayout;
    header->setSpacing(4);
    title = new QLabel(this);
    title->setObjectName("toolAssignmentsTitle");
    title->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    title->setMinimumWidth(1);
    title->setTextFormat(Qt::PlainText);
    auto heading = title->font();
    heading.setBold(true);
    title->setFont(heading);
    header->addWidget(title);
    header->addSpacing(8);
    const auto button = [&](const char* name)
    {
        auto* b = new QPushButton(this);
        b->setObjectName(name);
        b->setFlat(true);
        header->addWidget(b);
        return b;
    };
    change = button("assignTool");
    apply = button("applyToolAssignment");
    header->addStretch();
    all = button("showAssignedSurfaces");
    all->setProperty("toolAction", true);
    all->setProperty("flatSelection", true);
    all->setIcon(allItemsIcon());
    all->setIconSize({16, 16});
    all->setCursor(Qt::PointingHandCursor);
    all->setToolTip(tr("Показать все поверхности инструмента"));
    all->setAccessibleName(all->toolTip());
    layout->addLayout(header);
    table = new QTableWidget(0, ColumnCount, this);
    table->setObjectName("toolSurfaces");
    table->setItemDelegate(new SetupDelegate(table));
    table->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    table->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table->setWhatsThis(tr("Ctrl — добавить или убрать поверхность, Shift — выбрать диапазон, Ctrl+A — выбрать все."));
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setShowGrid(false);
    table->setWordWrap(true);
    table->horizontalHeader()->setMinimumSectionSize(24);
    table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->setHorizontalHeaderLabels({tr("УП"), tr("Поверхность"), tr("Ø, мм"), tr("L, мм"), tr("Переходы")});
    table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table->horizontalHeaderItem(Diameter)->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    table->horizontalHeaderItem(Length)->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    table->horizontalHeaderItem(Actions)->setTextAlignment(Qt::AlignCenter);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table->verticalHeader()->setDefaultSectionSize(std::max(24, fontMetrics().height() + 6));
    layout->addWidget(table, 1);
    table->installEventFilter(this);
    table->viewport()->installEventFilter(this);
    connect(table->verticalScrollBar(), &QScrollBar::valueChanged, this, &ToolAssignments::positionEditor);
    connect(table->horizontalScrollBar(), &QScrollBar::valueChanged, this, &ToolAssignments::positionEditor);
    connect(table, &QTableWidget::cellDoubleClicked, this, &ToolAssignments::startEdit);
    table->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(table, &QWidget::customContextMenuRequested, this, [this](QPoint at)
    {
        const auto row = table->rowAt(at.y());
        if (assigning || row < 0 || row >= assigned.size())
            return;
        table->setCurrentCell(row, SurfaceName, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        auto* menu = new QMenu(table);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        const auto action = [this, menu, row, id = selected](int column, const QString& label)
        {
            menu->addAction(label, this, [this, row, id, column]
            {
                if (selected == id)
                    startEdit(row, column);
            });
        };
        if (!assigned[row].length.isEmpty())
        {
            action(SurfaceName, tr("Переименовать"));
            action(Diameter, tr("Изменить диаметр"));
            action(Length, tr("Изменить длину"));
            menu->addSeparator();
        }
        auto* pick = menu->addAction(tr("Подобрать из каталога…"), this, [this, id = assigned[row].id]
        {
            Q_EMIT catalogRequested(id);
        });
        pick->setObjectName("pickForSurface");
        menu->popup(table->viewport()->mapToGlobal(at));
    });
    connect(all, &QPushButton::clicked, this, [this]
    {
        cancelEditor();
        table->selectionModel()->clear();
    });
    connect(change, &QPushButton::clicked, this, [this]
    {
        cancelEditor();
        assigning = !assigning;
        populate();
        Q_EMIT previewChanged();
    });
    connect(table, &QTableWidget::itemSelectionChanged, this, [this]
    {
        if (assigning)
        {
            updateActions();
            Q_EMIT previewChanged();
        }
        else
        {
            selected = selectedIds();
            if (selected.size() != 1 || editing != selected.first())
                cancelEditor();
            updateActions();
            Q_EMIT surfacesSelected(selected);
        }
    });
    connect(apply, &QPushButton::clicked, this, [this]
    {
        const auto ids = preview();
        if (!ids.isEmpty() && comparison.isEmpty())
            Q_EMIT assignmentRequested(ids);
    });
}

void ToolAssignments::addDrillingControls(QPushButton* assign, QPushButton* settings)
{
    drillingControls = new QWidget(this);
    drillingControls->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    auto* column = new QVBoxLayout(drillingControls);
    column->setContentsMargins(0, 0, 0, 0);
    column->addWidget(assign);
    column->addWidget(settings);
    layout()->addWidget(drillingControls);
}

void ToolAssignments::showDrillingControls(bool show)
{
    drillingControls->setVisible(show);
}

void ToolAssignments::startEdit(int row, int column)
{
    if (assigning || row < 0 || row >= assigned.size())
        return;
    const auto use = assigned.at(row);
    // End faces and the drilling result have no independent profile sizes.
    if (use.length.isEmpty() || column < SurfaceName || column > Length)
        return;
    cancelEditor();
    table->setCurrentCell(row, column, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    auto* item = table->item(row, column);
    table->scrollToItem(item);
    editing = use.id;
    editColumn = column;
    if (column == Length && use.calculated)
    {
        Q_EMIT lengthRequested(editing);
        return;
    }
    input = new QLineEdit(item->text(), table->viewport());
    input->setObjectName("toolSurfaceEdit");
    input->setAccessibleName(column == SurfaceName ? tr("Название участка") :
                             column == Diameter ? tr("Диаметр, мм") : tr("Длина, мм"));
    input->setMaxLength(column == SurfaceName ? 45 : 24);
    if (column != SurfaceName)
        input->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    input->setProperty("dimensionInput", true);
    input->installEventFilter(this);
    connect(input, &QLineEdit::editingFinished, this, &ToolAssignments::commitEditor);
    positionEditor();
    input->show();
    input->setFocus();
    input->selectAll();
}

void ToolAssignments::adjustLength(const TurningProfile& profile, const QString& id)
{
    if (!profile.derivedBoreLength(id))
        return;
    if (!lengthEditor)
    {
        lengthEditor = new ProfileLengthEditor(table->viewport());
        connect(lengthEditor, &ProfileLengthEditor::dismissed, this, [this]
        {
            cancelEditor();
            table->setFocus();
        });
        connect(lengthEditor, &ProfileLengthEditor::committed, this, [this](const QString& land, double length)
        {
            cancelEditor();
            Q_EMIT nominalEdited(land, false, localized(length));
        });
    }
    positionEditor();
    lengthEditor->show();
    lengthEditor->raise();
    lengthEditor->open(profile, id);
}

void ToolAssignments::positionEditor()
{
    if (editing.isEmpty())
        return;
    const int row = table->currentRow();
    auto* cell = table->item(row, editColumn);
    if (!cell || assigned.value(row).id != editing)
        return;
    auto box = table->visualItemRect(cell);
    const int height = std::max(24, fontMetrics().height() + 6);
    if (editColumn != SurfaceName)
    {
        const auto center = box.center();
        box.setHeight(std::min(height, box.height()));
        box.moveCenter(center);
    }
    if (input)
    {
        if (editColumn == SurfaceName && box.width() < 140)
            box.setRight(table->visualItemRect(table->item(row, Length)).right());
        input->setGeometry(box);
    }
    else if (lengthEditor)
    {
        box.setLeft(table->visualItemRect(table->item(row, Diameter)).left());
        lengthEditor->setGeometry(box);
    }
}

void ToolAssignments::commitEditor()
{
    if (!input)
        return;
    const auto id = editing;
    const int column = editColumn;
    const auto text = input->text().trimmed();
    const bool changed = input->isModified();
    cancelEditor();
    if (!changed)
        return;
    if (column == SurfaceName)
        Q_EMIT nameEdited(id, text);
    else
        Q_EMIT nominalEdited(id, column == Diameter, text);
}

void ToolAssignments::cancelEditor()
{
    editing.clear();
    editColumn = -1;
    if (auto* editor = input.data())
    {
        // Hiding the field can synchronously commit focused inputs again.
        input.clear();
        const QSignalBlocker guard(editor);
        editor->hide();
        editor->deleteLater();
    }
    if (lengthEditor)
        lengthEditor->hide();
}

bool ToolAssignments::eventFilter(QObject* object, QEvent* e)
{
    if (object == table->viewport() && e->type() == QEvent::Resize)
        QMetaObject::invokeMethod(this, &ToolAssignments::fitHeights, Qt::QueuedConnection);
    if (e->type() != QEvent::KeyPress)
        return QWidget::eventFilter(object, e);
    const int key = static_cast<QKeyEvent*>(e)->key();
    if (object == input && (key == Qt::Key_Escape || key == Qt::Key_Return || key == Qt::Key_Enter))
    {
        if (key == Qt::Key_Escape)
            cancelEditor();
        else
            commitEditor();
        table->setFocus();
        return true;
    }
    if (object == table)
    {
        if (key == Qt::Key_Escape && table->selectionModel()->hasSelection())
        {
            table->selectionModel()->clear();
            return true;
        }
        if (!assigning && (key == Qt::Key_F2 || key == Qt::Key_Return || key == Qt::Key_Enter))
        {
            startEdit(table->currentRow(), std::max(int(SurfaceName), table->currentColumn()));
            return true;
        }
    }
    return QWidget::eventFilter(object, e);
}

void ToolAssignments::markDrafts(int row)
{
    const auto& use = assigned.at(row);
    for (const int column : {Diameter, Length})
    {
        const auto key = use.id + (column == Diameter ? "/diameter/nominal" : "/length/nominal");
        auto* item = table->item(row, column);
        item->setText(drafts.value(key, column == Diameter ? use.diameter : use.length));
        item->setForeground(drafts.contains(key) ? QBrush(rapidColor()) : QBrush());
    }
}

void ToolAssignments::setDraft(const QString& key, const QString& text, bool invalid)
{
    if (!key.endsWith("/nominal"))
        return;
    if (invalid)
        drafts.insert(key, text);
    else
        drafts.remove(key);
    if (!assigning)
        for (int i = 0; i < assigned.size(); ++i)
            if (assigned[i].id == key.section('/', 0, 0))
                markDrafts(i);
}

void ToolAssignments::clearDrafts()
{
    cancelEditor();
    if (!drafts.isEmpty())
    {
        drafts.clear();
        populate();
    }
}

void ToolAssignments::setProject(const Project* project)
{
    // Use verified NC references. Replanning can change every block number.
    decltype(references) next;
    if (project)
    {
        const auto tools = toolLabels(project->parameters);
        for (const auto& program : project->programs)
        {
            if (!program.verification.ok)
                continue;
            for (const auto& step : program.transitions)
            {
                const auto tool = tools.constFind(step.tool);
                if (tool == tools.cend() || tool->corrector != step.corrector || step.blocks.isEmpty())
                    continue;
                const auto caption = step.sharedSurfaces.isEmpty() ? step.title : tr("Общий черновой проход");
                const Frame frame{program.setupId, step.id, caption, step.blocks.first(), pathStage(step), step.endChamfer};
                auto& bySurface = next[tool->id];
                for (const auto& id : step.coveredSurfaces())
                    bySurface[id].append(frame);
            }
        }
    }
    if (next == references)
        return;
    references = std::move(next);
    if (!assigning)
        populate();
}

QStringList ToolAssignments::programsFor(const QString& tool) const
{
    QStringList result;
    for (const auto& frames : references.value(tool))
        for (const auto& frame : frames)
            if (!result.contains(frame.setup))
                result.append(frame.setup);
    result.sort();
    return result;
}

void ToolAssignments::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::PaletteChange)
    {
        all->setIcon(allItemsIcon());
        table->verticalHeader()->setDefaultSectionSize(std::max(24, fontMetrics().height() + 6));
        populate(preview());
    }
}

QWidget* ToolAssignments::frameLinks(int row)
{
    auto* cell = new QWidget(table);
    auto* grid = new QGridLayout(cell);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(4);
    grid->setVerticalSpacing(0);
    const auto& use = assigned.at(row);
    const auto frames = references.value(toolId).value(use.id);
    const bool drill = use.id == "drill";
    if (!stacked && !drill)
    {
        grid->setColumnStretch(0, 1);
        grid->setColumnStretch(1, 1);
    }
    const auto open = [this, row, surface = use.id, tool = toolId](const Frame& frame)
    {
        // A recalculation or tool change may have replaced an open menu.
        if (assigning || tool != toolId || assigned.value(row).id != surface ||
            !references.value(tool).value(surface).contains(frame))
            return;
        table->setCurrentCell(row, 0);
        Q_EMIT programRequested(frame.setup, surface, frame.line);
    };
    // A through bore can be cut in both setups. Align each program number
    // with its own pair of stages, grouping only within that program.
    QStringList setups;
    for (const auto& frame : frames)
        if (!setups.contains(frame.setup))
            setups.append(frame.setup);
    if (setups.isEmpty())
        setups = use.setup.split('\n');
    else
        table->item(row, SetupColumn)->setText(setups.join('\n'));
    int line = 0;
    for (int setupIndex = 0; setupIndex < setups.size(); ++setupIndex)
    {
        const auto& setup = setups.at(setupIndex);
        for (const auto stage : {PathStage::Rough, PathStage::Finish, PathStage::Drill})
        {
            if (drill != (stage == PathStage::Drill))
                continue;
            QList<Frame> links;
            for (const auto& frame : frames)
                if (frame.setup == setup && frame.stage == stage)
                    links.append(frame);
            const int column = !stacked && stage == PathStage::Finish ? 1 : 0;
            const int group = stacked ? line : setupIndex;
            if (links.isEmpty())
            {
                // While the program is missing, keep the assignment readable but
                // never link to an old block. Once verified, show actual stages.
                using Stages = compute::CutStages;
                if (!references.isEmpty() || (stage == PathStage::Rough && use.scope == Stages::FinishOnly) ||
                    (stage == PathStage::Finish && use.scope != Stages::FinishOnly && use.scope != Stages::Both))
                    continue;
                auto* label = new QLabel(stageLabel(stage), cell);
                label->setObjectName("toolAssignedStage");
                label->setEnabled(false);
                label->setToolTip(tr("Назначение инструмента. Переход к кадру будет доступен после расчёта УП."));
                grid->addWidget(label, group, column, Qt::AlignCenter);
                ++line;
                continue;
            }
            auto* link = new QToolButton(cell);
            link->setObjectName("toolProgramFrame");
            link->setProperty("flatSelection", true);
            link->setCursor(Qt::PointingHandCursor);
            link->setFocusPolicy(Qt::StrongFocus);
            link->setText(stageLabel(stage));
            link->setIcon(strokeIcon(stageColor(stage)));
            link->setIconSize({10, 12});
            link->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            const auto hint = [](const Frame& frame)
            {
                return tr("%1   %2   N%3").arg(frame.step, frame.title).arg(frame.line);
            };
            if (links.size() == 1)
            {
                const auto frame = links.first();
                link->setToolTip(hint(frame).toHtmlEscaped());
                link->setAccessibleName(hint(frame));
                connect(link, &QToolButton::clicked, this, [open, frame] { open(frame); });
            }
            else
            {
                // A chamfer is a separate NC destination within the same stage.
                auto* menu = new QMenu(link);
                std::stable_sort(links.begin(), links.end(), [](const Frame& a, const Frame& b)
                {
                    return a.chamfer < b.chamfer;
                });
                QStringList hints;
                for (const auto& frame : links)
                {
                    hints.append(hint(frame));
                    auto* action = menu->addAction(QString(hints.last()).replace('&', "&&"));
                    connect(action, &QAction::triggered, this, [open, frame] { open(frame); });
                }
                link->setMenu(menu);
                link->setPopupMode(QToolButton::InstantPopup);
                link->setToolTip(hints.join('\n'));
                link->setAccessibleName(use.surface + " · " + link->text() + " · " + tr("Выбрать переход"));
            }
            link->ensurePolished();
            link->setMinimumWidth(link->sizeHint().width());
            grid->addWidget(link, group, column, Qt::AlignCenter);
            ++line;
        }
    }
    return cell;
}

void ToolAssignments::setRows(const QString& tool, int number, const QList<Row>& uses, const QList<Row>& targets,
                              const QStringList& current)
{
    const auto t = "T" + QString::number(number);
    if (comparison.isEmpty() && toolId == tool && toolNumber == t && assigned == uses &&
        available == targets && selected == current)
        return;
    cancelEditor();
    comparison.clear();
    comparisonColumn.clear();
    assigning = uses.isEmpty() && !targets.isEmpty();
    toolId = tool;
    toolNumber = t;
    assigned = uses;
    available = targets;
    selected = current;
    populate();
}

// A spare drill can preview the result before it is assigned to this part.
void ToolAssignments::compare(const QString& caption, const QList<Row>& targets, const QString& valueHeader, bool showIssue)
{
    cancelEditor();
    const auto target = comparison.isEmpty() ? QStringList{} : preview();
    comparison = caption;
    comparisonColumn = valueHeader;
    showIssueInTitle = showIssue;
    toolId.clear();
    toolNumber.clear();
    selected.clear();
    assigned.clear();
    available = targets;
    assigning = true;
    populate(target);
}

QStringList ToolAssignments::selectedIds() const
{
    // Current and selected rows differ after Ctrl-click or keyboard navigation.
    QStringList ids;
    const auto& rows = assigning ? available : assigned;
    for (int i = 0; i < rows.size(); ++i)
        if (table->selectionModel()->isRowSelected(i, {}))
            ids.append(rows.at(i).id);
    return ids;
}

QStringList ToolAssignments::preview() const
{
    return assigning ? selectedIds() : QStringList{};
}

bool ToolAssignments::pickSurface(const QString& id, Qt::KeyboardModifiers modifiers)
{
    const auto& rows = assigning ? available : assigned;
    const bool multiple = comparison.isEmpty();
    const bool add = multiple && modifiers.testFlag(Qt::ControlModifier);
    const bool range = multiple && modifiers.testFlag(Qt::ShiftModifier);
    for (int i = 0; i < rows.size(); ++i)
        if (rows.at(i).id == id)
        {
            if (range && table->currentRow() >= 0)
            {
                const int start = std::min(i, table->currentRow()), end = std::max(i, table->currentRow());
                const QItemSelection selection(table->model()->index(start, 0), table->model()->index(end, Actions));
                table->selectionModel()->select(selection, add ? QItemSelectionModel::Select :
                                                                QItemSelectionModel::ClearAndSelect);
            }
            else
                table->setCurrentCell(i, SurfaceName, QItemSelectionModel::Rows |
                    (add ? QItemSelectionModel::Toggle : QItemSelectionModel::ClearAndSelect));
            table->scrollToItem(table->item(i, SurfaceName));
            return true;
        }
    return add || range;
}

void ToolAssignments::populate(const QStringList& targets)
{
    const QSignalBlocker sync(table);
    const auto& rows = assigning ? available : assigned;
    table->setSelectionMode(comparison.isEmpty() ? QAbstractItemView::ExtendedSelection : QAbstractItemView::SingleSelection);
    // QTableWidget defers deletion of replaced index widgets. Hide the
    // old links immediately, including during the first layout pass.
    for (int i = 0; i < table->rowCount(); ++i)
        if (auto* old = table->cellWidget(i, Actions))
            old->hide();
    table->clearContents();
    table->setRowCount(int(rows.size()));
    const bool drill = rows.size() == 1 && rows.first().id == "drill";
    table->setColumnHidden(Length, drill);
    table->horizontalHeaderItem(Diameter)->setToolTip(drill ? tr("Диаметр отверстия после сверления")
                                                          : tr("Диаметр поверхности готовой детали"));
    table->horizontalHeaderItem(Length)->setToolTip(tr("Длина участка вдоль оси детали"));
    table->horizontalHeaderItem(SurfaceName)->setToolTip(comparison.isEmpty() ? table->whatsThis() : QString{});
    table->setColumnHidden(Actions, false);
    table->horizontalHeaderItem(Actions)->setText(!comparisonColumn.isEmpty() ? comparisonColumn
                                                   : assigning ? tr("Сейчас") : tr("Переходы"));
    table->horizontalHeaderItem(Actions)->setToolTip(comparisonColumn.isEmpty() ? QString{} :
        drill ? tr("Глубина сверления до вершины сверла") : tr("Требуемая глубина обработки для выбранного инструмента"));
    const auto& selection = assigning ? targets : selected;
    for (int i = 0; i < rows.size(); ++i)
    {
        const auto& row = rows.at(i);
        table->setItem(i, SetupColumn, new QTableWidgetItem(row.setup));
        table->item(i, SetupColumn)->setData(Qt::UserRole, row.id);
        table->setItem(i, SurfaceName, new QTableWidgetItem(row.surface));
        table->item(i, SurfaceName)->setToolTip(row.surface.toHtmlEscaped());
        table->setItem(i, Diameter, new QTableWidgetItem(row.diameter));
        table->setItem(i, Length, new QTableWidgetItem(row.length));
        for (auto column : {Diameter, Length})
            table->item(i, column)->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        if (assigning)
        {
            auto* prior = new QTableWidgetItem(row.limit.isEmpty() ? row.previous : row.limit);
            prior->setTextAlignment(Qt::AlignCenter);
            table->setItem(i, Actions, prior);
            if (!row.issue.isEmpty())
            {
                const auto problem = row.problem == Row::Problem::Diameter ? Diameter :
                                     row.problem == Row::Problem::Groove ? Length :
                                     row.problem == Row::Problem::Opening ? SurfaceName : Actions;
                table->item(i, problem)->setForeground(rapidColor());
                table->item(i, problem)->setToolTip(row.issue);
            }
        }
        else
            markDrafts(i);
        if (!assigning)
            table->setCellWidget(i, Actions, frameLinks(i));
    }
    table->setVisible(!rows.isEmpty());
    table->selectionModel()->clear();
    for (int i = 0; i < rows.size(); ++i)
        if (selection.contains(rows.at(i).id))
            table->setCurrentCell(i, std::max(0, editColumn), QItemSelectionModel::Select | QItemSelectionModel::Rows);
    if (table->currentRow() < 0)
        table->scrollToTop();
    fitHeights();
}

void ToolAssignments::fitHeights()
{
    updateActions();
    const auto fm = table->fontMetrics();
    // A visible scrollbar may itself cause wrapping. Measure the unscrolled
    // table first, independently of the direction the window was resized.
    const auto full = table->maximumViewportSize();
    const int space = full.width();
    const bool detailed = space >= 33 * fm.height();
    const bool drill = table->isColumnHidden(Length);
    const auto diameterCaption = drill ? tr("Ø отверстия, мм") : detailed ? tr("Ø детали, мм") : tr("Ø, мм");
    const auto lengthCaption = space >= 31 * fm.height() ? tr("Длина, мм") : tr("L, мм");
    if (table->horizontalHeaderItem(Diameter)->text() != diameterCaption)
        table->horizontalHeaderItem(Diameter)->setText(diameterCaption);
    if (table->horizontalHeaderItem(Length)->text() != lengthCaption)
        table->horizontalHeaderItem(Length)->setText(lengthCaption);
    // A freshly calculated operation may arrive after the table is visible.
    // Header auto-sizing misses buttons in off-screen and just-created cells.
    const auto fit = [&](int column, int minimum)
    {
        if (table->isColumnHidden(column))
            return 0;
        int required = fm.horizontalAdvance(table->horizontalHeaderItem(column)->text()) + 14;
        for (int i = 0; i < table->rowCount(); ++i)
        {
            if (const auto* item = table->item(i, column))
                for (const auto& line : item->text().split('\n'))
                    required = std::max(required, fm.horizontalAdvance(line) + 14);
            if (const auto* cell = table->cellWidget(i, column))
                required = std::max(required, cell->sizeHint().width() + 4);
        }
        table->setColumnWidth(column, std::max(minimum, required));
        return table->columnWidth(column);
    };
    const int setup = fit(SetupColumn, space / 12);
    const int diameter = fit(Diameter, space / 10);
    const int length = fit(Length, space / 10);
    int actionWidth = assigning ? space / 6 : space / 4;
    if (!assigning && !drill && !table->isColumnHidden(Actions))
    {
        // Reserve a readable surface name before placing the two phase links
        // side by side. Use the same threshold when growing and shrinking.
        const int room = space - setup - diameter - length;
        int linkWidth = 0;
        for (int i = 0; i < table->rowCount(); ++i)
            if (const auto* cell = table->cellWidget(i, Actions))
                for (auto* link : cell->findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
                    linkWidth = std::max(linkWidth, link->sizeHint().width());
        const int pair = 2 * linkWidth + 8;
        const bool stack = room < pair + fm.horizontalAdvance(tr("Отверстие")) + 14;
        if (!stack)
            actionWidth = std::max(space / 3, pair);
        if (stack != stacked)
        {
            stacked = stack;
            for (int i = 0; i < assigned.size(); ++i)
            {
                if (auto* old = table->cellWidget(i, Actions))
                    old->hide();
                table->setCellWidget(i, Actions, frameLinks(i));
            }
        }
    }
    const int actions = fit(Actions, actionWidth);
    // Keep an identifiable surface even if the remaining columns must scroll.
    const int fixed = setup + diameter + length + actions;
    const auto nameWidth = [&](int available) { return std::max(available - fixed - 14, fm.horizontalAdvance(tr("Участок"))); };
    const auto rowHeight = [&](int row, int width)
    {
        int height = table->verticalHeader()->defaultSectionSize();
        if (const auto* surface = table->item(row, SurfaceName); surface &&
            (fm.horizontalAdvance(surface->text()) > width || table->item(row, SetupColumn)->text().contains('\n')))
            height += fm.lineSpacing();
        if (auto* cell = table->cellWidget(row, Actions))
            height = std::max(height, cell->sizeHint().height() + 2);
        return height;
    };
    int width = nameWidth(space);
    int needed = 0;
    for (int i = 0; i < table->rowCount(); ++i)
        needed += rowHeight(i, width);
    if (needed > full.height())
        width = nameWidth(space - table->verticalScrollBar()->sizeHint().width());
    table->setColumnWidth(SurfaceName, width + 14);
    const auto heading = fm.horizontalAdvance(tr("Поверхность детали")) <= width ? tr("Поверхность детали")
                         : fm.horizontalAdvance(tr("Поверхность")) <= width ? tr("Поверхность") : tr("Участок");
    if (table->horizontalHeaderItem(SurfaceName)->text() != heading)
        table->horizontalHeaderItem(SurfaceName)->setText(heading);
    for (int i = 0; i < table->rowCount(); ++i)
        table->setRowHeight(i, rowHeight(i, width));
    // Share the available height with the tool list, up to the actual last row.
    const int rows = table->verticalHeader()->length();
    const int bar = space < table->horizontalHeader()->length() ? table->horizontalScrollBar()->sizeHint().height() : 0;
    const int chrome = table->horizontalHeader()->sizeHint().height() + 2 * table->frameWidth() + bar;
    table->setMinimumHeight(chrome + std::min(rows, 2 * table->verticalHeader()->defaultSectionSize()));
    table->setMaximumHeight(chrome + rows);
    positionEditor();
}

void ToolAssignments::updateActions()
{
    const bool free = assigned.isEmpty();
    const auto ids = preview();
    Row candidate;
    bool mixedScope = false;
    for (const auto& row : available)
        if (ids.contains(row.id))
        {
            if (candidate.id.isEmpty())
                candidate = row;
            else
            {
                mixedScope |= candidate.scope != row.scope;
                if (candidate.previous != row.previous)
                    candidate.previous.clear();
            }
        }
    if (!comparison.isEmpty())
        title->setText(showIssueInTitle && !candidate.issue.isEmpty() ? candidate.issue : comparison);
    else if (mixedScope)
        title->setText(tr("Разные проходы"));
    else if (assigning && !candidate.id.isEmpty())
        title->setText(candidate.scope == compute::CutStages::RoughOnly ? tr("Только черновой") :
                       candidate.scope == compute::CutStages::Both ? tr("Черновой и чистовой") : stageLabel(PathStage::Rough));
    else
        title->setText(free ? tr("%1 · Не назначен").arg(toolNumber)
                            : assigning ? tr("Назначить %1").arg(toolNumber) : tr("Поверхности %1").arg(toolNumber));
    table->setAccessibleName(title->text());
    title->setToolTip(title->fontMetrics().horizontalAdvance(title->text()) > title->width() ? title->text() : QString{});
    const int side = std::max(26, fontMetrics().height() + 10);
    all->setFixedSize(side, side);
    title->setMinimumHeight(side);
    all->setVisible((!assigning && assigned.size() > 1 && !selected.isEmpty()) ||
                    (!comparison.isEmpty() && available.size() > 1 && !candidate.id.isEmpty()));
    change->setVisible(!free && !available.isEmpty());
    change->setText(assigning ? tr("Отмена") : tr("Назначить…"));
    apply->setVisible(assigning && comparison.isEmpty() && (free || !candidate.id.isEmpty()));
    apply->setEnabled(comparison.isEmpty() && !ids.isEmpty());
    const auto count = ids.size() > 1 ? tr(" (%1)").arg(ids.size()) : QString{};
    const auto action = (candidate.previous.isEmpty() ? tr("Назначить %1").arg(toolNumber)
                                                      : tr("Заменить %1 на %2").arg(candidate.previous, toolNumber)) + count;
    apply->setToolTip(mixedScope ? tr("Отдельно назначенные чистовые инструменты сохранятся.") : action);
    apply->setAccessibleName(action);
    const int room = width() - layout()->contentsMargins().left() - layout()->contentsMargins().right() -
                     (change->isHidden() ? 0 : change->sizeHint().width() + 4);
    const bool crowded = title->sizeHint().width() + apply->fontMetrics().horizontalAdvance(action) + 32 > room;
    if (crowded && !candidate.previous.isEmpty())
    {
        auto label = tr("%1 → %2").arg(candidate.previous, toolNumber) + count;
        if (apply->fontMetrics().horizontalAdvance(label) + 22 > room)
            label.remove(' ');
        apply->setText(label);
    }
    else
        apply->setText(action);
}

// Keep only the project identifiers and the tool name editable in the list.
class ToolTable::Delegate final : public ItemDelegate
{
  public:
    using ItemDelegate::ItemDelegate;
    QList<QWidget*> cells;
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        ItemDelegate::paint(painter, option, index);
        if (index.column() != 0 || !option.state.testFlag(QStyle::State_Selected))
            return;
        const auto* table = static_cast<ToolTable*>(parent());
        const auto joined = [&](int row) { return table->item(row, 0) && table->item(row, 0)->isSelected(); };
        auto stripe = rowIndicatorRect(option.rect);
        stripe.moveLeft(option.rect.left());
        if (joined(index.row() - 1))
            stripe.setTop(option.rect.top());
        if (joined(index.row() + 1))
            stripe.setBottom(option.rect.bottom());
        paintStateStripe(*painter, stripe, Qt::LeftEdge, accentColor());
    }
    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override
    {
        ItemDelegate::initStyleOption(option, index);
        if (index.column() == 3 && option->fontMetrics.horizontalAdvance(option->text) + 12 > option->rect.width())
            option->text.replace(", ", "\n");
    }
    QWidget* createEditor(QWidget*, const QStyleOptionViewItem&, const QModelIndex& index) const override
    {
        return cells.value(index.column());
    }
    void destroyEditor(QWidget* editor, const QModelIndex&) const override { editor->hide(); }
    void updateEditorGeometry(QWidget* editor, const QStyleOptionViewItem& option, const QModelIndex&) const override
    {
        const auto* table = static_cast<ToolTable*>(parent());
        const int inset = cells.value(2) == editor ? table->iconSize().width() + 4 : cells.value(0) == editor ? 3 : 0;
        editor->setGeometry(option.rect.adjusted(inset, 0, 0, 0));
    }
    void setEditorData(QWidget*, const QModelIndex&) const override {}
    void setModelData(QWidget*, QAbstractItemModel*, const QModelIndex&) const override {}
    bool eventFilter(QObject*, QEvent*) override { return false; }
};

ToolTable::ToolTable(QWidget* parent) : QTableWidget(0, 4, parent), delegate(new Delegate(this))
{
    setObjectName("profileToolLibrary");
    setItemDelegate(delegate);
    setAccessibleName(tr("Инструменты проекта"));
    setHorizontalHeaderLabels({"T", "D", tr("Инструмент"), tr("УП")});
    horizontalHeaderItem(0)->setToolTip(tr("Позиция инструмента T в управляющей программе"));
    horizontalHeaderItem(1)->setToolTip(toolCorrectorHint());
    horizontalHeaderItem(3)->setToolTip(tr("Операции, в которых инструмент используется по расчёту УП"));
    horizontalHeaderItem(3)->setTextAlignment(Qt::AlignCenter);
    horizontalHeader()->setMinimumSectionSize(24);
    horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    verticalHeader()->hide();
    setShowGrid(false);
    setIconSize({32, 20});
    setWordWrap(true);
    connect(horizontalHeader(), &QHeaderView::sectionResized, this, [this](int column)
    {
        if (column == 2)
            fitHeights();
    }, Qt::QueuedConnection);
    setSelectionBehavior(SelectRows);
    setSelectionMode(ExtendedSelection);
    setEditTriggers(NoEditTriggers);
    setTabKeyNavigation(false);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    connect(this, &QTableWidget::cellDoubleClicked, this, [this](int, int column) { focusCell(column); });
}
QItemSelectionModel::SelectionFlags ToolTable::selectionCommand(const QModelIndex& index, const QEvent* event) const
{
    const auto flags = QTableWidget::selectionCommand(index, event);
    // The properties below the list always refer to a selected tool.
    if (flags.testFlag(QItemSelectionModel::Toggle) && selectionModel()->isSelected(index) &&
        selectionModel()->selectedRows().size() == 1)
        return QItemSelectionModel::NoUpdate;
    return flags;
}

void ToolTable::showEditors(int row, const QList<QWidget*>& fields)
{
    if (row == editedRow && delegate->cells == fields)
        return;
    if (editedRow >= 0 && editedRow < rowCount())
        for (int i = 0; i < delegate->cells.size(); ++i)
            closePersistentEditor(item(editedRow, i));
    editedRow = row;
    delegate->cells = fields;
    if (row < 0)
        return;
    for (int i = 0; i < fields.size(); ++i)
    {
        auto* field = fields.at(i);
        // Let the view handle selection and double clicks, even on the current row.
        field->setAttribute(Qt::WA_TransparentForMouseEvents, !field->hasFocus());
        field->installEventFilter(this);
        openPersistentEditor(item(row, i));
        // Qt inserts persistent editors at the front of the focus chain.
        // Restore the order of the columns each time the selected tool changes.
        setTabOrder(i ? fields.at(i - 1) : this, field);
    }
    scrollToItem(item(row, 0));
}
void ToolTable::resizeEvent(QResizeEvent* event)
{
    // Extra geometry fields can shorten the viewport just after the current row changed.
    const auto index = currentIndex();
    const bool visible = index.isValid() && QRect(QPoint(), event->oldSize()).intersects(visualRect(index));
    QTableWidget::resizeEvent(event);
    fitProgramColumn();
    if (visible && !viewport()->rect().contains(visualRect(index)))
        scrollTo(index);
}
void ToolTable::changeEvent(QEvent* event)
{
    QTableWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange && rowCount())
        fitRows();
}

void ToolTable::fitRows()
{
    const auto fm = fontMetrics();
    const int row = fm.height() + 10;
    // Account for item padding on unselected cells as well as the active spin box.
    const int number = fm.horizontalAdvance("99") + 20;
    setColumnWidth(0, number + 3);
    setColumnWidth(1, number);
    fitProgramColumn();
    verticalHeader()->setDefaultSectionSize(row);
    fitHeights();
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void ToolTable::fitProgramColumn()
{
    const auto fm = fontMetrics();
    const int fixed = columnWidth(0) + columnWidth(1) + iconSize().width() + 16;
    const int single = fm.horizontalAdvance("010") + 22;
    const int both = fm.horizontalAdvance("010, 020") + 20;
    // At large text sizes wrap the setup numbers before squeezing the name.
    const int name = fm.horizontalAdvance(horizontalHeaderItem(2)->text());
    setMinimumWidth(fixed + name + single + verticalScrollBar()->sizeHint().width());
    const int room = viewport()->width() - fixed - fm.horizontalAdvance(tr("Канавочный …"));
    setColumnWidth(3, room < both ? single : both);
}

void ToolTable::fitHeights()
{
    const auto index = currentIndex();
    const bool follow = index.isValid() && viewport()->rect().intersects(visualRect(index));
    const int labelWidth = columnWidth(2) - iconSize().width() - 16;
    const auto fm = fontMetrics();
    const int header = horizontalHeader()->sizeHint().height() + 2 * frameWidth();
    const bool programsWrap = columnWidth(3) < fm.horizontalAdvance("010, 020") + 12;
    int minimum = header, maximum = header;
    for (int i = 0; i < rowCount(); ++i)
    {
        int height = verticalHeader()->defaultSectionSize();
        if (const auto* name = item(i, 2); programsWrap || (name && fm.horizontalAdvance(name->text()) > labelWidth))
            height += fm.lineSpacing();
        setRowHeight(i, height);
        // On a short display let the list scroll inside its own viewport.
        if (i < 2)
            minimum += height;
        maximum += height;
    }
    setMinimumHeight(minimum);
    setMaximumHeight(maximum);
    // Word wrapping changes the positions of all rows below the first
    // wrapped name, without necessarily resizing the viewport itself.
    if (follow && !viewport()->rect().contains(visualRect(index)))
        scrollTo(index);
}
void ToolTable::focusCell(int column)
{
    auto* field = delegate->cells.value(column);
    if (!field || editedRow < 0)
        return;
    setCurrentCell(editedRow, column);
    scrollToItem(item(editedRow, column));
    field->setFocus(Qt::OtherFocusReason);
    if (auto* box = qobject_cast<QAbstractSpinBox*>(field))
        box->selectAll();
    else if (auto* text = qobject_cast<QLineEdit*>(field))
        text->selectAll();
}
void ToolTable::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_F2 || event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
    {
        focusCell(event->key() == Qt::Key_F2 ? 2 : currentColumn());
        return;
    }
    QTableWidget::keyPressEvent(event);
}
bool ToolTable::eventFilter(QObject* object, QEvent* event)
{
    if (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)
        if (auto* field = qobject_cast<QWidget*>(object); delegate->cells.contains(field))
        {
            field->setAttribute(Qt::WA_TransparentForMouseEvents, event->type() == QEvent::FocusOut);
            if (event->type() == QEvent::FocusIn && editedRow >= 0 && currentRow() == editedRow)
                setCurrentCell(editedRow, int(delegate->cells.indexOf(field)));
        }
    if (event->type() == QEvent::KeyPress)
    {
        const auto key = static_cast<QKeyEvent*>(event)->key();
        const int col = int(delegate->cells.indexOf(qobject_cast<QWidget*>(object)));
        // A new T can move the tool to a different row. Finish reordering before putting focus on D.
        if (col == 0 && key == Qt::Key_Tab && static_cast<QKeyEvent*>(event)->modifiers() == Qt::NoModifier)
        {
            setFocus(Qt::OtherFocusReason);
            focusCell(1);
            return true;
        }
        if (col >= 0 && key == Qt::Key_Escape)
        {
            if (auto* box = qobject_cast<QDoubleSpinBox*>(object))
            {
                // Discard the pending text before the spin box commits it on focus loss.
                box->setValue(box->value());
                setFocus(Qt::OtherFocusReason);
                return true;
            }
        }
        if (col >= 0 && (key == Qt::Key_Return || key == Qt::Key_Enter))
        {
            setFocus(Qt::OtherFocusReason);
            return true;
        }
        if (col >= 0 && rowCount() && (key == Qt::Key_Up || key == Qt::Key_Down))
        {
            setFocus(Qt::OtherFocusReason);
            setCurrentCell(std::clamp(currentRow() + (key == Qt::Key_Up ? -1 : 1), 0, rowCount() - 1), col);
            return true;
        }
    }
    return QTableWidget::eventFilter(object, event);
}
} // namespace pf::ui
