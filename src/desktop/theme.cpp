#include "theme.h"
#include "control_frame.h"
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QFontDatabase>
#include <QPalette>
#include <QPainter>
#include <QPropertyAnimation>
#include <QProxyStyle>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QStyleHints>
#include <QStyleOption>
#include <QWheelEvent>

namespace pf::ui
{
void paintDisclosureArrow(QPainter& painter, QPointF center, qreal degrees, const QColor& idle, bool active)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(active ? accentColor() : idle, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.translate(center);
    painter.rotate(degrees);
    painter.drawPolyline(QPolygonF{{-3.5, -1.75}, {0, 1.75}, {3.5, -1.75}});
    painter.restore();
}

namespace
{
constexpr int SmallText = 9;
constexpr int LargeText = 11;
void applyWidgetStyleSheet(int points);

class WheelScrolling final : public QObject
{
  public:
    using QObject::QObject;
    bool eventFilter(QObject* object, QEvent* event) override
    {
        if (event->type() == QEvent::Polish)
        {
            if (auto* list = qobject_cast<QAbstractItemView*>(object))
                list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
            if (auto* spin = qobject_cast<QAbstractSpinBox*>(object))
                spin->setFocusPolicy(Qt::StrongFocus);
            return false;
        }
        if (event->type() != QEvent::Wheel)
            return false;
        auto* wheel = static_cast<QWheelEvent*>(event);
        if (wheel->modifiers() != Qt::NoModifier)
            return false;
        auto* widget = qobject_cast<QWidget*>(object);
        if (!widget)
            return false;
        if (auto* spin = qobject_cast<QAbstractSpinBox*>(widget); spin && !spin->hasFocus())
        {
            wheel->ignore();
            return true;
        }
        auto* area = qobject_cast<QAbstractScrollArea*>(widget->parentWidget());
        if (!area || area->viewport() != widget ||
            !(qobject_cast<QScrollArea*>(area) || qobject_cast<QAbstractItemView*>(area)))
            return false;
        auto* bar = area->verticalScrollBar();
        if (!bar->maximum() || bar->isSliderDown())
            return false;
        auto* animation = bar->findChild<QPropertyAnimation*>("wheelMotion", Qt::FindDirectChildrenOnly);
        const int pixels = wheel->pixelDelta().y();
        if (pixels || wheel->phase() != Qt::NoScrollPhase)
        {
            if (animation)
                animation->stop();
            if (!pixels)
                return false;
            bar->setValue(bar->value() - pixels);
        }
        else
        {
            if (!wheel->angleDelta().y())
                return false;
            if (!animation)
            {
                animation = new QPropertyAnimation(bar, "value", bar);
                animation->setObjectName("wheelMotion");
                animation->setDuration(140);
                animation->setEasingCurve(QEasingCurve::OutCubic);
                connect(bar, &QScrollBar::sliderPressed, animation, &QPropertyAnimation::stop);
                connect(bar, &QScrollBar::actionTriggered, animation, &QPropertyAnimation::stop);
            }
            const int delta = -qRound(wheel->angleDelta().y() / 120. * QApplication::wheelScrollLines() *
                                      area->fontMetrics().lineSpacing());
            const int current = bar->value();
            int from = current;
            if (animation->state() == QAbstractAnimation::Running &&
                (animation->endValue().toInt() - current) * delta > 0)
                from = animation->endValue().toInt();
            animation->stop();
            const auto target = qBound(bar->minimum(), from + delta, bar->maximum());
            // A stationary animation at the limit would undo a subsequent ensureWidgetVisible().
            if (target != current)
            {
                animation->setStartValue(current);
                animation->setEndValue(target);
                animation->start();
            }
        }
        wheel->accept();
        return true;
    }
};

class WidgetStyle final : public QProxyStyle
{
  public:
    WidgetStyle() : QProxyStyle(QStringLiteral("Fusion")) {}

