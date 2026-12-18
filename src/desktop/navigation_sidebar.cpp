#include "navigation_sidebar.h"
#include "controls.h"
#include "dimension_panel.h"
#include "theme.h"
#include <QBoxLayout>
#include <QEvent>
#include <QGridLayout>
#include <QHoverEvent>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>

namespace pf::ui
{
namespace
{
constexpr int FileTextInset = 5;
constexpr int HeadingInset = 28;
constexpr int ChildInset = 40;

QRect disclosureRect(const QWidget* row)
{
    return {0, 0, HeadingInset, row->height()};
}

// The same silhouettes identify sections with or without captions.
enum class SectionIcon { None, Sizes, Stock, Tools, Machining, Code, Route, Operation, Details, Expand, Collapse };

void drawSectionIcon(QPainter& p, QPointF center, SectionIcon icon, int side, bool highlightArrow = false)
{
    p.save();
    const auto ink = p.pen().color();
    // Work on a 16-unit square. Snap stroke centres and widths separately so
    // adjacent lines stay equally heavy at 125% and 150% display scaling.
    const auto device = p.deviceTransform();
    const auto pixels = std::max(1, qRound(side * device.m11()));
    const auto topLeft = device.map(center) - QPointF(pixels / 2., pixels / 2.);
    p.translate(device.inverted().map(QPointF(topLeft.toPoint())));
    const qreal unit = pixels / 16.;
    p.scale(unit / device.m11(), unit / device.m11());
    const int width = std::max(1, qRound(1.2 * unit));
    const auto grid = [=](qreal v) { return (width / 2. + qRound(v * (pixels - width) / 16.)) / unit; };
    const auto pt = [grid](qreal x, qreal y) { return QPointF(grid(x), grid(y)); };
    const auto line = [&](qreal x1, qreal y1, qreal x2, qreal y2) {
        p.drawLine(pt(x1, y1), pt(x2, y2));
    };
    const auto node = [&](qreal x, qreal y) {
        const int size = qRound(unit * 3.5);
        const auto corner = [&](qreal v) { return qRound(grid(v) * unit - size / 2.) / unit; };
        p.fillRect(QRectF(corner(x), corner(y), size / unit, size / unit), ink);
    };
    const auto solid = [&](const QPolygonF& points) {
        QPainterPath shape;
        shape.addPolygon(points);
        p.fillPath(shape, ink);
    };
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(ink, width / unit, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
    switch (icon)
    {
    case SectionIcon::Sizes:
        line(0, 1, 0, 15);
        line(16, 1, 16, 15);
        line(4, 8, 12, 8);
        solid({{0, grid(8)}, {5.4, grid(8) - 2.6}, {5.4, grid(8) + 2.6}});
        solid({{16, grid(8)}, {10.6, grid(8) - 2.6}, {10.6, grid(8) + 2.6}});
        break;
    case SectionIcon::Stock:
    {
        const QRectF back(pt(0, 2), pt(7, 14));
        const QRectF end(pt(9, 2), pt(16, 14));
        QPainterPath bar;
        bar.moveTo(end.center().x(), end.top());
        bar.arcTo(back, 90, 180);
        bar.lineTo(end.center().x(), end.bottom());
        p.drawPath(bar);
        p.drawEllipse(end);
        break;
    }
    case SectionIcon::Machining:
        p.drawPolygon(QPolygonF{pt(0, 3), pt(7, 3), pt(7, 7), pt(16, 7),
                                pt(16, 12), pt(7, 12), pt(7, 16), pt(0, 16)});
        line(7, 7, 7, 12);
        solid({{9, 0}, {16, 0}, {9, 5.5}});
        break;
    case SectionIcon::Tools:
    {
        p.drawPolyline(QPolygonF{pt(2, 5), pt(2, 1), pt(7, 1), pt(10, 3), pt(16, 3),
                                 pt(16, 11), pt(11, 11), pt(10, 12)});
        QPainterPath insert;
        insert.addPolygon(QPolygonF{{0, 15}, {1, 7.5}, {8.2, 6.7}, {7.3, 14}});
        insert.addEllipse(QPointF(4.1, 10.9), 1.5, 1.5);
        p.fillPath(insert, ink);
        break;
    }
    case SectionIcon::Code:
        line(0, 1, 8, 1);
        line(0, 5, 6, 5);
        line(0, 9, 3, 9);
        p.drawPolyline(QPolygonF{pt(2, 14), pt(8, 14), pt(14, 8), pt(14, 2)});
        node(2, 14);
        node(14, 2);
        break;
    case SectionIcon::Route:
        line(2, 2, 2, 14);
        for (const int y : {2, 8, 14})
        {
            node(2, y);
            line(7, y, y == 14 ? 12 : 16, y);
        }
        break;
    case SectionIcon::Operation:
        p.drawRect(QRectF(pt(0, 1), pt(16, 15)));
        line(0, 5, 16, 5);
        line(0, 10, 16, 10);
        line(5, 5, 5, 15);
        break;
    case SectionIcon::Details:
        p.drawPolygon(QPolygonF{pt(2, 0), pt(10, 0), pt(15, 5), pt(15, 16), pt(2, 16)});
        solid({pt(10, 0), pt(10, 5), pt(15, 5)});
        line(5, 8, 12, 8);
        line(5, 12, 10, 12);
        break;
    case SectionIcon::Expand:
    case SectionIcon::Collapse:
        p.drawRect(QRectF(pt(0, 1), pt(16, 15)));
        p.fillRect(QRectF(pt(0, 1), pt(4, 15)), ink);
        p.setPen(QPen(highlightArrow ? accentColor() : ink, 1.6, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
        if (icon == SectionIcon::Expand)
            p.drawPolyline(QPolygonF{{8, 5}, {11, 8}, {8, 11}});
        else
            p.drawPolyline(QPolygonF{{11, 5}, {8, 8}, {11, 11}});
        break;
    case SectionIcon::None:
        break;
    }
    p.restore();
}

// The divider and row indicators stay above the scrolling navigation content.
class NavigationEdge final : public QWidget
{
  public:
    NavigationEdge(QScrollArea* tree, QVBoxLayout* rows, QWidget* parent)
        : QWidget(parent), viewport(tree->viewport()), rows(rows)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        viewport->setAttribute(Qt::WA_Hover);
        viewport->installEventFilter(this);
        connect(tree->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { refreshRows(); });
    }

    bool eventFilter(QObject* object, QEvent* e) override
    {
        if (object == viewport && (e->type() == QEvent::HoverEnter || e->type() == QEvent::HoverMove))
            pointer = static_cast<QHoverEvent*>(e)->position().toPoint();
        else if (object == viewport && (e->type() == QEvent::HoverLeave || e->type() == QEvent::Hide ||
                                        e->type() == QEvent::WindowDeactivate))
            pointer = {-1, -1};
        else if (e->type() != QEvent::Move && e->type() != QEvent::Resize &&
                 e->type() != QEvent::Show && e->type() != QEvent::Hide)
            return false;
        refreshRows();
        return false;
    }

  protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const qreal pixel = 1. / p.deviceTransform().m11();
        const qreal dividerX = width() - pixel;
        p.fillRect(QRectF(dividerX, 0, pixel, height()), border());
        const auto relativeY = [this](const QWidget* row) { return row->mapTo(parentWidget(), QPoint()).y(); };
        p.setClipRect(0, relativeY(viewport), width(), viewport->height());
        for (int i = 0; i < rows->count(); ++i)
        {
            const auto* item = rows->itemAt(i)->widget();
            if (!item || !item->isVisible())
                continue;
            const bool current = item->property("currentLocation").toBool();
            if (!current)
                continue;
            const QRect row(0, relativeY(item), width(), item->height());
            paintStateStripe(p, rowIndicatorRect(row), Qt::LeftEdge, accentColor());
        }
    }

  private:
    QWidget* viewport;
    QVBoxLayout* rows;
    QPoint pointer{-1, -1};
    QPointer<QWidget> hovered;

    void refreshRows()
    {
        // Showing or hiding a group can move another row under a stationary pointer.
        auto* row = qobject_cast<QToolButton*>(viewport->childAt(pointer));
        if (row && !row->property("navigationItem").toBool())
            row = nullptr;
        if (row && row->property("navHeading").toBool() &&
            !disclosureRect(row).contains(row->mapFrom(viewport, pointer)))
            row = nullptr;
        if (hovered != row)
        {
            if (hovered)
            {
                hovered->setProperty("navigationHover", false);
                if (hovered->property("navHeading").toBool())
                    hovered->unsetCursor();
                hovered->update();
            }
            hovered = row;
            if (row)
            {
                row->setProperty("navigationHover", true);
                if (row->isEnabled() && row->property("navHeading").toBool())
                    row->setCursor(Qt::PointingHandCursor);
                row->update();
            }
        }
        update(QRect(StateStripeGap, 0, 3, height()));
    }
};

class SidebarToggle final : public QToolButton
{
  public:
    using QToolButton::QToolButton;

  protected:
    void paintEvent(QPaintEvent* event) override
    {
        QToolButton::paintEvent(event);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(palette().color(QPalette::ButtonText));
        drawSectionIcon(p, {width() / 2., height() / 2.}, isChecked() ? SectionIcon::Expand : SectionIcon::Collapse, 16,
                        isEnabled() && (underMouse() || isDown()));
    }
};

class FileMenuButton final : public QToolButton
{
  public:
    using QToolButton::QToolButton;

    QSize sizeHint() const override
    {
        return {fontMetrics().horizontalAdvance(text()) + 2 * FileTextInset, SidebarControlSize};
    }

  protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const bool active = underMouse() || isDown() || (menu() && menu()->isVisible());
        p.fillRect(rect(), active ? selection() : dark() ? QColor("#232323") : QColor("#eaeaea"));
        p.setPen(palette().color(QPalette::ButtonText));
        p.drawText(rect(), Qt::AlignCenter | Qt::TextSingleLine, text());
        if (hasFocus() && window()->testAttribute(Qt::WA_KeyboardFocusChange))
        {
            p.setPen(muted());
            p.drawRect(rect().adjusted(0, 0, -1, -1));
        }
    }
};

class NavButton final : public QToolButton
{
  public:
    NavButton(const QString& name, bool heading, QWidget* parent) : QToolButton(parent), heading(heading)
    {
        setText(name);
        setCheckable(true);
        setProperty("navigationItem", true);
        setProperty("navHeading", heading);
        setFocusPolicy(heading ? Qt::TabFocus : Qt::StrongFocus);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    }
    SectionIcon icon = SectionIcon::None;
    void setCompact(bool value, int availableHeight = 28)
    {
        compact = value;
        setProperty("compactTab", value);
        setToolTip(value ? (heading || accessibleName().isEmpty() ? text() : accessibleName()) : QString{});
        const int rowHeight = std::clamp(availableHeight, fontMetrics().height() + 2,
                                         std::max(28, fontMetrics().height() + 2));
        setFixedHeight(compact ? std::clamp(availableHeight, 24, 34) : rowHeight);
        update();
    }
    void setDisclosure(Qt::ArrowType arrow)
    {
        if (arrowType() == arrow)
            return;
        setArrowType(arrow);
        setAccessibleDescription(arrow == Qt::DownArrow || arrow == Qt::LeftArrow ? tr("Список раскрыт")
                                 : arrow == Qt::RightArrow ? tr("Список свёрнут") : QString());
    }

