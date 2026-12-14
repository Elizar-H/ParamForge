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
class SetupDelegate final : public QStyledItemDelegate
{
  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const auto text = index.data().toString();
        if (!text.contains('\n'))
            return QStyledItemDelegate::paint(painter, option, index);
        QStyleOptionViewItem line(option);
        initStyleOption(&line, index);
        const auto parts = text.split('\n');
        for (int i = 0; i < parts.size(); ++i)
        {
            line.rect.setTop(option.rect.top() + i * option.rect.height() / int(parts.size()));
            line.rect.setBottom(option.rect.top() + (i + 1) * option.rect.height() / int(parts.size()) - 1);
            line.text = parts.at(i);
            option.widget->style()->drawControl(QStyle::CE_ItemViewItem, &line, painter, option.widget);
        }
    }
};

QString stageLabel(PathStage stage)
{
    switch (stage)
    {
    case PathStage::Rough: return QObject::tr("Черновая");
    case PathStage::Finish: return QObject::tr("Чистовая");
    case PathStage::Turning: return QObject::tr("Без чистового");
    case PathStage::Drill: return QObject::tr("Сверление");
    }
    return {};
}
} // namespace

ToolAssignments::ToolAssignments(QWidget* parent) : QWidget(parent)
{
    setObjectName("toolAssignments");
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    addPanelDivider(this, Qt::TopEdge);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 3, 0, 0);
    layout->setSpacing(2);
    auto* header = new QHBoxLayout;
    header->setSpacing(4);
    title = new QLabel(this);
    title->setObjectName("toolAssignmentsTitle");
    title->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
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
    all = button("showAssignedSurfaces");
    change = button("assignTool");
    apply = button("applyToolAssignment");
    header->addStretch();
    layout->addLayout(header);
    table = new QTableWidget(0, ColumnCount, this);
    table->setObjectName("toolSurfaces");
    table->setItemDelegateForColumn(SetupColumn, new SetupDelegate(table));
    table->setItemDelegateForColumn(Actions, new SetupDelegate(table));
    table->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    table->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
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
    header->setAlignment(Qt::AlignTop);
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
        table->setCurrentCell(row, SurfaceName);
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
        selected.clear();
        table->setCurrentCell(-1, -1);
        updateActions();
        if (assigning)
            Q_EMIT previewChanged();
        else
            Q_EMIT surfaceSelected({});
    });
    connect(change, &QPushButton::clicked, this, [this]
    {
        cancelEditor();
        assigning = !assigning;
        populate();
        Q_EMIT previewChanged();
    });
    connect(table, &QTableWidget::currentCellChanged, this, [this](int row)
    {
        if (row < 0)
            return;
        if (assigning)
        {
            updateActions();
            Q_EMIT previewChanged();
        }
        else
        {
            if (editing != assigned.at(row).id)
                cancelEditor();
            selected = assigned.at(row).id;
            updateActions();
            Q_EMIT surfaceSelected(selected);
        }
    });
    connect(apply, &QPushButton::clicked, this, [this]
    {
        const auto id = preview();
        if (id.isEmpty() || !comparison.isEmpty())
            return;
        assigning = false;
        Q_EMIT assignmentRequested(id);
    });
}

void ToolAssignments::addDrillingControls(QPushButton* assign, QPushButton* settings)
{
    drillingControls = new QWidget(this);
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
    table->setCurrentCell(row, column);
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
        if (key == Qt::Key_Escape && all->isVisible())
        {
            all->click();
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
            const auto stages = pathStages(project->parameters, program.transitions);
            for (qsizetype i = 0; i < program.transitions.size(); ++i)
            {
                const auto& step = program.transitions[i];
                const auto tool = tools.constFind(step.tool);
                if (tool == tools.cend() || tool->corrector != step.corrector || step.blocks.isEmpty())
                    continue;
                next[tool->id][step.surface].append({program.setupId, step.id, step.title, step.blocks.first(),
                                                     stages[i], step.finishesShoulder});
            }
        }
    }
    if (next == references)
        return;
    references = std::move(next);
    if (!assigning)
        populate();
}

bool ToolAssignments::finishesShoulder(const QString& tool, const QString& surface) const
{
    const auto frames = references.value(tool).value(surface);
    return std::any_of(frames.cbegin(), frames.cend(), [](const Frame& frame) { return frame.finishesShoulder; });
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
        table->verticalHeader()->setDefaultSectionSize(std::max(24, fontMetrics().height() + 6));
        populate(preview());
    }
}

