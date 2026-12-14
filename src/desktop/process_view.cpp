#include "process_view.h"
#include "core/engine.h"
#include "core/geometry.h"
#include "core/planning.h"
#include "core/tooling.h"
#include "drawing.h"
#include "numeric_edit.h"
#include "theme.h"
#include "tool_sketch.h"
#include "tool_pages.h"
#include <QEvent>
#include <QGridLayout>
#include <QLabel>
#include <QPainter>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <exception>

namespace pf::ui
{
ProcessDiagram::ProcessDiagram(QWidget* parent) : QWidget(parent)
{
    setObjectName("processDiagram");
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMinimumHeight(300);
}
QRect ProcessDiagram::drawingRect() const
{
    return rect().adjusted(PanelInset, PanelInset, -PanelInset, -PanelInset);
}
void ProcessDiagram::setParameters(const Parameters& p)
{
    if (!drawableSetup(p))
        return;
    parameters = p;
    update();
}
void ProcessDiagram::setSetup(int index)
{
    if (setupIndex != index)
        viewport.reset();
    setupIndex = index;
    update();
}
void ProcessDiagram::highlight(const QString& key)
{
    focusedKey = key;
    update();
}
void ProcessDiagram::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.fillRect(rect(), paper());
    const auto c = calculate(parameters);
    const auto setup = setupIndex == 0 ? firstSetupFixture(parameters, c) : secondSetupFixture(parameters, c);
    const QRectF bounds(drawingRect());
    viewport = fitSetup(bounds, parameters, setup, SetupView::Fixture, true, viewport ? &*viewport : nullptr);
    drawSetup(painter, bounds, parameters, setup, focusedKey, SetupView::Fixture, viewport);
    drawCoordinateAxes(painter, size(), viewport->zDirection);
}
void ProcessDiagram::resizeEvent(QResizeEvent* e)
{
    viewport.reset();
    QWidget::resizeEvent(e);
}
ProcessView::ProcessView(QWidget* parent) : QWidget(parent)
{
    auto layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* left = new QWidget(this);
    left->setMinimumWidth(284);
    left->setMaximumWidth(320);
    auto* column = new QVBoxLayout(left);
    column->setContentsMargins(0, 0, 1, 0);
    column->setSpacing(0);
    auto* selector = new QHBoxLayout;
    selector->setContentsMargins(ContentSideInset, PanelInset, ContentSideInset, 0);
    selector->addWidget(new QLabel(tr("Установ"), left));
    setupChoice = new SetupSelector(left);
    setupChoice->setObjectName("fixtureSetup");
    setupChoice->setAccessibleName(tr("Установ"));
    selector->addWidget(setupChoice);
    selector->addStretch();
    column->addLayout(selector);
    pages = new QStackedWidget(left);
    pages->setObjectName("processParameters");
    column->addWidget(pages, 1);
    layout->addWidget(left, 3);
    addPanelDivider(left, Qt::RightEdge);
    const QVector<QStringList> keys = {
        {"stockDiameter", "stockBore", "blankLength", "blankOverhang", "trimAllowance", "frontFacingAllowance"},
        {"outerToolNumber", "outerCorrector", "outerTool", "customOuterName",
         "bodyToolNumber", "bodyCorrector", "bodyTool", "customBodyName",
         "boringToolNumber", "boringCorrector", "boringTool", "customBoringName",
         "boringOverhang", "boringClamp", "customBoringDiameter",
         "customBoringMinBore",
         "customBoringOffset",
         "customBoringLength",
         "customBoringMaxOverhang",
         "cutoffWidth"},
        {"depthOutside", "depthInside", "finishAllowance", "cuttingSpeed", "feedRough", "feedFinish", "rpmMax",
         "clearanceX", "clearanceZ"},
        {"partName", "material", "organization", "drawingNumber", "developer", "checker", "rateSetter",
         "normController"}};
    for (int index = 0; index < keys.size(); ++index)
    {
        auto scroll = new QScrollArea(pages);
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto content = new QWidget(scroll);
        auto form = new QVBoxLayout(content);
        form->setContentsMargins(ContentSideInset, 12, ContentSideInset, 12);
        form->setSpacing(3);
        QVector<ParameterRow*> group;
        QVBoxLayout* rowForm = form;
        QWidget* rowHost = content;
        const auto parameterGroup = [content, form, &rowForm, &rowHost](const QString& title, const QString& name)
        {
            if (form->count())
                form->addSpacing(8);
            rowHost = new QWidget(content);
            rowHost->setObjectName(name);
            rowHost->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
            rowForm = new QVBoxLayout(rowHost);
            rowForm->setContentsMargins(0, 0, 0, 8);
            rowForm->setSpacing(3);
            auto heading = new QLabel(title, rowHost);
            auto font = heading->font();
            font.setBold(true);
            heading->setFont(font);
            rowForm->addWidget(heading);
            form->addWidget(rowHost);
            return heading;
        };
        if (index == Preparation)
        {
            auto heading = parameterGroup("Заготовка", "stockParameters");
            resetStock = new QToolButton(rowHost);
            resetStock->setObjectName("resetStock");
            resetStock->setText("Сбросить");
            resetStock->setToolTip("Вернуть исходные торцевые припуски и автоматический расчёт заготовки");
            rowForm->removeWidget(heading);
            auto header = new QHBoxLayout;
            header->addWidget(heading);
            header->addStretch();
            header->addWidget(resetStock);
            rowForm->insertLayout(0, header);
            connect(resetStock, &QToolButton::clicked, this, &ProcessView::stockResetRequested);
        }
        QGridLayout* toolGrid = nullptr;
        if (index == Tooling)
        {
            // The original sleeve has three fixed roles. Keep the existing field bindings for each position.
            rowHost = new QWidget(content);
            rowHost->setObjectName("setupToolTable");
            toolGrid = new QGridLayout(rowHost);
            toolGrid->setContentsMargins(0, 0, 0, 0);
            toolGrid->setHorizontalSpacing(4);
            toolGrid->setVerticalSpacing(3);
            toolGrid->setColumnStretch(2, 1);
            const QStringList titles{"T", "D", tr("Инструмент")};
            for (int col = 0; col < titles.size(); ++col)
            {
                auto* heading = new QLabel(titles[col], rowHost);
                heading->setProperty("toolHeading", true);
                heading->setAlignment(col < 2 ? Qt::AlignCenter : Qt::AlignLeft | Qt::AlignVCenter);
                toolGrid->addWidget(heading, 0, col);
            }
            form->addWidget(rowHost);
            auto* outerSketch = new ToolSketch(content);
            outerSketch->setObjectName("legacyTurningSketch");
            ProfileTool outerGeometry;
            outerGeometry.id = "outer";
            outerSketch->setTool(outerGeometry);
            form->addWidget(outerSketch);
        }
        if (index == Regimes)
            parameterGroup("Обработка", "cuttingParameters");
        for (const auto& key : keys[index])
        {
            if (key == "boringOverhang")
            {
                parameterGroup("Растачивание", "boringParameters");
                boringToolCard = rowHost;
                boringSketch = new ToolSketch(rowHost);
                boringSketch->setObjectName("legacyBoringSketch");
                toolGrid = nullptr;
            }
            if (key == "clearanceX")
                parameterGroup("Подходы", "approachParameters");
            if (key == "cutoffWidth")
            {
                parameterGroup("Ручная отрезка", "partingParameters");
                partingParameters = rowHost;
            }
            Field f;
            if (schema()["defaults"].toObject()[key].isString())
            {
                f.key = key;
                f.label = key == "partName"           ? "Наименование"
                          : key == "material"         ? "Материал"
                          : key == "boringTool"       ? "Оправка"
                          : key == "outerTool"        ? "Резец"
                          : key == "bodyTool"         ? "Резец"
                          : key == "customOuterName"  ? "Название"
                          : key == "customBodyName"   ? "Название"
                          : key == "customBoringName" ? "Название"
                                                      : QString();
                for (const auto& entry : schema()["cardFields"].toArray())
                    if (entry.toObject()["key"].toString() == key)
                        f.label = entry.toObject()["label"].toString();
            }
            else
                f = field(key);
            if (key == "cutoffWidth")
            {
                f.label = "Ширина реза";
                f.note = "Задаётся по отрезному инструменту. Учитывается в длине заготовки и картах. "
                         "Отрезка выполняется вручную между установами и не входит в УП.";
            }
            if (index == Tooling && key.endsWith("ToolNumber"))
            {
                f.label = "Номер T";
                f.note = "Номер этого инструмента в таблице ЧПУ. Геометрия и привязка задаются на станке.";
            }
            if (index == Tooling && key.endsWith("Corrector"))
            {
                f.label = "Корректор D";
                f.note = toolCorrectorHint();
            }
            auto row = new ParameterRow(f, false, rowHost);
            if (rowHost == boringToolCard)
            {
                static const QHash<QString, ToolSketch::Measure> sizes{
                    {"customBoringMinBore", ToolSketch::Opening}, {"customBoringDiameter", ToolSketch::Diameter},
                    {"customBoringLength", ToolSketch::Length}, {"customBoringOffset", ToolSketch::Offset},
                    {"boringOverhang", ToolSketch::Overhang}, {"boringClamp", ToolSketch::Grip}};
                if (sizes.contains(key))
                    boringSketch->watchField(row, sizes.value(key));
            }
            group.append(row);
            rows.append(row);
            fieldSections[key] = index;
            if (toolGrid)
            {
                const bool reverse = key.contains("body", Qt::CaseInsensitive);
                const bool boring = key.contains("boring", Qt::CaseInsensitive);
                const int line = boring ? 5 : reverse ? 3 : 1;
                const int col = key.endsWith("ToolNumber") ? 0 : key.endsWith("Corrector") ? 1 : 2;
                row->useAsToolCell();
                if (row->choices)
                {
                    const auto role = boring ? tr("Оправка") : reverse ? tr("Обратный") : tr("Прямой");
                    row->choices->setAccessibleName(role);
                    for (int i = 0; i < row->choices->count(); ++i)
                    {
                        const auto text = role + " · " + row->choices->itemText(i);
                        row->choices->setItemText(i, text);
                        row->choices->setItemData(i, text, Qt::ToolTipRole);
                    }
                }
                toolGrid->addWidget(row, line + int(key.endsWith("Name")), col);
            }
            else
                rowForm->addWidget(row);
            const auto mode = stockAutoFlag(key);
            if (!mode.isEmpty())
            {
                auto* check = new QCheckBox("Авто", row);
                check->setObjectName(mode);
                check->setAccessibleName("Авто — " + f.label);
                check->setToolTip("Рассчитывать по параметрам детали и закрепления");
                row->layout()->addWidget(check);
                stockModes.insert(mode, check);
                connect(check, &QCheckBox::toggled, this, [this, mode](bool on)
                {
                    Q_EMIT valueEdited(mode, on ? "true" : "false");
                });
            }
            connect(row, &ParameterRow::edited, this, &ProcessView::valueEdited);
        }
        if (index == Preparation)
        {
            simulationBlank = new QCheckBox("Заготовка для моделирования", rowHost);
            simulationBlank->setObjectName("simulationBlank");
            simulationBlank->setToolTip("WORKPIECE задаёт только изображение заготовки в симуляторе SINUMERIK. "
                                        "Не задаёт движения и не заменяет установку заготовки на станке. "
                                        "Снимите флажок, чтобы выпустить УП без WORKPIECE.");
            simulationBlank->installEventFilter(this);
            rowForm->addWidget(simulationBlank);
            connect(simulationBlank, &QCheckBox::toggled, this,
                    [this](bool on) { Q_EMIT valueEdited("simulationBlank", on ? "true" : "false"); });
            parameterGroup("Закрепление", "fixtureParameters");
            fixtureParameters = rowHost;
            secondFixture = new QListWidget(rowHost);
            secondFixture->setWordWrap(true);
            secondFixture->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            secondFixture->setObjectName("secondFixtureFacts");
            secondFixture->setItemDelegate(new ItemDelegate(secondFixture));
            secondFixture->installEventFilter(this);
            rowForm->addWidget(secondFixture);
        }
        if (index == Tooling)
            boringToolCard->layout()->addWidget(boringSketch);
        if (index == Tooling)
        {
            programTools = new ProgramTools(content);
            form->addWidget(programTools);
        }
        form->addStretch();
        pageRows.append(group);
        scroll->setWidget(content);
        pages->addWidget(scroll);
    }
    diagram = new ProcessDiagram(this);
    connect(programTools, &ProgramTools::useSelected, this, [this](const QString& id, const QString&, const QString& setup)
    {
        if (!setup.isEmpty())
            setupChoice->setCurrentIndex(setup == setupChoice->button(1)->text() ? 1 : 0);
        diagram->highlight(id);
    });
    layout->addWidget(diagram, 4);
    connect(setupChoice, &SetupSelector::currentIndexChanged, this, [this] { updateContext(); });
    for (auto row : rows)
        connect(row, &ParameterRow::activated, this,
                [this, row](const QString& key)
                {
                    focusedField = key;
                    diagram->highlight(key == "cutoffWidth" ? key
                                       : fieldSections.value(key) == Tooling
                                           ? (key.startsWith("outer") || key.startsWith("customOuter") ? "outerTooling"
                                              : key.startsWith("body") || key.startsWith("customBody")
                                                  ? "bodyTooling"
                                                  : "boringTooling")
                                           : key);
                    for (auto* parent = row->parentWidget(); parent; parent = parent->parentWidget())
                        if (auto* scroll = qobject_cast<QScrollArea*>(parent))
                        {
                            scroll->ensureWidgetVisible(row, 0, 12);
                            break;
                        }
                });
    connect(pages, &QStackedWidget::currentChanged, this, &ProcessView::updateContext);
    connect(secondFixture, &QListWidget::currentRowChanged, this,
            [this](int i) { diagram->highlight(i == 0 ? "gripLength" : ""); });
    setParameters(Parameters());
}
void ProcessView::setParameters(const Parameters& p)
{
    parameters = p;
    setupChoice->setOperationNumbers(p);
    const QSignalBlocker blankBlocker(simulationBlank);
    simulationBlank->setChecked(p.b("simulationBlank"));
    for (auto it = stockModes.cbegin(); it != stockModes.cend(); ++it)
    {
        const QSignalBlocker blocker(it.value());
        it.value()->setChecked(p.b(it.key()));
    }
    auto display = p;
    const auto sizes = calculate(p);
    display.set("blankLength", sizes.rawStockLength);
    display.set("blankOverhang", sizes.stockOverhang);
    for (auto row : rows)
    {
        row->setParameters(display);
    }
    diagram->setParameters(p);
    try
    {
        const auto tool = boringTool(p);
        const auto allowedOverhang =
            std::max(0., std::min({p.n("boringOverhang"), tool.maxOverhang,
                                   tool.length - std::max(p.n("boringClamp"), 4 * tool.diameter)}));
        const auto reach = std::max(0., allowedOverhang - 5);
        boringSketch->setMountedBar(tool, p.n("boringOverhang"), p.n("boringClamp"));
        boringToolCard->setToolTip(tr("Вылет до %1 мм\nВход с отводом от Ø%2 мм\nГлубина до %3 мм")
            .arg(localized(tool.maxOverhang), localized(tool.minBore + 2 * p.n("clearanceX")), localized(reach)));
    }
    catch (const std::exception&)
    {
        boringToolCard->setToolTip({});
        boringSketch->setTool({});
    }
    setupChoice->button(1)->setToolTip(tr("Второй установ после отрезки и переворота\nДлина заготовки %1 мм\nДлина детали %2 мм")
        .arg(localized(sizes.cutLength), localized(sizes.targetLength)));
    const QSignalBlocker factsBlocker(secondFixture);
    const int selected = secondFixture->currentRow();
    secondFixture->clear();
    secondFixture->addItems(
        {tr("Захват за Ø%1 × %2 мм").arg(localized(sizes.targetBodyDiameter),
                                        localized(sizes.secondClampEnd - sizes.secondClampStart)),
         tr("Карман Ø%1 × %2 мм").arg(localized(sizes.softJawPocketDiameter), localized(sizes.softJawPocketDepth)),
         "Упор по первому торцу"});
    secondFixture->item(0)->setToolTip(tr("Пояс %1…%2 мм от первого торца")
        .arg(localized(sizes.secondClampStart), localized(sizes.secondClampEnd)));
    secondFixture->setCurrentRow(std::max(0, selected));
    updateContext();
}
void ProcessView::updateContext()
{
    const int section = pages->currentIndex();
    if (section < 0)
        return;
    const bool second = setupChoice->currentIndex() == 1;
    resetStock->setVisible(!second);
    boringToolCard->setVisible(!second);
    partingParameters->setVisible(!second);
    simulationBlank->setVisible(!second && parameters.s("controller") == "sinumerik840dsl");
    diagram->setSetup(second ? 1 : 0);
    secondFixture->setVisible(second);
    fixtureParameters->setVisible(second);
    for (auto row : rows)
    {
        if (fieldSections.value(row->key) == Tooling)
            row->setVisible((!second || row->key.startsWith("outer") || row->key.startsWith("customOuter")) &&
                            (!row->key.startsWith("customBoring") || parameters.s("boringTool") == "custom") &&
                            (row->key != "customOuterName" || parameters.s("outerTool") == "custom") &&
                            (row->key != "customBodyName" || parameters.s("bodyTool") == "custom"));
        if (row->key == "blankLength" || row->key == "blankOverhang" || row->key == "stockDiameter" ||
            row->key == "stockBore" || row->key == "frontFacingAllowance" || row->key == "cutoffWidth")
            row->setVisible(!second);
        if (row->key == "depthInside")
            row->setVisible(!second);
        if (row->key == "depthOutside")
        {
            row->setCaption(second ? "Глубина торцевого прохода ap, мм" : field(row->key).label + ", мм");
            row->setToolTip(second ? "Осевой съём за один черновой проход заднего торца." : field(row->key).note);
        }
    }
    if (section == Tooling)
    {
        const bool outer = second || focusedField.startsWith("outer") || focusedField.startsWith("customOuter");
        const bool body = focusedField.startsWith("body") || focusedField.startsWith("customBody");
        diagram->highlight(focusedField == "cutoffWidth" && !second           ? "cutoffWidth"
                           : outer                                            ? "outerTooling"
                           : body                                             ? "bodyTooling"
                           : fieldSections.value(focusedField, -1) == Tooling ? "boringTooling"
                                                                              : "tooling");
    }
    else
    {
        QString key;
        for (auto row : pageRows[section])
            if (!row->isHidden() && row->input->isEnabled())
            {
                if (key.isEmpty())
                    key = row->key;
                if (row->key == focusedField)
                {
                    key = focusedField;
                    break;
                }
            }
        diagram->highlight(key);
    }
}
void ProcessView::setErrors(const QVector<Error>& errors)
{
    for (auto row : rows)
    {
        bool bad = false;
        for (const auto& e : errors)
            if (e.field == row->key)
                bad = true;
        row->setError(bad);
    }
}
void ProcessView::focusField(const QString& key)
{
    if (!fieldSections.contains(key))
        return;
    if ((fieldSections.value(key) == Tooling && !key.startsWith("outer") && !key.startsWith("customOuter")) ||
        QStringList{"depthInside", "blankLength", "blankOverhang", "stockDiameter", "stockBore", "frontFacingAllowance"}
            .contains(key))
        setupChoice->setCurrentIndex(0);
    setSection(fieldSections[key]);
    for (auto row : rows)
        if (row->key == key)
        {
            (row->choices && !row->choices->isEditable() ? static_cast<QWidget*>(row) : row->input)->setFocus();
            return;
        }
}
void ProcessView::setSection(int index)
{
    if (index >= Preparation && index <= Regimes)
        pages->setCurrentIndex(index);
}
int ProcessView::sectionIndex() const
{
    return pages->currentIndex();
}
QWidget* ProcessView::takeMetadataPage()
{
    auto* metadata = pages->widget(Metadata);
    if (metadata)
        pages->removeWidget(metadata);
    return metadata;
}
bool ProcessView::eventFilter(QObject* object, QEvent* e)
{
    if (object == simulationBlank && e->type() == QEvent::FocusIn)
        if (auto scroll = qobject_cast<QScrollArea*>(pages->currentWidget()))
            scroll->ensureWidgetVisible(simulationBlank, 0, 12);
    if (object == secondFixture && e->type() == QEvent::FocusIn)
    {
        diagram->highlight(secondFixture->currentRow() == 0 ? "gripLength" : "");
        if (auto scroll = qobject_cast<QScrollArea*>(pages->currentWidget()))
            scroll->ensureWidgetVisible(secondFixture, 0, 12);
    }
    return QWidget::eventFilter(object, e);
}
} // namespace pf::ui
