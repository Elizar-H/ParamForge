#include "controls.h"
#include "core/card_additions.h"
#include "part_3d.h"
#include "theme.h"
#include <QAbstractItemView>
#include <QActionGroup>
#include <QApplication>
#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QScreen>
#include <QSettings>
#include <QStackedWidget>
#include <QStylePainter>
#include <QToolTip>
#include <QWheelEvent>
#include <QVariantAnimation>
#include <QMenu>
#include <QScrollBar>
#include <algorithm>
#include <utility>

namespace pf::ui
{
SetupSelector::SetupSelector(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->setSizeConstraint(QLayout::SetNoConstraint);
    auto* group = new QButtonGroup(this);
    for (int i = 0; i < 2; ++i)
    {
        auto* button = buttons[i] = new SelectionButton(this);
        button->setObjectName(i ? "preview020" : "preview010");
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setText(i ? "020" : "010");
        button->setToolTip(i ? tr("Второй установ после переворота") : tr("Первый установ"));
        button->setAccessibleName(i ? "Показать второй установ" : "Показать первый установ");
        group->addButton(button, i);
        layout->addWidget(button, 1);
    }
    buttons[0]->setChecked(true);
    connect(group, &QButtonGroup::idToggled, this, [this](int index, bool on)
    {
        if (on) Q_EMIT currentIndexChanged(index);
    });
}
void SetupSelector::setOperationNumbers(const Parameters& parameters)
{
    buttons[0]->setText(operationNumber(parameters, "010"));
    buttons[1]->setText(operationNumber(parameters, "020"));
}
QSize SetupSelector::minimumSizeHint() const
{
    return {2 * std::max(46, buttons[0]->sizeHint().width()), buttons[0]->sizeHint().height()};
}
QSize SetupSelector::sizeHint() const
{
    return minimumSizeHint();
}
void SetupSelector::setCurrentIndex(int index)
{
    if (index >= 0 && index < 2) buttons[index]->setChecked(true);
}
namespace
{
constexpr int iconSpan = 16;
constexpr int iconGap = 5;

int contentWidth(const QAbstractButton* button)
{
    const int label = button->fontMetrics().horizontalAdvance(button->text());
    return label + (button->icon().isNull() ? 0 : iconSpan + (label ? iconGap : 0));
}

void paintViewSwitch(QAbstractButton* button, Qt::Edge edge = Qt::TopEdge)
{
    QPainter p(button);
    const auto box = button->rect();
    if (button->isEnabled() && (button->underMouse() || button->isDown()))
        p.fillRect(box, selection());

    const bool icon = !button->icon().isNull();
    const int full = contentWidth(button);
    const bool compact = icon && box.width() < full;
    const int span = std::min(box.width(), compact ? iconSpan : full);
    const int left = (box.width() - span) / 2;
    // Only mutually exclusive tabs share a continuous track. An independent
    // action (including a document status button) has no stripe when off.
    const bool tabs = button->group() && button->group()->exclusive();
    if (button->isEnabled() && (button->isChecked() || tabs))
        paintStateStripe(p, box, edge, button->isChecked() ? accentColor() : inactiveStripeColor());

    const int y = edge == Qt::TopEdge ? 1 : -1;
    auto label = QRect(left, y, span, box.height());
    if (icon)
    {
        // Without a label the colour is the only way to identify an unchecked filter.
        const auto mode = button->isEnabled() && (button->isChecked() || button->text().isEmpty()) ? QIcon::Normal : QIcon::Disabled;
        button->icon().paint(&p, left, (box.height() - iconSpan) / 2 + y, iconSpan, iconSpan, Qt::AlignCenter, mode);
        label.setLeft(left + iconSpan + iconGap);
    }
    const bool symbol = button->property("persistentSymbol").toBool();
    if (symbol)
    {
        auto font = p.font();
        font.setPixelSize(std::clamp(box.height() - 11, 13, 16));
        font.setWeight(QFont::Medium);
        p.setFont(font);
        label = box.translated(0, y);
    }
    p.setPen(!button->isEnabled() ? button->palette().color(QPalette::Disabled, QPalette::Text) :
             button->isChecked() || symbol || button->property("persistentText").toBool() ? ink() : muted());
    if (!label.isEmpty())
        p.drawText(label, Qt::AlignCenter | Qt::TextSingleLine, button->text());
    if (button->hasFocus() && button->window()->testAttribute(Qt::WA_KeyboardFocusChange))
    {
        p.setPen(QPen(ink(), 1, Qt::DotLine));
        p.drawRect(box.adjusted(1, 3, -2, -2));
    }
}
} // namespace
void ElidedButton::paintEvent(QPaintEvent*)
{
    QStyleOptionButton option;
    initStyleOption(&option);
    const auto width = style()->subElementRect(QStyle::SE_PushButtonContents, &option, this).width();
    option.text = fontMetrics().elidedText(text(), elideMode, width);
    QStylePainter painter(this);
    painter.drawControl(QStyle::CE_PushButton, option);
}

StatusButton::StatusButton(const QString& text, QWidget* parent) : QPushButton(text, parent)
{
    setProperty("flatSelection", true);
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
}
void StatusButton::paintEvent(QPaintEvent*) { paintViewSwitch(this); }
QSize SelectionButton::sizeHint() const
{
    const int padding = icon().isNull() ? PanelInset : 6;
    return {contentWidth(this) + 2 * padding, std::max(26, fontMetrics().height() + 10)};
}
void SelectionButton::paintEvent(QPaintEvent*) { paintViewSwitch(this); }

// Follow the popup itself so Escape, outside clicks and keyboard opens
// all leave the same visual state, including mid-animation reversals.
class PopupArrow final : public QVariantAnimation
{
  public:
    PopupArrow(QWidget* owner, QWidget* popup) : QVariantAnimation(owner)
    {
        setDuration(125);
        setEasingCurve(QEasingCurve::InOutQuad);
        setStartValue(0.);
        setEndValue(1.);
        connect(this, &QVariantAnimation::valueChanged, owner, [owner] { owner->update(); });
        popup->installEventFilter(this);
    }

