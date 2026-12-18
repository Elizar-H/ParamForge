#include "route_list.h"
#include "core/card_additions.h"
#include "controls.h"
#include "theme.h"
#include "profile_tools.h"
#include <QAbstractButton>
#include <QSignalBlocker>
#include <QEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QResizeEvent>
#include <QStyle>
#include <algorithm>
namespace pf::ui
{
namespace
{
enum Role { SetupRole = Qt::UserRole + 1, NameRole, SizesRole, ToolRole, FeedRole, FinishRole, RpmRole, DetailsRole };

// Keep one selectable row per surface, including bores machined in both setups.
struct Columns
{
    QRect op, name, tool, rpm, feed, primary, finish;
    int minimumWidth;
    Columns(const QFontMetrics& fm, QRect bounds)
    {
        name = bounds.adjusted(12, 0, -6, 0);
        const int feedWidth = 2 * std::max({fm.horizontalAdvance("0,001") + 12,
                                            fm.horizontalAdvance(QObject::tr("Чист.")) + 12,
                                            (fm.horizontalAdvance(QObject::tr("Подача, мм/об")) + 20) / 2});
        const int toolWidth = fm.horizontalAdvance("00/00") + 6;
        const int rpmWidth = std::max(fm.horizontalAdvance("0000–10000") + 6,
                                      fm.horizontalAdvance(QObject::tr("Обороты")) + 16);
        op = name;
        op.setWidth(fm.horizontalAdvance("000") + 2);
        name.setLeft(op.right() + 9);
        // Keep the entire speed range and both feeds at the narrowest splitter position.
        // Leave the surface a line of its own when the dimensions need to wrap.
        const int surfaceWidth = std::max({fm.horizontalAdvance(QObject::tr("Поверхность")) + 16,
                                           fm.horizontalAdvance(QObject::tr("Отверстие 99")) + 4,
                                           fm.horizontalAdvance(QObject::tr("Передний торец")) + 4});
        minimumWidth = bounds.width() - name.width() + surfaceWidth + 3 + toolWidth + rpmWidth + feedWidth;
        if (name.width() < toolWidth + rpmWidth + feedWidth)
            return; // No usable viewport yet.
        feed = name;
        feed.setLeft(name.right() - feedWidth + 1);
        primary = finish = feed;
        primary.setWidth(feedWidth / 2);
        finish.setLeft(primary.right() + 1);
        rpm = name;
        rpm.setRight(feed.left() - 1);
        rpm.setLeft(rpm.right() - rpmWidth + 1);
        tool = name;
        tool.setRight(rpm.left() - 1);
        tool.setLeft(tool.right() - toolWidth + 1);
        name.setRight(tool.left() - 4);
    }
};

class SortButton final : public QAbstractButton
{
  public:
    SortButton(QWidget* parent, RouteList* list, RouteList::Order order, const QString& label, const QString& hint)
        : QAbstractButton(parent), list(list), order(order)
    {
        setText(label);
        setAccessibleName(hint);
        setToolTip(hint);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        connect(this, &QAbstractButton::clicked, list, [list, order] { list->sortRows(order); });
        connect(list, &RouteList::orderChanged, this, [this] { update(); });
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        if (underMouse() || hasFocus())
            p.fillRect(rect(), selection());
        const bool active = order != RouteList::Order::Program && list->order() == order;
        auto title = font();
        title.setBold(true);
        p.setFont(title);
        p.setPen(active || underMouse() || hasFocus() ? ink() : muted());
        const auto label = order == RouteList::Order::Operation &&
                           p.fontMetrics().horizontalAdvance(text()) + 12 > width() ? tr("Поверхность") : text();
        const auto caption = p.fontMetrics().elidedText(label, Qt::ElideRight, width() - (active ? 12 : 0));
        auto area = rect();
        if (order == RouteList::Order::Tool)
            area.setLeft(std::max(0, (width() - p.fontMetrics().horizontalAdvance(caption) - (active ? 10 : 0)) / 2));
        p.drawText(area, Qt::AlignLeft | Qt::AlignVCenter, caption);
        if (active)
        {
            const int x = area.left() + p.fontMetrics().horizontalAdvance(caption) + 7, y = area.center().y();
            const int d = list->descending() ? 2 : -2;
            p.drawPolyline(QPolygon({{x - 3, y - d}, {x, y + d}, {x + 3, y - d}}));
        }
    }

