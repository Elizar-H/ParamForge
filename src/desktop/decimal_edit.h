#pragma once
#include <QApplication>
#include <QDoubleSpinBox>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPointer>
#include <QStyle>
#include <QStyleOptionSpinBox>
#include <QWheelEvent>
#include <optional>

namespace pf::ui
{
class DecimalEdit final : public QDoubleSpinBox
{
  public:
    explicit DecimalEdit(QWidget* parent) : QDoubleSpinBox(parent)
    {
        setFocusPolicy(Qt::StrongFocus);
        setDecimals(3);
        setRange(.001, 10000);
        setKeyboardTracking(false);
        setGroupSeparatorShown(false);
        lineEdit()->installEventFilter(this);
    }

    QPointer<QWidget> returnOnEscape;

    QSize minimumSizeHint() const override
    {
        auto hint = QDoubleSpinBox::minimumSizeHint();
        QStyleOptionSpinBox option;
        initStyleOption(&option);
        option.rect.setSize({240, hint.height()});
        const auto editRect = style()->subControlRect(QStyle::CC_SpinBox, &option, QStyle::SC_SpinBoxEditField, this);
        const auto fm = lineEdit()->fontMetrics();
        const int chars = std::max(fm.horizontalAdvance(locale().toString(minimum(), 'f', decimals())),
                                   fm.horizontalAdvance(locale().toString(maximum(), 'f', decimals())));
        hint.setWidth(std::max(hint.width(), option.rect.width() - editRect.width() + chars + 6));
        return hint;
    }

  protected:
    void focusInEvent(QFocusEvent* event) override
    {
        QDoubleSpinBox::focusInEvent(event);
        firstClick = event->reason() == Qt::MouseFocusReason;
        press.reset();
    }
    bool eventFilter(QObject* object, QEvent* event) override
    {
        if (object == lineEdit())
        {
            if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick)
            {
                const auto* mouse = static_cast<QMouseEvent*>(event);
                const bool selectValue = firstClick && mouse->button() == Qt::LeftButton &&
                                         mouse->modifiers() == Qt::NoModifier;
                firstClick = false;
                if (selectValue)
                {
                    press = mouse->position().toPoint();
                    anchor = lineEdit()->cursorPositionAt(*press);
                    dragging = false;
                    selectAll();
                    return true;
                }
            }
            else if (press && event->type() == QEvent::MouseMove)
            {
                const auto point = static_cast<QMouseEvent*>(event)->position().toPoint();
                dragging |= (point - *press).manhattanLength() >= QApplication::startDragDistance();
                if (dragging)
                    lineEdit()->setSelection(anchor, lineEdit()->cursorPositionAt(point) - anchor);
                return true;
            }
            else if (press && event->type() == QEvent::MouseButtonRelease)
            {
                press.reset();
                return true;
            }
        }
        return QDoubleSpinBox::eventFilter(object, event);
    }
    bool event(QEvent* e) override
    {
        const auto handled = QDoubleSpinBox::event(e);
        // Qt recalculates the buttonless edit rectangle when the table moves between forms, too.
        if ((e->type() == QEvent::Resize || e->type() == QEvent::Show || e->type() == QEvent::StyleChange ||
             e->type() == QEvent::FontChange) && buttonSymbols() == NoButtons)
            lineEdit()->setGeometry(rect().adjusted(6, 0, -1, 0));
        return handled;
    }
    void keyPressEvent(QKeyEvent* event) override
    {
        firstClick = false;
        if (event->key() == Qt::Key_Escape && (returnOnEscape || lineEdit()->isModified() || property("stockField").isValid()))
        {
            lineEdit()->setText(value() == minimum() && !specialValueText().isEmpty()
                                    ? specialValueText() : prefix() + textFromValue(value()) + suffix());
            selectAll();
            if (returnOnEscape)
                returnOnEscape->setFocus(Qt::OtherFocusReason);
            event->accept();
            return;
        }
        QDoubleSpinBox::keyPressEvent(event);
    }
    void wheelEvent(QWheelEvent* event) override
    {
        // Scrolling the form must not change a machining parameter or disable automatic stock sizing.
        event->ignore();
    }
    QString textFromValue(double value) const override
    {
        if (value == 0 && !lineEdit()->placeholderText().isEmpty())
            return {};
        auto text = locale().toString(value, 'f', decimals());
        if (text.contains(locale().decimalPoint()))
        {
            while (text.endsWith('0'))
                text.chop(1);
            if (text.endsWith(locale().decimalPoint()))
                text.chop(1);
        }
        return text;
    }
    QValidator::State validate(QString& text, int& pos) const override
    {
        text.replace('.', locale().decimalPoint());
        text.replace(',', locale().decimalPoint());
        return QDoubleSpinBox::validate(text, pos);
    }

  private:
    bool firstClick = false, dragging = false;
    int anchor = 0;
    std::optional<QPoint> press;
};
} // namespace pf::ui