    void paint(QWidget* widget, QPointF center, QColor color) const
    {
        QPainter p(widget);
        const auto fraction = currentValue().toReal();
        paintDisclosureArrow(p, center, 180. * fraction, color,
                             widget->isEnabled() && (widget->underMouse() || fraction > 0));
    }

  protected:
    bool eventFilter(QObject*, QEvent* e) override
    {
        if (e->type() == QEvent::Show || e->type() == QEvent::Hide)
        {
            const auto next = e->type() == QEvent::Show ? Forward : Backward;
            if (state() == Running)
                setDirection(next);
            else if (currentTime() != (next == Forward ? duration() : 0))
            {
                setDirection(next);
                start();
            }
        }
        return false;
    }
};

QToolButton* disclosureButton(QWidget* parent, QWidget* popup)
{
    class Button final : public QToolButton
    {
      public:
        Button(QWidget* parent, QWidget* popup) : QToolButton(parent), indicator(this, popup)
        {
            setCursor(Qt::PointingHandCursor);
            setFixedSize(24, 24);
            setCheckable(true);
            setProperty("toolbarAction", true);
        }
        void paintEvent(QPaintEvent* event) override
        {
            QToolButton::paintEvent(event);
            indicator.paint(this, QRectF(rect()).center(), ink());
        }

      private:
        PopupArrow indicator;
    };
    return new Button(parent, popup);
}

namespace
{
int modeArrowWidth(const QWidget* button)
{
    return std::max(16, button->style()->pixelMetric(QStyle::PM_MenuButtonIndicator, nullptr, button) + 4);
}

class ViewMenu final : public QMenu
{
  public:
    explicit ViewMenu(QWidget* parent) : QMenu(parent)
    {
        if (qobject_cast<QPushButton*>(parent))
            parent->installEventFilter(this);
    }

  protected:
    bool eventFilter(QObject* object, QEvent* e) override
    {
        // On Windows a popup press can also arrive on the owner's window
        // after release. Suppress only the original press, never the next click.
        if (object == parentWidget() && closingPress &&
            (e->type() == QEvent::MouseButtonPress || e->type() == QEvent::MouseButtonDblClick) &&
            std::exchange(closingPress, 0) == static_cast<QMouseEvent*>(e)->timestamp())
        {
            e->accept();
            return true;
        }
        return QMenu::eventFilter(object, e);
    }

    void paintEvent(QPaintEvent* e) override
    {
        QMenu::paintEvent(e);
        // A regular menu icon replaces the check mark on Windows.
        QPainter painter(this);
        for (auto* item : actions())
        {
            const auto icon = item->property("trailingIcon").value<QIcon>();
            if (icon.isNull() || !item->isVisible())
                continue;
            const auto row = actionGeometry(item);
            icon.paint(&painter, row.right() - PanelInset - iconSpan, row.center().y() - iconSpan / 2,
                       iconSpan, iconSpan, Qt::AlignCenter, item->isEnabled() ? QIcon::Normal : QIcon::Disabled);
        }
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        // Consume a second click on the opener here. Besides a platform replay,
        // QMenu itself can forward the press to the button after an Escape.
        if (!rect().contains(e->pos()))
        {
            const auto global = e->globalPosition().toPoint();
            // A filter menu belongs to its arrow. Hit-test that button directly
            // even while Qt is changing the active popup or the screen scale.
            const auto* button = qobject_cast<const QPushButton*>(parentWidget());
            const auto* tool = button ? nullptr : qobject_cast<const QToolButton*>(QApplication::widgetAt(global));
            if ((button && button->menu() == this && button->rect().contains(button->mapFromGlobal(global))) ||
                (tool && tool->menu() == this))
            {
                if (button)
                    closingPress = e->timestamp();
                setAttribute(Qt::WA_NoMouseReplay);
                e->accept();
                hide();
                return;
            }
        }
        QMenu::mousePressEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (e->button() != Qt::LeftButton || !rect().contains(e->pos()))
            return QMenu::mouseReleaseEvent(e);
        if (auto* item = actionAt(e->pos()); item && !item->isSeparator() && item->isEnabled())
            item->trigger();
    }
    void keyPressEvent(QKeyEvent* e) override
    {
        if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter || e->key() == Qt::Key_Space) && activeAction())
            activeAction()->trigger();
        else
            QMenu::keyPressEvent(e);
    }

  private:
    quint64 closingPress = 0;
};