  private:
    RouteList* list;
    RouteList::Order order;
};

class RouteHeader final : public QWidget
{
  public:
    RouteHeader(QWidget* parent, RouteList* list) : QWidget(parent), list(list)
    {
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        setToolTip(tr("Обороты шпинделя по переходам УП. Диапазон показывает наименьшее и наибольшее значения.\n"
                      "Черн. и Чист. — подачи по этапам, мм/об. Одно значение — без отдельного чистового прохода."));
        program = new SortButton(this, list, RouteList::Order::Program, tr("УП"), tr("Вернуть порядок УП"));
        operation = new SortButton(this, list, RouteList::Order::Operation, tr("Поверхность, мм"),
                                   tr("Сортировать по виду обработки"));
        tool = new SortButton(this, list, RouteList::Order::Tool, "T",
                              tr("Сортировать по инструменту. Через дробь указаны черновой и чистовой резцы."));
        program->setObjectName("surfaceProgramOrder");
        operation->setObjectName("surfaceOperationOrder");
        tool->setObjectName("surfaceToolOrder");
        list->viewport()->installEventFilter(this);
    }
    QSize sizeHint() const override { return {0, 2 * fontMetrics().height() + 8}; }
    bool eventFilter(QObject*, QEvent* e) override
    {
        if (e->type() == QEvent::Resize)
            arrange();
        return false;
    }
    void resizeEvent(QResizeEvent*) override { arrange(); }
    void arrange()
    {
        const Columns col(fontMetrics(), QRect(0, 0, list->viewport()->width(), height()));
        program->setGeometry(col.op);
        operation->setGeometry(col.name);
        tool->setGeometry(col.tool);
        tool->setVisible(!col.tool.isEmpty());
        update();
    }
    void paintEvent(QPaintEvent*) override
    {
        const Columns col(fontMetrics(), QRect(0, 0, list->viewport()->width(), height()));
        QPainter p(this);
        p.setPen(muted());
        auto bold = font();
        bold.setBold(true);
        p.setFont(bold);
        if (!col.rpm.isEmpty())
        {
            auto title = col.rpm;
            title.setBottom(col.rpm.center().y());
            p.drawText(title, Qt::AlignCenter, tr("Обороты"));
            auto unit = col.rpm;
            unit.setTop(title.bottom() + 1);
            p.setFont(font());
            p.drawText(unit, Qt::AlignCenter, tr("об/мин"));
            p.setFont(bold);
        }
        if (!col.feed.isEmpty())
        {
            auto title = col.feed;
            title.setBottom(col.feed.center().y());
            p.drawText(title, Qt::AlignCenter, tr("Подача, мм/об"));
            p.setFont(font());
            for (const bool finish : {false, true})
            {
                auto area = finish ? col.finish : col.primary;
                area.setTop(title.bottom() + 1);
                p.drawText(area, Qt::AlignCenter, finish ? tr("Чист.") : tr("Черн."));
            }
        }
    }
  private:
    RouteList* list;
    SortButton *program, *operation, *tool;
};

class RouteDelegate final : public ItemDelegate
{
  public:
    explicit RouteDelegate(RouteList* list) : ItemDelegate(list), list(list) {}
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        auto size = ItemDelegate::sizeHint(option, index);
        const int width = list->viewport()->width();
        size.setWidth(width);
        if (stacked(option.fontMetrics, index, Columns(option.fontMetrics, QRect(0, 0, width, 1))))
            size.rheight() += option.fontMetrics.height() + 2;
        return size;
    }
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        QStyleOptionViewItem item(option);
        initStyleOption(&item, index);
        if (option.state.testFlag(QStyle::State_MouseOver))
            painter->fillRect(option.rect, selection());
        if (option.state.testFlag(QStyle::State_Selected))
        {
            auto stripe = rowIndicatorRect(option.rect);
            const auto joined = [&](int row) { return list->item(row) && list->item(row)->isSelected(); };
            if (joined(index.row() - 1))
                stripe.setTop(option.rect.top());
            if (joined(index.row() + 1))
                stripe.setBottom(option.rect.bottom());
            paintStateStripe(*painter, stripe, Qt::LeftEdge, accentColor());
        }
        const auto& fm = item.fontMetrics;
        const Columns col(fm, option.rect);
        const auto sizes = index.data(SizesRole).toString();
        auto nameArea = col.name, sizesArea = col.name;
        const bool twoLines = stacked(fm, index, col);
        if (twoLines)
        {
            nameArea.setBottom(option.rect.center().y());
            sizesArea.setTop(nameArea.bottom() + 1);
        }
        else if (!sizes.isEmpty())
            nameArea.setRight(sizesArea.right() - fm.horizontalAdvance(sizes) - 8);
        painter->save();
        painter->setClipRect(option.rect, Qt::IntersectClip);
        painter->setFont(item.font);
        painter->setPen(ink());
        painter->drawText(col.op, Qt::AlignCenter, index.data(SetupRole).toString());
        painter->drawText(nameArea, Qt::AlignLeft | Qt::AlignVCenter,
                          fm.elidedText(index.data(NameRole).toString(), Qt::ElideRight, nameArea.width()));
        if (!col.feed.isEmpty())
        {
            painter->drawText(col.tool, Qt::AlignCenter, index.data(ToolRole).toString());
            if (!col.rpm.isEmpty())
                painter->drawText(col.rpm, Qt::AlignCenter, fm.elidedText(index.data(RpmRole).toString(),
                                                                        Qt::ElideMiddle, col.rpm.width()));
            const auto feed = index.data(FeedRole).toString(), finish = index.data(FinishRole).toString();
            if (finish.isEmpty())
                painter->drawText(col.feed, Qt::AlignCenter, feed);
            else
            {
                painter->drawText(col.primary, Qt::AlignCenter, feed);
                painter->drawText(col.finish, Qt::AlignCenter, finish);
            }
        }
        painter->setPen(option.state.testFlag(QStyle::State_Selected) ? ink() : muted());
        painter->drawText(sizesArea, (twoLines ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter,
                          fm.elidedText(sizes, Qt::ElideRight, sizesArea.width()));
        painter->restore();
        paintKeyboardFocus(painter, option, option.rect);
    }