  protected:
    bool hitButton(const QPoint& pos) const override
    {
        // Keep Tab/Space activation, but only the chevron can fold a group with the mouse.
        return heading && isCheckable() ? disclosureRect(this).contains(pos) : QToolButton::hitButton(pos);
    }
    void nextCheckState() override
    {
        if (heading)
            QToolButton::nextCheckState();
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const auto background = parentWidget()->palette().color(QPalette::Window);
        p.fillRect(rect(), background);
        const bool hot = isEnabled() && property("navigationHover").toBool();
        if (hot)
            p.fillRect(heading && isCheckable() ? disclosureRect(this) : rect(), selection());
        p.setRenderHint(QPainter::Antialiasing);
        const auto color = palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled, QPalette::ButtonText);
        p.setPen(color);
        if (hasFocus() && window()->testAttribute(Qt::WA_KeyboardFocusChange))
        {
            p.setBrush(Qt::NoBrush);
            p.drawRect(rect().adjusted(4, 2, -4, -2));
        }
        const auto arrow = arrowType();
        const int inset = heading && isCheckable() ? HeadingInset : ChildInset;
        if (arrow != Qt::NoArrow)
        {
            paintDisclosureArrow(p, QRectF(disclosureRect(this)).center(), arrow == Qt::RightArrow ? -90 : 0,
                                 isEnabled() ? muted() : color, hot);
        }
        if (icon != SectionIcon::None)
        {
            p.save();
            if (!property("currentLocation").toBool() && !property("navigationHover").toBool())
                p.setPen(muted());
            const int side = compact ? std::min(20, height() - 6) : 14;
            drawSectionIcon(p, {compact ? width() / 2. : 22., height() / 2.}, icon, side);
            p.restore();
            if (compact)
                return;
        }
        p.setPen(heading && isCheckable() && !property("currentLocation").toBool() ? muted() : color);
        p.drawText(rect().adjusted(inset, 0, -7, 0),
                   Qt::AlignLeft | Qt::AlignVCenter, text());
    }

