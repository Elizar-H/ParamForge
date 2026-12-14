#include "control_frame.h"
#include "theme.h"
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QEvent>
#include <QFrame>
#include <QHoverEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QStyle>
#include <QStyleOptionSpinBox>
#include <QToolButton>

namespace pf::ui
{
namespace
{
class ControlFrame final : public QWidget
{
  public:
    explicit ControlFrame(QWidget* control) : QWidget(control)
    {
        setObjectName("controlFrame");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
        if (qobject_cast<QAbstractSpinBox*>(control))
            control->setAttribute(Qt::WA_Hover);
        control->installEventFilter(this);
        setGeometry(control->rect());
        show();
    }

  protected:
    bool eventFilter(QObject* object, QEvent* event) override
    {
        if (object != parentWidget())
            return false;
        if (event->type() == QEvent::Resize)
            setGeometry(parentWidget()->rect());
        else if (qobject_cast<QAbstractSpinBox*>(object))
        {
            if (event->type() == QEvent::HoverEnter || event->type() == QEvent::HoverMove)
                pointer = static_cast<QHoverEvent*>(event)->position().toPoint();
            else if (event->type() == QEvent::HoverLeave || event->type() == QEvent::Hide)
                pointer = {-1, -1};
            else
                return false;
            update();
        }
        return false;
    }

    void paintEvent(QPaintEvent*) override
    {
        const auto* control = parentWidget();
        if (qobject_cast<const QLineEdit*>(control) &&
            (qobject_cast<QComboBox*>(control->parentWidget()) || qobject_cast<QAbstractSpinBox*>(control->parentWidget())))
            return;
        const auto name = control->objectName();
        const bool composite = qobject_cast<const QComboBox*>(control) || qobject_cast<const QAbstractSpinBox*>(control);
        const bool focused = control->window()->testAttribute(Qt::WA_KeyboardFocusChange) &&
                             (control->hasFocus() || (composite && control->isAncestorOf(QApplication::focusWidget())));
        auto color = border();
        const auto focusColor = dark() ? QColor("#eeeeee") : QColor("#272727");
        QRectF box(rect());
        if (name == "closeDimensionList" || name == "closeChamferList" || name == "kitLocation" ||
            name == "fitTrajectory" || control->property("toolbarAction").toBool())
        {
            if (!focused)
                return;
            color = muted();
        }
        else if (const auto* button = qobject_cast<const QToolButton*>(control); button && name == "statusDetailsToggle")
        {
            if (!focused && !control->underMouse() && !button->isChecked())
                return;
        }
        else if (name == "stepDropArea")
        {
            box.adjust(8, 8, -8, -8);
            color = dark() ? QColor("#858585") : QColor("#929292");
        }
        else
        {
            if (control->property("invalidFrame").toBool())
                color = QColor("#bd6161");
            else if (focused && !qobject_cast<const QPushButton*>(control))
                color = focusColor;
        }
        QPainter painter(this);
        const auto transform = painter.deviceTransform();
        const auto pixels = transform.mapRect(box);
        // Snap the two boundaries independently, then use the same integer thickness on all four sides.
        const QRectF outer(QPointF(qRound(pixels.left()), qRound(pixels.top())),
                           QPointF(qRound(pixels.right()), qRound(pixels.bottom())));
        const int stroke = qMax(1, qRound(transform.m11()));
        if (composite || qobject_cast<const QLineEdit*>(control))
        {
            if (const auto* spin = qobject_cast<const QAbstractSpinBox*>(control);
                spin && spin->buttonSymbols() == QAbstractSpinBox::UpDownArrows)
            {
                QStyleOptionSpinBox option;
                option.initFrom(spin);
                option.buttonSymbols = spin->buttonSymbols();
                option.frame = spin->hasFrame();
                for (const auto part : {QStyle::SC_SpinBoxUp, QStyle::SC_SpinBoxDown})
                {
                    const auto area = spin->style()->subControlRect(QStyle::CC_SpinBox, &option, part, spin);
                    if (area.isEmpty())
                        continue;
                    const bool hot = spin->isEnabled() && !spin->isReadOnly() && area.contains(pointer);
                    paintDisclosureArrow(painter, QRectF(area).center(), part == QStyle::SC_SpinBoxUp ? 180 : 0,
                                         spin->palette().color(QPalette::ButtonText), hot);
                }
            }
            if (focused || control->property("invalidFrame").toBool())
            {
                if (control->property("dimensionInput").toBool() && !control->property("invalidFrame").toBool())
                {
                    painter.fillRect(transform.inverted().mapRect(
                        QRectF(outer.left(), outer.bottom() - 1, outer.width(), 1)), muted());
                    return;
                }
                QPainterPath frame;
                frame.addRect(outer);
                frame.addRect(outer.adjusted(stroke, stroke, -stroke, -stroke));
                painter.fillPath(transform.inverted().map(frame), color);
            }
            return;
        }
        const auto corner = ControlCornerRadius * transform.m11();
        QPainterPath ring;
        ring.addRoundedRect(outer, corner, corner);
        const auto inner = outer.adjusted(stroke, stroke, -stroke, -stroke);
        if (!inner.isEmpty())
            ring.addRoundedRect(inner, qMax(0., corner - stroke), qMax(0., corner - stroke));
        painter.setRenderHint(QPainter::Antialiasing);
        painter.fillPath(transform.inverted().map(ring), color);
    }

  private:
    QPoint pointer{-1, -1};
};

class ControlFrameInstaller final : public QObject
{
  public:
    using QObject::QObject;

    void attach(QWidget* widget)
    {
        const auto name = widget->objectName();
        if (name == "export" || name == "validationStatus" || name == "statusDetailsToggle" ||
            name == "sidebarToggle" || name == "fileMenuButton" ||
            widget->property("navigationItem").toBool() || widget->property("flatSelection").toBool())
            return;
        if (!qobject_cast<QLineEdit*>(widget) && !qobject_cast<QComboBox*>(widget) &&
            !qobject_cast<QAbstractSpinBox*>(widget) && !qobject_cast<QPushButton*>(widget) &&
            !qobject_cast<QToolButton*>(widget) &&
            !(qobject_cast<QFrame*>(widget) && name == "stepDropArea"))
            return;
        if (!widget->findChild<QWidget*>("controlFrame", Qt::FindDirectChildrenOnly))
            new ControlFrame(widget);
    }

    bool eventFilter(QObject* object, QEvent* event) override
    {
        if (event->type() == QEvent::Polish)
            if (auto* widget = qobject_cast<QWidget*>(object))
                attach(widget);
        if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::KeyPress)
        {
            const bool keyboard = event->type() == QEvent::KeyPress;
            if (keyboard)
            {
                const int key = static_cast<QKeyEvent*>(event)->key();
                if (key != Qt::Key_Tab && key != Qt::Key_Backtab)
                    return false;
            }
            auto* widget = qobject_cast<QWidget*>(object);
            if (widget && widget->window()->testAttribute(Qt::WA_KeyboardFocusChange) != keyboard)
            {
                auto* window = widget->window();
                window->setAttribute(Qt::WA_KeyboardFocusChange, keyboard);
                if (auto* focused = window->focusWidget())
                    focused->update();
            }
        }
        return false;
    }
};
}

void installControlFrames()
{
    static QPointer<ControlFrameInstaller> installer;
    if (installer)
        return;
    installer = new ControlFrameInstaller(qApp);
    qApp->installEventFilter(installer);
    for (auto* widget : QApplication::allWidgets())
        if (widget->testAttribute(Qt::WA_WState_Polished))
            installer->attach(widget);
}
}