  private:
    RouteList* list;
    static bool stacked(const QFontMetrics& fm, const QModelIndex& index, const Columns& col)
    {
        const auto sizes = index.data(SizesRole).toString();
        const int nameRoom = std::min(fm.horizontalAdvance(index.data(NameRole).toString()),
                                      fm.horizontalAdvance(QObject::tr("Отверстие 99")));
        return index.data(SetupRole).toString().contains('\n') ||
               (!sizes.isEmpty() && col.name.width() < 12 + nameRoom + fm.horizontalAdvance(sizes));
    }
};
} // namespace
RouteList::RouteList(QWidget* parent) : QListWidget(parent)
{
    setItemDelegate(new RouteDelegate(this));
    setMouseTracking(true);
    setDragEnabled(false);
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    // A changed neighbour also changes the length of the row's stripe.
    connect(this, &QListWidget::itemSelectionChanged, viewport(), qOverload<>(&QWidget::update));
    setResizeMode(QListView::Adjust);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
    setAccessibleName(tr("Режимы резания по поверхностям"));
    setAccessibleDescription(tr("Shift — диапазон, Ctrl — отдельные строки. F2 — изменить подачу."));
}
QSize RouteList::minimumSizeHint() const
{
    const Columns columns(fontMetrics(), viewport()->rect());
    const int bar = style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, this);
    return {columns.minimumWidth + bar + 2 * frameWidth(), QListWidget::minimumSizeHint().height()};
}
void RouteList::resizeEvent(QResizeEvent* e)
{
    QListWidget::resizeEvent(e);
    if (e->size().width() != e->oldSize().width())
    {
        // A splitter drag can change the number of text lines without changing any item data.
        scheduleDelayedItemsLayout();
        updateGeometry();
    }
}
int RouteList::fieldAt(QPoint position) const
{
    const auto* row = itemAt(position);
    if (!row)
        return -1;
    const Columns col(fontMetrics(), visualItemRect(row));
    if (col.rpm.contains(position))
        return RpmRole;
    if (!col.feed.contains(position))
        return -1;
    if (row->data(FinishRole).toString().isEmpty() || col.primary.contains(position))
        return FeedRole;
    return col.finish.contains(position) ? FinishRole : -1;
}
void RouteList::mousePressEvent(QMouseEvent* e)
{
    groupCell = -1;
    if (e->button() == Qt::LeftButton && !e->modifiers() && fieldAt(e->pos()) >= 0 &&
        itemAt(e->pos())->isSelected() && selectedItems().size() > 1)
    {
        groupCell = fieldAt(e->pos());
        e->accept();
        return;
    }
    QListWidget::mousePressEvent(e);
}
void RouteList::mouseMoveEvent(QMouseEvent* e)
{
    if (groupCell < 0)
        QListWidget::mouseMoveEvent(e);
    viewport()->setCursor(fieldAt(e->pos()) >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
}
void RouteList::mouseReleaseEvent(QMouseEvent* e)
{
    const auto role = fieldAt(e->pos());
    const bool group = groupCell >= 0;
    const bool edit = e->button() == Qt::LeftButton && !e->modifiers() && role >= 0 &&
                      (group ? groupCell == role && itemAt(e->pos())->isSelected()
                             : itemAt(e->pos()) == currentItem() && state() != DraggingState);
    groupCell = -1;
    if (!group)
        QListWidget::mouseReleaseEvent(e);
    if (edit && role == RpmRole)
        Q_EMIT editRpm();
    else if (edit)
        Q_EMIT editFeed(role == FinishRole);
}
void RouteList::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_F2 && !e->modifiers() && !selectedItems().isEmpty())
        Q_EMIT editFeed(false);
    else
        QListWidget::keyPressEvent(e);
}
QWidget* RouteList::createHeader(QWidget* parent)
{
    return new RouteHeader(parent, this);
}
QSize RouteList::sizeHint() const
{
    auto hint = QListWidget::sizeHint();
    int rowsHeight = 2 * frameWidth();
    for (int i = 0; i < count(); ++i)
        rowsHeight += sizeHintForRow(i);
    if (horizontalScrollBar()->maximum() > horizontalScrollBar()->minimum())
        rowsHeight += horizontalScrollBar()->sizeHint().height();
    hint.setHeight(std::max(minimumHeight(), rowsHeight));
    return hint;
}
QString spindleHint(const TurningProfile& profile, const Transition& step, double limit)
{
    const auto rpm = QObject::tr("%1 об/мин").arg(localized(step.rpm));
    const auto describe = [&](const SurfaceCut& cut)
    {
        if (cut.fixedRpm)
            return QObject::tr("Задано вручную · %1").arg(rpm);
        auto text = QObject::tr("%1 м/мин · расчётный Ø%2 мм → %3")
                        .arg(localized(cut.speed), localized(step.referenceDiameter), rpm);
        if (step.rpm >= limit)
            text += QObject::tr(" (предел)");
        return text;
    };
    if (step.kind == "drill")
        return describe(profile.drilling.asCut());
    for (const auto& cut : profile.cuts)
        if (cut.surface == step.surface)
            return describe(cut);
    return rpm;
}

