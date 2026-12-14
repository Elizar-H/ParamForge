#include "profile_view.h"
#include "profile_tools.h"
#include "tool_catalog.h"
#include <QDialog>
#include <QDialogButtonBox>
#include "theme.h"
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QSpinBox>
#include <QVBoxLayout>
#include <algorithm>

namespace pf::ui
{
namespace
{
QLabel* note(QWidget* parent, const QString& text = {})
{
    auto* label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setVisible(!text.isEmpty());
    return label;
}

// Keep the full result readable, but let the table and sketch shrink on
// smaller screens. totalHeightForWidth() includes their preferred sizes.
void fitNotes(QDialog* dialog)
{
    auto* layout = dialog->layout();
    const auto margins = layout->contentsMargins();
    const int width = dialog->minimumWidth() - margins.left() - margins.right();
    for (auto* line : dialog->findChildren<QLabel*>(Qt::FindDirectChildrenOnly))
        if (line->wordWrap() && !line->isHidden())
            line->setMinimumHeight(line->heightForWidth(width));
    dialog->setMinimumHeight(layout->minimumSize().height());
    layout->activate();
}

class BoringToolPicker final : public QDialog
{
  public:
    BoringToolPicker(QWidget* parent, const Parameters& p, const QString& id)
        : QDialog(parent), params(p), profile(profileOf(p)), oldId(id)
    {
        setObjectName("boringToolPicker");
        setWindowTitle(tr("Подбор расточной оправки"));
        setMinimumWidth(std::max(476, 29 * fontMetrics().height()));
        const auto affected = profile.boresUsing(oldId);
        const auto old = profile.tool(oldId);
        QStringList names;
        for (const auto& surface : affected)
            names << profile.label(surface);
        const auto limits = profileCalculations(params, profile);
        auto* layout = new QVBoxLayout(this);
        layout->setSizeConstraint(QLayout::SetNoConstraint);
        const auto surfaces = names.size() <= 3 ? names.join(", ") : tr("Отверстий %1").arg(names.size());
        auto* current = note(this, tr("Замена T%1 D%2   ·   %3").arg(old->number).arg(old->corrector).arg(surfaces));
        auto font = current->font();
        font.setBold(true);
        current->setFont(font);
        current->setToolTip(names.join('\n').toHtmlEscaped());
        layout->addWidget(current);
        auto* opening = note(this, tr("%1 Ø%2 мм   ·   Отвод %3 мм на сторону")
            .arg(profile.needsDrilling(p) ? tr("После сверления") : tr("Отверстие заготовки"),
                 localized(limits.boreEntryDiameter), localized(p.n("clearanceX"))));
        opening->setToolTip(tr("С учётом отвода с двух сторон остаётся %1 − 2 × %2 = %3 мм.")
            .arg(localized(limits.boreEntryDiameter), localized(p.n("clearanceX")), localized(limits.clearIn)));
        layout->addWidget(opening);

        auto* row = new QHBoxLayout;
        available = new ChoiceList(this);
        available->setObjectName("boringToolCandidates");
        available->setAccessibleName(tr("Расточные оправки проекта"));
        available->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        row->addWidget(available, 1);
        for (const auto& t : profile.tools)
        {
            TurningProfile trial;
            if (t.internal && t.id != oldId && t.fitsStockOpening(limits) &&
                boringReplacementProblem(params, oldId, t, &trial).isEmpty())
            {
                available->addItem(toolIcon(ToolKind::Boring),
                                   tr("T%1 D%2 · %3").arg(t.number).arg(t.corrector).arg(t.name), t.id);
                const auto summary = assess(t, trial);
                const auto bounds = tr("По паспорту от Ø%1 мм, глубина до %2 мм")
                    .arg(localized(t.minBore), localized(t.reach));
                available->setItemData(available->count() - 1, bounds + '\n' + summary.summary, Qt::UserRole + 1);
                available->setItemData(available->count() - 1, summary.details, Qt::ToolTipRole);
            }
        }
        station = new QWidget(this);
        auto* fields = new QHBoxLayout(station);
        fields->setContentsMargins(0, 0, 0, 0);
        const auto field = [&](const QString& name, const QString& label, int limit) {
            auto* edit = new QSpinBox(station);
            edit->setObjectName(name);
            edit->setAccessibleName(label);
            edit->setRange(1, limit);
            fields->addWidget(new QLabel(label, station));
            fields->addWidget(edit);
            return edit;
        };
        number = field("replacementNumber", tr("Позиция T"), 99);
        offset = field("replacementCorrector", tr("Корректор D"), params.s("controller") == "axioma" ? 4 : 99);
        if (const auto free = copyForProject(profile, {}))
            number->setValue(free->number);
        fields->addStretch();
        row->addWidget(station, 1);
        changeSource = new QPushButton(this);
        changeSource->setObjectName("replacementCatalog");
        changeSource->setVisible(available->count() > 0);
        changeSource->setFlat(true);
        row->addWidget(changeSource);
        layout->addLayout(row);

        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
        buttons->button(QDialogButtonBox::Cancel)->setText(tr("Отмена"));
        const auto caption = affected.size() == 1 ? tr("Назначить на отверстие")
                           : affected.size() == 2 ? tr("Назначить на оба отверстия")
                                                  : tr("Назначить на все отверстия (%1)").arg(affected.size());
        apply = buttons->addButton(caption, QDialogButtonBox::AcceptRole);
        apply->setObjectName("applyReplacementHolder");
        catalog = new ToolCatalog(this, ToolCatalog::Purpose::Replacement, apply);
        catalog->beginSelection(ToolKind::Boring, {});
        layout->addWidget(catalog, 1);
        fit = note(this);
        fit->setObjectName("replacementFit");
        layout->addWidget(fit);
        issue = note(this);
        issue->setObjectName("replacementProblem");
        auto colors = issue->palette();
        colors.setColor(QPalette::WindowText, rapidColor());
        issue->setPalette(colors);
        layout->addWidget(issue);
        layout->addWidget(buttons);
        // Only an explicit assignment may replace the tool on several bores.
        for (auto* button : findChildren<QPushButton*>())
            button->setAutoDefault(false);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(catalog, &ToolCatalog::cancelRequested, this, [this]
        {
            if (available->count())
                showCatalog(false);
            else
                reject();
        });
        connect(changeSource, &QPushButton::clicked, this, [this] { showCatalog(catalog->isHidden()); });
        connect(available, &QComboBox::currentIndexChanged, this, &BoringToolPicker::updateAvailable);
        connect(catalog, &ToolCatalog::selectionChanged, this, &BoringToolPicker::updateAvailable);
        for (auto* edit : {number, offset})
            connect(edit, &QSpinBox::valueChanged, this, &BoringToolPicker::updateAvailable);
        showCatalog(available->count() == 0);
    }

