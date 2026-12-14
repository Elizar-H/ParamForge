#include "dimension_flyout.h"
#include <QApplication>
#include <QLayout>
#include <QHideEvent>
#include <algorithm>

namespace pf::ui
{
DimensionFlyout::DimensionFlyout(QWidget* owner) : QFrame(owner)
{
    setAutoFillBackground(true);
    hide();
    connect(owner, &QObject::destroyed, this, [this] { delete this; });
}

void DimensionFlyout::openAt(QWidget* button, int width, bool dismissOutside)
{
    anchor = button;
    preferredWidth = width;
    closeOutside = dismissOutside;
    if (parentWidget() != button->window())
        setParent(button->window());
    ensurePolished();
    reposition();
    show();
    raise();
    qApp->installEventFilter(this);
}

void DimensionFlyout::reposition()
{
    if (!anchor || !parentWidget())
        return;
    const auto host = parentWidget()->rect().adjusted(4, 4, -4, -4);
    if (host.isEmpty())
        return;
    layout()->activate();
    const auto target = QRect(anchor->mapTo(parentWidget(), QPoint()), anchor->size());
    const int w = std::min(host.width(), std::max(preferredWidth, minimumSizeHint().width()));
    const int h = std::min(host.height(), sizeHint().height());
    const int right = target.right() + 6;
    const int left = target.left() - w - 6;
    const int x = right + w > host.right() + 1 && left >= host.left() ? left : right;
    setGeometry(std::clamp(x, host.left(), host.right() - w + 1),
                std::clamp(target.top(), host.top(), host.bottom() - h + 1), w, h);
}

bool DimensionFlyout::eventFilter(QObject* obj, QEvent* e)
{
    auto* widget = qobject_cast<QWidget*>(obj);
    if (!widget || !anchor || !isVisible())
        return false;
    if (e->type() == QEvent::Hide && (widget == anchor || widget->isAncestorOf(anchor)))
        hide();
    else if ((e->type() == QEvent::Move || e->type() == QEvent::Resize) &&
             (widget == anchor || widget->isAncestorOf(anchor)))
    {
        // Walk the clipping chain through the scrolling viewport to its window.
        const auto center = anchor->rect().center();
        for (auto* p = anchor->parentWidget(); p && p != parentWidget(); p = p->parentWidget())
            if (!p->rect().contains(anchor->mapTo(p, center)))
            {
                hide();
                return false;
            }
        reposition();
    }
    else if (closeOutside && e->type() == QEvent::MouseButtonPress &&
             widget != anchor && !anchor->isAncestorOf(widget) && widget != this && !isAncestorOf(widget))
    {
        hide();
    }
    return false;
}

void DimensionFlyout::hideEvent(QHideEvent* e)
{
    qApp->removeEventFilter(this);
    QFrame::hideEvent(e);
    Q_EMIT dismissed();
}
}