void RouteList::setProject(const Project* result)
{
    speeds.clear();
    if (result && hasProfile(result->parameters))
    {
        const auto shape = profileOf(result->parameters);
        for (const auto& program : result->programs)
            if (program.verification.ok)
                for (const auto& step : program.transitions)
                {
                    if (step.surface.isEmpty() || step.blocks.isEmpty() || step.rpm <= 0)
                        continue;
                    const auto hint = step.id + "   " + spindleHint(shape, step, result->parameters.n("rpmMax"));
                    for (const auto& id : step.coveredSurfaces())
                    {
                        auto& s = speeds[id];
                        s.low = s.low ? std::min(s.low, int(step.rpm)) : int(step.rpm);
                        s.high = std::max(s.high, int(step.rpm));
                        s.details << hint;
                    }
                }
    }
    updateSpeeds();
}

void RouteList::updateSpeeds()
{
    for (int i = 0; i < count(); ++i)
    {
        auto* row = item(i);
        const auto s = speeds.value(row->data(Qt::UserRole).toString());
        auto value = s.low ? QString::number(s.low) : QStringLiteral("—");
        if (s.high > s.low)
            value += "–" + QString::number(s.high);
        row->setData(RpmRole, value);
        auto details = row->data(DetailsRole).toString();
        if (!s.details.isEmpty())
            details += "\n" + s.details.join('\n');
        row->setData(Qt::AccessibleTextRole, details);
        row->setToolTip(details + tr("\nCtrl — отдельные строки, Shift — диапазон.\nЩёлкните по подаче или оборотам для правки."));
    }
}

QStringList RouteList::selectedSurfaces() const
{
    QStringList ids;
    for (int i = 0; i < count(); ++i)
        if (item(i)->isSelected())
            ids << item(i)->data(Qt::UserRole).toString();
    return ids;
}

void RouteList::sortRows(Order order)
{
    reversed = order != Order::Program && sortBy == order && !reversed;
    sortBy = order;
    Q_EMIT orderChanged();
}

