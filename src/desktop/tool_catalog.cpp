#include "tool_catalog.h"
#include "controls.h"
#include "profile_view.h"
#include "tool_sketch.h"
#include "theme.h"
#include <QApplication>
#include <QTimer>
#include <QToolTip>
#include <QScrollBar>
#include <QPainter>
#include <QShortcut>
#include <QCryptographicHash>
#include <QHeaderView>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QTableWidget>
#include <QMouseEvent>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <algorithm>

namespace pf::ui
{
namespace
{
constexpr auto PersonalGroup = "tools/templates";
constexpr auto OverridesGroup = "tools/exampleOverrides";

// Store the reusable geometry only. Position, correction, and surface assignments belong to the project.
QByteArray templateData(const ProfileTool& tool)
{
    QJsonObject data{{"name", tool.name.trimmed()}, {"internal", tool.internal}, {"radius", tool.noseRadius},
                     {"opening", tool.minBore}, {"reach", tool.reach}, {"width", tool.grooveWidth}};
    if (tool.drill)
    {
        data.insert("diameter", tool.drill->diameter);
        data.insert("angle", tool.drill->angle);
    }
    return QJsonDocument(data).toJson(QJsonDocument::Compact);
}

QString templateKey(const QByteArray& data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

std::optional<ProfileTool> readTemplate(const QByteArray& data, const QString& id)
{
    const auto o = QJsonDocument::fromJson(data).object();
    ProfileTool t{id, o.value("name").toString(), o.value("internal").toBool(), 0, 1,
                  o.value("opening").toDouble(), o.value("reach").toDouble(),
                  o.value("radius").toDouble(), o.value("width").toDouble()};
    if (o.contains("diameter"))
        t.drill = ProfileTool::DrillPoint{o.value("diameter").toDouble(), o.value("angle").toDouble()};
    if (t.name.isEmpty() || templateData(t) != data)
        return std::nullopt;
    return t;
}

QList<ProfileTool> personalTools()
{
    QList<ProfileTool> result;
    QSettings settings;
    settings.beginGroup(PersonalGroup);
    for (const auto& key : settings.childKeys())
    {
        const auto data = settings.value(key).toByteArray();
        if (templateKey(data) != key)
            continue;
        if (const auto t = readTemplate(data, "personal/" + key))
            result.append(*t);
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        return a.name.localeAwareCompare(b.name) < 0;
    });
    return result;
}

QList<ProfileTool> exampleTools()
{
    // Templates have no station or assignment. Only a copy ever enters the part's tool list.
    QList<ProfileTool> examples{{{}, QObject::tr("Наружный чистовой резец"), false, 0, 1, 0, 0, .4}};
    for (double r : {.2, .4, .8})
        examples.append({{}, QObject::tr("Проходной резец"), false, 0, 1, 0, 0, r});
    for (double d : {12., 20., 24.})
        examples.append({{}, toolKindName(ToolKind::Boring), true, 0, 1, d, d * 5, .4});
    for (const auto& bar : boringTools())
        examples.append({bar.id, bar.name, true, 0, 1, bar.minBore, bar.maxOverhang, .4});
    for (double b : {2., 3., 4.})
        examples.append({{}, toolKindName(ToolKind::Grooving), false, 0, 1, 0, 12, .2, b});
    for (double d : StandardDrillDiameters)
        examples.append({{}, drillName(d), false, 0, 1, 0, StandardDrillReach, .4, 0,
                         ProfileTool::DrillPoint{d, StandardDrillAngle}});
    QSettings settings;
    settings.beginGroup(OverridesGroup);
    for (auto& sample : examples)
    {
        const auto key = templateKey(templateData(sample));
        if (sample.id.isEmpty())
            sample.id = "example/" + key;
        if (settings.contains(key))
            if (const auto t = readTemplate(settings.value(key).toByteArray(), "override/" + key);
                t && toolKind(*t) == toolKind(sample))
                sample = *t;
    }
    return examples;
}

enum Column { Name, Size, Reach, Edge, ColumnCount };
constexpr int ToolIndex = Qt::UserRole + 1;

constexpr int GroupHeading = ToolIndex + 1;
constexpr int ProjectStations = GroupHeading + 1;

class CatalogDelegate final : public ItemDelegate
{
  public:
    using ItemDelegate::ItemDelegate;

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        if (!index.data(GroupHeading).toBool())
            return ItemDelegate::paint(painter, option, index);
        painter->save();
        painter->fillRect(option.rect, QApplication::palette().window());
        auto font = option.font;
        font.setBold(true);
        painter->setFont(font);
        painter->setPen(muted());
        painter->drawText(option.rect.adjusted(5, 0, -5, 0), index.column() == Name
            ? Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap : Qt::AlignCenter, index.data().toString());
        painter->restore();
    }
};

QStringList headings(ToolKind kind)
{
    const auto radius = QObject::tr("Радиус, мм");
    const auto depth = QObject::tr("Глубина, мм");
    switch (kind)
    {
        case ToolKind::Boring: return {QObject::tr("Расточные оправки"), QObject::tr("Мин. Ø, мм"), depth, radius};
        case ToolKind::Grooving: return {QObject::tr("Канавочные резцы"), QObject::tr("Ширина, мм"), depth, radius};
        case ToolKind::Drill: return {QObject::tr("Свёрла"), QObject::tr("Диаметр, мм"), toolReachText(kind).label, QObject::tr("Угол")};
        default: return {QObject::tr("Наружные резцы"), {}, {}, radius};
    }
}

QStringList descriptions(ToolKind kind)
{
    const auto name = QObject::tr("Т с номером обозначает инструмент открытой детали");
    const auto radius = QObject::tr("Радиус вершины пластины, мм");
    switch (kind)
    {
        case ToolKind::Boring: return {name, QObject::tr("Минимальный диаметр отверстия для оправки (DMIN), мм"),
                                       toolReachText(kind).hint, radius};
        case ToolKind::Grooving: return {name, QObject::tr("Ширина режущей кромки, мм"),
                                         toolReachText(kind).hint, radius};
        case ToolKind::Drill: return {name, QObject::tr("Диаметр сверла, мм"), toolReachText(kind).hint,
                                      QObject::tr("Угол при вершине сверла")};
        default: return {name, {}, {}, radius};
    }
}

QString holderDetails(const ProfileTool& tool)
{
    if (tool.internal)
        for (const auto& bar : boringTools())
            if (bar.id == tool.id)
                return QObject::tr("Державка Ø%1 × %2 мм\nСмещение %3 мм\nВылет %4–%5 мм")
                    .arg(localized(bar.diameter), localized(bar.length), localized(bar.offset),
                         localized(bar.minOverhang), localized(bar.maxOverhang));
    return {};
}

} // namespace

