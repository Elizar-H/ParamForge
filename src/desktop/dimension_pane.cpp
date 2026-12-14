#include "dimension_pane.h"
#include "dimension_flyout.h"
#include "controls.h"
#include "core/tolerances.h"
#include "drawing.h"
#include "numeric_edit.h"
#include "theme.h"
#include <QAbstractItemView>
#include <QApplication>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QHeaderView>
#include <QTableWidget>
#include <QPainter>
#include <QSignalBlocker>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QVBoxLayout>
#include <algorithm>

namespace pf::ui
{
namespace
{
constexpr int GradeInset = 10;
constexpr int GradeGap = 5;
constexpr int GradeTail = 9;
constexpr int FieldSpacing = 10;

class GradeTable final : public QTableWidget
{
  public:
    using QTableWidget::QTableWidget;
    QSize sizeHint() const override
    {
        return {QTableWidget::sizeHint().width(), verticalHeader()->length() + 2 * frameWidth()};
    }
};

class DeviationDelegate final : public ItemDelegate
{
  public:
    using ItemDelegate::ItemDelegate;
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const auto cell = option.rect;
        const bool enabled = index.flags().testFlag(Qt::ItemIsEnabled);
        const auto limits = enabled ? index.data(Qt::UserRole + 3).toString() : QStringLiteral("—");
        auto codeFont = option.font;
        codeFont.setWeight(QFont::DemiBold);
        const auto lastGrade = index.siblingAtRow(index.model()->rowCount() - 1);
        const QFontMetrics codeMetrics(codeFont);
        int codeWidth = codeMetrics.horizontalAdvance(lastGrade.data().toString());
        const int valueWidth = option.fontMetrics.horizontalAdvance(limits);
        if (codeWidth + GradeGap + valueWidth + GradeInset > cell.width())
            codeWidth = codeMetrics.horizontalAdvance(index.data().toString());
        const int textWidth = codeWidth + GradeGap + valueWidth;
        const int room = qMax(0, cell.width() - textWidth);
        const int inset = qMin(GradeInset, qMax(0, room - 1));
        const int tail = qMin(GradeTail, room - inset);
        const int tileWidth = qMin(cell.width() - tail, 2 * inset + textWidth);
        const int tileHeight = qMin(cell.height(), option.fontMetrics.height() + 4);
        const QRect tile(cell.x(), cell.y() + (cell.height() - tileHeight) / 2, tileWidth, tileHeight);

