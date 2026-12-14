#include "tool_pages.h"
#include "controls.h"
#include "core/tooling.h"
#include "core/turning_profile.h"
#include <QButtonGroup>
#include <QHeaderView>
#include <QLabel>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QStackedLayout>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

namespace pf::ui
{
namespace
{
class ProgramTree final : public QTreeWidget
{
  public:
    using QTreeWidget::QTreeWidget;

  protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QTreeWidget::resizeEvent(event);
        // Selecting another setup changes the height of the fields above the tree.
        if (event->size().height() < event->oldSize().height() && currentItem())
            scrollToItem(currentItem());
    }
};

class ToolTitle final : public ItemDelegate
{
  public:
    using ItemDelegate::ItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const auto* tree = static_cast<QTreeWidget*>(parent());
        const auto font = index.data(Qt::FontRole);
        const auto metrics = font.isValid() ? QFontMetrics(font.value<QFont>()) : option.fontMetrics;
        const int icon = index.data(Qt::DecorationRole).isValid() ? tree->iconSize().width() + 6 : 0;
        const int width = std::max(1, tree->columnWidth(1) - 16 - icon);
        const auto text = index.data().toString();
        const int height = metrics.boundingRect(QRect(0, 0, width, QWIDGETSIZE_MAX),
                                                 Qt::TextWordWrap, text).height();
        return {width + icon, std::max(height + 10, icon ? tree->iconSize().height() + 6 : 0)};
    }
};
} // namespace

QHash<QString, ToolLabel> toolLabels(const Parameters& p)
{
    QHash<QString, ToolLabel> result;
    if (hasProfile(p))
    {
        const auto profile = profileOf(p);
        for (const auto& t : profile.tools)
            result.insert("T" + QString::number(t.number),
                          {t.id, t.name, toolKind(t), t.corrector});
    }
    else
    {
        const auto add = [&](const QString& id, const QString& name, ToolKind type)
        {
            result.insert("T" + QString::number(int(p.n(id + "ToolNumber"))),
                          {id + "Tooling", name, type, int(p.n(id + "Corrector"))});
        };
        add("outer", turningToolName(p), ToolKind::Outside);
        add("body", bodyToolName(p), ToolKind::Outside);
        add("boring", boringTool(p).name, ToolKind::Boring);
    }
    return result;
}

ToolPages::ToolPages(QWidget* page, QWidget* parent, QWidget* library) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* tabs = new QHBoxLayout;
    tabs->setContentsMargins(ContentSideInset, PanelInset, ContentSideInset, 0);
    auto* group = new QButtonGroup(this);
    const auto tab = [&](const QString& name, const QString& text)
    {
        auto* button = new SelectionButton(this);
        button->setText(text);
        button->setObjectName(name);
        group->addButton(button);
        tabs->addWidget(button);
        return button;
    };
    tabs->setSpacing(0);
    list = tab("allTools", tr("В проекте"));
    catalogTab = tab("standardTools", tr("Каталог"));
    catalogTab->setToolTip(tr("Библиотека и инструменты этой детали. Постоянные записи меняются в настройках."));
    tabs->addStretch();
    layout->addLayout(tabs);
    layout->addWidget(page, 1);
    layout->addWidget(library, 1);
    list->setChecked(true);
    library->hide();
    connect(list, &QToolButton::toggled, this, [this, page, library](bool active)
    {
        page->setVisible(active);
        library->setVisible(!active);
        Q_EMIT browsingChanged();
    });
}

void ToolPages::showEditor() { list->setChecked(true); }
void ToolPages::showCatalog() { catalogTab->setChecked(true); }

void ToolPages::restoreCatalog(QWidget* catalog)
{
    layout()->addWidget(catalog);
    catalog->setVisible(browsing());
}
bool ToolPages::browsing() const { return !list->isChecked(); }