QWidget* ToolAssignments::frameLinks(int row, const QString& surface, const QList<Frame>& frames)
{
    auto* cell = new QWidget(table);
    auto* grid = new QGridLayout(cell);
    grid->setContentsMargins(2, 0, 2, 0);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(0);
    QString setup;
    int group = -1, column = 0;
    for (const auto& frame : frames)
    {
        if (setup != frame.setup || column == (stacked ? 1 : 2))
        {
            setup = frame.setup;
            ++group;
            column = 0;
        }
        auto* link = new QToolButton(cell);
        link->setObjectName("toolProgramFrame");
        link->setProperty("flatSelection", true);
        link->setCursor(Qt::PointingHandCursor);
        link->setFocusPolicy(Qt::StrongFocus);
        link->setText(stageLabel(frame.stage));
        link->setIcon(strokeIcon(stageColor(frame.stage)));
        link->setIconSize({10, 12});
        link->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        const auto hint = tr("%1   %2   N%3").arg(frame.step, frame.title).arg(frame.line);
        link->setToolTip(hint.toHtmlEscaped());
        link->setAccessibleName(hint);
        grid->addWidget(link, group, column++, Qt::AlignCenter);
        connect(link, &QToolButton::clicked, this, [this, row, frame, surface, tool = toolId]
        {
            if (assigning || tool != toolId || assigned.value(row).id != surface ||
                !references.value(tool).value(surface).contains(frame))
                return;
            table->setCurrentCell(row, 0);
            Q_EMIT programRequested(frame.setup, surface, frame.line);
        });
    }
    return cell;
}

void ToolAssignments::setRows(const QString& tool, int number, const QList<Row>& uses, const QList<Row>& targets,
                              const QString& current)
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
    const auto target = comparison.isEmpty() ? QString{} : preview();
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

QString ToolAssignments::preview() const
{
    return assigning ? available.value(table->currentRow()).id : QString{};
}

bool ToolAssignments::previewSurface(const QString& id)
{
    if (!assigning)
        return false;
    for (int i = 0; i < available.size(); ++i)
        if (available.at(i).id == id)
        {
            table->setCurrentCell(i, SurfaceName);
            table->scrollToItem(table->currentItem());
            return true;
        }
    return false;
}

void ToolAssignments::populate(const QString& target)
{
    const QSignalBlocker sync(table);
    const auto& rows = assigning ? available : assigned;
    table->clearContents();
    table->setRowCount(int(rows.size()));
    const auto links = references.value(toolId);
    const bool showLinks = !assigning && !links.isEmpty();
    const bool drill = rows.size() == 1 && rows.first().id == "drill";
    table->setColumnHidden(Length, drill);
    table->horizontalHeaderItem(Diameter)->setToolTip(drill ? tr("Диаметр отверстия после сверления")
                                                          : tr("Диаметр поверхности готовой детали"));
    table->horizontalHeaderItem(Length)->setToolTip(tr("Длина участка вдоль оси детали"));
    table->setColumnHidden(Actions, !showLinks && !assigning);
    table->horizontalHeaderItem(Actions)->setText(!comparisonColumn.isEmpty() ? comparisonColumn
                                                   : assigning ? tr("Сейчас") : tr("Переходы"));
    table->horizontalHeaderItem(Actions)->setToolTip(comparisonColumn.isEmpty() ? QString{} :
        drill ? tr("Глубина сверления до вершины сверла") : tr("Требуемая глубина обработки для выбранного инструмента"));
    int current = -1;
    for (int i = 0; i < rows.size(); ++i)
    {
        const auto& row = rows.at(i);
        if (row.id == (assigning ? target : selected))
            current = i;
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
        if (showLinks && links.contains(row.id))
            table->setCellWidget(i, Actions, frameLinks(i, row.id, links.value(row.id)));
    }
    table->setVisible(!rows.isEmpty());
    table->setCurrentCell(current, current < 0 ? -1 : std::max(0, editColumn));
    if (current < 0)
        table->scrollToTop();
    fitHeights();
}