ToolCatalog::ToolCatalog(QWidget* parent, Purpose mode, QPushButton* dialogAction)
    : QWidget(parent), purpose(mode)
{
    auto* col = new QVBoxLayout(this);
    col->setContentsMargins(dialogAction ? QMargins{} : QMargins{ContentSideInset, PanelInset, ContentSideInset, PanelInset});
    col->setSpacing(6);
    auto* heading = new QHBoxLayout;
    target = new QLabel(this);
    target->setObjectName("catalogTarget");
    target->setTextFormat(Qt::PlainText);
    target->setWordWrap(true);
    auto font = target->font();
    font.setBold(true);
    target->setFont(font);
    target->hide();
    heading->addWidget(target, 1);
    cancel = new QPushButton(tr("Отмена"), this);
    cancel->setObjectName("cancelCatalogPicker");
    cancel->setFlat(true);
    cancel->hide();
    heading->addWidget(cancel);
    col->addLayout(heading);
    showBrowseHeading();
    selectionInfo = new QLabel(this);
    selectionInfo->setObjectName("catalogSelectionInfo");
    selectionInfo->setWordWrap(true);
    selectionInfo->setTextFormat(Qt::PlainText);
    selectionInfo->hide();
    col->addWidget(selectionInfo);
    auto* escape = new QShortcut(QKeySequence::Cancel, this);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, [this]
    {
        if (saved || this->purpose == Purpose::Project)
            Q_EMIT cancelRequested();
        else if (!search->text().isEmpty())
            search->clear();
        else if (this->purpose == Purpose::Library)
            window()->close();
    });
    connect(cancel, &QPushButton::clicked, this, &ToolCatalog::cancelRequested);
    auto* actions = new QHBoxLayout;
    actions->setSpacing(4);
    search = new QLineEdit(this);
    search->setObjectName("standardToolSearch");
    search->setPlaceholderText(tr("Имя или размер"));
    search->setAccessibleName(tr("Поиск по названию и размерам"));
    search->setClearButtonEnabled(true);
    search->setMinimumWidth(60);
    actions->addWidget(search, 1);
    filter = new ChoiceList(this);
    filter->setObjectName("standardToolFilter");
    filter->setAccessibleName(tr("Тип инструмента"));
    filter->setIconSize({14, 22});
    filter->addItems({tr("Все типы"), tr("Наружные"), tr("Расточные"), tr("Канавочные"), tr("Свёрла")});
    for (auto type : {ToolKind::Outside, ToolKind::Boring, ToolKind::Grooving, ToolKind::Drill})
        filter->setItemIcon(int(type) + 1, toolIcon(type, Qt::Vertical));
    filter->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    actions->addWidget(filter);
    const int controlHeight = std::max(26, fontMetrics().height() + 10);
    search->setFixedHeight(controlHeight);
    filter->setFixedHeight(controlHeight);
    if (purpose != Purpose::Project)
    {
        create = new QPushButton(dialogAction ? tr("Новая оправка…") : tr("Создать…"), this);
        create->setObjectName("newCatalogTool");
        create->setProperty("toolbarAction", true);
        create->setToolTip(dialogAction ? tr("Проверить свою оправку. В деталь она попадёт после назначения.")
                                         : tr("Добавить инструмент для всех деталей"));
        connect(create, &QPushButton::clicked, this, [this]
        {
            const bool editDraft = holderDraft && currentTool() && currentTool()->id == "draft";
            editTool(editDraft ? &*holderDraft : nullptr);
        });
        create->setFlat(true);
        create->setFixedHeight(controlHeight);
        actions->addWidget(create);
    }
    col->addLayout(actions);
    rows = new QTableWidget(0, ColumnCount, this);
    rows->setObjectName("standardToolLibrary");
    rows->setAccessibleName(tr("Каталог инструментов"));
    rows->setItemDelegate(new CatalogDelegate(rows));
    for (int index = 0; index < ColumnCount; ++index)
    {
        auto* header = new QTableWidgetItem;
        header->setTextAlignment(index == Name ? Qt::AlignLeft | Qt::AlignVCenter : Qt::AlignCenter);
        rows->setHorizontalHeaderItem(index, header);
    }
    rows->horizontalHeaderItem(Name)->setText(tr("Инструмент"));
    rows->setSelectionBehavior(QAbstractItemView::SelectRows);
    rows->setSelectionMode(purpose == Purpose::Library ? QAbstractItemView::ExtendedSelection
                                                       : QAbstractItemView::SingleSelection);
    if (purpose == Purpose::Library)
    {
        auto* removeKey = new QShortcut(QKeySequence::Delete, rows);
        removeKey->setContext(Qt::WidgetShortcut);
        connect(removeKey, &QShortcut::activated, this, &ToolCatalog::removePersonal);
    }
    rows->setEditTriggers(QAbstractItemView::NoEditTriggers);
    rows->setShowGrid(false);
    rows->setWordWrap(true);
    rows->setIconSize({14, 22});
    rows->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    rows->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    rows->verticalHeader()->hide();
    rows->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    rows->horizontalHeader()->setMinimumSectionSize(24);
    rows->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    rows->setMinimumHeight(76);
    rows->viewport()->installEventFilter(this);
    col->addWidget(rows, 1);
    empty = new QLabel(tr("Инструменты не найдены"), rows->viewport());
    empty->setAlignment(Qt::AlignCenter);
    empty->setAttribute(Qt::WA_TransparentForMouseEvents);
    empty->hide();
    auto* buttons = new QHBoxLayout;
    if (purpose == Purpose::Library)
    {
        remove = new QPushButton(this);
        remove->setObjectName("removeLibraryTool");
        remove->setFlat(true);
        connect(remove, &QPushButton::clicked, this, [this]
        {
            if (currentTool() && currentTool()->id.startsWith("override/") &&
                rows->selectionModel()->selectedRows().size() == 1)
                restoreExample();
            else
                removePersonal();
        });
        connect(rows, &QTableWidget::itemSelectionChanged, this, &ToolCatalog::updateRemoval);
        buttons->addWidget(remove);
    }
    matches = new QLabel(this);
    matches->setObjectName("catalogProjectMatches");
    matches->setWordWrap(true);
    matches->hide();
    buttons->addWidget(matches);
    buttons->addStretch();
    add = dialogAction;
    if (!add)
    {
        const bool managing = purpose == Purpose::Library;
        add = new QPushButton(managing ? tr("Изменить…") : tr("Добавить в проект"), this);
        add->setObjectName(managing ? "editCatalogTool" : "addStandardTool");
        buttons->addWidget(add);
        connect(add, &QPushButton::clicked, this, [this, managing]
        {
            if (const auto* tool = currentTool())
            {
                if (managing)
                    editTool(tool, true);
                else
                    Q_EMIT copyRequested(*tool);
            }
        });
    }
    col->addLayout(buttons);
    warning = new QLabel(this);
    warning->setObjectName("catalogConstraint");
    warning->setTextFormat(Qt::PlainText);
    warning->setWordWrap(true);
    warning->hide();
    col->addWidget(warning);
    sketch = new ToolSketch(this);
    sketch->setObjectName("standardToolSketch");
    sketch->setMinimumHeight(dialogAction ? 88 : 112);
    sketch->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    col->addWidget(sketch);
    connect(rows, &QTableWidget::currentCellChanged, this, &ToolCatalog::showTool);
    connect(filter, &QComboBox::currentIndexChanged, this, &ToolCatalog::refresh);
    connect(search, &QLineEdit::textChanged, this, &ToolCatalog::refresh);
    if (dialogAction)
        connect(rows, &QTableWidget::itemActivated, add, [this] { add->setFocus(Qt::OtherFocusReason); });
    else
        connect(rows, &QTableWidget::itemActivated, add, &QPushButton::click);
    if (purpose == Purpose::Library)
    {
        rows->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(rows, &QTableWidget::customContextMenuRequested, this, [this](QPoint pos)
        {
            const auto row = rows->rowAt(pos.y());
            if (row < 0 || !rows->item(row, Name)->data(ToolIndex).isValid())
                return;
            if (rows->item(row, Name)->isSelected())
                rows->setCurrentCell(row, Name, QItemSelectionModel::NoUpdate);
            else
                rows->setCurrentCell(row, Name, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
            auto* menu = new QMenu(rows);
            menu->setAttribute(Qt::WA_DeleteOnClose);
            const auto id = currentTool()->id;
            const auto valid = [this, id] { return currentTool() && currentTool()->id == id; };
            menu->addAction(add->text(), this, [this, valid] { if (valid()) add->click(); })->setEnabled(add->isEnabled());
            menu->addAction(tr("Создать на основе…"), this, [this, valid] { if (valid()) editTool(currentTool()); });
            const auto selected = rows->selectionModel()->selectedRows();
            if (std::any_of(selected.cbegin(), selected.cend(), [this](const auto& idx) {
                    const auto n = idx.data(ToolIndex);
                    return n.isValid() && tools.at(n.toInt()).id.startsWith("personal/");
                }))
            {
                menu->addSeparator();
                auto* remove = menu->addAction(tr("Удалить из каталога…"), this, &ToolCatalog::removePersonal);
                remove->setShortcut(Qt::Key_Delete);
                remove->setObjectName("deleteToolTemplate");
            }
            menu->popup(rows->viewport()->mapToGlobal(pos));
        });
    }
    refill();
}