    QPushButton* apply = nullptr;
    const ProfileTool* chosen() const
    {
        if (catalog->isHidden())
            return profile.tool(available->currentData().toString());
        return draft ? &*draft : nullptr;
    }
    void showIssue(const QString& text)
    {
        issue->setText(text);
        issue->show();
        apply->setEnabled(false);
        fitNotes(this);
    }

  private:
    const Parameters params;
    const TurningProfile profile;
    const QString oldId;
    ChoiceList* available = nullptr;
    ToolCatalog* catalog = nullptr;
    QPushButton* changeSource = nullptr;
    QWidget* station = nullptr;
    QSpinBox *number = nullptr, *offset = nullptr;
    QLabel *issue = nullptr, *fit = nullptr;
    std::optional<ProfileTool> draft;

    ToolFitSummary assess(const ProfileTool& tool, const TurningProfile& trial) const
    {
        auto p = params;
        p.set("turning", trial.json());
        p = resolveProfile(p);
        const auto resolved = profileOf(p);
        const auto calc = profileCalculations(p, resolved);
        return describeToolFit(tool, resolved, p, calc, splitBores(resolved, p, calc));
    }
    void showCatalog(bool open)
    {
        available->setVisible(!open);
        station->setVisible(open);
        catalog->setVisible(open);
        changeSource->setText(open ? tr("В проекте") : tr("Выбрать в каталоге…"));
        updateAvailable();
        const auto bounds = screen()->availableGeometry().adjusted(8, 8, -8, -8);
        const auto center = frameGeometry().center();
        const int frame = isVisible() ? frameGeometry().height() - height() : 46;
        const int preferred = open ? std::max(layout()->sizeHint().height(), 29 * fontMetrics().height())
                                   : minimumHeight();
        resize(isVisible() ? width() : minimumWidth(), std::min(preferred, bounds.height() - frame));
        if (isVisible())
        {
            const auto h = frameGeometry().height();
            move(frameGeometry().left(), std::max(bounds.top(), std::min(center.y() - h / 2, bounds.bottom() - h)));
        }
        if (!open)
            available->setFocus();
    }
    void updateAvailable()
    {
        issue->hide();
        issue->setToolTip({});
        fit->hide();
        apply->setEnabled(false);
        if (catalog->isHidden())
        {
            fit->setText(available->currentData(Qt::UserRole + 1).toString());
            fit->setToolTip(available->currentData(Qt::ToolTipRole).toString());
        }
        else
        {
            draft.reset();
            const auto* source = catalog->currentTool();
            if (!source)
                return;
            draft = copyForProject(profile, *source);
            if (!draft)
                return showIssue(tr("Все номера T от 1 до 99 заняты."));
            draft->number = number->value();
            draft->corrector = offset->value();
            TurningProfile trial;
            auto reason = boringReplacementProblem(params, oldId, *draft, &trial);
            if (!reason.isEmpty())
            {
                issue->setToolTip(reason.toHtmlEscaped());
                const auto limits = profileCalculations(params, profile);
                for (const auto& t : profile.tools)
                    if (t.number == draft->number)
                        return showIssue(reason);
                if (!draft->fitsStockOpening(limits))
                    return showIssue(tr("Для входа нужен Ø%1 мм. Не хватает %2 мм по диаметру.")
                        .arg(localized(draft->minBore + 2 * params.n("clearanceX")), localized(draft->minBore - limits.clearIn)));
                const auto affected = profile.boresUsing(oldId);
                const auto check = previewBores(params, profile, *draft, affected, false, oldId);
                for (const auto& surface : affected)
                    if (!check.value(surface).issue.isEmpty())
                        return showIssue(check.value(surface).issue);
                return showIssue(reason);
            }
            const auto result = assess(*draft, trial);
            fit->setText(result.summary);
            fit->setToolTip(result.details);
        }
        fit->setVisible(!fit->text().isEmpty());
        apply->setEnabled(chosen() != nullptr);
        fitNotes(this);
    }
};
}

void ProfileView::chooseBoringTool(const QString& oldId)
{
    // A table click can also activate the same item on some platforms.
    for (auto* open : window()->findChildren<QDialog*>("boringToolPicker", Qt::FindDirectChildrenOnly))
        if (open->isVisible())
        {
            open->raise();
            open->activateWindow();
            return;
        }
    if (!profile.tool(oldId) || profile.boresUsing(oldId).isEmpty())
        return;
    auto* picker = new BoringToolPicker(window(), params, oldId);
    picker->setAttribute(Qt::WA_DeleteOnClose);
    connect(picker->apply, &QPushButton::clicked, picker, [this, picker, before = params, oldId]
    {
        const auto* chosen = picker->chosen();
        if (!chosen)
            return;
        if (params != before)
        {
            picker->showIssue(tr("Параметры детали изменились. Закройте окно и откройте подбор заново."));
            return;
        }
        TurningProfile next;
        const auto problem = boringReplacementProblem(params, oldId, *chosen, &next);
        if (!problem.isEmpty())
        {
            picker->showIssue(problem);
            return;
        }
        selectedTool = chosen->id;
        profile = std::move(next);
        picker->accept();
        publish();
    });
    picker->open();
}
} // namespace pf::ui
