#include "profile_length_editor.h"
#include "controls.h"
#include "dimension_flyout.h"
#include <QComboBox>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QShortcut>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <algorithm>
namespace pf::ui
{
ProfileLengthEditor::ProfileLengthEditor(QWidget* parent) : QFrame(parent)
{
    setObjectName("totalLengthEditor");
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(8);
    auto* field = new QWidget(this);
    field->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    column->addWidget(field);
    auto* header = new QHBoxLayout(field);
    header->setContentsMargins(0, 0, 0, 0);
    header->setSpacing(3);
    target = new QLineEdit(this);
    header->addWidget(target, 1);
    target->setObjectName("newTotalLength");
    target->setAccessibleName("Новая общая длина, мм");
    target->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    target->setMinimumWidth(0);
    target->setProperty("dimensionInput", true);
    picker = new DimensionFlyout(this);
    choose = disclosureButton(this, picker);
    choose->setObjectName("lengthStepToggle");
    choose->setAccessibleName("Выбрать участок для изменения длины");
    choose->setToolTip(choose->accessibleName());
    header->addWidget(choose);
    setFocusProxy(target);
    picker->setObjectName("lengthStepPanel");
    auto* layout = new QGridLayout(picker);
    layout->setContentsMargins(10, 8, 10, 8);
    layout->setHorizontalSpacing(10);
    layout->setVerticalSpacing(5);
    connect(choose, &QToolButton::clicked, this, [this] {
        if (picker->isVisible())
        {
            picker->hide();
            target->setFocus();
        }
        else
            showPicker();
    });
    connect(picker, &DimensionFlyout::dismissed, this, [this] {
        choose->setChecked(false);
        Q_EMIT pickingChanged(false);
    });
    lands = new ChoiceList;
    lands->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    lands->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    lands->setObjectName("lengthLand");
    lands->setAccessibleName("Изменить длину участка");
    preview = new QLabel;
    preview->setWordWrap(true);
    preview->setTextFormat(Qt::PlainText);
    apply = new QPushButton("Применить");
    apply->setObjectName("applyTotalLength");
    auto* cancel = new QPushButton("Отмена");
    relation = new QLabel;
    relation->setWordWrap(true);
    relation->setTextFormat(Qt::PlainText);
    layout->addWidget(relation, 1, 0, 1, 2);
    layout->addWidget(new QLabel("Изменить участок"), 2, 0, 1, 2);
    layout->addWidget(lands, 3, 0, 1, 2);
    layout->addWidget(preview, 4, 0, 1, 2);
    auto* actions = new QHBoxLayout;
    actions->setSpacing(4);
    actions->addWidget(apply);
    actions->addWidget(cancel);
    layout->addLayout(actions, 5, 0, 1, 2);
    layout->setRowStretch(6, 1);
    connect(target, &QLineEdit::textChanged, this, &ProfileLengthEditor::updatePreview);
    connect(lands, &QComboBox::currentIndexChanged, this, &ProfileLengthEditor::updatePreview);
    connect(apply, &QPushButton::clicked, this,
            [this]
            {
                const auto id = lands->currentData().toString();
                Q_EMIT committed(id, proposedLength);
            });
    connect(cancel, &QPushButton::clicked, this, &ProfileLengthEditor::dismissed);
    for (const auto key : {QKeySequence(Qt::ALT | Qt::Key_Down), QKeySequence(Qt::Key_F4)})
    {
        auto* focusPicker = new QShortcut(key, this);
        focusPicker->setContext(Qt::WidgetWithChildrenShortcut);
        connect(focusPicker, &QShortcut::activated, this, [this]
        {
            if (!picker->isVisible())
                showPicker();
            lands->setFocus();
            lands->showPopup();
        });
    }
    auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, cancel, &QPushButton::click);
    auto* cancelPicker = new QShortcut(QKeySequence(Qt::Key_Escape), picker);
    cancelPicker->setContext(Qt::WidgetWithChildrenShortcut);
    connect(cancelPicker, &QShortcut::activated, cancel, &QPushButton::click);
    connect(target, &QLineEdit::returnPressed, this,
            [this]
            {
                if (apply->isEnabled())
                    apply->click();
                else
                {
                    showPicker();
                    lands->setFocus();
                }
            });
    hide();
}