void ToolCatalog::showBrowseHeading()
{
    const bool browsing = purpose == Purpose::Project;
    target->setText(tr("Каталог инструментов"));
    target->setVisible(browsing);
    cancel->setText(tr("К инструментам"));
    cancel->setVisible(browsing);
}

void ToolCatalog::browse(int typeIndex)
{
    const QSignalBlocker guard(search);
    const QSignalBlocker block(filter);
    search->clear();
    filter->setCurrentIndex(typeIndex);
    refresh();
    search->setFocus(Qt::OtherFocusReason);
}

void ToolCatalog::beginSelection(ToolKind kind, const QString& surface)
{
    rows->setSelectionMode(QAbstractItemView::SingleSelection);
    saved = BrowseState{filter->currentIndex(), search->text(), currentTool() ? currentTool()->id : QString{},
                        rows->verticalScrollBar()->value()};
    if (!surface.isEmpty())
    {
        target->setText(surface + " · " + toolKindName(kind));
        target->show();
        cancel->setText(tr("Отмена"));
        cancel->show();
    }
    filter->hide();
    if (!projectTools.isEmpty())
        refill();
    browse(int(kind) + 1);
}

void ToolCatalog::endSelection()
{
    if (!saved)
        return;
    const auto state = *saved;
    saved.reset();
    rows->setSelectionMode(QAbstractItemView::SingleSelection);
    showBrowseHeading();
    filter->show();
    setConstraint({});
    const QSignalBlocker searchGuard(search), filterGuard(filter);
    search->setText(state.query);
    filter->setCurrentIndex(state.type);
    refill(state.selected);
    rows->verticalScrollBar()->setValue(state.scroll);
}