  private:
    bool heading, compact = false;
};
} // namespace


NavigationSidebar::NavigationSidebar(QWidget* parent) : QWidget(parent)
{
    setObjectName("navigationSidebar");
    setAttribute(Qt::WA_StyledBackground);
    grid = new QGridLayout(this);
    grid->setContentsMargins(0, 0, 1, 0);
    grid->setSpacing(0);
    top = new QBoxLayout(QBoxLayout::LeftToRight);
    top->setContentsMargins(SidebarControlInset, SidebarControlInset, SidebarControlInset, SidebarControlInset);
    top->setSpacing(SidebarControlInset);
    fileButton = new FileMenuButton(this);
    fileButton->setText("Файл");
    fileButton->setObjectName("fileMenuButton");
    fileButton->setFixedHeight(SidebarControlSize);
    fileButton->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    toggle = new SidebarToggle(this);
    toggle->setObjectName("sidebarToggle");
    toggle->setFocusPolicy(Qt::TabFocus);
    toggle->setCheckable(true);
    toggle->setFixedSize(SidebarControlSize, SidebarControlSize);
    top->addWidget(toggle, 0, Qt::AlignCenter);
    top->addWidget(fileButton, 1);
    backButton = new QToolButton(this);
    backButton->setObjectName("returnToSection");
    backButton->setProperty("toolbarAction", true);
    backButton->setCursor(Qt::PointingHandCursor);
    backButton->setFixedHeight(SidebarControlSize);
    backButton->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    backButton->hide();
    connect(toggle, &QToolButton::clicked, this, [this] { setCompact(!compact); });
    grid->addLayout(top, 0, 0);
    separator = new QWidget(this);
    separator->setObjectName("navigationSeparator");
    separator->setAttribute(Qt::WA_StyledBackground);
    separator->setFixedHeight(1);
    addPanelDivider(separator, Qt::BottomEdge);
    grid->addWidget(separator, 1, 0);

    navigation = new QScrollArea(this);
    navigation->setFocusPolicy(Qt::TabFocus);
    navigation->setFrameShape(QFrame::NoFrame);
    navigation->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    navigation->setWidgetResizable(true);
    navigation->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* tree = new QWidget;
    rows = new QVBoxLayout(tree);
    rows->setContentsMargins(0, 3, 0, 3);
    rows->setSpacing(0);
    edge = new NavigationEdge(navigation, rows, this);
    const QStringList names = {"Деталь", "Технология", "Код и траектория", "Документация"};
    const QVector<QStringList> children = {{"Размеры"},
                                           {"Заготовка", "Инструменты", "Обработка"}, {},
                                           {"Маршрутная", "Операционная", "Реквизиты"}};
    for (int i = 0; i < names.size(); ++i)
    {
        if (i == Technology || i == Documents)
        {
            auto* gap = new QWidget(tree);
            auto* layout = new QVBoxLayout(gap);
            layout->setContentsMargins(0, 5, 0, 5);
            auto* line = new QWidget(gap);
            line->setFixedHeight(1);
            line->setFixedWidth(20);
            addPanelDivider(line, Qt::BottomEdge);
            layout->addWidget(line, 0, Qt::AlignHCenter);
            gap->setFixedHeight(11);
            gap->setObjectName("navigationGroupDivider");
            rows->addWidget(gap);
            groupLines.append(gap);
        }
        auto* button = new NavButton(names[i], true, tree);
        button->setCheckable(i != Programs);
        if (i == Programs)
        {
            button->icon = SectionIcon::Code;
            button->setProperty("navHeading", false);
        }
        button->setChecked(i != Programs);
        button->setObjectName("page_" + QString::number(i));
        const auto group = static_cast<Group>(i);
        if (group == Programs)
            button->setAccessibleName(tr("Управляющая программа"));
        button->installEventFilter(edge);
        rows->addWidget(button);
        pageButtons.append(button);
        if (group == Programs)
            connect(button, &QToolButton::clicked, this, [this] { Q_EMIT sectionRequested(Programs, 0); });
        else
            connect(button, &QToolButton::clicked, this, &NavigationSidebar::arrange);
        sections.append(QVector<QToolButton*>{});
        for (const auto& text : children[i])
            addSection(group, text);
        // Keep stable section IDs while placing the machining plan next to the stock.
        if (group == Technology)
            rows->insertWidget(rows->indexOf(sections[group][1]), sections[group][2]);
    }
    rows->addStretch();
    navigation->setWidget(tree);
    navigation->viewport()->installEventFilter(this);
    connect(navigation->verticalScrollBar(), &QScrollBar::rangeChanged, this, &NavigationSidebar::arrange,
            Qt::QueuedConnection);
    grid->addWidget(navigation, 2, 0);
    dimensions = new QStackedWidget(parent);
    dimensions->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Ignored);
    dimensions->layout()->setSizeConstraint(QLayout::SetNoConstraint);
    dimensions->setObjectName("dimensionHost");
    expandDimensions = makePanelArrow(parent, "showDimensions", tr("Показать размеры"), Qt::RightArrow);
    expandDimensions->setFixedSize(expandDimensions->size() + QSize(2 * PanelInset, 2 * PanelInset));
    connect(expandDimensions, &QToolButton::clicked, this, [this] { showDimensions(true); });
    grid->setRowStretch(2, 1);
    arrange();
}

