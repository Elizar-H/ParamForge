#include "profile_chamfer_list.h"
#include "controls.h"
#include "dimension_panel.h"
#include "theme.h"
#include <QPainter>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QRegularExpression>
#include <QShortcut>
#include <QSignalBlocker>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace pf::ui
{
namespace
{
class ChamferEdgeDelegate final : public ItemDelegate
{
  public:
    using ItemDelegate::ItemDelegate;
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        ItemDelegate::paint(painter, option, index);
        if (option.state.testFlag(QStyle::State_Selected))
            paintStateStripe(*painter, rowIndicatorRect(option.rect), Qt::LeftEdge, accentColor());
    }
};
}
namespace
{
class ChamferSizeDelegate final : public ItemDelegate
{
  public:
    explicit ChamferSizeDelegate(ProfileChamferList* list) : ItemDelegate(list), owner(list) {}

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const auto hint = ItemDelegate::sizeHint(option, index);
        const int textWidth = std::max(option.fontMetrics.horizontalAdvance(index.data().toString()),
                                       option.fontMetrics.horizontalAdvance(QStringLiteral("00,0000 × 00,0000")));
        return hint.expandedTo({textWidth + 18, option.fontMetrics.height() + 12});
    }

    void updateEditorGeometry(QWidget* editor, const QStyleOptionViewItem& option, const QModelIndex&) const override
    {
        // The text-only rectangle supplied by the default delegate clips the editor's top and bottom padding.
        editor->setGeometry(option.rect.adjusted(6, 2, -3, -2));
    }

    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex& index) const override
    {
        owner->showProblem({});
        auto* edit = new QLineEdit(parent);
        edit->setObjectName("chamferSizeInput");
        edit->setProperty("dimensionInput", true);
        edit->setAccessibleName(QObject::tr("Размер фаски, мм"));
        edit->setToolTip(index.data(Qt::ToolTipRole).toString());
        return edit;
    }

    void setEditorData(QWidget* widget, const QModelIndex& index) const override
    {
        auto* edit = static_cast<QLineEdit*>(widget);
        edit->setText(index.data().toString());
        edit->selectAll();
    }

    void setModelData(QWidget* widget, QAbstractItemModel*, const QModelIndex& index) const override
    {
        auto text = static_cast<QLineEdit*>(widget)->text().trimmed();
        if (text == index.data().toString())
            return;
        const bool millimetres = text.endsWith(QStringLiteral("мм"), Qt::CaseInsensitive) || text.endsWith("mm", Qt::CaseInsensitive);
        if (millimetres)
            text.chop(2);
        const auto parts = text.split(QRegularExpression(QStringLiteral("[×xXхХ]")));
        const auto number = [](QString s) {
            return s.trimmed().replace(',', '.').toDouble();
        };
        const auto axial = number(parts.first());
        const auto second = parts.value(1).trimmed();
        const bool editing45 = index.data(Qt::UserRole).toBool();
        const bool at45 = (parts.size() == 1 && editing45) || second == QStringLiteral("45°") ||
                          (editing45 && !millimetres && number(second) == 45.);
        const auto radial = at45 ? axial : number(second);
        if (parts.size() > 2 || !std::isfinite(axial) || !std::isfinite(radial) || axial <= 0 || radial <= 0)
        {
            owner->showProblem(QObject::tr("Введите положительный размер фаски, например 2×45° или 2×1 мм."));
            return;
        }
        Q_EMIT owner->sizeEdited(index.siblingAtColumn(0).data(Qt::UserRole).toString(), {axial, radial});
    }

  private:
    ProfileChamferList* owner;
};
}