void ToolCatalog::setConstraint(const QString& issue, const QString& context)
{
    selectionInfo->setText(context);
    selectionInfo->setVisible(saved && !context.isEmpty());
    const bool blocked = saved && !issue.isEmpty();
    if (purpose != Purpose::Library)
        add->setEnabled(!blocked && currentTool());
    warning->setText(issue);
    auto colors = warning->palette();
    colors.setColor(QPalette::WindowText, rapidColor());
    warning->setPalette(colors);
    warning->setVisible(blocked);
}

QWidget* ToolCatalog::createPreview(QWidget* parent)
{
    auto* pane = new QWidget(parent);
    pane->setObjectName("catalogPreview");
    auto* col = new QVBoxLayout(pane);
    col->setContentsMargins(0, 0, 0, 0);
    preview = new ToolSketch(pane, Qt::Vertical);
    preview->setObjectName("catalogToolDrawing");
    preview->setMinimumWidth(146);
    sketch->hide();
    col->addWidget(preview);
    showTool(rows->currentRow());
    return pane;
}

void ToolCatalog::setProjectTools(const QList<ProfileTool>& items)
{
    if (purpose != Purpose::Project || projectTools == items)
        return;
    projectTools = items;
    reload();
}

void ToolCatalog::reload()
{
    const auto id = currentTool() ? currentTool()->id : QString{};
    const int scroll = rows->verticalScrollBar()->value();
    refill(id);
    rows->verticalScrollBar()->setValue(scroll);
}

