#include "parameter_row.h"
#include "controls.h"
#include "core/tooling.h"
#include "numeric_edit.h"
#include "theme.h"
#include <QAbstractItemView>
#include <QApplication>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <utility>

namespace pf::ui
{
ParameterRow::ParameterRow(const Field& f, bool hasTolerance, QWidget* parent) : QWidget(parent), key(f.key)
{
    setObjectName("row_" + key);
    setSizePolicy(QSizePolicy::Preferred, hasTolerance ? QSizePolicy::Preferred : QSizePolicy::Fixed);
    setFocusPolicy(Qt::StrongFocus);
    setToolTip(f.note);
    auto layout = new QHBoxLayout(this);
    if (hasTolerance)
    {
        layout->setContentsMargins(ContentSideInset, 0, 3, 0);
        layout->setSpacing(3);
    }
    else
    {
        layout->setContentsMargins(6, 4, 6, 4);
        layout->setSpacing(8);
    }
    QHBoxLayout* captionLayout = layout;
    if (hasTolerance)
    {
        caption = new QWidget(this);
        caption->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        caption->setAttribute(Qt::WA_TransparentForMouseEvents);
        captionLayout = new QHBoxLayout(caption);
        captionLayout->setContentsMargins(0, 2, 0, 2);
        captionLayout->setSpacing(layout->spacing());
        layout->addWidget(caption, 1);
    }
    QString name = f.label;
    if (hasTolerance && name.contains(' '))
    {
        const auto split = name.lastIndexOf(' ');
        symbol = new QLabel(name.mid(split + 1), this);
        symbol->setFixedWidth(20);
        symbol->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        symbol->setAttribute(Qt::WA_TransparentForMouseEvents);
        captionLayout->addWidget(symbol);
        name = name.left(split);
    }
    captionText = name;
    label = new QLabel(name + (!hasTolerance && !f.unit.isEmpty() ? ", " + f.unit : QString()), this);
    label->setTextFormat(Qt::PlainText);
    label->setAttribute(Qt::WA_TransparentForMouseEvents);
    label->setWordWrap(true);
    if (hasTolerance)
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    captionLayout->addWidget(label, 1);
    if (hasTolerance)
    {
        dimensionValue = new DimensionButton(this);
        dimensionValue->setObjectName("dimension_" + key);
        dimensionValue->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        dimensionValue->setFocusPolicy(Qt::StrongFocus);
        dimensionValue->setAccessibleName("Размер: " + f.label);
        layout->addWidget(dimensionValue);
        connect(dimensionValue, &QToolButton::clicked, this, [this] { Q_EMIT dimensionRequested(key); });
        dimensionValue->installEventFilter(this);
        setFocusProxy(dimensionValue);
        return;
    }
    input = new NumericEdit(this);
    input->setObjectName("parameter_" + key);
    input->setAccessibleName(f.label);
    input->setFixedSize(88, 30);
    textValue = schema()["defaults"].toObject().value(key).isString();
    if (!textValue)
        sizeNumberInput();
    const bool stacked = textValue && key != "boringTool" && key != "outerTool" && key != "bodyTool" &&
                         key != "customBoringName" && key != "customOuterName" && key != "customBodyName";
    if (stacked)
    {
        layout->setDirection(QBoxLayout::TopToBottom);
        layout->setSpacing(3);
    }
    if (textValue)
    {
        input->setFixedWidth(210);
        input->setAlignment(Qt::AlignLeft);
        if (key == "customBoringName" || key == "customOuterName" || key == "customBodyName")
        {
            input->setMinimumWidth(140);
            input->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        }
    }
    if (key == "boringTool" || key == "outerTool" || key == "bodyTool")
    {
        choices = new ChoiceList(this);
        choices->setObjectName(key == "boringTool" ? "boringTools" : key == "bodyTool" ? "bodyTools" : "outerTools");
        choices->setAccessibleName(f.label);
        if (key == "boringTool")
        {
            for (const auto& tool : boringTools())
                choices->addItem(tool.name, tool.id);
            choices->addItem("Своя оправка", "custom");
        }
        else
        {
            choices->addItem(key == "bodyTool" ? "SCLCL 2525M12" : "SCLCR 2525M12",
                             key == "bodyTool" ? "sclcl" : "sclcr");
            choices->addItem("Свой резец", "custom");
        }
        choices->setFixedSize(210, 30);
        choices->setMinimumWidth(140);
        choices->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        input->hide();
        input->setFocusPolicy(Qt::NoFocus);
        layout->addWidget(choices);
        choices->installEventFilter(this);
        connect(choices, &QComboBox::activated, this,
                [this](int) { Q_EMIT edited(key, choices->currentData().toString()); });
    }
    else if (key == "material")
    {
        choices = new ChoiceList(this);
        choices->setObjectName("materialChoices");
        choices->setAccessibleName("Материал");
        choices->setEditable(true);
        choices->installEventFilter(this);
        choices->setInsertPolicy(QComboBox::NoInsert);
        choices->setLineEdit(input);
        input->setMinimumWidth(0);
        input->setMaximumWidth(QWIDGETSIZE_MAX);
        input->setMinimumHeight(0);
        input->setMaximumHeight(QWIDGETSIZE_MAX);
        input->setStyleSheet("QLineEdit { border: none; padding: 0; background: transparent; }");
        input->revertOnEscape = false;
        choices->addItems({"Сталь 20", "Сталь 45", "Сталь 40Х", "Сталь Ст3сп", "Сталь 09Г2С", "Сталь 12Х18Н10Т"});
        choices->setFixedSize(210, 30);
        layout->addWidget(choices);
        connect(choices, &ChoiceList::textActivated, this, [this](const QString& value) { Q_EMIT edited(key, value); });
    }
    else
        layout->addWidget(input);
    if (stockAutoFlag(key).isEmpty())
        connect(input, &QLineEdit::textEdited, this, [this](const QString& text) { Q_EMIT edited(key, text); });
    else
    {
        input->setProperty("stockField", key);
        connect(input, &QLineEdit::editingFinished, this, [this]
        {
            if (input->isModified())
            {
                input->setModified(false);
                Q_EMIT edited(key, input->text());
            }
        });
    }
    if (stacked)
    {
        (choices ? static_cast<QWidget*>(choices) : input)->setMinimumWidth(0);
        (choices ? static_cast<QWidget*>(choices) : input)->setMaximumWidth(QWIDGETSIZE_MAX);
        (choices ? static_cast<QWidget*>(choices) : input)->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    setFocusProxy(choices && !choices->isEditable() ? static_cast<QWidget*>(choices) : input);
    connect(input, &NumericEdit::leaveEditor, this, [this] { input->prepareReplacement(); });
    input->installEventFilter(this);
}
void ParameterRow::setParameters(const Parameters& p)
{
    if (input && !stockAutoFlag(key).isEmpty())
        input->setCommittedText(localized(p.n(key)));
    if (input && textValue)
    {
        const auto initial = schema()["defaults"].toObject().value(key).toString();
        const bool preset = !initial.isEmpty() && p.s(key) == initial;
        if (input->property("preset").toBool() != preset)
        {
            input->setProperty("preset", preset);
            input->style()->unpolish(input);
            input->style()->polish(input);
            input->update();
        }
    }
    if (choices && !input->hasFocus())
    {
        const QSignalBlocker blocker(choices);
        choices->setCurrentIndex(choices->isEditable() ? choices->findText(p.s(key)) : choices->findData(p.s(key)));
        if (choices->isEditable())
            choices->setEditText(p.s(key));
    }
    else if (input && !input->hasFocus())
        input->setText(textValue ? p.s(key) : localized(p.n(key)));
    if (dimensionValue)
    {
        const auto& d = dimension(key);
        const auto lo = p.n(d.lower), hi = p.n(d.upper);
        dimensionValue->setValue(localized(p.n(key)), lo, hi, p.s(d.designation));
    }
}
void ParameterRow::setError(bool value)
{
    if (erroneous == value)
        return;
    erroneous = value;
    auto editor = choices ? static_cast<QWidget*>(choices) : input ? static_cast<QWidget*>(input) : dimensionValue;
    editor->setProperty("invalidFrame", value);
    editor->update();
    update();
}
int ParameterRow::dimensionHeaderHeight() const
{
    return caption->height();
}

void ParameterRow::setDimensionEditor(QWidget* editor)
{
    auto* line = static_cast<QHBoxLayout*>(layout());
    const auto cell = dimensionValue->sizeHint().boundedTo(dimensionValue->maximumSize());
    editor->setFixedSize(cell);
    dimensionValue->hide();
    line->addWidget(editor);
    editor->show();
    setFocusProxy(editor->focusProxy());
}

void ParameterRow::removeDimensionEditor(QWidget* editor)
{
    auto* line = static_cast<QHBoxLayout*>(layout());
    line->removeWidget(editor);
    dimensionValue->show();
    setFocusProxy(dimensionValue);
}
void ParameterRow::beginRename(const QString& name)
{
    if (nameEdit)
        return;
    nameEdit = new QLineEdit(name, this);
    nameEdit->setObjectName("surfaceNameEdit");
    nameEdit->setAccessibleName("Название участка");
    nameEdit->setToolTip(tr("Введите только название участка. Оно относится ко всем его размерам и переходам. "
                            "Чтобы вернуть исходное название, оставьте поле пустым."));
    nameEdit->setMaxLength(45);
    nameEdit->setGeometry(QRect(label->mapTo(this, QPoint()), label->size()));
    nameEdit->installEventFilter(this);
    nameEdit->show();
    nameEdit->setFocus();
    nameEdit->selectAll();
}
void ParameterRow::finishRename(bool commit, bool restoreFocus)
{
    auto* edit = std::exchange(nameEdit, nullptr);
    const auto name = edit->text().trimmed();
    edit->hide();
    edit->deleteLater();
    if (restoreFocus)
        setFocus();
    if (commit)
        Q_EMIT nameEdited(name);
}
void ParameterRow::setCaption(const QString& text, const QString& notation)
{
    captionText = text;
    if (symbol && !notation.isEmpty())
        symbol->setText(notation);
    updateCaption();
    if (dimensionValue)
        dimensionValue->setAccessibleName(text);
}

void ParameterRow::useAsToolCell()
{
    label->hide();
    layout()->setContentsMargins(0, 0, 0, 0);
    if (!textValue)
        sizeNumberInput();
    else
    {
        auto* editor = choices ? static_cast<QWidget*>(choices) : input;
        editor->setMinimumWidth(0);
        editor->setMaximumWidth(QWIDGETSIZE_MAX);
        editor->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        if (!choices)
            input->setPlaceholderText(tr("Название инструмента"));
    }
}
void ParameterRow::sizeNumberInput()
{
    const auto& limits = field(key);
    const auto fm = input->fontMetrics();
    if (label->isHidden())
    {
        input->setFixedSize(fm.horizontalAdvance(QString::number(limits.maximum)) + 20, std::max(30, input->sizeHint().height()));
        return;
    }
    const int digits = std::max(fm.horizontalAdvance(QString::number(limits.minimum, 'f', 4)),
                                fm.horizontalAdvance(QString::number(limits.maximum, 'f', 4)));
    input->setFixedSize(std::max(88, digits + 18), std::max(30, input->sizeHint().height()));
}
void ParameterRow::updateCaption()
{
    label->setText(captionText);
}
void ParameterRow::paintEvent(QPaintEvent* event)
{
    QWidget::paintEvent(event);
    if (dimensionValue)
    {
        QPainter p(this);
        if (isEnabled() && property("dimensionHover").toBool() && !dimensionValue->isChecked())
            p.fillRect(rect(), selection());
        auto rule = border();
        rule.setAlphaF(.55f);
        const qreal pixel = 1. / devicePixelRatioF();
        p.fillRect(QRectF(0, height() - pixel, width(), pixel), rule);
    }
}
bool ParameterRow::event(QEvent* event)
{
    if (dimensionValue && (event->type() == QEvent::Enter || event->type() == QEvent::Leave))
    {
        dimensionValue->update();
        update();
    }
    return QWidget::event(event);
}
void ParameterRow::keyPressEvent(QKeyEvent* e)
{
    if (dimensionValue && (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter))
    {
        Q_EMIT dimensionRequested(key);
        return;
    }
    if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter)
    {
        if (choices && !choices->isEditable())
        {
            choices->showPopup();
            return;
        }
        input->setFocus();
        return;
    }
    if (!e->text().isEmpty() && (e->modifiers() == Qt::NoModifier || e->modifiers() == Qt::ShiftModifier) &&
        (textValue || e->text()[0].isDigit() || QString("-+.,").contains(e->text()[0])))
    {
        if (dimensionValue)
        {
            Q_EMIT replaceRequested(key, e->text());
            return;
        }
        if (choices && !choices->isEditable())
        {
            choices->showPopup();
            return;
        }
        input->setFocus();
        input->prepareReplacement();
        QApplication::sendEvent(input, e);
        return;
    }
    QWidget::keyPressEvent(e);
}
void ParameterRow::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton && choices && !choices->isEditable())
    {
        choices->showPopup();
        return;
    }
    if (e->button() == Qt::LeftButton && dimensionValue)
    {
        dimensionPressed = true;
        dimensionDown = e->position();
        setFocus(Qt::MouseFocusReason);
        e->accept();
        return;
    }
    if (e->button() == Qt::LeftButton && input && input->isEnabled())
    {
        input->setFocus(Qt::MouseFocusReason);
        input->prepareReplacement();
    }
    QWidget::mousePressEvent(e);
}
void ParameterRow::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton && dimensionPressed)
    {
        dimensionPressed = false;
        if (rect().contains(e->position().toPoint()) &&
            (e->position() - dimensionDown).manhattanLength() < QApplication::startDragDistance())
            Q_EMIT dimensionRequested(key);
        e->accept();
        return;
    }
    QWidget::mouseReleaseEvent(e);
}
void ParameterRow::focusInEvent(QFocusEvent* e)
{
    QWidget::focusInEvent(e);
    Q_EMIT activated(key);
    update();
}
bool ParameterRow::eventFilter(QObject* object, QEvent* e)
{
    if (object == input && !textValue && e->type() == QEvent::FontChange)
        sizeNumberInput();
    if (object == nameEdit)
    {
        if (e->type() == QEvent::KeyPress)
        {
            const auto pressedKey = static_cast<QKeyEvent*>(e)->key();
            if (pressedKey == Qt::Key_Escape || pressedKey == Qt::Key_Return || pressedKey == Qt::Key_Enter)
            {
                finishRename(pressedKey != Qt::Key_Escape, true);
                return true;
            }
        }
        if (e->type() == QEvent::FocusOut && static_cast<QFocusEvent*>(e)->reason() != Qt::PopupFocusReason)
            finishRename(true, false);
        return QWidget::eventFilter(object, e);
    }
    if (choices && object == choices && !choices->isEditable() && e->type() == QEvent::KeyPress)
    {
        const auto pressedKey = static_cast<QKeyEvent*>(e)->key();
        if (pressedKey == Qt::Key_Return || pressedKey == Qt::Key_Enter)
        {
            choices->showPopup();
            return true;
        }
    }
    if (e->type() == QEvent::FocusIn)
    {
        Q_EMIT activated(key);
        update();
    }
    if (object == dimensionValue && e->type() == QEvent::KeyPress)
    {
        keyPressEvent(static_cast<QKeyEvent*>(e));
        return e->isAccepted();
    }
    return QWidget::eventFilter(object, e);
}
} // namespace pf::ui