class DrawingModeButton final : public SelectionButton
{
  public:
    explicit DrawingModeButton(QWidget* parent, QMenu* options = nullptr)
        : SelectionButton(parent), viewOptions(options)
    {
        if (!viewOptions)
            return;
        setToolTip(tr("3D · Повторный щелчок или правая кнопка — настройки вида"));
        setAccessibleDescription(tr("Настройки вида · Alt+↓"));
        setCursor(Qt::PointingHandCursor);
        arrow = new PopupArrow(this, viewOptions);
    }

    QSize sizeHint() const override
    {
        return {fontMetrics().horizontalAdvance(text()) + 2 * (modeArrowWidth(this) + 2),
                SelectionButton::sizeHint().height()};
    }

  protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        if (hasOptions() && (event->button() == Qt::RightButton || (isChecked() && event->button() == Qt::LeftButton)))
        {
            pressed = event->button();
            setDown(true);
            event->accept();
            return;
        }
        SelectionButton::mousePressEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (pressed == Qt::NoButton || event->button() != pressed)
            return SelectionButton::mouseReleaseEvent(event);
        pressed = Qt::NoButton;
        setDown(false);
        if (rect().contains(event->pos()))
            toggleOptions();
        event->accept();
    }
    void keyPressEvent(QKeyEvent* event) override
    {
        const auto key = event->key();
        if (hasOptions() && (key == Qt::Key_Menu || key == Qt::Key_F4 ||
            (key == Qt::Key_Down && event->modifiers() == Qt::AltModifier) ||
            (isChecked() && (key == Qt::Key_Space || key == Qt::Key_Return || key == Qt::Key_Enter))))
        {
            if (!event->isAutoRepeat())
                toggleOptions();
            event->accept();
            return;
        }
        SelectionButton::keyPressEvent(event);
    }
    void paintEvent(QPaintEvent* event) override
    {
        SelectionButton::paintEvent(event);
        if (hasOptions() && isChecked())
            arrow->paint(this, {width() - modeArrowWidth(this) / 2. - 1., height() / 2. + 1.}, muted());
    }

  private:
    bool hasOptions() const { return viewOptions && viewOptions->isEnabled(); }
    void toggleOptions()
    {
        if (!hasOptions())
            return;
        if (viewOptions->isVisible())
            return viewOptions->hide();
        if (!isChecked())
            click();
        if (isChecked())
            viewOptions->popup(mapToGlobal(QPoint(width() - viewOptions->sizeHint().width(), height())));
    }
    QMenu* viewOptions;
    PopupArrow* arrow = nullptr;
    Qt::MouseButton pressed = Qt::NoButton;
};
}

QToolButton* viewModeButton(QWidget* parent, QMenu* options) { return new DrawingModeButton(parent, options); }