void ToolCatalog::refill(const QString& select)
{
    const QSignalBlocker guard(rows);
    rows->clearSpans();
    rows->setRowCount(0);
    tools = personalTools();
    for (const auto& sample : exampleTools())
        if (!contains(sample))
            tools.append(sample);
    if (holderDraft)
        tools.prepend(*holderDraft);
    // A project copy never becomes a catalog entry implicitly. During
    // assignment offer the actual matching stations instead of duplicating them.
    QHash<QByteArray, QStringList> stations;
    for (const auto& local : std::as_const(projectTools))
        stations[templateData(local)].append("T" + QString::number(local.number));
    if (saved && !stations.isEmpty())
    {
        QSet<QByteArray> matched;
        tools.removeIf([&](const auto& tool) {
            const auto key = templateData(tool);
            if (!stations.contains(key))
                return false;
            matched.insert(key);
            return true;
        });
        for (const auto& local : std::as_const(projectTools))
            if (matched.contains(templateData(local)))
                tools.append(local);
    }
    int selected = -1;
    for (auto kind : {ToolKind::Outside, ToolKind::Boring, ToolKind::Grooving, ToolKind::Drill})
    {
        const auto labels = headings(kind);
        const auto tips = descriptions(kind);
        const auto append = [&](const QStringList& values, bool heading)
        {
            const int row = rows->rowCount();
            rows->insertRow(row);
            for (int col = 0; col < ColumnCount; ++col)
            {
                auto* item = new QTableWidgetItem(values[col]);
                item->setTextAlignment(col == Name ? Qt::AlignLeft | Qt::AlignVCenter : Qt::AlignCenter);
                item->setToolTip(tips[col]);
                if (heading)
                {
                    item->setFlags(Qt::NoItemFlags);
                    item->setData(GroupHeading, true);
                }
                rows->setItem(row, col, item);
            }
            if (kind == ToolKind::Outside)
                rows->setSpan(row, Name, 1, 3);
            return row;
        };
        append(labels, true);
        for (int i = 0; i < tools.size(); ++i)
        {
            auto& t = tools[i];
            if (toolKind(t) != kind)
                continue;
            const auto size = t.drill ? localized(t.drill->diameter) : t.internal ? localized(t.minBore)
                             : t.grooveWidth ? localized(t.grooveWidth) : QString{};
            const auto reach = kind == ToolKind::Outside ? QString{} : localized(t.reach);
            const auto edge = t.drill ? localized(t.drill->angle) + "°" : localized(t.noseRadius);
            const auto numbers = t.number ? "T" + QString::number(t.number) : stations.value(templateData(t)).join(", ");
            const auto titleText = t.number ? t.name + "  ·  " + numbers : t.name;
            const int row = append({titleText, size, reach, edge}, false);
            if (t.id == select)
                selected = row;
            const bool personal = t.id.startsWith("personal/");
            auto* title = rows->item(row, Name);
            title->setIcon(toolIcon(kind, Qt::Vertical));
            const auto source = t.number ? tr("В этой детали · T%1 D%2").arg(t.number).arg(t.corrector)
                              : t.id == "draft" ? tr("Пробная оправка")
                              : t.id.startsWith("override/") ? tr("Изменённый образец")
                              : personal ? tr("Личный") : tr("Типовой");
            const auto details = holderDetails(t);
            const auto hint = titleText + '\n' + source + (details.isEmpty() ? QString{} : '\n' + details);
            title->setToolTip(hint.toHtmlEscaped());
            title->setData(Qt::AccessibleDescriptionRole, hint);
            if (personal)
            {
                auto font = rows->font();
                font.setBold(true);
                title->setFont(font);
            }
            title->setData(ProjectStations, numbers);
            QStringList terms{titleText, toolKindName(kind), source, toolSize(t), size, reach, edge};
            if (!t.drill)
                terms << "R" + edge;
            title->setData(Qt::UserRole, terms.join(' '));
            title->setData(ToolIndex, i);
        }
    }
    rows->setCurrentCell(selected, selected < 0 ? -1 : Name, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    refresh();
}

const ProfileTool* ToolCatalog::currentTool() const
{
    const int row = rows->currentRow();
    const auto* item = rows->item(row, Name);
    if (!item || rows->isRowHidden(row) || !item->data(ToolIndex).isValid())
        return nullptr;
    return &tools.at(item->data(ToolIndex).toInt());
}

void ToolCatalog::showTool(int)
{
    const auto* t = currentTool();
    const auto numbers = t ? rows->item(rows->currentRow(), Name)->data(ProjectStations).toString() : QString{};
    const bool duplicate = !saved && !numbers.isEmpty();
    matches->setVisible(duplicate);
    matches->setText(duplicate ? tr("В проекте · %1").arg(numbers) : QString{});
    if (purpose == Purpose::Library)
    {
        add->setToolTip(tr("Изменить в каталоге. В сохранённых деталях останутся их копии."));
        updateRemoval();
    }
    else if (purpose == Purpose::Replacement)
        create->setText(t && t->id == "draft" ? tr("Изменить…") : tr("Новая оправка…"));
    else if (t && t->number)
    {
        add->setText(tr("Назначить T%1").arg(t->number));
        add->setToolTip(tr("Инструмент уже в этой детали. Повторная копия не создаётся."));
    }
    else
    {
        add->setText(saved ? tr("Добавить и назначить") : duplicate ? tr("Добавить копию") : tr("Добавить в проект"));
        add->setToolTip(saved ? tr("Скопировать в проект и назначить на выбранный этап обработки")
                              : tr("Скопировать с первым свободным номером T и корректором D1. Назначения сохранятся."));
    }
    if (preview)
    {
        preview->setVisible(t);
        if (t)
        {
            preview->setTool(*t);
            preview->setAccessibleDescription(rows->item(rows->currentRow(), Name)->toolTip());
        }
    }
    sketch->setVisible(t && (!preview || saved));
    setConstraint({});
    if (t)
    {
        sketch->setTool(*t);
        sketch->setToolTip(rows->item(rows->currentRow(), Name)->toolTip());
    }
    Q_EMIT selectionChanged();
}

void ToolCatalog::refresh()
{
    const QSignalBlocker guard(rows);
    auto query = search->text().simplified().replace('.', ',');
    if (query.size() > 1 && query.startsWith(u'Т', Qt::CaseInsensitive) && query.at(1).isDigit())
        query[0] = u'T';
    const int kind = filter->currentIndex() - 1;
    const bool all = kind < 0;
    rows->horizontalHeader()->setVisible(!all);
    rows->setColumnHidden(Size, kind == int(ToolKind::Outside));
    rows->setColumnHidden(Reach, kind == int(ToolKind::Outside));
    if (!all)
    {
        const auto tips = descriptions(ToolKind(kind));
        for (int col = 0; col < ColumnCount; ++col)
            rows->horizontalHeaderItem(col)->setToolTip(tips[col]);
    }
    int first = -1, group = -1;
    const auto terms = query.split(' ', Qt::SkipEmptyParts);
    for (int i = 0; i < rows->rowCount(); ++i)
    {
        const auto* title = rows->item(i, Name);
        if (title->data(GroupHeading).toBool())
        {
            group = i;
            rows->setRowHidden(group, true);
            continue;
        }
        const auto& tool = tools.at(title->data(ToolIndex).toInt());
        const auto text = title->data(Qt::UserRole).toString().replace('.', ',');
        const bool show = (all || int(toolKind(tool)) == kind) &&
            std::all_of(terms.cbegin(), terms.cend(), [&](const QString& term) { return text.contains(term, Qt::CaseInsensitive); });
        rows->setRowHidden(i, !show);
        if (show && all)
            rows->setRowHidden(group, false);
        if (show && first < 0)
            first = i;
    }
    // A previous Ctrl-click must not toggle the first matching row off.
    if (!currentTool())
        rows->setCurrentCell(first, first < 0 ? -1 : Name, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    else if (rows->isColumnHidden(rows->currentColumn()))
        rows->setCurrentCell(rows->currentRow(), Name, QItemSelectionModel::NoUpdate);
    empty->setVisible(first < 0);
    fitColumns();
    showTool(rows->currentRow());
    if (rows->currentRow() == first)
        rows->scrollToTop();
    else if (rows->currentItem())
        rows->scrollToItem(rows->currentItem());
}

void ToolCatalog::fitColumns()
{
    empty->setGeometry(rows->viewport()->rect());
    const auto fm = rows->fontMetrics();
    auto font = rows->font();
    font.setBold(true);
    const QFontMetrics bold(font);
    const int space = rows->viewport()->width();
    const int icon = rows->iconSize().width() + 6;
    const int desiredName = fm.horizontalAdvance(tr("Наружный проходной резец")) + icon + 22;
    const int kind = filter->currentIndex() - 1;
    const bool wrap = rows->width() - rows->verticalScrollBar()->sizeHint().width() <
                      desiredName + 3 * (bold.horizontalAdvance(tr("Диаметр, мм")) + 16);
    const int nameWidth = std::max(fm.horizontalAdvance(tr("Канавочный")) + icon + 20,
                                   bold.horizontalAdvance(wrap ? tr("Канавочные") : tr("Канавочные резцы")) + 12);
    const int padding = wrap ? 12 : 16;
    const auto workingLength = toolReachText(ToolKind::Drill).label;
    const auto headerText = [&](QString label)
    {
        if (wrap)
        {
            if (label == workingLength && label.contains(' '))
                label[label.indexOf(' ')] = '\n';
            else
                label.replace(", мм", ",\nмм");
        }
        return label;
    };
    int widths[ColumnCount]{};
    for (auto type : {ToolKind::Outside, ToolKind::Boring, ToolKind::Grooving, ToolKind::Drill})
    {
        if (kind >= 0 && kind != int(type))
            continue;
        const auto names = headings(type);
        for (int col = 1; col < ColumnCount; ++col)
        {
            const auto label = headerText(names[col]);
            if (kind >= 0 && rows->horizontalHeaderItem(col)->text() != label)
                rows->horizontalHeaderItem(col)->setText(label);
            widths[col] = std::max(widths[col], bold.size(0, label).width() + padding);
        }
    }
    for (int i = 0; i < rows->rowCount(); ++i)
    {
        const auto* title = rows->item(i, Name);
        if (!title || rows->isRowHidden(i))
            continue;
        if (title->data(GroupHeading).toBool())
        {
            for (int col = 1; col < ColumnCount; ++col)
            {
                auto* item = rows->item(i, col);
                const auto label = headerText(item->text().simplified());
                if (label != item->text())
                    item->setText(label);
            }
            rows->setRowHeight(i, bold.height() * (wrap ? 2 : 1) + 10);
        }
        else
            for (int col = 1; col < ColumnCount; ++col)
                widths[col] = std::max(widths[col], fm.horizontalAdvance(rows->item(i, col)->text()) + 16);
    }
    const int rowHeight = std::max(32, fm.height() + 10);
    const int headerHeight = kind >= 0 ? rows->horizontalHeader()->sizeHint().height() : 0;
    rows->setMinimumHeight(std::max(76, headerHeight + rowHeight + 2 * rows->frameWidth()));
    int room = space;
    for (int col = 1; col < ColumnCount; ++col)
        if (!rows->isColumnHidden(col))
            room -= widths[col];
    const int grow = std::max(0, room - desiredName) / (kind == int(ToolKind::Outside) ? 3 : 5);
    for (int col = 1; col < ColumnCount; ++col)
        if (!rows->isColumnHidden(col))
        {
            rows->setColumnWidth(col, widths[col] + grow);
            room -= grow;
        }
    rows->setColumnWidth(Name, std::max(nameWidth, room));
    const int textWidth = std::max(1, rows->columnWidth(Name) - icon - 16);
    for (int i = 0; i < rows->rowCount(); ++i)
    {
        const auto* title = rows->item(i, Name);
        if (rows->isRowHidden(i) || !title || title->data(GroupHeading).toBool())
            continue;
        const auto metrics = title->data(Qt::FontRole).isValid() ? QFontMetrics(title->font()) : fm;
        const int lines = metrics.boundingRect(QRect(0, 0, rows->columnSpan(i, Name) > 1 ?
                                               textWidth + rows->columnWidth(Size) + rows->columnWidth(Reach) :
                                               textWidth, QWIDGETSIZE_MAX),
                                               Qt::TextWordWrap, title->text()).height();
        rows->setRowHeight(i, std::max(rows->iconSize().height(), lines) + 8);
    }
}

bool ToolCatalog::eventFilter(QObject* object, QEvent* e)
{
    if (object == rows->viewport() && (e->type() == QEvent::Resize || e->type() == QEvent::Show))
    {
        fitColumns();
        if (e->type() == QEvent::Show)
            QTimer::singleShot(0, this, [this] {
                const int row = rows->currentRow();
                if (row < 0 || !rows->isVisible())
                    return;
                if (row > 0 && !rows->isRowHidden(row - 1) && rows->item(row - 1, Name)->data(GroupHeading).toBool())
                {
                    if (rows->rowViewportPosition(row - 1) < 0 || rows->rowViewportPosition(row) + rows->rowHeight(row) > rows->viewport()->height())
                        rows->scrollToItem(rows->item(row - 1, Name), QAbstractItemView::PositionAtTop);
                }
                else
                    rows->scrollToItem(rows->currentItem());
            });
    }
    return QWidget::eventFilter(object, e);
}

void ToolCatalog::changeEvent(QEvent* e)
{
    QWidget::changeEvent(e);
    if (e->type() == QEvent::FontChange)
        fitColumns();
}

bool ToolCatalog::contains(const ProfileTool& tool) const
{
    const auto serialized = templateData(tool);
    return std::any_of(tools.cbegin(), tools.cend(), [&](const auto& entry) { return templateData(entry) == serialized; });
}

void ToolCatalog::selectEntry(const QString& id, ToolKind kind)
{
    const QSignalBlocker a(search), b(filter);
    search->clear();
    if (!saved && filter->currentIndex() > 0)
        filter->setCurrentIndex(int(kind) + 1);
    refill(id);
}

bool ToolCatalog::writeTemplate(const ProfileTool& tool, const QString& replace)
{
    const bool fromProject = purpose == Purpose::Project && !saved && replace.isEmpty();
    if ((!fromProject && purpose != Purpose::Library) || tool.name.trimmed().isEmpty() || contains(tool))
        return false;
    const auto serialized = templateData(tool);
    const bool standard = !replace.isEmpty() && !replace.startsWith("personal/");
    const auto key = !standard ? templateKey(serialized)
                   : replace.startsWith("override/") ? replace.section('/', 1)
                                                     : templateKey(templateData(*currentTool()));
    QSettings settings;
    settings.beginGroup(standard ? OverridesGroup : PersonalGroup);
    settings.setValue(key, serialized);
    settings.sync();
    if (settings.status() != QSettings::NoError)
    {
        QMessageBox::warning(this, tr("Каталог инструментов"), tr("Не удалось сохранить инструмент."));
        return false;
    }
    // A personal entry is keyed by its content. Preserve the old entry if writing the new one failed.
    if (replace.startsWith("personal/") && replace != "personal/" + key)
    {
        settings.remove(replace.section('/', 1));
        settings.sync();
        if (settings.status() != QSettings::NoError)
            QMessageBox::warning(this, tr("Каталог инструментов"), tr("Новая запись сохранена. Не удалось удалить прежнюю."));
    }
    if (fromProject)
        reload();
    else
        selectEntry((standard ? "override/" : "personal/") + key, toolKind(tool));
    return true;
}

void ToolCatalog::updateRemoval()
{
    const auto selected = rows->selectionModel()->selectedRows();
    const bool reset = selected.size() == 1 && currentTool() && currentTool()->id.startsWith("override/");
    const bool personal = std::any_of(selected.cbegin(), selected.cend(), [this](const auto& row)
    {
        const auto n = row.data(ToolIndex);
        return !rows->isRowHidden(row.row()) && n.isValid() && tools.at(n.toInt()).id.startsWith("personal/");
    });
    remove->setVisible(reset || personal);
    remove->setText(reset ? tr("Вернуть исходный") : tr("Удалить…"));
    add->setEnabled(currentTool() && selected.size() == 1);
}

void ToolCatalog::restoreExample()
{
    const auto* t = currentTool();
    if (!t || !t->id.startsWith("override/"))
        return;
    const auto key = t->id.section('/', 1);
    QSettings settings;
    settings.beginGroup(OverridesGroup);
    settings.remove(key);
    settings.sync();
    if (settings.status() != QSettings::NoError)
        QMessageBox::warning(this, tr("Каталог инструментов"), tr("Не удалось восстановить образец."));
    for (const auto& original : exampleTools())
        if (templateKey(templateData(original)) == key)
            return selectEntry(original.id, toolKind(original));
    reload();
}

void ToolCatalog::removePersonal()
{
    QStringList keys;
    QString name;
    int protectedCount = 0;
    for (const auto& index : rows->selectionModel()->selectedRows())
    {
        if (rows->isRowHidden(index.row()) || !index.data(ToolIndex).isValid())
            continue;
        const auto& tool = tools.at(index.data(ToolIndex).toInt());
        if (!tool.id.startsWith("personal/"))
        {
            ++protectedCount;
            continue;
        }
        keys.append(tool.id.section('/', 1));
        name = tool.name;
    }
    if (keys.isEmpty())
    {
        if (protectedCount)
            QToolTip::showText(rows->mapToGlobal(rows->rect().center()), tr("Можно удалить только личные инструменты."), rows);
        return;
    }
    QString question = keys.size() == 1 ? tr("Удалить «%1» из каталога?").arg(name)
                                       : tr("Удалить выбранные личные инструменты из каталога (%1)?").arg(keys.size());
    if (protectedCount)
        question += tr("\nТиповые инструменты останутся в каталоге (%1).").arg(protectedCount);
    question += tr("\nКопии в проектах сохранятся.");
    QMessageBox confirm(QMessageBox::Question, tr("Каталог инструментов"), question, QMessageBox::Cancel, this);
    confirm.setTextFormat(Qt::PlainText);
    auto* accept = confirm.addButton(tr("Удалить"), QMessageBox::AcceptRole);
    confirm.button(QMessageBox::Cancel)->setText(tr("Отмена"));
    confirm.setDefaultButton(QMessageBox::Cancel);
    confirm.exec();
    if (confirm.clickedButton() != accept)
        return;
    QSettings settings;
    settings.beginGroup(PersonalGroup);
    for (const auto& key : keys)
        settings.remove(key);
    settings.sync();
    if (settings.status() != QSettings::NoError)
        QMessageBox::warning(this, tr("Каталог инструментов"), tr("Не удалось удалить инструмент."));
    refill();
}

ToolChoice::ToolChoice(QWidget* parent) : ChoiceList(parent)
{
    menu = new QMenu(this);
    watchPopup(menu);
    menu->installEventFilter(this);
    connect(menu, &QMenu::aboutToShow, menu, &QMenu::clear);
    connect(menu, &QMenu::aboutToHide, this, [this] { ChoiceList::hidePopup(); });
    setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    setMinimumContentsLength(6);
}

bool ToolChoice::eventFilter(QObject* object, QEvent* e)
{
    // Do not deliver a closing click to the same button again after the popup has hidden.
    if (object == menu && (e->type() == QEvent::MouseButtonPress || e->type() == QEvent::MouseButtonDblClick))
    {
        const auto* click = static_cast<QMouseEvent*>(e);
        // Near a screen edge the popup can cover its own field. Visible menu items take priority.
        if (!menu->rect().contains(click->position().toPoint()) &&
            rect().contains(mapFromGlobal(click->globalPosition().toPoint())))
        {
            closingPress = click->timestamp();
            menu->setAttribute(Qt::WA_NoMouseReplay);
            menu->hide();
            e->accept();
            return true;
        }
    }
    return ChoiceList::eventFilter(object, e);
}

void ToolChoice::mousePressEvent(QMouseEvent* e)
{
    // Qt can also post the original popup press to the combo's window on Windows.
    // Only ignore that same event. A fast second click has its own timestamp.
    if (closingPress && closingPress == e->timestamp())
    {
        closingPress = 0;
        e->accept();
        return;
    }
    closingPress = 0;
    ChoiceList::mousePressEvent(e);
}

QWidget* ToolChoice::popupWidget() const { return menu; }

void ToolChoice::showPopup()
{
    if (menu->isVisible())
    {
        hidePopup();
        return;
    }
    menu->setMinimumWidth(width());
    menu->popup(mapToGlobal(QPoint(0, height() + 2)));
    update();
}

void ToolChoice::hidePopup()
{
    if (menu->isVisible())
        menu->hide();
    else
        ChoiceList::hidePopup();
}

void ToolChoice::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter ||
        (currentData().toString().isEmpty() && e->key() == Qt::Key_Down))
        showPopup();
    else
        ChoiceList::keyPressEvent(e);
}

