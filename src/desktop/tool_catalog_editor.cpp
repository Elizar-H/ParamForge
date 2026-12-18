#include "tool_catalog.h"
#include "decimal_edit.h"
#include "theme.h"
#include "tool_sketch.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QScreen>
#include <QSignalBlocker>
#include <QSplitter>
#include <QPushButton>
#include <QVBoxLayout>
#include <algorithm>

namespace pf::ui
{
void ToolCatalog::manage(QWidget* parent, const QList<ProfileTool>& project)
{
    QDialog dialog(parent);
    dialog.setObjectName("toolLibrarySettings");
    dialog.setWindowTitle(tr("Каталог инструментов"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* split = new QSplitter(&dialog);
    split->setChildrenCollapsible(false);
    auto* catalog = new ToolCatalog(split, Purpose::Library);
    split->addWidget(catalog);
    split->addWidget(catalog->createPreview(split));
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    layout->addWidget(split, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    buttons->button(QDialogButtonBox::Close)->setText(tr("Закрыть"));
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (!project.isEmpty())
    {
        auto* import = buttons->addButton(tr("Добавить из детали"), QDialogButtonBox::ActionRole);
        import->setObjectName("importProjectTool");
        auto* menu = new QMenu(import);
        import->setMenu(menu);
        connect(menu, &QMenu::aboutToShow, catalog, [catalog, menu, project]
        {
            menu->clear();
            for (const auto& tool : project)
            {
                const auto label = tr("T%1  ·  %2").arg(tool.number).arg(tool.name);
                auto* item = menu->addAction(label, catalog, [catalog, tool] { catalog->editTool(&tool); });
                if (catalog->contains(tool))
                {
                    item->setText(label + tr("  ·  уже в каталоге"));
                    item->setEnabled(false);
                }
            }
        });
    }
    for (auto* button : dialog.findChildren<QPushButton*>())
        button->setAutoDefault(false);
    layout->addWidget(buttons);
    const auto area = parent->screen()->availableGeometry().size() - QSize(24, 64);
    dialog.resize(QSize(900, 590).boundedTo(area));
    split->setSizes({530, 320});
    catalog->search->setFocus();
    dialog.exec();
}

void ToolCatalog::editTool(const ProfileTool* source, bool update, int projectType)
{
    const bool fromProject = purpose == Purpose::Project && source;
    const bool project = purpose == Purpose::Project && !fromProject;
    const bool replacement = purpose == Purpose::Replacement;
    const bool seeded = source != nullptr;
    const ProfileTool seed = source ? *source : ProfileTool{};
    const int typeIndex = project ? projectType : filter->currentIndex();
    const auto initial = seeded ? toolKind(seed) : ToolKind(std::max(0, typeIndex - 1));
    QDialog editor(this);
    editor.setObjectName("catalogEditor");
    editor.setWindowTitle(project ? tr("Новый инструмент в проекте") : replacement ? tr("Примерка оправки")
                          : fromProject ? tr("Сохранить в каталог")
                          : update ? tr("Изменить инструмент в каталоге") : tr("Новый инструмент в каталоге"));
    auto* body = new QHBoxLayout(&editor);
    auto* layout = new QVBoxLayout;
    body->addLayout(layout, 1);
    auto* form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setVerticalSpacing(4);
    layout->addLayout(form);

    auto* type = new ChoiceList(&editor);
    type->setObjectName("catalogKind");
    for (auto k : {ToolKind::Outside, ToolKind::Boring, ToolKind::Grooving, ToolKind::Drill})
        type->addItem(toolIcon(k, Qt::Vertical), toolKindName(k));
    type->setCurrentIndex(int(initial));
    type->setIconSize({14, 22});
    if (saved || seeded)
    {
        type->hide();
        form->addRow(tr("Тип"), new QLabel(toolKindName(initial), &editor));
    }
    else
        form->addRow(tr("Тип"), type);
    auto* name = new QLineEdit(&editor);
    name->setObjectName("catalogName");
    name->setMaxLength(60);
    if (seeded)
        name->setText(seed.name);
    form->addRow(tr("Название"), name);

    auto* drawing = new ToolSketch(&editor, Qt::Vertical);
    drawing->setObjectName("catalogEditorSketch");
    name->setMinimumWidth(212);
    drawing->setMinimumSize(178, 290);
    body->addWidget(drawing);
    const auto dimension = [&](const char* id, const QString& label, ToolSketch::Measure measure, double value,
                               double low = .001, double high = 10000., int precision = 3)
    {
        auto* field = new DecimalEdit(&editor);
        field->setObjectName(id);
        field->setAccessibleName(label);
        field->setDecimals(precision);
        field->setRange(low, high);
        field->setSingleStep(measure == ToolSketch::Nose || measure == ToolSketch::Width ? .1 : 1.);
        field->setValue(value);
        form->addRow(label, field);
        drawing->watchField(field, measure);
        return field;
    };
    // Only these two controls are shared by several tool kinds. Their values
    // have different meanings and must remain local to each draft in this dialog.
    struct Dimensions { double radius, reach; };
    QHash<ToolKind, Dimensions> drafts{
        {ToolKind::Outside, {.4, 0.}},
        {ToolKind::Boring, {.4, 60.}},
        {ToolKind::Grooving, {.1, 12.}},
        {ToolKind::Drill, {.4, StandardDrillReach}},
    };
    if (seeded)
        drafts[initial] = {seed.noseRadius, seed.reach};
    const auto first = drafts.value(initial);
    auto* radius = dimension("catalogRadius", tr("Радиус вершины, мм"), ToolSketch::Nose,
                             first.radius, .001, 10.);
    auto* diameter = dimension("catalogDiameter", tr("Диаметр сверла, мм"), ToolSketch::Diameter,
                               seed.drill ? seed.drill->diameter : drillDefault);
    auto* opening = dimension("catalogOpening", tr("Мин. Ø отверстия, мм"), ToolSketch::Opening, seed.internal ? seed.minBore : 12.);
    auto* width = dimension("catalogWidth", tr("Ширина кромки, мм"), ToolSketch::Width,
                            seed.grooveWidth ? seed.grooveWidth : 3., .01, 100.);
    auto* angle = dimension("catalogAngle", tr("Угол при вершине, °"), ToolSketch::PointAngle,
                            seed.drill ? seed.drill->angle : StandardDrillAngle, .01, 179.99, 2);
    auto* depth = dimension("catalogReach", tr("Рабочая глубина, мм"), ToolSketch::Reach, first.reach);
    auto* issue = new QLabel(&editor);
    issue->setObjectName("catalogIssue");
    issue->setWordWrap(true);
    issue->setTextFormat(Qt::PlainText);
    auto colors = issue->palette();
    colors.setColor(QPalette::WindowText, rapidColor());
    issue->setPalette(colors);
    layout->addWidget(issue);
    layout->addStretch();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &editor);
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("Отмена"));
    auto* save = buttons->button(QDialogButtonBox::Save);
    save->setText(project ? tr("Добавить в проект") : replacement ? tr("Проверить") : tr("Сохранить в каталог"));
    save->setObjectName("saveCatalogTool");
    layout->addWidget(buttons);
    const auto read = [&]
    {
        const auto kind = ToolKind(type->currentIndex());
        ProfileTool t;
        t.number = 0;
        t.id = replacement ? "draft" : "preview";
        t.name = name->text().trimmed();
        if (kind == ToolKind::Drill && (t.name.isEmpty() || (seed.drill && t.name == drillName(seed.drill->diameter))))
            t.name = drillName(diameter->value());
        t.internal = kind == ToolKind::Boring;
        if (t.internal)
            t.minBore = opening->value();
        if (kind == ToolKind::Grooving)
            t.grooveWidth = width->value();
        if (kind != ToolKind::Outside)
            t.reach = depth->value();
        if (kind == ToolKind::Drill)
            t.drill = ProfileTool::DrillPoint{diameter->value(), angle->value()};
        else
            t.noseRadius = radius->value();
        return t;
    };
    const auto show = [&]
    {
        auto tool = read();
        if (tool.drill)
            name->setPlaceholderText(drillName(tool.drill->diameter));
        drawing->setTool(tool);
        QString error;
        if (tool.name.isEmpty() || !std::all_of(tool.name.cbegin(), tool.name.cend(), [](QChar c) {
                return c.isPrint() || c.isSurrogate(); }))
            error = tr("Введите название в одну строку.");
        else if (tool.grooveWidth > 0 && 2 * tool.noseRadius >= tool.grooveWidth)
            error = tr("Два радиуса вершины должны быть меньше ширины пластины.");
        else if ((purpose == Purpose::Library || fromProject) && contains(tool))
            error = update && seed.name == tool.name ? tr("Эти параметры уже сохранены.")
                                                     : tr("Такой инструмент уже есть в каталоге.");
        issue->setText(error);
        issue->setVisible(!error.isEmpty() && !tool.name.isEmpty() &&
                          !(seeded && tool.name == seed.name && contains(tool)));
        save->setEnabled(error.isEmpty());
    };
    auto last = initial;
    const auto changeKind = [&]
    {
        const auto kind = ToolKind(type->currentIndex());
        const bool drill = kind == ToolKind::Drill, groove = kind == ToolKind::Grooving;
        if (!seeded)
            name->setPlaceholderText(toolKindName(kind));
        if (kind != last)
        {
            drafts[last] = {radius->value(), depth->value()};
            last = kind;
        }
        const auto values = drafts.value(kind);
        const QSignalBlocker blockDepth(depth), blockRadius(radius);
        depth->setRange(groove ? .01 : .001, groove ? 1000. : 10000.);
        depth->setValue(values.reach);
        radius->setValue(values.radius);
        form->setRowVisible(radius, !drill);
        form->setRowVisible(opening, kind == ToolKind::Boring);
        form->setRowVisible(diameter, drill);
        form->setRowVisible(width, groove);
        form->setRowVisible(angle, drill);
        form->setRowVisible(depth, kind != ToolKind::Outside);
        const auto limit = toolReachText(kind);
        auto* label = static_cast<QLabel*>(form->labelForField(depth));
        label->setText(limit.label);
        label->setToolTip(limit.hint);
        depth->setAccessibleName(limit.label);
        depth->setToolTip(limit.hint);
        show();
        editor.adjustSize();
    };
    changeKind();
    connect(type, &QComboBox::currentIndexChanged, &editor, changeKind);
    connect(name, &QLineEdit::textChanged, &editor, show);
    for (auto* field : {radius, diameter, opening, width, angle, depth})
        connect(field, &QDoubleSpinBox::valueChanged, &editor, show);
    connect(buttons, &QDialogButtonBox::rejected, &editor, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &editor, [&]
    {
        if (!save->isEnabled())
            return;
        const auto tool = read();
        if (project)
        {
            editor.accept();
            Q_EMIT copyRequested(tool);
        }
        else if (replacement)
        {
            // Keep a trial holder local to the picker until the user assigns it.
            holderDraft = tool;
            selectEntry(tool.id, toolKind(tool));
            editor.accept();
        }
        else if (writeTemplate(tool, update ? seed.id : QString{}))
            editor.accept();
    });
    name->setFocus();
    name->selectAll();
    editor.exec();
}
} // namespace pf::ui