FitButton::FitButton(QWidget* parent) : QToolButton(parent)
{
    setProperty("flatSelection", true);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

QSize FitButton::sizeHint() const
{
    const int side = std::max(26, fontMetrics().height() + 10);
    return {side, side};
}

void FitButton::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    if (isEnabled() && (underMouse() || isDown() || (hasFocus() && window()->testAttribute(Qt::WA_KeyboardFocusChange))))
        painter.fillRect(rect(), selection());
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(QRectF(rect()).center() + QPointF(0, 1));
    const qreal scale = (std::min(width(), height()) - 8.) / 20.;
    painter.scale(scale, scale);
    const auto color = isEnabled() && (underMouse() || isDown()) ? accentColor() :
                       isEnabled() ? ink() : muted();
    painter.setPen(QPen(color, 1.55, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    if (selectionOnly)
    {
        painter.drawEllipse(QPointF(-2.5, -2.5), 6.5, 6.5);
        painter.drawLine(QPointF(2.2, 2.2), QPointF(9, 9));
        painter.setPen(QPen(accentColor(), 2., Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(-5.5, -.8), QPointF(.5, -4.2));
        return;
    }
    const QPointF corner[] = {{-8, -3.2}, {-8, -8}, {-3.2, -8}};
    for (int i = 0; i < 4; ++i)
    {
        painter.drawPolyline(corner, 3);
        painter.drawLine(QPointF(-8, -8), QPointF(-2.6, -2.6));
        painter.rotate(90);
    }
}

QMenu* modelViewOptions(const QString& prefix, Part3D* model, QWidget* parent)
{
    auto* solidOptions = new ViewMenu(parent);
    solidOptions->setObjectName("viewOptions");
    solidOptions->setToolTipsVisible(true);
    model->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(model, &QWidget::customContextMenuRequested, solidOptions, [model, solidOptions](QPoint pos)
    {
        if (!model->rect().contains(pos))
            pos = model->rect().center();
        solidOptions->popup(model->mapToGlobal(pos));
    });
    auto* section = solidOptions->addAction(QToolButton::tr("Продольный разрез"));
    section->setToolTip(QToolButton::tr("Открыть четверть модели, чтобы увидеть внутренние поверхности"));
    section->setObjectName(prefix + "modelSection");
    section->setCheckable(true);
    QObject::connect(section, &QAction::toggled, model, &Part3D::setSection);
    auto* snap = solidOptions->addAction(QToolButton::tr("Выравнивать при вращении"));
    snap->setToolTip(QToolButton::tr("Отпустите мышь вблизи вида спереди, сбоку или сверху. Модель выровняется по ближайшей плоскости."));
    snap->setObjectName(prefix + "modelSnap");
    snap->setCheckable(true);
    snap->setChecked(true);
    QObject::connect(snap, &QAction::toggled, model, &Part3D::setSnapEnabled);
    solidOptions->addSeparator();
    for (const auto normal : {Qt::ZAxis, Qt::YAxis, Qt::XAxis})
    {
        const auto plane = Part3D::planeName(normal);
        auto* action = solidOptions->addAction(QToolButton::tr("Плоскость %1").arg(plane));
        action->setToolTip(QToolButton::tr("Смотреть вдоль оси %1").arg(QStringLiteral("XYZ").at(int(normal))));
        action->setObjectName(prefix + "modelView" + plane);
        QObject::connect(action, &QAction::triggered, model, [model, normal] { model->alignToPlane(normal); });
    }
    return solidOptions;
}

namespace
{
// One preference for every dimensioned drawing, including the preview beside a card.
// The actions belong to the application, not to the current part or a particular menu.
QActionGroup* dimensionChoices()
{
    static auto* choices = [] {
        auto* group = new QActionGroup(qApp);
        const auto add = [group](DimensionMode mode, const QString& text, const QString& hint)
        {
            auto* action = group->addAction(text);
            action->setCheckable(true);
            action->setData(QVariant::fromValue(mode));
            action->setToolTip(hint);
            return action;
        };
        auto* automatic = add(DimensionMode::Automatic, DrawingToolbar::tr("Авто"),
                              DrawingToolbar::tr("Если места мало, оставить только выбранный размер"));
        auto* always = add(DimensionMode::Always, DrawingToolbar::tr("Всегда показывать"),
                           DrawingToolbar::tr("Показывать все размеры при любом масштабе"));
        auto* hidden = add(DimensionMode::Hidden, DrawingToolbar::tr("Скрыть"),
                           DrawingToolbar::tr("Оставить контур и оси без размерных линий"));
        const auto saved = QSettings().value("appearance/dimensions").toString();
        (saved == "always" ? always : saved == "hidden" ? hidden : automatic)->setChecked(true);
        QObject::connect(group, &QActionGroup::triggered, group, [always, hidden](QAction* selected) {
            QSettings().setValue("appearance/dimensions",
                                 selected == always ? "always" : selected == hidden ? "hidden" : "auto");
        });
        return group;
    }();
    return choices;
}
}

DimensionMode DrawingToolbar::dimensionMode() const
{
    return dimensionChoices()->checkedAction()->data().value<DimensionMode>();
}

DrawingToolbar::DrawingToolbar(const QString& prefix, Part3D* model, QWidget* parent) : QWidget(parent)
{
    setObjectName("drawingViewToolbar");
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    tolerances = new QAction(QStringLiteral("±"), this);
    tolerances->setObjectName(prefix + "drawingTolerances");
    tolerances->setCheckable(true);
    tolerances->setChecked(true);
    tolerances->setToolTip(tr("Предельные отклонения"));
    deviations = new SelectionButton(this);
    deviations->setDefaultAction(tolerances);
    deviations->setProperty("persistentSymbol", true);
    deviations->setObjectName(prefix + "toggleTolerances");
    deviations->setAccessibleName(tolerances->toolTip());
    fit = new FitButton(this);
    fit->setObjectName(prefix + "drawingFitAll");
    connect(fit, &QToolButton::clicked, model, [this, model]
    {
        if (solid->isChecked())
            model->fitView();
    });
    flatOptions = new ViewMenu(this);
    flatOptions->setObjectName("viewOptions");
    flatOptions->setAccessibleName(tr("Размеры на чертеже"));
    flatOptions->setToolTipsVisible(true);
    auto* heading = flatOptions->addAction(tr("Размеры"));
    heading->setEnabled(false);
    auto headingFont = flatOptions->font();
    headingFont.setWeight(QFont::DemiBold);
    heading->setFont(headingFont);
    flatOptions->addActions(dimensionChoices()->actions());
    connect(dimensionChoices(), &QActionGroup::triggered, this, [this] {
        selectMode(flat->group()->checkedId());
        Q_EMIT dimensionModeChanged(dimensionMode());
    });
    solidOptions = modelViewOptions(prefix, model, this);
    section = solidOptions->findChild<QAction*>(prefix + "modelSection");
    connect(section, &QAction::triggered, this, [this] { manualSection = true; });
    auto* group = new QButtonGroup(this);
    for (int i = 0; i < 2; ++i)
    {
        auto* button = viewModeButton(this, i ? solidOptions : flatOptions);
        (i ? solid : flat) = button;
        button->setObjectName(prefix + (i ? "view3D" : "view2D"));
        button->setText(i ? "3D" : "2D");
        button->setFocusPolicy(Qt::StrongFocus);
        group->addButton(button, i);
    }
    selectMode(0);
    updateButtonWidths();
    connect(group, &QButtonGroup::idClicked, this, &DrawingToolbar::modeChanged);
    connect(tolerances, &QAction::toggled, this, &DrawingToolbar::tolerancesChanged);
    if (parent)
    {
        parent->installEventFilter(this);
        addPanelDivider(parent, Qt::TopEdge, true);
    }
}
void DrawingToolbar::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    Q_EMIT sizeChanged(event->size());
}
bool DrawingToolbar::eventFilter(QObject* object, QEvent* event)
{
    if (object == parentWidget() && (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest ||
                                     event->type() == QEvent::Show || event->type() == QEvent::FontChange))
        updateButtonWidths();
    return QWidget::eventFilter(object, event);
}
void DrawingToolbar::updateButtonWidths()
{
    if (!parentWidget() || !flat || !solid)
        return;
    const int cell = std::max(flat->sizeHint().width(), solid->sizeHint().width());
    const int row = fit->sizeHint().height();
    const bool drawing = flat->isChecked() && drawingAvailable;
    const bool withFit = (drawing && fitNeeded) || solid->isChecked();
    const bool withTolerance = drawing && dimensionMode() != DimensionMode::Hidden && tolerances->isVisible();
    fit->setVisible(withFit);
    deviations->setVisible(withTolerance);
    const int count = int(withTolerance) + int(withFit);
    const int actions = count ? count * row + ToolbarGroupGap : 0;
    const int width = 2 * (cell + PanelInset) + actions;
    if (parentWidget()->minimumWidth() < width)
        parentWidget()->setMinimumWidth(width);
    setGeometry(parentWidget()->width() - width, 0, width, row + 2 * PanelInset);
    const int start = PanelInset + actions;
    if (withTolerance)
        deviations->setGeometry(start - ToolbarGroupGap - row, PanelInset, row, row);
    if (withFit)
        fit->setGeometry(PanelInset, PanelInset, row, row);
    flat->setGeometry(start, PanelInset, cell, row);
    solid->setGeometry(start + cell, PanelInset, cell, row);
}
void DrawingToolbar::revealInterior(bool enabled)
{
    // At the initial XZ orientation the outer wall hides the entire bore.
    // Once the user has chosen a section explicitly, keep their choice.
    if (!manualSection)
        section->setChecked(enabled);
}

void DrawingToolbar::setDimensionOptions(bool hasDeviations, bool available)
{
    tolerances->setVisible(hasDeviations);
    drawingAvailable = available;
    if (!available)
        flatOptions->hide();
    flatOptions->setEnabled(available);
    selectMode(flat->group()->checkedId());
}
void DrawingToolbar::selectMode(int index)
{
    flat->setMenu(index == 0 && drawingAvailable ? flatOptions : nullptr);
    solid->setMenu(index == 1 ? solidOptions : nullptr);
    if (index == 1)
    {
        fit->setAccessibleName(tr("Вписать модель"));
        fit->setToolTip(tr("Вписать модель · двойной щелчок колёсиком\n"
                           "Масштаб — Ctrl + колёсико, сдвиг — зажатое колёсико\n"
                           "Вращение — левая кнопка"));
    }
    else
    {
        const auto title = dimensionMode() == DimensionMode::Hidden ? tr("Вписать деталь") : tr("Показать все размеры");
        fit->setAccessibleName(title);
        fit->setToolTip(title + tr("\nВернуть исходный вид — двойной щелчок колёсиком"));
    }
    flat->setAccessibleName(tr("Чертёж детали"));
    const auto dimensions = tr("Размеры · %1").arg(dimensionChoices()->checkedAction()->text());
    flat->setAccessibleDescription(drawingAvailable ? dimensions + tr(" · Alt+↓") : QString{});
    flat->setToolTip(drawingAvailable ? dimensions + tr("\nПовторный щелчок — настройки размеров\n"
                                                        "Масштаб — Ctrl + колёсико, сдвиг — зажатое колёсико\n"
                                                        "Вернуть исходный вид — двойной щелчок колёсиком")
                                     : flat->accessibleName());
    solid->setAccessibleName(tr("Модель детали"));
    if (auto* active = flat->group()->button(index))
        active->setChecked(true);
    updateButtonWidths();
}

namespace
{
// Fixed panels use the same one-device-pixel rule as the draggable splitter handle.
class PanelDivider final : public QWidget
{
  public:
    PanelDivider(QWidget* panel, Qt::Edge edge, bool lightThemeOnly)
        : QWidget(panel), edge(edge), lightThemeOnly(lightThemeOnly)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        panel->installEventFilter(this);
        alignToPanel();
    }

  protected:
    bool eventFilter(QObject*, QEvent* e) override
    {
        if (e->type() == QEvent::Resize || e->type() == QEvent::Show)
            alignToPanel();
        return false;
    }
    void paintEvent(QPaintEvent*) override
    {
        if (lightThemeOnly && dark())
            return;
        QPainter painter(this);
        const qreal pixel = 1. / painter.deviceTransform().m11();
        QRectF line(rect());
        switch (edge)
        {
        case Qt::LeftEdge: line.setWidth(pixel); break;
        case Qt::RightEdge: line.setLeft(line.right() - pixel); break;
        case Qt::TopEdge: line.setHeight(pixel); break;
        case Qt::BottomEdge: line.setTop(line.bottom() - pixel); break;
        }
        painter.fillRect(line, border());
    }

  private:
    Qt::Edge edge;
    bool lightThemeOnly;
    void alignToPanel()
    {
        const auto panel = parentWidget()->rect();
        if (edge == Qt::LeftEdge || edge == Qt::RightEdge)
            setGeometry(edge == Qt::LeftEdge ? 0 : panel.right(), 0, 1, panel.height());
        else
            setGeometry(0, edge == Qt::TopEdge ? 0 : panel.bottom(), panel.width(), 1);
    }
};

class SplitterHandle final : public QSplitterHandle
{
  public:
    SplitterHandle(Qt::Orientation orientation, Splitter* parent) : QSplitterHandle(orientation, parent)
    {
        setAccessibleName(tr("Изменить размер панелей"));
    }

  protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        const auto center = QRectF(rect()).center();
        const bool verticalLine = orientation() == Qt::Horizontal;
        const QPointF halfLine = verticalLine ? QPointF(0, height() / 2.) : QPointF(width() / 2., 0);
        const QPointF halfGrip = verticalLine ? QPointF(0, 14) : QPointF(14, 0);
        const auto canvas = static_cast<Splitter*>(splitter())->canvasSide();
        if (canvas)
        {
            const int mid = width() / 2;
            painter.fillRect(canvas == Qt::LeftEdge ? QRect(0, 0, mid, height())
                                                    : QRect(mid, 0, width() - mid, height()), paper());
            if (!underMouse() && QWidget::mouseGrabber() != this)
                return;
        }
        else
        {
            painter.setPen(QPen(border(), 0, Qt::SolidLine, Qt::FlatCap));
            painter.drawLine(center - halfLine, center + halfLine);
        }
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(underMouse() ? ink() : muted(), 3, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(center - halfGrip, center + halfGrip);
    }
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton)
        {
            pressOffset = coordinate(event->position().toPoint() - contentsRect().topLeft());
            home = closestLegalPosition(static_cast<Splitter*>(splitter())->initialHandlePosition());
        }
        QSplitterHandle::mousePressEvent(event);
    }
    void mouseMoveEvent(QMouseEvent* event) override
    {
        const int pointer = coordinate(splitter()->mapFromGlobal(event->globalPosition().toPoint()));
        if (event->buttons().testFlag(Qt::LeftButton) && qAbs(pointer - pressOffset - home) <= 7)
            moveSplitter(home);
        else
            QSplitterHandle::mouseMoveEvent(event);
    }
    bool event(QEvent* event) override
    {
        if (event->type() == QEvent::Enter || event->type() == QEvent::Leave)
            update();
        return QSplitterHandle::event(event);
    }

  private:
    int coordinate(QPoint point) const { return orientation() == Qt::Horizontal ? point.x() : point.y(); }
    int pressOffset = 0, home = 0;
};
} // namespace
void addPanelDivider(QWidget* panel, Qt::Edge edge, bool lightThemeOnly)
{
    new PanelDivider(panel, edge, lightThemeOnly);
}