void ProfileLengthEditor::open(const TurningProfile& profile, const QString& derivedBore)
{
    base = profile;
    derived = derivedBore;
    const QSignalBlocker block(lands);
    lands->clear();
    lands->addItem("Выберите участок");
    const auto& choices = adjustsBore() ? base.inner : base.outer;
    for (const auto& l : choices)
        if (l.id != derived)
            lands->addItem(base.label(l.id) + "  Ø" + localized(l.diameter.nominal), l.id);
    const auto* bore = base.land(derived);
    if (bore)
    {
        QStringList terms{localized(base.total())};
        for (const auto& segment : base.inner)
            if (segment.id != derived)
                terms << localized(segment.length.nominal);
        relation->setText(adjustsBore() ? terms.join(" − ") + " = " + localized(bore->length.nominal) + " мм"
                                       : tr("Сквозное отверстие, L = %1 мм").arg(localized(base.total())));
        if (lands->count() == 2)
            lands->setCurrentIndex(1);
    }
    relation->setVisible(bore != nullptr);
    target->setAccessibleName(bore ? "Новая длина отверстия, мм" : "Новая общая длина, мм");
    target->setText(localized(bore ? bore->length.nominal : base.total()));
    updatePreview();
    showPicker();
    // openAt reparents the flyout to the window. Set its tab order afterwards.
    setTabOrder(target, lands);
    setTabOrder(lands, apply);
    target->setFocus();
    target->selectAll();
}
void ProfileLengthEditor::showPicker()
{
    choose->setChecked(true);
    picker->openAt(this, 254, false);
    Q_EMIT pickingChanged(true);
}

void ProfileLengthEditor::selectLand(const QString& id)
{
    const auto index = lands->findData(id);
    lands->setCurrentIndex(std::max(0, index));
}
void ProfileLengthEditor::updatePreview()
{
    apply->setEnabled(false);
    const auto input = target->text().trimmed();
    static const QRegularExpression decimal(R"(^[0-9]+(?:[.,][0-9]{1,3})?$)");
    const auto length = QString(input).replace(',', '.').toDouble();
    if (!decimal.match(input).hasMatch() || length < .001 || length > 9900)
    {
        preview->setText("Введите длину от 0,001 до 9900 мм.");
        return;
    }
    const auto* l = base.land(lands->currentData().toString());
    if (!l)
    {
        preview->clear();
        return;
    }
    const auto* bore = base.land(derived);
    const auto current = bore ? bore->length.nominal : base.total();
    if (length == current)
    {
        preview->setText(tr("Длина %1 мм").arg(localized(l->length.nominal)));
        return;
    }
    proposedLength = roundTo(l->length.nominal + (adjustsBore() ? current - length : length - current));
    if (proposedLength < .001)
    {
        preview->setText("Длина выбранной ступени должна быть положительной.");
        return;
    }
    auto candidate = base;
    for (auto& step : (adjustsBore() ? candidate.inner : candidate.outer))
        if (step.id == l->id)
            step.length.nominal = proposedLength;
    try
    {
        candidate.resolveSizes();
    }
    catch (const std::exception&)
    {
        preview->setText("Для новой длины требуется изменить допуск ступени.");
        return;
    }
    for (const auto& section : candidate.inner)
        if (section.length.nominal <= 0)
        {
            preview->setText("При этой длине ступень отверстия выходит за торец.");
            return;
        }
    preview->setText(
        QString("%1: %2 мм → %3 мм").arg(base.label(l->id), localized(l->length.nominal), localized(proposedLength)));
    apply->setEnabled(true);
}
} // namespace pf::ui
