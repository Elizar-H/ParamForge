#include "documentation_view.h"
#include "controls.h"
#include "core/turning_profile.h"
#include "theme.h"
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QStyledItemDelegate>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <algorithm>

namespace pf::ui
{
namespace
{
QString caption(const CardRow& row)
{
    return row.label.startsWith(row.operation) ? row.label : row.operation + "  " + row.label;
}

// Each selectable gap is keyed by the preceding row. Only the line moves,
// so both the operation numbers and the mouse targets stay fixed until OK.
class InsertionDelegate final : public QStyledItemDelegate
{
  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    bool helpEvent(QHelpEvent* event, QAbstractItemView* view, const QStyleOptionViewItem& opt,
                   const QModelIndex& index) override
    {
        if (opt.fontMetrics.horizontalAdvance(index.data().toString()) <= opt.rect.width() - 16)
            return false;
        return QStyledItemDelegate::helpEvent(event, view, opt, index);
    }
    void paint(QPainter* painter, const QStyleOptionViewItem& opt, const QModelIndex& index) const override
    {
        painter->save();
        painter->setClipRect(opt.rect);
        const auto text = opt.rect.adjusted(8, 0, -8, -2);
        painter->setPen(ink());
        painter->drawText(text, Qt::AlignVCenter | Qt::AlignLeft,
                          opt.fontMetrics.elidedText(index.data().toString(), Qt::ElideRight, text.width()));
        if (opt.state.testFlag(QStyle::State_Selected))
            painter->fillRect(opt.rect.left() + 4, opt.rect.bottom() - 1, opt.rect.width() - 8, 2, accentColor());
        painter->restore();
    }
};

class InsertionOrder final : public QListWidget
{
  public:
    InsertionOrder(const QVector<std::optional<CardRow>>& choices, int position, bool route, QWidget* parent)
        : QListWidget(parent)
    {
        setObjectName("additionPosition");
        setAccessibleName(route ? tr("Место операции в маршруте") : tr("Место указания в карте"));
        setAccessibleDescription(tr("Выберите место вставки мышью или стрелками вверх и вниз"));
        setItemDelegate(new InsertionDelegate(this));
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setSelectionMode(QAbstractItemView::SingleSelection);
        setEditTriggers(QAbstractItemView::NoEditTriggers);
        viewport()->setCursor(Qt::PointingHandCursor);
        int number = 0;
        for (const auto& row : choices)
        {
            const QString label = !row ? QString() : route ? caption(*row)
                                                            : QString::number(++number) + ".  " + caption(*row);
            auto* slot = new QListWidgetItem(label, this);
            slot->setSizeHint({0, row ? fontMetrics().height() + 14 : 7});
            const auto target = row ? tr("После %1").arg(label) : tr("Перед первой операцией");
            slot->setData(Qt::AccessibleTextRole, target);
            if (row)
                slot->setToolTip(label);
        }
        setCurrentRow(position);
    }

  protected:
    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton)
            moveTo(e->pos());
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (e->buttons().testFlag(Qt::LeftButton))
            moveTo(e->pos());
    }
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton && viewport()->rect().contains(e->pos()))
            moveTo(e->pos());
    }

  private:
    void moveTo(QPoint at)
    {
        if (!count())
            return;
        if (at.y() < 0 || at.y() >= viewport()->height())
        {
            setCurrentRow(std::clamp(currentRow() + (at.y() < 0 ? -1 : 1), 0, count() - 1));
            scrollToItem(currentItem());
        }
        else if (auto* target = itemAt(at))
        {
            // The top edge of the next row belongs to the same gap.
            const auto bounds = visualItemRect(target);
            setCurrentRow(std::max(0, row(target) - int(at.y() < bounds.center().y())));
        }
        else if (at.y() > visualItemRect(item(count() - 1)).bottom())
            setCurrentRow(count() - 1);
    }
};
}

// In an MK the clamping and inspection rows belong to their parent operation.
// In an OK each generated transition can have its own additional instructions.
QVector<const CardRow*> DocumentationView::positions() const
{
    QVector<const CardRow*> result;
    if (card == "МК")
        result.append(nullptr); // Before the first operation.
    for (const auto& row : document.rows)
    {
        if (row.card != card || row.operation.isEmpty() || !row.error.isEmpty())
            continue;
        if (card == "МК" && row.additionId.isEmpty() && row.key.count('/') != 1)
            continue;
        result.append(&row);
    }
    return result;
}

void DocumentationView::updateAdditionControls()
{
    const auto* row = selected();
    const bool manual = current && row && !row->additionId.isEmpty() && row->error.isEmpty();
    insertRow->setText(card == "МК" ? tr("+ Операция") : tr("+ Указание"));
    insertRow->setToolTip(card == "МК" ? tr("Вставить ручную операцию в маршрут (Ins)")
                                      : tr("Добавить указание в карту без изменения УП (Ins)"));
    insertRow->setEnabled(current && row);
    moveEarlier->setVisible(manual);
    moveLater->setVisible(manual);
    if (!manual)
        return;
    const auto entries = positions();
    const auto i = entries.indexOf(row);
    moveEarlier->setEnabled(i >= 2 && (card == "МК" || entries[i - 2]->operation == row->operation));
    moveLater->setEnabled(i >= 0 && i + 1 < entries.size() && (card == "МК" || entries[i + 1]->operation == row->operation));
}