void NavigationSidebar::addSection(Group group, const QString& text)
{
    const int index = int(sections[group].size());
    auto* child = new NavButton(text, false, rows->parentWidget());
    child->setObjectName(QString("section_%1_%2").arg(group).arg(index));
    static const QVector<QVector<SectionIcon>> icons = {
        {SectionIcon::Sizes},
        {SectionIcon::Stock, SectionIcon::Tools, SectionIcon::Machining}, {},
        {SectionIcon::Route, SectionIcon::Operation, SectionIcon::Details}};
    child->icon = icons[group][index];
    if (group == Technology && index == 0)
        child->setAccessibleName("Заготовка и закрепление");
    else if (group == Documents && index < 2)
        child->setAccessibleName(text + " карта");
    child->installEventFilter(edge);
    rows->addWidget(child);
    sections[group].append(child);
    connect(child, &QToolButton::clicked, this, [this, group, index]
    {
        if (group != Part || index != 0)
        {
            Q_EMIT sectionRequested(group, index);
            return;
        }
        const bool open = currentPage != Part || currentSection != 0 || !dimensionsOpen;
        if (currentPage != Part || currentSection != 0)
            Q_EMIT sectionRequested(Part, index);
        showDimensions(open);
    });
}

void NavigationSidebar::setReturnSection(int section)
{
    const QStringList titles = {tr("Назад к УП"), tr("К заготовке"), tr("К инструментам"), tr("К обработке")};
    const auto title = returnTitle = titles.value(section);
    backButton->setAccessibleName(title);
    backButton->setToolTip(title + " (Alt+←)");
    backButton->setText("←  " + title);
    backButton->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Left));
    backButton->setVisible(editable && !title.isEmpty());
}