void ToolChoice::addProjectItem(int row, bool selected)
{
    const auto id = itemData(row).toString();
    auto* action = menu->addAction(itemIcon(row), itemText(row).replace('&', "&&"), this, [this, id]
    {
        const int index = findData(id);
        if (index >= 0)
            setCurrentIndex(index);
    });
    action->setData(id);
    action->setCheckable(true);
    action->setChecked(selected);
    if (selected)
        menu->setDefaultAction(action);
}

QComboBox* ProfileView::createToolPicker(QWidget* parent, bool finishing)
{
    auto* picker = new ToolChoice(parent);
    picker->menu->setObjectName(finishing ? "finishToolMenu" : "cutToolMenu");
    connect(picker->menu, &QMenu::aboutToShow, this, [this, picker, finishing]
    {
        const auto surface = drillSelected() ? QStringLiteral("drill") : selectedCut;
        for (int i = 0; i < picker->count(); ++i)
        {
            const auto id = picker->itemData(i).toString();
            const auto* t = profile.tool(id);
            if ((finishing && id.isEmpty()) || (t && profile.matchesToolType(surface, *t)))
                picker->addProjectItem(i, i == picker->currentIndex());
        }
        if (!picker->menu->isEmpty())
            picker->menu->addSeparator();
        auto* choose = picker->menu->addAction(tr("Выбрать из каталога…"), this, [this, surface, finishing]
        {
            chooseFromCatalog(surface, finishing);
        });
        choose->setObjectName(finishing ? "catalogForFinish" : "catalogForCut");
    });
    return picker;
}
} // namespace pf::ui
