#include "dimension_panel.h"
#include "controls.h"
#include "numeric_edit.h"
#include "theme.h"
#include <QApplication>
#include <QFrame>
#include <QHideEvent>
#include <QHoverEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QScrollArea>
#include <QScrollBar>
#include <QStylePainter>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <utility>

namespace pf::ui
{
namespace
{
// Reserve the same space for a standard bore caption and two deviations on every part.
constexpr int ListWidth = 288;
constexpr int CloseSize = 24;
class DimensionMarker final : public QWidget
{
  public:
    explicit DimensionMarker(QWidget* owner) : QWidget(owner)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        hide();
    }
  protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        paintStateStripe(painter, rect(), Qt::LeftEdge, accentColor());
    }
};

class CollapseButton final : public QToolButton
{
  public:
    using QToolButton::QToolButton;

  protected:
    void paintEvent(QPaintEvent*) override
    {
        QStyleOptionToolButton option;
        initStyleOption(&option);
        option.text.clear();
        if (!option.state.testFlag(QStyle::State_KeyboardFocusChange))
            option.state &= ~QStyle::State_HasFocus;
        QStylePainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.drawComplexControl(QStyle::CC_ToolButton, option);
        painter.translate(QRectF(rect()).center());
        painter.setPen(QPen(palette().color(QPalette::ButtonText), 1.5, Qt::SolidLine, Qt::RoundCap));
        painter.drawPolyline(QPolygonF{QPointF(2.5, -4.5), QPointF(-2, 0), QPointF(2.5, 4.5)});
    }
};
}
QToolButton* makePanelCollapseButton(QWidget* parent, const QString& name, const QString& hint)
{
    auto* button = new CollapseButton(parent);
    button->setObjectName(name);
    button->setAccessibleName(hint);
    button->setToolTip(hint);
    button->setFixedSize(CloseSize, CloseSize);
    return button;
}

DimensionPanel::DimensionPanel(QWidget* page) : QWidget(page)
{
    setObjectName("dimensionList");
    setAttribute(Qt::WA_StyledBackground);
    setFixedWidth(ListWidth);
    auto* columns = new QHBoxLayout(this);
    columns->setContentsMargins(0, 0, 0, 0);
    columns->setSpacing(0);
    auto* panel = new QWidget(this);
    panel->setObjectName("partParameters");
    auto* content = new QVBoxLayout(panel);
    content->setContentsMargins(0, PanelInset, 0, PanelInset);
    content->setSpacing(2);
    title = new QWidget(panel);
    title->setFixedHeight(CloseSize);
    auto* heading = new QHBoxLayout(title);
    heading->setContentsMargins(14, 0, PanelInset, 0);
    auto* caption = new QLabel(tr("Размеры, мм"), title);
    caption->setObjectName("dimensionListTitle");
    heading->addWidget(caption, 1);
    auto* collapse = makePanelCollapseButton(title, "hideDimensions", tr("Скрыть размеры"));
    collapse->setCursor(Qt::PointingHandCursor);
    heading->addWidget(collapse);
    connect(collapse, &QToolButton::clicked, this, [this] { Q_EMIT visibilityRequested(false); });
    content->addWidget(title);
    scroll = new QScrollArea(panel);
    scroll->viewport()->setAttribute(Qt::WA_Hover);
    scroll->viewport()->installEventFilter(this);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->verticalScrollBar()->setObjectName("dimensionRowsScrollBar");
    auto* host = new QWidget(scroll);
    form = new QVBoxLayout(host);
    form->setSizeConstraint(QLayout::SetMinAndMaxSize);
    form->setContentsMargins(0, 0, 0, 0);
    form->setSpacing(0);
    form->addStretch();
    scroll->setWidget(host);
    content->addWidget(scroll, 1);
    columns->addWidget(panel);
    editorCard = new QFrame(host);
    editorCard->setObjectName("dimensionEditorCard");
    editorLayout = new QVBoxLayout(editorCard);
    editorLayout->setContentsMargins(0, 0, 0, 0);
    editorLayout->setSpacing(0);
    editorCard->hide();
    addPanelDivider(panel, Qt::RightEdge);
    selectionMarker = new DimensionMarker(panel);
    selectionMarker->setObjectName("dimensionSelectionMarker");
    host->installEventFilter(this);
}