        painter->save();
        painter->setClipRect(cell, Qt::IntersectClip);
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        if (enabled && (selected || option.state.testFlag(QStyle::State_MouseOver)))
        {
            if (selected)
                paintStateStripe(*painter, rowIndicatorRect(cell), Qt::LeftEdge, accentColor());
            else
                painter->fillRect(cell, selection());
        }
        if (index.column() + 1 < index.model()->columnCount())
            painter->fillRect(QRectF(cell.right(), cell.y(), 1. / painter->device()->devicePixelRatioF(), cell.height()), border());
        painter->setPen(option.palette.color(enabled ? QPalette::Active : QPalette::Disabled, QPalette::Text));
        painter->save();
        painter->setClipRect(cell.adjusted(0, 0, -tail, 0), Qt::IntersectClip);
        painter->translate(cell.x() + inset, cell.center().y() + .5);
        QRectF textArea(0, -cell.height() / 2., textWidth, cell.height());
        painter->setFont(codeFont);
        painter->drawText(textArea, Qt::AlignLeft | Qt::AlignVCenter, index.data().toString());
        painter->setFont(option.font);
        textArea.setLeft(codeWidth + GradeGap);
        painter->drawText(textArea, Qt::AlignLeft | Qt::AlignVCenter, limits);
        painter->restore();
        paintKeyboardFocus(painter, option, tile);
        painter->restore();
    }
};
} // namespace
DimensionPane::DimensionPane(const Dimension& d, const Parameters& p, QWidget* parent) : QFrame(parent), descriptor(d)
{
    setObjectName("dimensionPane");
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(5);
    auto* header = new QHBoxLayout;
    column->addLayout(header);
    header->setContentsMargins(0, 0, 0, 0);
    header->setSpacing(3);
    details = new DimensionFlyout(this);
    details->setObjectName("dimensionTolerancePanel");
    auto* fieldLayout = new QGridLayout(details);
    fieldLayout->setContentsMargins(10, 8, 10, 8);
    fieldLayout->setHorizontalSpacing(FieldSpacing);
    fieldLayout->setVerticalSpacing(5);
    fieldLayout->setColumnStretch(0, 2);
    fieldLayout->setColumnStretch(1, 3);
    fieldLayout->setColumnMinimumWidth(0, fontMetrics().horizontalAdvance(QStringLiteral("−0,00000")) + 16);
    nominal = new NumericEdit(this);
    nominal->setObjectName("parameter_" + d.nominal);
    nominal->setAccessibleName("Номинал");
    nominal->setAlignment(Qt::AlignLeft);
    toleranceToggle = new QToolButton(this);
    toleranceToggle->setObjectName("dimensionToleranceToggle");
    toleranceToggle->setCheckable(true);
    toleranceToggle->setFocusPolicy(Qt::StrongFocus);
    toleranceToggle->installEventFilter(this);
    toleranceToggle->setText(QStringLiteral("±"));
    toleranceToggle->setFixedSize(24, 24);
    toleranceToggle->setProperty("toolbarAction", true);
    toleranceToggle->setAccessibleName("Допуск размера");
    toleranceToggle->setToolTip("Допуск");
    header->addWidget(nominal, 1);
    header->addWidget(toleranceToggle);
    auto* upperTitle = new QLabel(tr("Верхнее отклонение"), details);
    auto* lowerTitle = new QLabel(tr("Нижнее отклонение"), details);
    int fieldRow = 0;
    for (auto* label : {upperTitle, lowerTitle})
    {
        label->setWordWrap(true);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        fieldLayout->addWidget(label, fieldRow++, 1);
    }
    upper = new NumericEdit(this);
    lower = new NumericEdit(this);
    upper->setObjectName("upperDeviation");
    lower->setObjectName("lowerDeviation");
    upper->setAccessibleName("Верхнее отклонение");
    lower->setAccessibleName("Нижнее отклонение");
    upper->setAlignment(Qt::AlignLeft);
    lower->setAlignment(Qt::AlignLeft);
    upper->setToolTip("Верхнее отклонение");
    lower->setToolTip("Нижнее отклонение");
    fieldLayout->addWidget(upper, 0, 0);
    fieldLayout->addWidget(lower, 1, 0);
    for (auto input : {nominal, upper, lower})
    {
        input->setProperty("dimensionInput", true);
        input->selectOnFocus = true;
        input->setCursor(Qt::IBeamCursor);
        input->setMinimumWidth(0);
        input->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        input->setFocusPolicy(Qt::StrongFocus);
        input->installEventFilter(this);
    }
    setFocusProxy(nominal);
    standards = new GradeTable(11, int(d.positions.size()), details);
    fieldLayout->addWidget(standards, 3, 0, 1, 2);
    standards->setFrameShape(QFrame::NoFrame);
    standards->setObjectName("standardTolerance");
    standards->setAccessibleName("Стандартные отклонения");
    standards->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
    standards->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    standards->setMouseTracking(true);
    standards->viewport()->setAutoFillBackground(false);
    standards->setTabKeyNavigation(false);
    standards->setShowGrid(false);
    standards->setSelectionMode(QAbstractItemView::SingleSelection);
    standards->setEditTriggers(QAbstractItemView::NoEditTriggers);
    auto* columns = standards->horizontalHeader();
    auto* grades = standards->verticalHeader();
    columns->hide();
    grades->hide();
    columns->setSectionResizeMode(QHeaderView::Stretch);
    grades->setSectionResizeMode(QHeaderView::Fixed);
    const int rowHeight = standards->fontMetrics().height() + 6;
    grades->setMinimumSectionSize(rowHeight);
    grades->setDefaultSectionSize(rowHeight);
    standards->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    standards->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    standards->setItemDelegate(new DeviationDelegate(standards));
    for (int col = 0; col < standards->columnCount(); ++col)
        for (int row = 0; row < standards->rowCount(); ++row)
            standards->setItem(row, col, new QTableWidgetItem(d.positions[col] + QString::number(6 + row)));
    auto* gradeTitle = new QLabel(tr("Квалитет"), details);
    gradeTitle->setObjectName("gradeTitle");
    fieldLayout->addWidget(gradeTitle, 2, 0, 1, 2);
    connect(toleranceToggle, &QToolButton::toggled, this, [this](bool open)
    {
        if (!open)
        {
            details->hide();
            return;
        }
        // Both grade columns stretch equally, including when a vertical scrollbar is visible.
        int columnWidth = 0;
        for (int col = 0; col < standards->columnCount(); ++col)
            for (int row = 0; row < standards->rowCount(); ++row)
            {
                const auto* item = standards->item(row, col);
                const auto sample = item->text() + "  " + item->data(Qt::UserRole + 3).toString();
                columnWidth = std::max(columnWidth, standards->fontMetrics().horizontalAdvance(sample));
            }
        const int tableWidth = standards->columnCount() * (columnWidth + 2 * GradeInset + GradeGap + GradeTail);
        const auto margins = details->layout()->contentsMargins();
        const int scrollbar = standards->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, standards);
        details->openAt(toleranceToggle, std::max(244, tableWidth + margins.left() + margins.right() + scrollbar));
        upper->setFocus(Qt::TabFocusReason);
    });
    connect(details, &DimensionFlyout::dismissed, this, [this] {
        const QSignalBlocker block(toleranceToggle);
        toleranceToggle->setChecked(false);
    });
    standards->installEventFilter(this);
    setTabOrder(nominal, toleranceToggle);
    setTabOrder(upper, lower);
    setTabOrder(lower, standards);
    connect(standards, &QTableWidget::itemClicked, this, &DimensionPane::chooseStandard);
    connect(nominal, &QLineEdit::textEdited, this,
            [this](const QString& text) { Q_EMIT numberEdited(descriptor.nominal, text); });
    connect(lower, &QLineEdit::textEdited, this,
            [this](const QString& text) { Q_EMIT numberEdited(descriptor.lower, text); });
    connect(upper, &QLineEdit::textEdited, this,
            [this](const QString& text) { Q_EMIT numberEdited(descriptor.upper, text); });
    for (auto* field : {lower, upper})
    {
        connect(field, &NumericEdit::editingCancelled, this, [this] {
            if (!originalGrade.isEmpty() && originalGrade != currentGrade)
                Q_EMIT designationEdited(descriptor.key, originalGrade);
        });
        connect(field, &NumericEdit::leaveEditor, this, [this] {
            details->hide();
            toleranceToggle->setFocus();
        });
    }
    connect(nominal, &NumericEdit::leaveEditor, this, &DimensionPane::closeRequested);
    setParameters(p);
}