void ToolAssignments::fitHeights()
{
    updateActions();
    const auto fm = table->fontMetrics();
    const int space = table->viewport()->width();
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
    if (!assigning && !table->isColumnHidden(Actions))
    {
        // Reserve a readable surface name before placing the two phase links
        // side by side. Use the same threshold when growing and shrinking.
        const int room = space - setup - diameter - length;
        const int pair = fm.horizontalAdvance(tr("Черновая")) + fm.horizontalAdvance(tr("Чистовая")) + 60;
        const bool stack = room < pair + fm.horizontalAdvance(tr("Отверстие")) + 14;
        if (stack != stacked)
        {
            stacked = stack;
            const auto links = references.value(toolId);
            for (int i = 0; i < assigned.size(); ++i)
            {
                const auto& id = assigned.at(i).id;
                if (links.contains(id))
                    table->setCellWidget(i, Actions, frameLinks(i, id, links.value(id)));
            }
        }
    }
    const int actions = fit(Actions, assigning ? space / 6 : stacked || drill ? space / 4 : space / 3);
    // Keep an identifiable surface even if the remaining columns must scroll.
    const int availableWidth = space - setup - diameter - length - actions;
    table->setColumnWidth(SurfaceName, std::max(availableWidth, fm.horizontalAdvance(tr("Отверстие")) + 14));
    const int width = table->columnWidth(SurfaceName) - 14;
    const auto heading = fm.horizontalAdvance(tr("Поверхность детали")) <= width ? tr("Поверхность детали")
                         : fm.horizontalAdvance(tr("Поверхность")) <= width ? tr("Поверхность") : tr("Участок");
    if (table->horizontalHeaderItem(SurfaceName)->text() != heading)
        table->horizontalHeaderItem(SurfaceName)->setText(heading);
    for (int i = 0; i < table->rowCount(); ++i)
    {
        int height = table->verticalHeader()->defaultSectionSize();
        if (const auto* surface = table->item(i, SurfaceName); surface &&
            (fm.horizontalAdvance(surface->text()) > width || table->item(i, SetupColumn)->text().contains('\n')))
            height += fm.lineSpacing();
        if (auto* cell = table->cellWidget(i, Actions))
            height = std::max(height, cell->sizeHint().height() + 2);
        table->setRowHeight(i, height);
    }
    // Reserve room only for actual surfaces. Drill controls share the
    // left form and have their own height instead of covering the drawing.
    const int row = table->verticalHeader()->defaultSectionSize();
    const int rows = std::min(table->verticalHeader()->length(), 6 * row);
    const int bar = space < table->horizontalHeader()->length() ? table->horizontalScrollBar()->sizeHint().height() : 0;
    table->setFixedHeight(table->horizontalHeader()->sizeHint().height() + rows + 2 * table->frameWidth() + bar);
    positionEditor();
}

void ToolAssignments::updateActions()
{
    const bool free = assigned.isEmpty();
    const auto candidate = available.value(table->currentRow());
    if (!comparison.isEmpty())
        title->setText(showIssueInTitle && !candidate.issue.isEmpty() ? candidate.issue : comparison);
    else if (assigning && !candidate.id.isEmpty())
        title->setText(candidate.scope == Row::Scope::RoughOnly ? tr("Только черновая") :
                       candidate.scope == Row::Scope::Both ? tr("Черновая и чистовая") : tr("Без чистового"));
    else
        title->setText(free ? tr("%1 · Не назначен").arg(toolNumber)
                            : assigning ? tr("Назначить %1").arg(toolNumber) : tr("Поверхности %1").arg(toolNumber));
    table->setAccessibleName(title->text());
    title->setToolTip(title->fontMetrics().horizontalAdvance(title->text()) > title->width() ? title->text() : QString{});
    all->setText(tr("Все"));
    all->setToolTip(tr("Показать все поверхности инструмента"));
    title->setMinimumHeight(all->sizeHint().height());
    all->setVisible((!assigning && assigned.size() > 1 && !selected.isEmpty()) ||
                    (!comparison.isEmpty() && available.size() > 1 && !candidate.id.isEmpty()));
    change->setVisible(!free && !available.isEmpty());
    change->setText(assigning ? tr("Отмена") : tr("Назначить…"));
    apply->setVisible(assigning && comparison.isEmpty() && (free || !candidate.id.isEmpty()));
    apply->setEnabled(comparison.isEmpty() && !preview().isEmpty());
    const auto action = candidate.previous.isEmpty() ? tr("Назначить %1").arg(toolNumber)
                                                     : tr("Заменить %1 на %2").arg(candidate.previous, toolNumber);
    apply->setAccessibleName(action);
    const int room = width() - layout()->contentsMargins().left() - layout()->contentsMargins().right() -
                     (change->isHidden() ? 0 : change->sizeHint().width() + 4);
    const bool crowded = title->sizeHint().width() + apply->fontMetrics().horizontalAdvance(action) + 32 > room;
    if (crowded && !candidate.previous.isEmpty())
    {
        auto label = tr("%1 → %2").arg(candidate.previous, toolNumber);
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