void DocumentationView::publishAdditions(const CardAdditions& items, const QString& select)
{
    const auto serialized = encodeCardAdditions(items);
    const auto error = checkCardAdditions(serialized);
    if (!error.isEmpty())
    {
        QMessageBox::information(this, tr("Проверьте запись"), error);
        return;
    }
    if (serialized != parameters.json().value("cardAdditions").toArray())
        Q_EMIT additionsEdited(serialized);
    for (int i = 0; i < table->rowCount(); ++i)
        if (table->item(i, 0)->data(Qt::UserRole).toString() == select)
        {
            table->setCurrentCell(i, 0);
            table->scrollToItem(table->item(i, 0));
            break;
        }
    table->setFocus();
}

// The stored anchor is always a generated row. Moving or removing one manual
// operation cannot leave the following operation pointing at a deleted id.
void DocumentationView::placeAddition(const CardAddition& value, const CardRow* after)
{
    auto items = cardAdditions(parameters);
    items.removeIf([&](const auto& item) { return item.id == value.id; });
    auto entry = value;
    entry.setup = card == "ОК" ? after->setupKey : QString();
    auto at = items.begin();
    if (after && !after->additionId.isEmpty())
    {
        at = std::find_if(items.begin(), items.end(), [&](const auto& item) { return item.id == after->additionId; });
        if (at == items.end())
            return;
        entry.after = at->after;
        ++at;
    }
    else
    {
        entry.after = after ? after->key : "mk";
        at = std::find_if(items.begin(), items.end(), [&](const auto& item)
        {
            return item.after == entry.after && item.setup == entry.setup;
        });
    }
    items.insert(at, entry);
    publishAdditions(items, entry.key());
}

void DocumentationView::moveAddition(int delta)
{
    if (!current || (delta < 0 ? moveEarlier : moveLater)->isHidden() ||
        !(delta < 0 ? moveEarlier : moveLater)->isEnabled())
        return;
    const auto* row = selected();
    const auto entries = positions();
    const auto index = entries.indexOf(row);
    const auto target = delta < 0 ? index - 2 : index + 1;
    if (index < 0 || target < 0 || target >= entries.size())
        return;
    for (const auto& item : cardAdditions(parameters))
        if (item.id == row->additionId)
        {
            placeAddition(item, entries[target]);
            return;
        }
}

void DocumentationView::removeAddition()
{
    if (!current || !selected() || selected()->additionId.isEmpty())
        return;
    const auto row = *selected();
    const bool route = row.card == "МК";
    QMessageBox confirm(QMessageBox::Question, route ? tr("Удаление операции") : tr("Удаление указания"),
                        route ? tr("Удалить операцию «%1» вместе со всеми переходами?").arg(caption(row))
                              : tr("Удалить указание «%1» из карты?").arg(row.label),
                        QMessageBox::Cancel, this);
    confirm.setTextFormat(Qt::PlainText);
    auto* remove = confirm.addButton(tr("Удалить"), QMessageBox::DestructiveRole);
    confirm.button(QMessageBox::Cancel)->setText(tr("Отмена"));
    confirm.setDefaultButton(QMessageBox::Cancel);
    confirm.exec();
    if (confirm.clickedButton() != remove || !current)
        return;
    auto items = cardAdditions(parameters);
    items.removeIf([&](const auto& item) { return item.id == row.additionId; });
    const auto neighbor = table->currentRow() > 0 ? table->currentRow() - 1 : 1;
    const auto* next = table->item(neighbor, 0);
    publishAdditions(items, next ? next->data(Qt::UserRole).toString() : QString());
}