ProfileChamferList::ProfileChamferList(QWidget* parent) : QWidget(parent)
{
    setObjectName("profileChamferPanel");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, PanelInset, 0, PanelInset);
    layout->setSpacing(2);
    auto* header = new QHBoxLayout;
    header->setContentsMargins(ContentSideInset, 0, ContentSideInset, 0);
    auto* title = new QLabel(tr("Фаски, мм"), this);
    title->setObjectName("dimensionListTitle");
    header->addWidget(title, 1);
    auto* back = makePanelCollapseButton(this, "closeChamferList", tr("Вернуться к размерам"));
    header->addWidget(back);
    connect(back, &QToolButton::clicked, this, &ProfileChamferList::dimensionsRequested);
    layout->addLayout(header);
    edges = new QTreeWidget(this);
    edges->setObjectName("profileChamferEdges");
    edges->setItemDelegateForColumn(0, new ChamferEdgeDelegate(edges));
    edges->setHeaderLabels({tr("Кромка"), tr("Размер")});
    edges->setRootIsDecorated(false);
    edges->setFrameShape(QFrame::NoFrame);
    edges->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    edges->setTextElideMode(Qt::ElideRight);
    edges->header()->setStretchLastSection(false);
    edges->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    edges->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    edges->setItemDelegateForColumn(1, new ChamferSizeDelegate(this));
    edges->setEditTriggers(QAbstractItemView::NoEditTriggers);
    connect(edges, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int column) {
        if (column == 1)
            edges->editItem(item, 1);
    });
    connect(edges, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) { edges->editItem(item, 1); });
    auto* editKey = new QShortcut(Qt::Key_F2, edges);
    editKey->setContext(Qt::WidgetShortcut);
    connect(editKey, &QShortcut::activated, this, [this] {
        if (auto* item = edges->currentItem())
            edges->editItem(item, 1);
    });
    layout->addWidget(edges);
    problem = new QLabel(this);
    problem->setObjectName("chamferSizeProblem");
    problem->setContentsMargins(ContentSideInset, 0, ContentSideInset, 0);
    problem->setWordWrap(true);
    problem->hide();
    layout->addWidget(problem);
    setFocusProxy(edges);
    connect(edges, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        showProblem({});
        if (item)
            Q_EMIT edgeSelected(item->data(0, Qt::UserRole).toString());
    });
}

void ProfileChamferList::setProfile(const TurningProfile& profile)
{
    const QSignalBlocker blocker(edges);
    int row = 0;
    for (const auto* chain : {&profile.outer, &profile.inner})
        for (const auto& land : *chain)
            for (const bool front : {false, true})
            {
                const auto& bevel = front ? land.frontChamfer : land.backChamfer;
                if (!bevel.present())
                    continue;
                auto* item = edges->topLevelItem(row++);
                if (!item)
                {
                    item = new QTreeWidgetItem(edges);
                    item->setFlags(item->flags() | Qt::ItemIsEditable);
                }
                const auto id = land.id + (front ? "/frontChamfer" : "/backChamfer");
                const auto location = profile.label(land.id) + (front ? tr(" · справа") : tr(" · слева"));
                const bool at45 = std::abs(bevel.axial - bevel.radial) <= 1e-7;
                const auto size = localized(bevel.axial) + (at45 ? QStringLiteral("×45°")
                    : QStringLiteral(" × ") + localized(bevel.radial));
                item->setData(0, Qt::UserRole, id);
                item->setText(0, location);
                item->setToolTip(0, location);
                item->setData(1, Qt::UserRole, at45);
                item->setText(1, size);
                item->setToolTip(1, at45 ? tr("Фаска под 45°. Введите катет в мм, например 2.")
                                         : tr("Осевой × радиальный катет в мм, например 2 × 1."));
            }
    while (edges->topLevelItemCount() > row)
        delete edges->takeTopLevelItem(row);
}

bool ProfileChamferList::hasEdges() const { return edges->topLevelItemCount() > 0; }

void ProfileChamferList::showProblem(const QString& message)
{
    problem->setText(message);
    problem->setVisible(!message.isEmpty());
}

QString ProfileChamferList::selectEdge(const QString& id)
{
    auto* selected = edges->currentItem();
    for (int i = 0; i < edges->topLevelItemCount(); ++i)
        if (auto* item = edges->topLevelItem(i); item->data(0, Qt::UserRole).toString() == id)
        {
            selected = item;
            break;
        }
    if (!selected)
        selected = edges->topLevelItem(0);
    edges->setCurrentItem(selected);
    return selected ? selected->data(0, Qt::UserRole).toString() : QString();
}
}