void RouteList::setRoute(const TurningProfile& profile, const QString& selected, const QHash<QString, SplitBore>& split,
                         bool drill, const Parameters& params, const QStringList& group)
{
    const QSignalBlocker guard(this);
    auto route = profile.cuts;
    if (drill && !route.isEmpty())
    {
        const auto firstBore = std::find_if(route.cbegin(), route.cend(), [&](const auto& cut)
        {
            const auto* tool = profile.tool(cut.tool);
            return cut.setup != "010" || (tool && tool->internal);
        });
        route.insert(firstBore, profile.drilling.asCut());
    }
    // Only the presentation is sorted. Surface ids stay attached to the original route.
    if (sortBy != Order::Program)
    {
        const auto key = [&](const SurfaceCut& c) -> std::pair<int, int>
        {
            if (sortBy == Order::Tool)
            {
                const auto* a = profile.tool(c.tool);
                const auto* b = profile.tool(c.toolFor(true));
                return {a ? a->number : 100, b ? b->number : 100};
            }
            const bool face = c.surface == "front" || c.surface == "back";
            return {face ? -1 : int(requiredToolKind(profile, c.surface)), 0};
        };
        std::stable_sort(route.begin(), route.end(), [&](const SurfaceCut& a, const SurfaceCut& b) {
            return reversed ? key(a) > key(b) : key(a) < key(b);
        });
    }
    while (count() > route.size())
        delete takeItem(count() - 1);
    int active = -1;
    bool changed = false;
    for (int i = 0; i < route.size(); ++i)
    {
        if (i == count())
            addItem(QString());
        auto* row = item(i);
        const auto& c = route[i];
        row->setData(Qt::UserRole, c.surface);
        row->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        const auto code = split.contains(c.surface) ? operationNumber(params, "010") + " + " + operationNumber(params, "020")
                                                     : operationNumber(params, c.setup);
        const auto title = code + "   " + profile.label(c.surface);
        const auto* land = profile.land(c.surface);
        QString sizes;
        if (land)
            sizes = QString("Ø%1 × %2").arg(localized(land->diameter.nominal), localized(land->length.nominal));
        else if (c.surface == "drill")
            if (const auto* bit = profile.tool(c.tool); bit && bit->drill)
                sizes = QString("Ø%1").arg(localized(bit->drill->diameter));
        const QString summary = sizes.isEmpty() ? title : title + "   " + sizes + tr(" мм");
        const auto* tool = profile.tool(c.tool);
        const auto number = tool ? QString::number(tool->number) : QStringLiteral("—");
        const auto primary = c.feed > 0 ? localized(c.feed) : QStringLiteral("—");
        const auto finish = c.finishPass ? localized(c.finishFeed) : QString{};
        row->setData(SetupRole, QString(code).replace(" + ", "\n"));
        row->setData(NameRole, profile.label(c.surface));
        const auto* finalTool = profile.tool(c.toolFor(true));
        const bool different = tool != finalTool && finalTool;
        row->setData(ToolRole, different ? number + "/" + QString::number(finalTool->number) : number);
        row->setData(FeedRole, primary);
        row->setData(FinishRole, finish);
        row->setData(SizesRole, sizes);
        row->setText(summary);
        auto details = summary;
        if (tool)
            details += (different ? tr("\nЧерновой T%1 D%2 — %3") : tr("\nT%1 D%2 — %3"))
                           .arg(number).arg(tool->corrector).arg(tool->name);
        if (different)
            details += tr("\nЧистовой T%1 D%2 — %3").arg(finalTool->number).arg(finalTool->corrector).arg(finalTool->name);
        if (c.feed > 0)
            details += finish.isEmpty() ? tr("\nПодача %1 мм/об").arg(primary)
                : tr("\nЧерновая подача %1 мм/об\nЧистовая подача %2 мм/об").arg(primary, finish);
        row->setData(DetailsRole, details);
        if (c.surface == selected)
            active = i;
        const bool pick = group.isEmpty() ? c.surface == selected : group.contains(c.surface);
        if (row->isSelected() != pick)
        {
            row->setSelected(pick);
            changed = true;
        }
    }
    if (currentRow() != active && (group.isEmpty() || changed))
        setCurrentRow(active, QItemSelectionModel::NoUpdate);
    updateSpeeds();
    updateGeometry();
    viewport()->update();
}
} // namespace pf::ui