void DimensionPanel::useCardLayout(bool stacked, int tabHeight)
{
    // The card owns one persistent toggle at the origin of its drawing pane.
    title->hide();
    title->parentWidget()->layout()->setContentsMargins(0, stacked ? PanelInset : tabHeight + 2 * PanelInset, 0,
                                                        PanelInset);
    setMaximumWidth(stacked ? QWIDGETSIZE_MAX : ListWidth);
}

void DimensionPanel::updateSelectionMarker()
{
    if (!selectionMarker)
        return;
    auto* list = selectionMarker->parentWidget();
    const auto* viewport = scroll->viewport();
    QWidget* child = viewport->childAt(hoverPosition);
    while (child && child != viewport && !qobject_cast<ParameterRow*>(child))
        child = child->parentWidget();
    auto* hovered = qobject_cast<ParameterRow*>(child);
    if (hoveredRow != hovered)
    {
        if (hoveredRow)
        {
            hoveredRow->setProperty("dimensionHover", false);
            hoveredRow->update();
        }
        hoveredRow = hovered;
        if (hovered)
        {
            hovered->setProperty("dimensionHover", true);
            hovered->update();
        }
    }
    const QRect visible(0, viewport->mapTo(list, QPoint()).y(), list->width(), viewport->height());
    QRect clipped;
    if (activeRow)
        clipped = rowIndicatorRect(QRect(0, activeRow->mapTo(list, QPoint()).y(), list->width(),
                                         activeRow->dimensionHeaderHeight())).intersected(visible);
    selectionMarker->setGeometry(clipped);
    selectionMarker->setVisible(!clipped.isEmpty());
    selectionMarker->raise();
}

ParameterRow* DimensionPanel::row(const QString& key) const
{
    for (auto* item : fields)
        if (item->key == key)
            return item;
    return nullptr;
}

ParameterRow* DimensionPanel::addRow(const Field& field)
{
    auto* item = new ParameterRow(field, true, scroll->widget());
    item->installEventFilter(this);
    item->dimensionValue->installEventFilter(this);
    form->insertWidget(form->count() - 1, item);
    fields.append(item);
    connect(item, &ParameterRow::dimensionRequested, this,
            [this, item](const QString& key)
            {
                if (activeRow != item)
                    Q_EMIT editRequested(key);
                else if (expanded && expanded->focusProxy())
                    expanded->focusProxy()->setFocus();
            });
    connect(item, &ParameterRow::replaceRequested, this,
            [this](const QString& key, const QString& text)
            {
                Q_EMIT editRequested(key);
                if (expanded && activeRow->key == key && expanded->focusProxy())
                {
                    auto* input = expanded->focusProxy();
                    input->setFocus();
                    QKeyEvent event(QEvent::KeyPress, 0, Qt::NoModifier, text);
                    QApplication::sendEvent(input, &event);
                }
            });
    return item;
}

void DimensionPanel::clearRows()
{
    hoveredRow = nullptr;
    closeEditor(false);
    updateSelectionMarker();
    const auto old = std::exchange(fields, {});
    for (auto* item : old)
        delete item;
}

void DimensionPanel::focusRow(ParameterRow* item, Qt::FocusReason reason)
{
    if (item && item->isEnabled() && scroll->isVisible())
    {
        revealHeader(item);
        item->setFocus(reason);
    }
}

void DimensionPanel::showEditor(ParameterRow* item, const Dimension& d, const Parameters& values)
{
    if (!item || !item->isEnabled() || (editor() && activeRow == item))
        return;
    auto* pane = new DimensionPane(d, values, editorLayout->parentWidget());
    for (QWidget* field : QList<QWidget*>{pane->nominal, pane->toleranceToggle, pane->upper, pane->standards})
        field->installEventFilter(this);
    connect(pane, &DimensionPane::numberEdited, this, &DimensionPanel::numberEdited);
    connect(pane, &DimensionPane::designationEdited, this, &DimensionPanel::designationEdited);
    connect(pane, &DimensionPane::closeRequested, this, [this] { closeEditor(); });
    expandRow(item, pane);
    Q_EMIT editorOpened();
    pane->nominal->setFocus();
}

void DimensionPanel::expandRow(ParameterRow* item, QWidget* pane)
{
    if (expanded == pane && activeRow == item)
        return;
    const int top = item->mapTo(scroll->viewport(), QPoint()).y();
    const bool visible = top >= 0 && top + item->height() <= scroll->viewport()->height();
    if (expanded)
        removeEditor();
    activeRow = item;
    expanded = pane;
    item->dimensionValue->setChecked(true);
    item->update();
    editorLayout->addWidget(pane);
    editorCard->setFocusProxy(pane->focusProxy());
    item->setDimensionEditor(editorCard);
    pane->show();
    Q_EMIT activeDimensionChanged(item->key);
    Q_EMIT visibilityRequested(true);
    form->activate();
    if (visible)
    {
        auto* bar = scroll->verticalScrollBar();
        bar->setValue(bar->value() + item->mapTo(scroll->viewport(), QPoint()).y() - top);
    }
    revealHeader(item);
    updateSelectionMarker();
}