ProgramTools::ProgramTools(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(new QLabel(tr("Переходы УП"), this));
    // Keep the tool selectors still when an asynchronous NC result arrives.
    results = new QStackedLayout;
    layout->addLayout(results, 1);
    notice = new QLabel(this);
    notice->setContentsMargins(ContentSideInset, PanelInset, ContentSideInset, PanelInset);
    notice->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    notice->setWordWrap(true);
    results->addWidget(notice);
    tree = new ProgramTree(this);
    tree->setObjectName("projectTools");
    tree->setIconSize({24, 16});
    tree->setAccessibleName(tr("Инструменты и переходы УП"));
    tree->setHeaderLabels({tr("T и D"), tr("Инструмент"), tr("УП")});
    tree->setWordWrap(true);
    tree->setExpandsOnDoubleClick(false);
    tree->setItemDelegate(new ItemDelegate(tree));
    tree->setItemDelegateForColumn(1, new ToolTitle(tree));
    tree->setRootIsDecorated(true);
    tree->setIndentation(12);
    tree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    tree->header()->setStretchLastSection(false);
    tree->header()->setSectionResizeMode(QHeaderView::Fixed);
    tree->setColumnWidth(0, 2 * tree->indentation() + tree->fontMetrics().horizontalAdvance("010.999") + 10);
    tree->setColumnWidth(2, tree->fontMetrics().horizontalAdvance("010, 020") + 14);
    tree->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    connect(tree->header(), &QHeaderView::sectionResized, tree, [this]
    {
        tree->doItemsLayout();
        if (tree->currentItem())
            tree->scrollToItem(tree->currentItem());
    }, Qt::QueuedConnection);
    tree->setSelectionMode(QAbstractItemView::SingleSelection);
    tree->setMinimumHeight(8 * fontMetrics().height() + 30);
    results->addWidget(tree);
    connect(tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item)
    {
        if (!item)
            return;
        selection = item->data(0, Qt::UserRole).toString();
        surface = item->data(1, Qt::UserRole).toString();
        phase = item->data(1, Qt::UserRole + 1).toStringList();
        Q_EMIT useSelected(selection, surface, item->data(0, Qt::UserRole + 1).toString());
    });
    connect(tree, &QTreeWidget::itemActivated, this, &ProgramTools::openTransition);
    connect(tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int column)
    {
        if (!item->parent())
            item->setExpanded(!item->isExpanded());
        else if (column == 2)
            openTransition();
    });
}

void ProgramTools::setProject(const Project* result, bool errors)
{
    programs = result ? result->programs : QVector<Program>{};
    labels = result ? toolLabels(result->parameters) : QHash<QString, ToolLabel>{};
    notice->setText(errors ? tr("Исправьте ошибки расчёта, чтобы увидеть инструменты в УП.") : tr("Расчёт УП…"));
    refresh();
}

void ProgramTools::refresh()
{
    const QSignalBlocker sync(tree);
    tree->clear();
    results->setCurrentWidget(programs.isEmpty() ? static_cast<QWidget*>(notice) : tree);
    QHash<QString, QTreeWidgetItem*> groups;
    for (const auto& program : std::as_const(programs))
        for (const auto& step : program.transitions)
        {
            const auto t = labels.value(step.tool);
            auto*& group = groups[t.id];
            if (!group)
            {
                group = new QTreeWidgetItem(tree, {step.tool + " D" + QString::number(t.corrector), t.name});
                auto font = tree->font();
                font.setBold(true);
                group->setFont(0, font);
                group->setFont(1, font);
                group->setIcon(1, toolIcon(t.kind));
                group->setData(0, Qt::UserRole, t.id);
                group->setToolTip(1, t.name.toHtmlEscaped());
            }
            if (!group->childCount() || group->child(group->childCount() - 1)->data(0, Qt::UserRole + 1) != program.setupId)
                group->setText(2, (group->childCount() ? group->text(2) + ", " : QString{}) + program.setupId);
            const int block = step.blocks.value(0);
            auto* row = new QTreeWidgetItem(group, {step.id, step.title, block ? tr("К УП") : QString{}});
            row->setData(0, Qt::UserRole, t.id);
            row->setData(0, Qt::UserRole + 1, program.setupId);
            row->setData(1, Qt::UserRole, step.surface);
            // A setup may use the same tool on one surface for roughing and finishing.
            row->setData(1, Qt::UserRole + 1, QStringList{program.setupId, step.kind, QString::number(step.finishing)});
            row->setData(2, Qt::UserRole, block);
            row->setToolTip(1, step.title.toHtmlEscaped());
            if (block)
                row->setToolTip(2, tr("Перейти к N%1").arg(block));
        }
    selectUse(selection, surface);
}

void ProgramTools::selectUse(const QString& id, const QString& key)
{
    if (selection != id || surface != key)
        phase.clear();
    selection = id;
    surface = key;
    const QSignalBlocker sync(tree);
    for (int i = 0; i < tree->topLevelItemCount(); ++i)
    {
        auto* group = tree->topLevelItem(i);
        if (group->data(0, Qt::UserRole) != id)
            continue;
        auto* target = group;
        for (int j = 0; (!key.isEmpty() || !phase.isEmpty()) && j < group->childCount(); ++j)
            if (group->child(j)->data(1, Qt::UserRole) == key &&
                (phase.isEmpty() || group->child(j)->data(1, Qt::UserRole + 1).toStringList() == phase))
            {
                target = group->child(j);
                break;
            }
        if (target != group)
            group->setExpanded(true);
        tree->setCurrentItem(target);
        tree->scrollToItem(target);
        return;
    }
    tree->setCurrentItem(nullptr);
}

void ProgramTools::openTransition()
{
    auto* item = tree->currentItem();
    if (item && item->parent() && item->data(2, Qt::UserRole).toInt() > 0)
        Q_EMIT programRequested(item->data(0, Qt::UserRole + 1).toString(), item->data(1, Qt::UserRole).toString(),
                                item->data(2, Qt::UserRole).toInt());
}
} // namespace pf::ui