    void drawPrimitive(PrimitiveElement element, const QStyleOption* option, QPainter* painter,
                       const QWidget* widget) const override
    {
        if (element == PE_FrameFocusRect && !option->state.testFlag(State_KeyboardFocusChange))
            return;
        const bool branch = element == PE_IndicatorBranch && option->state.testFlag(State_Children);
        const bool group = (element == PE_IndicatorArrowDown || element == PE_IndicatorArrowRight) &&
                           widget && widget->property("stockGroup").toBool();
        if (branch || group)
        {
            const bool expanded = branch ? option->state.testFlag(State_Open) : element == PE_IndicatorArrowDown;
            const bool hot = option->state.testFlag(State_Enabled) && option->state.testFlag(State_MouseOver);
            paintDisclosureArrow(*painter, QRectF(option->rect).center(), expanded ? 0 : -90, muted(), hot);
            return;
        }
        if (element == PE_IndicatorMenuCheckMark)
        {
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing);
            painter->translate(QRectF(option->rect).center());
            painter->setPen(QPen(option->palette.color(QPalette::Text), 1.65, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter->drawPolyline(QPolygonF{{-5, 0}, {-1.5, 3.5}, {5, -4}});
            painter->restore();
            return;
        }
        QProxyStyle::drawPrimitive(element, option, painter, widget);
    }

    int styleHint(StyleHint hint, const QStyleOption* option, const QWidget* widget,
                  QStyleHintReturn* result) const override
    {
        if (hint == SH_ToolTip_WakeUpDelay)
            return 350;
        if (hint == SH_ToolTip_FallAsleepDelay)
            return 0; // Use the same hover delay when moving between fields.
        return QProxyStyle::styleHint(hint, option, widget, result);
    }
};
} // namespace
void initializeWidgetStyle()
{
    static auto* scrolling = new WheelScrolling(qApp);
    qApp->installEventFilter(scrolling);
    QApplication::setStyle(new WidgetStyle);
    QApplication::setEffectEnabled(Qt::UI_AnimateTooltip, false);
    QApplication::setEffectEnabled(Qt::UI_FadeTooltip, false);
}
bool dark()
{
    return qApp->palette().color(QPalette::Base).lightness() < 128;
}
QColor ink()
{
    return qApp->palette().color(QPalette::Text);
}
QColor muted()
{
    return dark() ? QColor("#aaaaaa") : QColor("#626262");
}
QColor border()
{
    return dark() ? QColor("#494949") : QColor("#cccccc");
}
QColor rapidColor()
{
    return dark() ? QColor("#ef7770") : QColor("#b4342e");
}
QColor feedColor()
{
    return dark() ? QColor("#64c586") : QColor("#1c7d42");
}
QColor contourColor()
{
    return dark() ? QColor("#6fa9d4") : QColor("#376d99");
}
QRect rowIndicatorRect(const QRect& row)
{
    constexpr int preferredHeight = 18;
    const int height = std::min(preferredHeight, row.height());
    return {row.left() + StateStripeGap, row.top() + (row.height() - height) / 2, 3, height};
}

void paintStateStripe(QPainter& painter, QRectF rect, Qt::Edge edge, const QColor& color)
{
    const auto transform = painter.deviceTransform();
    QRectF pixels = transform.mapRect(rect).toRect();
    switch (edge)
    {
    case Qt::LeftEdge: pixels.setWidth(3); break;
    case Qt::RightEdge: pixels.setLeft(pixels.right() - 3); break;
    case Qt::TopEdge: pixels.setHeight(3); break;
    case Qt::BottomEdge: pixels.setTop(pixels.bottom() - 3); break;
    }
    painter.fillRect(transform.inverted().mapRect(pixels), color);
}

Accent accentPreference()
{
    return QSettings().value("appearance/accent", "navi").toString() == "orange" ? Accent::Orange : Accent::Navi;
}
QColor accentSwatch(Accent accent, bool darkTheme)
{
    if (accent == Accent::Orange)
        return darkTheme ? QColor("#f78166") : QColor("#b95039");
    return darkTheme ? QColor("#6fa7e6") : QColor("#0063de");
}
QColor accentColor()
{
    return qApp->palette().color(QPalette::Accent);
}
QColor inactiveStripeColor()
{
    // On white, the secondary text colour is almost as dark as the accent.
    return dark() ? muted() : border();
}
void setAccentPreference(Accent accent)
{
    QSettings().setValue("appearance/accent", accent == Accent::Orange ? "orange" : "navi");
    auto palette = qApp->palette();
    palette.setColor(QPalette::Accent, accentSwatch(accent, dark()));
    qApp->setPalette(palette);
    for (auto* widget : QApplication::allWidgets())
        if (widget->isVisible())
            widget->update();
}
QColor paper()
{
    return qApp->palette().color(QPalette::Base);
}
QColor selection()
{
    return dark() ? QColor("#3c3c3c") : QColor("#dedede");
}
void applyTheme(const QString& preference)
{
    QApplication::setEffectEnabled(Qt::UI_AnimateCombo, false);
    auto hints = qApp->styleHints();
    hints->setColorScheme(preference == "dark"    ? Qt::ColorScheme::Dark
                          : preference == "light" ? Qt::ColorScheme::Light
                                                  : Qt::ColorScheme::Unknown);
    const bool useDark = preference == "dark" || (preference != "light" && hints->colorScheme() == Qt::ColorScheme::Dark);
    QPalette p;
    const QColor base = useDark ? QColor("#242424") : QColor("#ffffff"),
                 surface = useDark ? QColor("#1b1b1b") : QColor("#f2f2f2");
    const QColor text = useDark ? QColor("#eeeeee") : QColor("#222222");
    p.setColor(QPalette::Window, surface);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, surface);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Accent, accentSwatch(accentPreference(), useDark));
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, base);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::Highlight, useDark ? QColor("#555555") : QColor("#d5d5d5"));
    p.setColor(QPalette::HighlightedText, text);
    p.setColor(QPalette::ToolTipBase, base);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::Disabled, QPalette::Text, useDark ? QColor("#777777") : QColor("#999999"));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, p.color(QPalette::Disabled, QPalette::Text));
    qApp->setPalette(p);
    installControlFrames();
    applyWidgetStyleSheet(interfaceFontSize());
    QSettings().setValue("appearance/theme", preference);
}
int interfaceFontSize()
{
    const int points = QSettings().value("appearance/fontSize", SmallText).toInt();
    return points >= SmallText && points <= LargeText ? points : SmallText;
}
void setInterfaceFontSize(int points)
{
    if (points < SmallText || points > LargeText)
        return;
    QSettings().setValue("appearance/fontSize", points);
    applyWidgetStyleSheet(points);
}
namespace
{
void applyWidgetStyleSheet(int points)
{
    const bool useDark = dark();
    // Resolve the fallback once, before the two hidden NC editors are polished.
    const auto ncFont = QFontDatabase::hasFamily("Cascadia Mono") ? "Cascadia Mono" : "Consolas";
    qApp->setStyleSheet(QString(R"(
        QWidget { font-family: "Segoe UI"; font-size: %14pt; }
        pf--ui--PartCanvas, pf--ui--ProfileSection, pf--ui--ProcessDiagram, pf--ui--TrajectoryCanvas { font-size: 10pt; }
        QLineEdit, QComboBox, QAbstractSpinBox { padding: 3px 5px; border: 1px solid transparent; border-radius: 0; background: %2; color: %3; }
        QLineEdit[dimensionInput="true"] { border: none; padding: 3px; }
        QAbstractSpinBox QLineEdit, QComboBox QLineEdit { padding: 0; border: none; background: transparent; }
        QAbstractSpinBox::up-button, QAbstractSpinBox::down-button { border: none; width: 18px; }
        QAbstractSpinBox::up-button:hover, QAbstractSpinBox::down-button:hover { background: %5; }
        QAbstractSpinBox::up-arrow, QAbstractSpinBox::down-arrow { image: none; width: 0; height: 0; }
        QLineEdit[preset="true"] { color: %6; }
        QLineEdit[preset="true"]:focus { color: %3; }
        QComboBox { combobox-popup: 0; padding-right: 25px; }
QComboBox#controller { padding-right: 4px; }
        QComboBox:enabled:!editable:hover { background: %5; }
        QComboBox#profileCutTool:disabled { color: %6; }
        QLabel[toolHeading="true"] { color: %6; font-weight: 600; }
        QComboBox::drop-down { border: none; width: 22px; }
        QComboBox::down-arrow { image: none; width: 0; height: 0; }
        QPushButton, QToolButton { padding: 5px 10px; border: 1px solid transparent; border-radius: %13px; background: %2; color: %3; }
        QPushButton:enabled:hover, QToolButton:enabled:hover, QToolButton:checked { background: %5; }
        QPushButton:disabled { color: %6; }
        QPushButton[disclosure="true"] { padding-right: 24px; }
        QPushButton[disclosure="true"]::menu-indicator { image: none; width: 0; height: 0; }
        QToolButton[navHeading="true"] { font-size: %16pt; font-weight: 700; }
        QToolButton[flatSelection="true"] { border: none; border-radius: 0; padding: 4px 8px; background: transparent; }
        QToolButton[stockGroup="true"] { padding: 4px 4px 4px 0; font-weight: 600; }
        QToolButton[stockGroup="true"]:hover, QToolButton[stockGroup="true"]:focus { background: %5; }
        QToolButton#fileMenuButton { border: none; border-radius: 0; padding: 0; background: transparent; }
        QPushButton#export { background: %7; color: %8; border: none; padding: 4px 8px; }
        QPushButton#export:disabled { background: %1; color: %6; }
        QScrollArea, QStackedWidget { border: none; background: transparent; }
        QListWidget { border: none; padding: 6px; background: transparent; }
        QListWidget::item { padding: 7px 10px; border-radius: %13px; }
        QListWidget::item:selected { background: %5; color: %3; }
        QHeaderView::section { background: %9; padding: 8px; border: none; border-bottom: 1px solid %1; color: %6; }
        QTableView { border: none; gridline-color: %1; background: %2; }
        QTableView::item { padding: 5px; }
        QTableWidget#cutPreviewPass::item { padding: 3px; }
        QTableWidget#cutPreviewPass QHeaderView::section { padding: 8px 4px; }
        QWidget#cardToolbar QPushButton { padding: 3px 8px; }
        QPushButton[toolbarAction="true"], QToolButton#returnToSection {
            padding: 3px 7px; background: transparent; border: none; border-radius: 0;
        }
        QPushButton[toolbarAction="true"]:enabled:hover, QToolButton#returnToSection:hover { background: %5; }
        QWidget#cardToolbar QPushButton#cardZoom { padding: 3px 24px 3px 7px; color: %6; }
        QWidget#cardToolbar QPushButton#cardZoom:hover { color: %3; }
        QToolButton#lengthStepToggle, QToolButton#dimensionToleranceToggle {
            border: none; background: %2; padding: 0; color: %3; font-weight: 600;
        }
        QToolButton#lengthStepToggle:hover, QToolButton#dimensionToleranceToggle:hover,
        QToolButton#lengthStepToggle:checked, QToolButton#dimensionToleranceToggle:checked { background: %5; }
QLineEdit#cardZoomInput { padding: 1px 3px; }
QTableWidget#cardRows::item { border-bottom: 1px solid %1; }
QTableWidget#cardRows QHeaderView::section { padding: 4px 8px; }
        QTableWidget#profileToolLibrary { selection-background-color: %5; selection-color: %3; }
        QTableWidget#profileToolLibrary QHeaderView::section,
        QTableWidget#standardToolLibrary QHeaderView::section,
        QTableWidget#toolSurfaces QHeaderView::section { padding: 4px 5px; }
        QTableWidget#toolSurfaces::item { padding: 1px 2px; }
        QToolButton#toolProgramFrame { border: none; padding: 1px 2px; background: transparent; }
        QToolButton#toolProgramFrame:hover, QToolButton#toolProgramFrame:focus { background: %5; color: %7; }
        QTableWidget#standardToolLibrary::item, QTableWidget#profileToolLibrary::item { padding: 3px 5px; }
        QTableWidget#profileToolLibrary::item:selected { background: %5; color: %3; }
        QTableWidget#profileToolLibrary *[toolCell="true"] { background: %5; border: 0; padding: 0 6px; }
        QTableWidget#profileToolLibrary QLineEdit#profileToolName { padding: 0 4px; }
        QTableWidget#profileToolLibrary *[toolCell="true"]:focus { background: %2; }
        QTreeWidget#projectTools { border: none; margin: 6px 14px; background: %9; }
        QTreeWidget#projectTools QHeaderView::section { padding: 4px 5px; }
        QTreeWidget#projectTools::item { padding: 4px 5px; }
        QTreeWidget#projectTools::item:selected, QTreeWidget#projectTools::item:hover { background: %5; color: %3; }
        QTreeWidget#machiningTree { border: none; background: %9; outline: none; }
        QTreeWidget#machiningTree::item { padding: 3px 2px; }
        QTreeWidget#machiningTree::item:selected { background: %5; color: %3; }
        QToolButton#openToolBlock:disabled { color: %6; }
        QPushButton[toolAction="true"] { padding: 0; border: none; background: transparent; }
        QPushButton[toolAction="true"]:hover, QPushButton[toolAction="true"]:focus { background: %5; }
        QPushButton[toolAction="true"]::menu-indicator { image: none; width: 0; }
        QPlainTextEdit { border: none; background: %2; color: %3; }
        QPlainTextEdit#ncCode, QPlainTextEdit#cardFrames { font-family: "%17"; }
        QPlainTextEdit#ncCode { background: %9; }
        QMenu { padding: 2px; border: 1px solid %1; background: %2; }
        QMenu::item { padding: 4px 12px; }
        QMenu::separator { height: 1px; margin: 3px 6px; background: %1; }
        QMenu#viewOptions::item { padding: 4px 10px 4px 6px; }
        QMenu#trajectoryFilterMenu::item { padding: 5px 36px 5px 6px; }
        QMenu#trajectoryFilterMenu::item:disabled { color: %6; }
        QMenu::item:selected { background: %5; }
        QToolButton#fileMenuButton QMenu { padding: 3px; }
        QToolButton#fileMenuButton QMenu::item { padding: 4px 16px; }
        QToolButton#fileMenuButton QMenu#settingsMenu::item { padding-right: 28px; }
        QToolButton#fileMenuButton QMenu#accentMenu::item { padding-right: 36px; }
        QToolButton#fileMenuButton QMenu::item:disabled { color: %6; }
        QToolButton#fileMenuButton QMenu::separator { height: 1px; margin: 3px 5px; background: %1; }
        QToolTip { border: 1px solid %1; padding: 5px; background-color: %2; color: %3; }
        QFrame#stepDropArea {
            margin: 8px; border: 1px solid transparent; border-radius: %13px;
            background-color: %12;
        }
        QWidget#partPreparation { border-bottom: 1px solid %1; }
        QLabel#stepDropTitle { color: %3; font-size: %15pt; font-weight: 600; }
        QLabel#stepDropFile { color: %6; }
        QLabel#gradeTitle { font-weight: 600; }
        QLabel#dimensionListTitle { color: %6; }
        QWidget#partParameters QMenu { padding: 2px; }
        QWidget#partParameters QMenu::item { padding: 4px 8px; }
        QLineEdit#surfaceNameEdit { padding: 2px; }
        QTreeWidget#profileChamferEdges { background: %9; }
        QTreeWidget#profileChamferEdges::item { padding: 6px 8px; }
        QTreeWidget#profileChamferEdges::item:selected { background: %9; color: %3; }
        QTreeWidget#profileChamferEdges::item:hover:!selected { background: %5; }
        QTableWidget#standardTolerance { background: transparent; selection-background-color: transparent; }
        QTableWidget#standardTolerance QScrollBar:vertical { background: transparent; width: 9px; }
        QTableWidget#standardTolerance QScrollBar::handle:vertical { border: none; margin: 0 2px; border-radius: %13px; }
        QListWidget#profileSections, QListWidget#processSections { padding: 4px; }
        QListWidget#profileSections,
        QListWidget#processSections, QStackedWidget#processParameters { border: none; }
        QListWidget#profileSurfaces, QListWidget#additionPosition { padding: 0; }
        QListWidget#additionPosition::item { padding: 0; }
        QWidget#partParameters { background: %9; }
        QAbstractScrollArea::corner { background: %9; border: none; }
        QScrollBar:vertical { background: %9; width: 12px; margin: 0; }
        QScrollBar:horizontal { background: %9; height: 12px; margin: 0; }
        QScrollBar::handle { background: %10; border: 2px solid %9; border-radius: %13px; }
        QScrollBar::handle:vertical { min-height: 28px; }
        QScrollBar::handle:horizontal { min-width: 28px; }
        QScrollBar::handle:hover { background: %6; }
        QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
        QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
        QWidget#trajectoryPanel { background: %2; }
        QToolButton#sidebarToggle { border-radius: 0; border: none; padding: 3px; background: transparent; }
        QToolButton#sidebarToggle:hover { background: %5; }
        QPushButton#validationStatus { border: none; background: transparent; text-align: left; padding: 2px 8px; }
        QPushButton#validationStatus[error="true"] { color: %11; }
        QToolButton#statusDetailsToggle { border: none; border-radius: 0; background: transparent; padding: 0; }
        QToolButton#statusDetailsToggle:hover, QToolButton#statusDetailsToggle:focus,
        QToolButton#statusDetailsToggle:checked { background: %5; }
        QFrame#statusDetails { border: none; background: %2; }
        QTableWidget#statusDetailsTable::item { padding: 2px 3px; }
    )")
                            .arg(border().name(), paper().name(), ink().name(),
                                 selection().name(), muted().name(),
                                 useDark ? "#dddddd" : "#353535", useDark ? "#1b1b1b" : "#ffffff",
                                 qApp->palette().color(QPalette::Window).name(),
                                 useDark ? "#858585" : "#929292", useDark ? "#e69e9e" : "#a34343",
                                 useDark ? "rgba(27,27,27,220)" : "rgba(242,242,242,220)", QString::number(ControlCornerRadius),
                                 QString::number(points), QString::number(points + 5), QString::number(points + 1), ncFont));
}
} // namespace
} // namespace pf::ui