QString toolCorrectorHint()
{
    return QObject::tr("T — номер инструмента. D — номер корректора его режущей кромки.\n"
                       "Для T1 D1 система ЧПУ берёт размеры и привязку инструмента № 1 из записи D1.");
}

Splitter::Splitter(QWidget* parent) : Splitter(Qt::Horizontal, parent) {}
Splitter::Splitter(Qt::Orientation orientation, QWidget* parent) : QSplitter(orientation, parent)
{
    // Keep a generous hit target even at fractional DPI. Only the centre line and grip are painted.
    setHandleWidth(11);
    setOpaqueResize(true);
}
void Splitter::setInitialSizes(const QList<int>& sizes)
{
    setSizes(sizes);
    initialSpan = 0;
}
int Splitter::initialHandlePosition()
{
    if (snapPosition >= 0)
        return snapPosition;
    const auto panes = sizes();
    const int span = panes[0] + panes[1];
    if (!initialSpan)
    {
        // Qt has resolved the initial sizes and minimums by the time the user first drags.
        firstPaneSize = panes[0];
        initialSpan = qMax(1, span);
    }
    const bool horizontal = orientation() == Qt::Horizontal;
    const auto stretch = [horizontal](QWidget* pane)
    {
        const auto policy = pane->sizePolicy();
        return horizontal ? policy.horizontalStretch() : policy.verticalStretch();
    };
    const bool firstFixed = stretch(widget(0)) == 0 && stretch(widget(1)) > 0;
    const int first = firstFixed ? firstPaneSize : qRound(double(firstPaneSize) * span / initialSpan);
    return horizontal && isRightToLeft() ? span - first : first;
}
QSplitterHandle* Splitter::createHandle()
{
    return new SplitterHandle(orientation(), this);
}
ResizeGrip::ResizeGrip(QWidget* parent) : QSizeGrip(parent)
{
    setFixedSize(16, 16);
    setAccessibleName("Изменить размер окна");
}
void ResizeGrip::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(underMouse() ? ink() : muted(), 1.5, Qt::SolidLine, Qt::RoundCap));
    if (layoutDirection() == Qt::RightToLeft)
    {
        painter.translate(width(), 0);
        painter.scale(-1, 1);
    }
    painter.drawLine(QPointF(4, 13), QPointF(13, 4));
    painter.drawLine(QPointF(9, 13), QPointF(13, 9));
}
bool ResizeGrip::event(QEvent* event)
{
    if (event->type() == QEvent::Enter || event->type() == QEvent::Leave)
        update();
    return QSizeGrip::event(event);
}
QSize DimensionButton::sizeHint() const
{
    const auto metrics = fontMetrics();
    // Reserve room for the name and number of the surface at the largest UI font.
    const int width = metrics.horizontalAdvance("9999,999") + metrics.horizontalAdvance("+0,0001") + 22;
    // A tolerance must fit in the same row as a bare nominal or its editor.
    return {std::clamp(width, 100, 113), std::max(28, qRound(metrics.height() * 1.7))};
}
void DimensionButton::setValue(const QString& text, double lower, double upper, const QString& designation)
{
    lo = lower;
    hi = upper;
    setAccessibleDescription(designation);
    setNominalText(text);
}
void DimensionButton::setNominalText(const QString& text)
{
    nominal = text;
    setText(lo == 0 && hi == 0 ? nominal : nominal + " " + toleranceText(lo, hi));
    setToolTip(lo == 0 && hi == 0 ? QString{} : this->text());
    update();
}
bool DimensionButton::event(QEvent* event)
{
    if (event->type() == QEvent::ToolTip && lo == 0 && hi == 0)
    {
        QToolTip::hideText();
        event->accept();
        return true;
    }
    return SelectionButton::event(event);
}
void SelectionButton::initStyleOption(QStyleOptionToolButton* option) const
{
    QToolButton::initStyleOption(option);
    if (!option->state.testFlag(QStyle::State_KeyboardFocusChange))
        option->state &= ~QStyle::State_HasFocus;
}
void DimensionButton::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    if (property("invalidFrame").toBool())
        p.fillRect(0, height() - 1, width() - 3, 1, QColor("#bd6161"));
    if (hasFocus() && window()->testAttribute(Qt::WA_KeyboardFocusChange))
    {
        p.setPen(QPen(muted(), 1, Qt::DotLine));
        p.drawRect(rect().adjusted(1, 1, -5, -2));
    }
    const auto metrics = p.fontMetrics();
    const int nominalWidth = metrics.horizontalAdvance(nominal);
    constexpr int margin = 5, gap = 7;
    const auto content = rect().adjusted(margin, 0, -12, 0);
    const auto color = palette().color(QPalette::ButtonText);
    p.setPen(color);
    if (lo == 0 && hi == 0)
    {
        p.drawText(content, Qt::AlignLeft | Qt::AlignVCenter,
                   metrics.elidedText(nominal, Qt::ElideRight, content.width()));
        return;
    }
    // Keep a long deviation from being displayed as a different, truncated number.
    int deviationWidth = 0;
    for (const auto& line : toleranceText(lo, hi).split('\n'))
        deviationWidth = std::max(deviationWidth, metrics.horizontalAdvance(line));
    const int groupWidth = nominalWidth + gap + deviationWidth;
    if (groupWidth > content.width())
    {
        const auto marker = QStringLiteral("…");
        p.drawText(content, Qt::AlignVCenter | Qt::AlignRight, marker);
        p.drawText(content, Qt::AlignVCenter | Qt::AlignLeft,
                   metrics.elidedText(nominal, Qt::ElideRight, content.width() - metrics.horizontalAdvance(marker) - gap));
        return;
    }
    const int left = content.left();
    p.drawText(QRect(left, 0, nominalWidth, height()), Qt::AlignVCenter | Qt::AlignLeft, nominal);
    drawDeviation(p, QRect(left + nominalWidth + gap, 0, deviationWidth, height()), lo, hi, color);
}
void ItemDelegate::paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    auto clean = option;
    clean.state &= ~QStyle::State_HasFocus;
    QStyledItemDelegate::paint(p, clean, index);
    paintKeyboardFocus(p, option, option.rect);
}
void ItemDelegate::paintKeyboardFocus(QPainter* painter, const QStyleOptionViewItem& option, const QRect& rect)
{
    if (!option.state.testFlags(QStyle::State_HasFocus | QStyle::State_KeyboardFocusChange))
        return;
    // Keep the row fill intact. A keyboard user still needs to see which cell is active.
    painter->fillRect(rect.left() + 2, rect.bottom() - 1, rect.width() - 4, 2, accentColor());
}
namespace
{
class ChoiceDelegate final : public QStyledItemDelegate
{
    static constexpr int iconWidth = 32;

  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const int space = index.data(Qt::DecorationRole).isValid() ? iconWidth + 6 : 0;
        return {QFontMetrics(option.font).horizontalAdvance(index.data().toString()) + 20 + space, 30};
    }
    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        p->save();
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        p->fillRect(option.rect, option.palette.color(selected ? QPalette::Highlight : QPalette::Base));
        p->setFont(option.font);
        p->setPen(option.palette.color(selected ? QPalette::HighlightedText : QPalette::Text));
        auto text = option.rect.adjusted(10, 0, -10, 0);
        const auto icon = qvariant_cast<QIcon>(index.data(Qt::DecorationRole));
        if (!icon.isNull())
        {
            icon.paint(p, QRect(text.x(), text.y(), iconWidth, text.height()));
            text.adjust(iconWidth + 6, 0, 0, 0);
        }
        p->drawText(text, Qt::AlignVCenter | Qt::AlignLeft, index.data().toString());
        p->restore();
    }
};
} // namespace
ChoiceList::ChoiceList(QWidget* parent) : QComboBox(parent)
{
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setSizeAdjustPolicy(QComboBox::AdjustToContents);
    setMaxVisibleItems(12);
    indicator = new PopupArrow(this, view());
    view()->setVerticalScrollMode(QAbstractItemView::ScrollPerItem);
    view()->setItemDelegate(new ChoiceDelegate(view()));
    view()->setStyleSheet("QAbstractItemView { padding: 0; outline: none; }");
}
void ChoiceList::watchPopup(QWidget* popup)
{
    popup->installEventFilter(indicator);
}
void ChoiceList::initStyleOption(QStyleOptionComboBox* option) const
{
    QComboBox::initStyleOption(option);
    const auto alternatives = currentData(CompactLabelRole).toStringList();
    if (alternatives.isEmpty())
        return;
    const auto field = style()->subControlRect(QStyle::CC_ComboBox, option, QStyle::SC_ComboBoxEditField, this);
    const int room = field.width() - (option->currentIcon.isNull() ? 0 : option->iconSize.width() + 6);
    for (const auto& text : alternatives)
    {
        if (option->fontMetrics.horizontalAdvance(option->currentText) <= room)
            break;
        option->currentText = text;
    }
}
QWidget* ChoiceList::popupWidget() const
{
    return view();
}
void ChoiceList::showPopup()
{
    QComboBox::showPopup();
    auto popup = view()->window();
    const auto below = mapToGlobal(QPoint(0, height() + 2));
    const auto above = mapToGlobal(QPoint(0, -2));
    const auto screenBounds = screen()->availableGeometry();
    auto bounds = popup->geometry();
    int contentHeight = 0;
    for (int row = 0; row < count(); ++row)
        contentHeight += view()->sizeHintForRow(row);
    const int fullHeight = contentHeight + std::max(2, bounds.height() - view()->viewport()->height());
    // A window can straddle monitors or extend beyond the work area. In that case
    // the anchor point even two pixels above the control can still be off screen.
    const int screenEnd = screenBounds.bottom() + 1;
    const int belowY = std::clamp(below.y(), screenBounds.top(), screenEnd);
    const int aboveY = std::clamp(above.y(), screenBounds.top(), screenEnd);
    const int roomBelow = screenEnd - belowY;
    const int roomAbove = aboveY - screenBounds.top();
    const bool openAbove = (property("popupAbove").toBool() && roomAbove >= fullHeight) ||
                           (roomBelow < fullHeight && roomAbove > roomBelow);
    popup->setMinimumWidth(std::min(popup->minimumWidth(), screenBounds.width()));
    int itemWidth = view()->sizeHintForColumn(0);
    for (int i = 0; i < count(); ++i)
        itemWidth = std::max(itemWidth, fontMetrics().horizontalAdvance(itemText(i)) +
                                           (itemIcon(i).isNull() ? 0 : iconSize().width() + 8) + 24);
    const int contentWidth = itemWidth + 2 * view()->frameWidth() +
                             (count() > maxVisibleItems() ? view()->verticalScrollBar()->sizeHint().width() : 0);
    bounds.setWidth(std::min(std::max({width(), bounds.width(), contentWidth}), screenBounds.width()));
    bounds.setHeight(std::min(fullHeight, std::max(1, openAbove ? roomAbove : roomBelow)));
    bounds.moveTopLeft(QPoint(std::clamp(below.x(), screenBounds.left(),
                                         std::max(screenBounds.left(), screenBounds.right() - bounds.width() + 1)),
                              openAbove ? aboveY - bounds.height() : belowY));
    popup->setGeometry(bounds);
    update();
}
void ChoiceList::hidePopup()
{
    QComboBox::hidePopup();
    update();
}
MenuButton::MenuButton(const QString& text, QWidget* parent, Mode mode) : QPushButton(text, parent)
{
    setProperty("disclosure", true);
    setMenu(mode == KeepOpen ? new ViewMenu(this) : new QMenu(this));
    indicator = new PopupArrow(this, menu());
}
void MenuButton::paintEvent(QPaintEvent* event)
{
    const bool iconOnly = text().isEmpty() && !icon().isNull();
    if (iconOnly)
    {
        // The native button centres a lone icon underneath the arrow.
        QStyleOptionButton option;
        initStyleOption(&option);
        option.icon = {};
        QStylePainter painter(this);
        painter.drawControl(QStyle::CE_PushButton, option);
        icon().paint(&painter, SidebarControlInset, (height() - iconSpan) / 2, iconSpan, iconSpan);
    }
    else
        QPushButton::paintEvent(event);
    indicator->paint(this, {width() - (iconOnly ? 9. : 12.), height() / 2.}, palette().color(QPalette::ButtonText));
}
void ChoiceList::paintEvent(QPaintEvent* event)
{
    QComboBox::paintEvent(event);
    QStyleOptionComboBox option;
    initStyleOption(&option);
    const QRect arrow = style()->subControlRect(QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxArrow, this);
    if (isEditable() && isEnabled() && option.activeSubControls.testFlag(QStyle::SC_ComboBoxArrow) &&
        option.state.testFlag(QStyle::State_MouseOver))
    {
        QPainter painter(this);
        painter.fillRect(arrow.adjusted(0, 1, 0, -1), selection());
    }
    indicator->paint(this, QRectF(arrow).center(), option.palette.color(QPalette::ButtonText));
}
void ChoiceList::wheelEvent(QWheelEvent* event)
{
    if (view()->isVisible())
        QComboBox::wheelEvent(event);
    else
        event->ignore();
}
} // namespace pf::ui