void NavigationSidebar::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() == QEvent::FontChange)
        // The labels receive their own font changes after the sidebar.
        QTimer::singleShot(0, this, &NavigationSidebar::arrange);
}
void NavigationSidebar::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    edge->setGeometry(rect());
    edge->raise();
}
bool NavigationSidebar::eventFilter(QObject* object, QEvent* event)
{
    if (object == navigation->viewport() && (event->type() == QEvent::Resize || event->type() == QEvent::Show))
        QTimer::singleShot(0, this, &NavigationSidebar::arrange);
    return QWidget::eventFilter(object, event);
}
void NavigationSidebar::setDocumentState(bool open, bool enabled)
{
    if (documentOpen == open && editable == enabled)
        return;
    documentOpen = open;
    editable = enabled;
    arrange();
}
void NavigationSidebar::mountDimensions(DimensionPanel* panel)
{
    dimensions->addWidget(panel);
    connect(panel, &DimensionPanel::visibilityRequested, this,
            [this, panel](bool visible)
            {
                if (panel == dimensions->currentWidget() && currentPage == Part && editable)
                    showDimensions(visible);
            });
}
void NavigationSidebar::setCurrent(Group page, int section, DimensionPanel* panel)
{
    if (page != Part || section != 0)
        dimensionsOpen = false;
    currentPage = page;
    currentSection = section;
    if (panel && dimensions->indexOf(panel) >= 0)
        dimensions->setCurrentWidget(panel);
    arrange();
}
void NavigationSidebar::setCompact(bool value)
{
    if (compact == value)
        return;
    compact = value;
    arrange();
}
void NavigationSidebar::showDimensions(bool visible)
{
    dimensionsOpen = visible;
    if (!visible)
        if (auto* panel = qobject_cast<DimensionPanel*>(dimensions->currentWidget()))
            panel->closeEditor(false);
    arrange();
}
void NavigationSidebar::fitDimensions()
{
    if (auto* panel = dimensions->currentWidget())
    {
        const int room = window()->width() / 2 - width();
        const int listWidth = std::clamp(room, 248, DimensionPanel::ListWidth);
        panel->setFixedWidth(listWidth);
        dimensions->setFixedWidth(listWidth);
    }
}
void NavigationSidebar::arrange()
{
    const bool rail = compact && editable;
    top->setDirection(rail ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    top->setContentsMargins(rail ? 0 : SidebarIconInset, SidebarControlInset,
                            rail ? 0 : SidebarControlInset, SidebarControlInset);
    separator->setVisible(documentOpen);
    for (auto* line : groupLines)
        line->setVisible(rail);
    toggle->setVisible(editable);
    toggle->setChecked(rail);
    toggle->setAccessibleName(rail ? tr("Развернуть панель") : tr("Свернуть панель"));
    backButton->setVisible(editable && !returnTitle.isEmpty());
    navigation->setVisible(documentOpen);
    // The hidden viewport still has its small construction size. Its scroll
    // range would otherwise paint a scrollbar over the icons on the first frame.
    const bool laidOut = navigation->isVisible();
    navigation->setVerticalScrollBarPolicy(laidOut ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    const bool showCode = rail || pageButtons[Technology]->isChecked();
    int visibleRows = rail ? 1 : int(pageButtons.size()) - int(!showCode);
    for (int i = 0; i < pageButtons.size(); ++i)
        if (editable && (rail || pageButtons[i]->isChecked()))
            visibleRows += int(sections[i].size());
    const int gaps = rail ? int(groupLines.size()) * 11 : 0;
    const int rowHeight = laidOut ? (navigation->viewport()->height() - 6 - gaps) / std::max(1, visibleRows)
                                  : SidebarBandHeight;
    for (int i = 0; i < pageButtons.size(); ++i)
    {
        auto* heading = static_cast<NavButton*>(pageButtons[i]);
        const bool current = i == currentPage;
        const bool hasChildren = !sections[i].isEmpty();
        const bool expanded = editable && (rail || heading->isChecked());
        const bool showChildren = expanded && hasChildren;
        heading->setDisclosure(rail || !hasChildren ? Qt::NoArrow : expanded ? Qt::DownArrow : Qt::RightArrow);
        heading->setCompact(rail && !hasChildren, rowHeight);
        const bool activeGroup = i == Technology && currentPage == Programs && !showCode;
        heading->setProperty("currentLocation", editable && (activeGroup || (current && !showChildren &&
                                                                          (i != Programs || showCode))));
        heading->setVisible(i == Programs ? showCode : !rail || !hasChildren);
        heading->setEnabled(editable);
        for (int j = 0; j < sections[i].size(); ++j)
        {
            auto* button = static_cast<NavButton*>(sections[i][j]);
            button->setCompact(rail, rowHeight);
            button->setProperty("currentLocation", showChildren && current && j == currentSection);
            button->setVisible(showChildren);
            button->setChecked(current && j == currentSection && (i != Part || j != 0 || dimensionsOpen));
            if (i == Part && j == 0)
            {
                const bool onDrawing = current && currentSection == 0;
                button->setDisclosure(Qt::NoArrow);
                button->setToolTip(onDrawing && dimensionsOpen ? tr("Скрыть размеры") : tr("Показать размеры"));
            }
        }
    }
    const bool onDrawing = editable && currentPage == Part && currentSection == 0;
    expandDimensions->setVisible(onDrawing && !dimensionsOpen);

    int openWidth = 0;
    for (auto* page : pageButtons)
        openWidth = std::max(openWidth, page->fontMetrics().horizontalAdvance(page->text()) + (page->isCheckable() ? HeadingInset : ChildInset) + 8);
    int condensed = std::max(SidebarRailWidth, fileButton->sizeHint().width());
    for (const auto& children : sections)
        for (auto* child : children)
        {
            const auto fm = child->fontMetrics();
            openWidth = std::max(openWidth, fm.horizontalAdvance(child->text()) + ChildInset + 8);
        }
    if (laidOut && navigation->verticalScrollBar()->maximum() > 0)
    {
        const int extra = navigation->verticalScrollBar()->sizeHint().width();
        openWidth += extra;
        condensed += extra;
    }
    const int menuWidth = !documentOpen ? 82 : (rail ? condensed : openWidth);
    grid->setColumnMinimumWidth(0, menuWidth);
    grid->setColumnStretch(0, 1);
    setFixedWidth(menuWidth + 1);
    fitDimensions();
    dimensions->setVisible(onDrawing && dimensionsOpen);
    edge->update();
    Q_EMIT layoutChanged();
}
} // namespace pf::ui