void DimensionPane::chooseStandard(QTableWidgetItem* item)
{
    if (item && item->flags().testFlag(Qt::ItemIsEnabled))
        Q_EMIT designationEdited(descriptor.key, item->text());
}
void DimensionPane::refreshGrades(const Parameters& p)
{
    const QSignalBlocker block(standards);
    const auto designation = p.s(descriptor.designation);
    currentGrade = designation;
    QTableWidgetItem* selected = nullptr;
    for (int col = 0; col < standards->columnCount(); ++col)
        for (int row = 0; row < standards->rowCount(); ++row)
        {
            auto* item = standards->item(row, col);
            const auto name = item->text();
            if (name == designation)
                selected = item;
            try
            {
                const auto [lo, hi] = deviations(descriptor, p.n(descriptor.nominal), name);
                item->setData(Qt::UserRole + 1, lo);
                item->setData(Qt::UserRole + 2, hi);
                item->setData(Qt::UserRole + 3, toleranceText(lo, hi, DeviationLayout::Range));
                const auto limits = QString("%1\nВерхнее отклонение %2 мм\nНижнее отклонение %3 мм")
                                        .arg(name, localized(hi), localized(lo));
                item->setToolTip(limits);
                item->setData(Qt::AccessibleTextRole, limits);
                item->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
            }
            catch (const std::exception&)
            {
                item->setToolTip({});
                item->setData(Qt::UserRole + 1, {});
                item->setData(Qt::UserRole + 2, {});
                item->setData(Qt::UserRole + 3, {});
                item->setData(Qt::AccessibleTextRole, name);
                item->setFlags(Qt::NoItemFlags);
            }
        }
    standards->setCurrentItem(selected);
    if (!selected)
        standards->clearSelection();
}
void DimensionPane::setParameters(const Parameters& p)
{
    refreshGrades(p);
    if (!nominal->hasFocus())
        nominal->setText(localized(p.n(descriptor.nominal)));
    if (!lower->hasFocus())
        lower->setText(localized(p.n(descriptor.lower)));
    if (!upper->hasFocus())
        upper->setText(localized(p.n(descriptor.upper)));
}
bool DimensionPane::eventFilter(QObject* object, QEvent* e)
{
    if (object == standards && e->type() == QEvent::FontChange)
    {
        const int rowHeight = standards->fontMetrics().height() + 6;
        standards->verticalHeader()->setMinimumSectionSize(rowHeight);
        standards->verticalHeader()->setDefaultSectionSize(rowHeight);
        standards->updateGeometry();
        if (details->isVisible())
            details->reposition();
    }
    if ((object == upper || object == lower) && e->type() == QEvent::FocusIn)
        originalGrade = currentGrade;
    if (e->type() == QEvent::KeyPress)
    {
        const auto key = static_cast<QKeyEvent*>(e)->key();
        if (object == standards && (key == Qt::Key_Return || key == Qt::Key_Enter))
        {
            chooseStandard(standards->currentItem());
            return true;
        }
        if (key == Qt::Key_Escape && (object == standards || object == toleranceToggle))
        {
            if (details->isVisible())
            {
                details->hide();
                toleranceToggle->setFocus();
            }
            else
                Q_EMIT closeRequested();
            return true;
        }
    }
    return QFrame::eventFilter(object, e);
}
void DimensionPane::focusField(NumericEdit* field)
{
    toleranceToggle->setChecked(field == upper || field == lower);
    field->setFocus();
}
void DimensionPane::setDraftText(const QString& key, const QString& text)
{
    if (key == descriptor.nominal && nominal->text() != text)
        nominal->setText(text);
    else if (key == descriptor.lower && lower->text() != text)
        lower->setText(text);
    else if (key == descriptor.upper && upper->text() != text)
        upper->setText(text);
}
} // namespace pf::ui