void DocumentationView::editAddition(bool editing)
{
    commitEdit();
    linkTimer->stop();
    const auto* selectedRow = selected();
    if (!current || !selectedRow || (editing && selectedRow->additionId.isEmpty()))
        return;
    const bool route = card == "МК";
    CardAddition entry;
    if (editing)
    {
        for (const auto& item : cardAdditions(parameters))
            if (item.id == selectedRow->additionId)
                entry = item;
        if (entry.id.isEmpty())
            return;
    }
    else
        entry.id = QUuid::createUuid().toString(QUuid::Id128);

    QDialog dialog(this);
    dialog.setObjectName("cardAdditionDialog");
    dialog.setWindowTitle(route ? (editing ? tr("Изменить операцию") : tr("Новая операция маршрута"))
                                : (editing ? tr("Изменить указание") : tr("Новое указание для карты")));
    auto* root = new QVBoxLayout(&dialog);
    auto* body = new QHBoxLayout;
    root->addLayout(body, 1);
    auto* layout = new QVBoxLayout;
    auto* form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    layout->addLayout(form);

    // Keep copies while the dialog is open. The document may be refreshed by
    // an outstanding calculation from the non-modal dimension window.
    QVector<std::optional<CardRow>> choices;
    int position = -1;
    for (const auto* row : positions())
    {
        if (editing && row == selectedRow)
        {
            position = int(choices.size()) - 1;
            continue;
        }
        if (!editing && (row == selectedRow || (row && route && row->operation == selectedRow->operation)))
            position = int(choices.size());
        choices.append(row ? std::optional(*row) : std::nullopt);
    }
    auto* title = new QLineEdit(entry.title, &dialog);
    title->setObjectName("additionTitle");
    title->setPlaceholderText(route ? tr("Название операции") : tr("Название указания"));
    auto* routePane = new QVBoxLayout;
    routePane->setSpacing(0);
    auto* headline = new QLabel(tr("Место вставки"), &dialog);
    auto* order = new InsertionOrder(choices, position, route, &dialog);
    headline->setBuddy(order);
    headline->setFixedHeight(title->sizeHint().height());
    auto* placement = new QLabel(&dialog);
    placement->setObjectName("additionPlacement");
    placement->setTextFormat(Qt::PlainText);
    placement->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    placement->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    auto* heading = new QHBoxLayout;
    heading->setContentsMargins(0, 0, 5, 0);
    heading->addWidget(headline);
    heading->addWidget(placement, 1);
    routePane->addLayout(heading);
    routePane->addWidget(order, 1);
    const auto showPosition = [&, placement](int at) {
        QString text;
        if (at >= 0 && at < choices.size())
        {
            if (!route)
                text = tr("После строки %1").arg(at + 1);
            else if (!choices[at] && at + 1 < choices.size())
                text = tr("Перед %1").arg(choices[at + 1]->operation);
            else if (choices[at] && at + 1 < choices.size())
                text = tr("Между %1 и %2").arg(choices[at]->operation, choices[at + 1]->operation);
            else if (choices[at])
                text = tr("После %1").arg(choices[at]->operation);
            else
                text = tr("В начало");
        }
        placement->setText(text);
        placement->setAccessibleName(text);
    };
    connect(order, &QListWidget::currentRowChanged, placement, showPosition);
    showPosition(position);
    body->addLayout(routePane, 4);
    body->setSpacing(16);
    body->addLayout(layout, 5);
    if (!route && editing && !selectedRow->error.isEmpty())
    {
        auto* warning = new QLabel(selectedRow->error, &dialog);
        warning->setObjectName("additionPositionError");
        warning->setTextFormat(Qt::PlainText);
        warning->setWordWrap(true);
        form->addRow(warning);
        connect(order, &QListWidget::currentRowChanged, warning, &QWidget::hide);
    }
    form->addRow(tr("Название"), title);
    auto* workplace = new QLineEdit(entry.workplace, &dialog);
    workplace->setObjectName("additionWorkplace");
    workplace->setPlaceholderText(tr("Необязательно"));
    if (route)
        form->addRow(tr("Рабочее место"), workplace);
    else
        workplace->hide();
    auto* steps = new QPlainTextEdit(entry.steps.join('\n'), &dialog);
    steps->setObjectName("additionSteps");
    steps->setTabChangesFocus(true);
    steps->setPlaceholderText(route ? tr("Каждый переход с новой строки") : tr("Текст указания"));
    auto* label = new QLabel(route ? tr("Переходы") : tr("Содержание"), &dialog);
    label->setBuddy(steps);
    layout->addWidget(label);
    layout->addWidget(steps);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("Отмена"));
    auto* ok = buttons->button(QDialogButtonBox::Ok);
    ok->setText(editing ? tr("Сохранить") : tr("Добавить"));
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    const auto index = [order] { return order->currentRow(); };
    const auto validate = [=] {
        ok->setEnabled(index() >= 0 && !title->text().trimmed().isEmpty() &&
                       !steps->toPlainText().trimmed().isEmpty());
    };
    connect(title, &QLineEdit::textChanged, &dialog, validate);
    connect(steps, &QPlainTextEdit::textChanged, &dialog, validate);
    connect(order, &QListWidget::currentRowChanged, &dialog, validate);
    validate();
    root->addWidget(buttons);
    const int unit = fontMetrics().height();
    const auto room = (screen()->availableGeometry().size() - QSize(36, 76))
                          .boundedTo(window()->size().expandedTo(QSize(680, 360)));
    dialog.resize(QSize(52 * unit, 22 * unit).boundedTo(room));
    if (position >= 0)
        QTimer::singleShot(0, order, [order] { order->scrollToItem(order->currentItem()); });
    // A missing transition must stay unassigned until the user picks a gap.
    title->setFocus();
    title->selectAll();
    if (dialog.exec() != QDialog::Accepted || !current || index() < 0)
        return;
    entry.title = title->text().trimmed();
    entry.workplace = workplace->text().trimmed();
    entry.steps.clear();
    for (const auto& line : steps->toPlainText().split('\n'))
        if (!line.trimmed().isEmpty())
            entry.steps.append(line.trimmed().replace('\t', ' '));
    const auto& choice = choices.at(index());
    placeAddition(entry, choice ? &*choice : nullptr);
}
} // namespace pf::ui