void DimensionPanel::revealHeader(ParameterRow* item)
{
    const int y = item->mapTo(scroll->viewport(), QPoint()).y();
    const int headerHeight = std::min(item->height(), item->dimensionHeaderHeight());
    auto* bar = scroll->verticalScrollBar();
    if (y < 0)
        bar->setValue(bar->value() + y);
    else if (y + headerHeight > scroll->viewport()->height())
        bar->setValue(bar->value() + y + headerHeight - scroll->viewport()->height());
}

void DimensionPanel::closeEditor(bool restoreFocus)
{
    if (!expanded)
        return;
    auto* item = activeRow;
    removeEditor();
    updateSelectionMarker();
    Q_EMIT activeDimensionChanged({});
    if (restoreFocus)
        focusRow(item);
}

void DimensionPanel::removeEditor()
{
    auto* item = activeRow;
    auto* old = expanded.data();
    expanded = nullptr;
    activeRow = nullptr;
    item->dimensionValue->setChecked(false);
    item->update();
    editorCard->hide();
    item->removeDimensionEditor(editorCard);
    editorCard->setParent(scroll->widget());
    editorCard->setFocusProxy(nullptr);
    old->hide();
    editorLayout->removeWidget(old);
    if (qobject_cast<DimensionPane*>(old))
        old->deleteLater();
}

bool DimensionPanel::moveToNeighbour(bool forward)
{
    const int step = forward ? 1 : -1;
    for (auto i = fields.indexOf(activeRow) + step; i >= 0 && i < fields.size(); i += step)
    {
        auto* next = fields[i];
        if (!next->isEnabled() || next->isHidden())
            continue;
        focusRow(next, forward ? Qt::TabFocusReason : Qt::BacktabFocusReason);
        Q_EMIT editRequested(next->key);
        return true;
    }
    return false;
}

void DimensionPanel::hideEvent(QHideEvent* event)
{
    if (!event->spontaneous())
        closeEditor(false);
    QWidget::hideEvent(event);
}

bool DimensionPanel::eventFilter(QObject* object, QEvent* event)
{
    if (event->type() == QEvent::KeyPress && editor())
    {
        const auto* key = static_cast<QKeyEvent*>(event);
        const bool backwards = key->key() == Qt::Key_Backtab ||
                               (key->key() == Qt::Key_Tab && key->modifiers() == Qt::ShiftModifier);
        const bool forwards = key->key() == Qt::Key_Tab && key->modifiers() == Qt::NoModifier;
        const auto* pane = editor();
        if (backwards && object == pane->nominal)
            return moveToNeighbour(false);
        if (forwards && (object == pane->standards || (object == pane->toleranceToggle && !pane->upper->isVisible())))
            return moveToNeighbour(true);
    }
    if (object == scroll->viewport() &&
        (event->type() == QEvent::HoverEnter || event->type() == QEvent::HoverMove ||
         event->type() == QEvent::HoverLeave || event->type() == QEvent::Hide))
    {
        hoverPosition = event->type() == QEvent::HoverEnter || event->type() == QEvent::HoverMove ?
            static_cast<QHoverEvent*>(event)->position().toPoint() : QPoint(-1, -1);
        updateSelectionMarker();
    }
    if (event->type() == QEvent::MouseButtonRelease &&
        (qobject_cast<ParameterRow*>(object) || dynamic_cast<DimensionButton*>(object)))
    {
        hoverPosition = scroll->viewport()->mapFromGlobal(static_cast<QMouseEvent*>(event)->globalPosition().toPoint());
        updateSelectionMarker();
    }
    if ((event->type() == QEvent::Move || event->type() == QEvent::Resize) &&
        (object == activeRow || object == hoveredRow || object == scroll->widget() || object == scroll->viewport()))
        updateSelectionMarker();
    if (object == scroll->viewport() && event->type() == QEvent::Resize && activeRow)
        QTimer::singleShot(0, this, [this]
        {
            if (activeRow)
                revealHeader(activeRow);
        });
    return QWidget::eventFilter(object, event);
}
} // namespace pf::ui
