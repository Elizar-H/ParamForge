#include "profile_tools.h"
#include "core/card_additions.h"
#include "profile_view.h"
#include "controls.h"
#include <QSet>
#include "tool_table.h"
#include "tool_catalog.h"
#include "theme.h"
#include "tool_pages.h"
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QStackedWidget>
#include <QTableWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <limits>

namespace pf::ui
{
namespace
{
void choices(QComboBox* box, const QList<QPair<QString, QString>>& options, const QString& value)
{
    bool same = box->count() == options.size();
    for (int i = 0; same && i < box->count(); ++i)
        same = box->itemData(i).toString() == options[i].first && box->itemText(i) == options[i].second;
    if (!same)
    {
        box->clear();
        for (const auto& [id, label] : options)
            box->addItem(label, id);
    }
    box->setCurrentIndex(box->findData(value));
}

QString capacity(double available, double required)
{
    const auto margin = roundTo(available - required, 4);
    if (margin < 0)
        return QString("Не хватает %1 мм").arg(localized(-margin));
    if (margin == 0)
        return QStringLiteral("Без запаса");
    return QString("Запас %1 мм").arg(localized(margin));
}

bool needsHolder(const TurningProfile& profile, const SurfaceCut& step, const ProfileTool& tool,
                 const Parameters& params, const Calculations& calc, const QHash<QString, SplitBore>& split)
{
    return tool.internal && calc.clearIn > 0 && profile.matchesToolType(step.surface, tool) &&
           (!tool.fitsStockOpening(calc) || toolDemand(profile, step, tool, params, split).tooDeep(tool));
}
} // namespace

std::optional<ProfileTool> copyForProject(const TurningProfile& profile, ProfileTool tool)
{
    // A row marked T already belongs to this project. A library template has no station.
    if (tool.number > 0 && !tool.id.isEmpty())
        if (const auto* existing = profile.tool(tool.id))
            return *existing;
    int number = 1;
    while (number <= 99 && std::any_of(profile.tools.cbegin(), profile.tools.cend(),
                                      [number](const auto& t) { return t.number == number; }))
        ++number;
    if (number > 99)
        return std::nullopt;
    int serial = 1;
    while (profile.tool("tool" + QString::number(serial)))
        ++serial;
    tool.id = "tool" + QString::number(serial);
    tool.number = number;
    tool.corrector = 1;
    return tool;
}

// Use a detached assignment: a different reach can change the setup or split a
// through bore. The program and the draft in the editor must remain untouched.
QHash<QString, BorePreview> previewBores(Parameters params, TurningProfile part, const ProfileTool& tool,
                                         const QStringList& surfaces, bool finishing, const QString& replacing)
{
    if (!part.tool(tool.id))
        part.tools.append(tool);
    for (auto& step : part.cuts)
        if (surfaces.contains(step.surface))
        {
            if (replacing.isEmpty())
                (finishing ? step.finishTool : step.tool) = tool.id;
            else
            {
                if (step.tool == replacing) step.tool = tool.id;
                if (step.finishTool == replacing) step.finishTool = tool.id;
            }
        }
    params.set("turning", part.json());
    params = resolveProfile(params);
    part = profileOf(params);
    const auto calc = profileCalculations(params, part);
    const auto split = splitBores(part, params, calc);
    QHash<QString, BorePreview> result;
    for (const auto& step : std::as_const(part.cuts))
    {
        if (!surfaces.contains(step.surface))
            continue;
        auto& row = result[step.surface];
        const auto depths = split.constFind(step.surface);
        if (depths != split.cend())
        {
            row.setup = operationNumber(params, "010") + '\n' + operationNumber(params, "020");
            row.depth = localized(depths->frontDepth) + '\n' + localized(depths->backDepth);
            continue;
        }
        row.setup = operationNumber(params, step.setup);
        const auto need = toolDemand(part, step, tool, params, split);
        row.depth = localized(need.depth);
        if (need.tooDeep(tool))
            row.issue = QObject::tr("%1 · %2. Нужно %3 мм, доступно %4 мм. Не хватает %5 мм.")
                .arg(row.setup, part.label(step.surface), row.depth, localized(tool.reach), localized(need.depth - tool.reach));
        else if (const auto problems = setupProblems(part, step, params, calc, false); !problems.isEmpty())
            row.issue = row.setup + " · " + part.label(step.surface) + ". " + problems.join(", ");
    }
    return result;
}

ToolFitSummary describeToolFit(const ProfileTool& tool, const TurningProfile& profile, const Parameters& params,
                               const Calculations& calc, const QHash<QString, SplitBore>& split)
{
    if (tool.drill)
    {
        if (!profile.needsDrilling(params) || profile.drilling.tool != tool.id)
            return {0, false, {}, {}};
        return {1, false,
                QObject::tr("До вершины %1 мм. %2").arg(localized(calc.drillDepth), capacity(tool.reach, calc.drillDepth)),
                (profile.blind ? QObject::tr("Полный Ø%1 мм до дна расточки на глубине %2 мм.")
                               : QObject::tr("Полный Ø%1 мм до плоскости отрезки на глубине %2 мм."))
                    .arg(localized(calc.boreEntryDiameter), localized(profile.blind ? profile.boreDepth(true) : calc.cutLength)),
                0, calc.drillDepth};
    }
    // Check the limiting surface of each kind. A through bore can use two
    // different programmed depths, and two grooves can differ in width.
    int uses = 0;
    bool replace = false, mismatch = false, rounded = false;
    double narrowest = std::numeric_limits<double>::infinity(), deepest = 0;
    QStringList details;
    for (const auto& step : std::as_const(profile.cuts))
    {
        if (!step.usesTool(tool.id))
            continue;
        ++uses;
        if (!profile.matchesToolType(step.surface, tool))
        {
            mismatch = true;
            continue;
        }
        if (!tool.internal && tool.grooveWidth <= 0)
            continue;
        const auto need = toolDemand(profile, step, tool, params, split);
        deepest = std::max(deepest, need.depth);
        if (tool.grooveWidth > 0)
        {
            narrowest = std::min(narrowest, need.grooveWidth);
            rounded |= !need.tooNarrow(tool) && tool.plungeColumns(need.grooveWidth) == 0;
        }
        replace |= tool.internal && calc.clearIn > 0 && (!tool.fitsStockOpening(calc) || need.tooDeep(tool));
        const auto pair = split.constFind(step.surface);
        const auto description =
            pair == split.cend()
                ? QObject::tr("%1 — %2 мм").arg(operationNumber(params, step.setup), localized(need.depth))
                : QObject::tr("%1 — %2 мм, %3 — %4 мм").arg(operationNumber(params, "010"), localized(pair->frontDepth),
                                                               operationNumber(params, "020"), localized(pair->backDepth));
        details << profile.label(step.surface) + "   " + description;
    }
    QStringList lines;
    if (mismatch)
        lines << QObject::tr("Тип инструмента не подходит к поверхности. Проверьте назначение в разделе «Обработка».");
    if (!details.isEmpty())
    {
        if (tool.internal)
        {
            details.prepend(
                QObject::tr("%1 Ø%2 мм. С отводом остаётся %2 − 2 × %3 = %4 мм.")
                    .arg(profile.needsDrilling(params) ? QObject::tr("После сверления") : QObject::tr("Отверстие заготовки"),
                         localized(calc.boreEntryDiameter), localized(params.n("clearanceX")), localized(calc.clearIn)));
            lines << (calc.clearIn > 0 ? QObject::tr("Вход с отводом Ø%1 мм. %2")
                                             .arg(localized(calc.clearIn), capacity(calc.clearIn, tool.minBore))
                                       : profile.needsDrilling(params) && !calc.drillDepth
                                          ? QObject::tr("Сначала выберите сверло для прутка.")
                                          : QObject::tr("Проверьте диаметр отверстия и радиальный отвод."));
        }
        else
        {
            lines << QObject::tr("Канавка %1 мм. %2").arg(localized(narrowest), capacity(narrowest, tool.grooveWidth));
            if (rounded)
                lines << QObject::tr("Для плоского дна нужна прямая кромка между радиусами.");
        }
        lines << QObject::tr("Глубина до %1 мм. %2").arg(localized(deepest), capacity(tool.reach, deepest));
    }
    const auto width = tool.internal ? calc.clearIn : std::isfinite(narrowest) ? narrowest : 0.;
    return {uses, replace, lines.join('\n'), details.join('\n').toHtmlEscaped(),
            details.isEmpty() ? 0. : width, deepest};
}

ToolKind toolKind(const ProfileTool& tool)
{
    return tool.drill ? ToolKind::Drill : tool.internal ? ToolKind::Boring
                      : tool.grooveWidth > 0 ? ToolKind::Grooving : ToolKind::Outside;
}

ToolKind requiredToolKind(const TurningProfile& profile, const QString& surface)
{
    if (surface == "drill")
        return ToolKind::Drill;
    if (profile.externalGroove(surface))
        return ToolKind::Grooving;
    const auto bore = std::any_of(profile.inner.cbegin(), profile.inner.cend(), [&](const auto& l) { return l.id == surface; });
    return bore ? ToolKind::Boring : ToolKind::Outside;
}

QString toolKindName(ToolKind kind)
{
    switch (kind)
    {
        case ToolKind::Boring: return QObject::tr("Расточная оправка");
        case ToolKind::Grooving: return QObject::tr("Канавочный резец");
        case ToolKind::Drill: return QObject::tr("Сверло");
        default: return QObject::tr("Наружный резец");
    }
}

ToolReachText toolReachText(ToolKind kind)
{
    switch (kind)
    {
        case ToolKind::Drill:
            return {QObject::tr("Рабочая длина, мм"),
                    QObject::tr("Допустимая глубина от торца до острия сверла. Включает высоту конической вершины.")};
        case ToolKind::Boring:
            return {QObject::tr("Глубина расточки, мм"),
                    QObject::tr("Максимальная глубина расточки по оси отверстия для этой оправки.")};
        case ToolKind::Grooving:
            return {QObject::tr("Макс. врезание, мм"),
                    QObject::tr("Допустимая глубина врезания по радиусу от поверхности заготовки до дна канавки.")};
        default: return {};
    }
}

QString toolSize(const ProfileTool& t)
{
    if (t.drill)
        return "Ø" + localized(t.drill->diameter);
    if (t.internal)
        return "мин. Ø" + localized(t.minBore);
    if (t.grooveWidth)
        return "b " + localized(t.grooveWidth);
    return "R" + localized(t.noseRadius);
}

bool ProfileView::drillSelected() const
{
    return selectedCut == "drill" && profile.needsDrilling(params);
}

QString ProfileView::assignedTool(bool finishing)
{
    const auto* step = cut();
    return drillSelected() ? profile.drilling.tool : step ? step->toolFor(finishing) : QString{};
}

void ProfileView::clearToolFilter()
{
    const QSignalBlocker search(toolSearch), filter(toolFilter);
    toolSearch->clear();
    toolFilter->setCurrentIndex(0);
}

void ProfileView::selectSurface(const QString& feature, Qt::KeyboardModifiers modifiers)
{
    if (!technology || panels->currentIndex() == 0 || !selectionTarget.isEmpty())
        return;
    if (panels->currentIndex() == 2)
        return selectCut(feature);
    const auto surface = feature.section('/', 0, 0);
    if ((!toolUses->isHidden() && toolUses->pickSurface(surface, modifiers)) || catalogOpen())
        return;
    for (const auto& step : std::as_const(profile.cuts))
        if (step.surface == surface && profile.tool(step.tool))
        {
            // Clicking a surface shared by two cutters keeps the active one.
            const auto id = step.usesTool(selectedTool) ? selectedTool : step.tool;
            const auto* rows = library->model();
            if (!rows->rowCount() || rows->match(rows->index(0, 0), Qt::UserRole, id, 1, Qt::MatchExactly).isEmpty())
                clearToolFilter();
            if (library->selectionModel()->selectedRows().size() > 1)
                library->clearSelection();
            selectedTool = id;
            selectedUses = {surface};
            groupCuts.clear();
            selectedCut = surface;
            refresh();
            return;
        }
}

namespace
{
ToolAssignments::Row surfaceRow(const Parameters& params, const TurningProfile& profile, const SurfaceCut& step, bool split,
                                 compute::CutStages stages)
{
    const auto* land = profile.land(step.surface);
    const auto* prior = profile.tool(step.tool);
    const auto numbers = split ? operationNumber(params, "010") + '\n' + operationNumber(params, "020")
                               : operationNumber(params, step.setup);
    // A replacement changes the primary tool only. An explicit finishing
    // assignment survives it, even if it currently points to the same tool.
    if (stages == compute::CutStages::None)
        stages = step.finishPass && !step.finishTool.isEmpty() ? compute::CutStages::RoughOnly
                                                               : compute::cutStages(step, step.tool);
    return {step.surface, numbers, profile.label(step.surface),
            land ? localized(land->diameter.nominal) : QString{},
            land ? localized(land->length.nominal) : QString{},
            prior ? "T" + QString::number(prior->number) : QString{},
            land && profile.derivedBoreLength(step.surface), stages};
}

// Preview a drill in a detached copy. A template's ID/position is not
// evidence that this assembly has been set up on the machine.
Calculations trialDrill(const Parameters& params, TurningProfile part, ProfileTool tool)
{
    tool.id = "preview";
    while (part.tool(tool.id))
        tool.id.append('_');
    part.drilling.tool = tool.id;
    part.tools.append(tool);
    return profileCalculations(params, part);
}
} // namespace

void ProfileView::updateToolSelection(const ProfileTool& tool, const QHash<QString, SplitBore>& split)
{
    QList<ToolAssignments::Row> assigned, available;
    if (tool.drill)
    {
        if (!profile.needsDrilling(params) || profile.drilling.tool != tool.id)
            return previewDrill(tool);
        assigned.append({"drill", operationNumber(params, "010"), tr("Осевое сверление"), localized(tool.drill->diameter), {}, {}});
    }
    for (const auto& step : std::as_const(profile.cuts))
    {
        const auto stages = compute::cutStages(step, tool.id);
        const bool used = stages != compute::CutStages::None;
        if (used || profile.matchesToolType(step.surface, tool))
            (used ? assigned : available).append(surfaceRow(params, profile, step, split.contains(step.surface), stages));
    }
    toolUses->setRows(tool.id, tool.number, assigned, available, selectedUses);
}

void ProfileView::previewDrill(const ProfileTool& tool)
{
    if (!profile.needsDrilling(params))
    {
        const auto note = profile.inner.isEmpty() ? tr("В детали нет отверстия")
                                                  : tr("В заготовке уже есть отверстие Ø%1").arg(localized(params.n("stockBore")));
        if (!selectionTarget.isEmpty())
            toolCatalog->setConstraint(note);
        else
            toolUses->compare(note, {}, {});
        return;
    }
    previewStock = trialDrill(params, profile, tool);
    const auto& calc = *previewStock;
    ToolAssignments::Row row{"drill", operationNumber(params, "010"), tr("Сверление"), localized(tool.drill->diameter), {}, {}};
    row.limit = localized(calc.drillDepth);
    if (calc.boreEntryDiameter >= profile.smallestBoreTarget())
    {
        row.issue = tr("Для расточки нужно сверло меньше Ø%1").arg(localized(profile.smallestBoreTarget()));
        row.problem = ToolAssignments::Row::Problem::Diameter;
    }
    else if (calc.drillDepth > tool.reach + 1.e-8)
        row.issue = tr("По длине не хватает %1 мм").arg(localized(calc.drillDepth - tool.reach));
    else
    {
        const ProfileTool* limiting = nullptr;
        for (const auto& step : std::as_const(profile.cuts))
            for (const auto& id : step.assignedTools())
                if (const auto* bar = profile.tool(id); bar && bar->internal && !bar->fitsStockOpening(calc) &&
                    (!limiting || bar->minBore > limiting->minBore))
                    limiting = bar;
        if (limiting)
        {
            row.issue = tr("Для T%1 не хватает %2 мм по диаметру")
                            .arg(limiting->number).arg(localized(roundTo(limiting->minBore - calc.clearIn)));
            row.problem = ToolAssignments::Row::Problem::Diameter;
        }
    }
    auto caption = row.issue.isEmpty() ? tr("Осевое сверление") : row.issue;
    if (!selectionTarget.isEmpty())
    {
        if (!copyForProject(profile, tool))
            row.issue = tr("Все номера T от 1 до 99 заняты.");
        const auto* current = profile.tool(assignedTool());
        const auto prior = current ? tr("Сейчас T%1").arg(current->number) : tr("Сверло не назначено");
        toolCatalog->setConstraint(row.issue, prior + tr(" · До вершины %1 мм").arg(row.limit));
        return;
    }
    toolUses->compare(caption, {row}, tr("До вершины, мм"));
}

void ProfileView::previewCatalogTool()
{
    // Only the transition picker has a target. Browsing the shared catalog
    // must not calculate or display assignments for the open part.
    previewStock.reset();
    const auto* tool = toolCatalog->currentTool();
    if (!tool || selectionTarget.isEmpty())
        return;
    if (tool->drill)
        return previewDrill(*tool);
    const auto* step = cut();
    const auto candidate = copyForProject(profile, *tool);
    if (!candidate)
        return toolCatalog->setConstraint(tr("Все номера T от 1 до 99 заняты."));
    if (!step || step->surface != selectionTarget || !profile.matchesToolType(selectionTarget, *tool))
        return toolCatalog->setConstraint(tr("Тип инструмента не подходит к поверхности."));
    const auto* current = profile.tool(assignedTool(selectingFinish));
    const auto prior = current ? tr("Сейчас T%1").arg(current->number) : tr("Инструмент не назначен");
    const auto calc = profileCalculations(params, profile);
    if (!groupCuts.isEmpty())
    {
        const auto bores = tool->internal && tool->fitsStockOpening(calc)
            ? previewBores(params, profile, *candidate, groupCuts, selectingFinish) : QHash<QString, BorePreview>{};
        const auto count = tr("Выбрано поверхностей · %1").arg(groupCuts.size());
        for (const auto& target : std::as_const(profile.cuts))
        {
            if (!groupCuts.contains(target.surface))
                continue;
            const auto need = toolDemand(profile, target, *tool, params, {});
            QString problem;
            if (!profile.matchesToolType(target.surface, *tool))
                problem = tr("Не подходит тип инструмента");
            else if (tool->internal)
                problem = tool->fitsStockOpening(calc) ? bores.value(target.surface).issue : tr("Оправка не входит в отверстие");
            else if (tool->grooveWidth > 0 && (need.tooNarrow(*tool) || !tool->plungeColumns(need.grooveWidth)))
                problem = tr("Пластина не подходит по ширине канавки");
            else if (need.tooDeep(*tool))
                problem = tr("По глубине не хватает %1 мм").arg(localized(need.depth - tool->reach));
            if (!problem.isEmpty())
                return toolCatalog->setConstraint(profile.label(target.surface) + " · " + problem, count);
        }
        return toolCatalog->setConstraint({}, count);
    }
    const auto need = toolDemand(profile, *step, *tool, params, {});
    QString issue;
    QStringList values{prior};
    if (tool->internal)
    {
        if (!tool->fitsStockOpening(calc))
            issue = calc.clearIn > 0 ? tr("Вход с отводом Ø%1 · не хватает %2 мм")
                .arg(localized(calc.clearIn), localized(tool->minBore - calc.clearIn))
                : tr("Нет отверстия для входа оправки");
        else
        {
            const auto view = previewBores(params, profile, *candidate, {step->surface}, selectingFinish).value(step->surface);
            const auto setups = view.setup.split('\n'), depths = view.depth.split('\n');
            for (int i = 0; i < setups.size() && i < depths.size(); ++i)
                values << tr("%1 — %2 мм").arg(setups[i], depths[i]);
            issue = view.issue;
        }
    }
    else if (tool->grooveWidth > 0)
    {
        values << tr("Глубина %1 мм").arg(localized(need.depth));
        if (need.tooNarrow(*tool))
            issue = tr("Пластина шире канавки на %1 мм").arg(localized(tool->grooveWidth - need.grooveWidth));
        else if (!tool->plungeColumns(need.grooveWidth))
            issue = tr("Нет прямой кромки для дна канавки");
    }
    if (!tool->internal && issue.isEmpty() && need.tooDeep(*tool))
        issue = tr("По глубине не хватает %1 мм").arg(localized(need.depth - tool->reach));
    toolCatalog->setConstraint(issue, values.join(" · "));
}

void ProfileView::showToolPrograms()
{
    QSet<QString> assigned;
    for (const auto& cut : std::as_const(profile.cuts))
        for (const auto& id : cut.assignedTools())
            assigned.insert(id);
    if (profile.needsDrilling(params))
        assigned.insert(profile.drilling.tool);
    for (int row = 0; row < library->rowCount(); ++row)
    {
        const auto* key = library->item(row, 0);
        if (!key)
            continue;
        const auto id = key->data(Qt::UserRole).toString();
        auto* cell = library->item(row, 3);
        if (!cell)
        {
            cell = new QTableWidgetItem;
            library->setItem(row, 3, cell);
            cell->setTextAlignment(Qt::AlignCenter);
        }
        const auto programs = toolUses->programsFor(id);
        const bool used = assigned.contains(id);
        cell->setText(!programs.isEmpty() ? programs.join(", ") : used ? QStringLiteral("…") : QStringLiteral("—"));
        cell->setToolTip(!programs.isEmpty() ? tr("Операции %1").arg(programs.join(", ")) :
                         used ? tr("Нет рассчитанной УП") : tr("Не назначен"));
        cell->setData(Qt::AccessibleTextRole, cell->toolTip());
    }
}

QStringList ProfileView::selectedToolIds() const
{
    QStringList ids;
    for (const auto& index : library->selectionModel()->selectedRows())
    {
        const auto id = index.data(Qt::UserRole).toString();
        if (profile.tool(id))
            ids.append(id);
    }
    return ids;
}

QStringList ProfileView::removableTools() const
{
    QSet<QString> assigned;
    for (const auto& step : profile.cuts)
        for (const auto& id : step.assignedTools())
            assigned.insert(id);
    if (profile.needsDrilling(params))
        assigned.insert(profile.drilling.tool);
    auto ids = selectedToolIds();
    ids.removeIf([&](const auto& id) { return assigned.contains(id); });
    ids.sort();
    return ids;
}

void ProfileView::updateToolRemoval()
{
    const auto count = removableTools().size();
    removeTool->setEnabled(count > 0);
    removeTool->setToolTip(count > 1 ? tr("Удалить свободные инструменты из проекта (%1)").arg(count)
                          : count == 1 ? tr("Удалить из проекта")
                                       : tr("Сначала замените инструмент в его переходах"));
}

void ProfileView::refreshToolTable()
{
    auto query = toolSearch->text().simplified();
    if (query.size() > 1 && query.startsWith(u'Т', Qt::CaseInsensitive) && query.at(1).isDigit())
        query[0] = u'T';
    const int kind = toolFilter->currentIndex() - 1;
    const auto id = selectedTool;
    QList<const ProfileTool*> tools;
    for (const auto& t : std::as_const(profile.tools))
    {
        const auto text = QString("T%1 D%2 %3").arg(t.number).arg(t.corrector).arg(t.name);
        if ((kind < 0 || kind == int(toolKind(t))) &&
            (text.contains(query, Qt::CaseInsensitive) || (t.id == id && toolName->hasFocus())))
            tools.append(&t);
    }
    std::stable_sort(tools.begin(), tools.end(), [](const auto* a, const auto* b) { return a->number < b->number; });
    library->setVisible(!tools.isEmpty());
    emptyTools->setVisible(tools.isEmpty());
    if (library->rowCount() != tools.size())
    {
        library->showEditors(-1, {});
        library->setRowCount(int(tools.size()));
    }
    if (tools.isEmpty())
    {
        selectedTool.clear();
        selectedUses.clear();
        return;
    }
    int current = 0;
    for (int row = 0; row < library->rowCount(); ++row)
    {
        const auto& tool = *tools.at(row);
        const QStringList values{QString::number(tool.number), QString::number(tool.corrector), tool.name};
        for (int col = 0; col < values.size(); ++col)
        {
            auto* cell = library->item(row, col);
            if (!cell)
            {
                cell = new QTableWidgetItem;
                library->setItem(row, col, cell);
            }
            cell->setText(values[col]);
            if (col == 2)
                cell->setToolTip(values[col].toHtmlEscaped());
        }
        library->item(row, 0)->setData(Qt::UserRole, tool.id);
        library->item(row, 2)->setIcon(toolIcon(toolKind(tool)));
        if (tool.id == id)
            current = row;
    }
    library->fitRows();
    showToolPrograms();
    const auto* t = tools[current];
    if (selectedTool != t->id)
        selectedUses.clear();
    selectedTool = t->id;
    if (library->currentRow() != current || !library->currentItem() || library->selectionModel()->selectedRows().isEmpty())
        library->setCurrentCell(current, 0, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    if (library->selectionModel()->selectedRows().size() > 1)
        library->showEditors(-1, {});
    else
        library->showEditors(current, {toolNo, corrector, toolName});
}

void ProfileView::refreshToolHeading()
{
    const auto* t = profile.tool(selectedTool);
    toolHeader->setVisible(t != nullptr);
    if (!t)
        return;
    const auto count = library->selectionModel()->selectedRows().size();
    if (count > 1)
    {
        const auto free = removableTools().size();
        toolHeading->setText(free ? tr("Выбрано %1  ·  Свободно %2").arg(count).arg(free)
                                  : tr("Выбрано %1  ·  Все используются").arg(count));
        toolHeading->setToolTip(tr("На чертеже показаны поверхности выбранных инструментов. "
                                   "Удалить можно только свободные инструменты."));
        return;
    }
    toolHeading->setText(tr("T%1 D%2  ·  %3").arg(t->number).arg(t->corrector).arg(toolKindName(toolKind(*t))));
    toolHeading->setToolTip(toolCorrectorHint());
}

void ProfileView::refreshTools(const Calculations& calc, const QHash<QString, SplitBore>& split)
{
    const bool catalog = panels->currentIndex() == 1;
    previewStock.reset();
    if (catalog)
        refreshToolTable();
    if (catalogOpen())
        toolCatalog->setProjectTools(profile.tools);
    if (!selectionTarget.isEmpty())
        previewCatalogTool();
    const bool drilling = drillSelected();
    const auto* current = drilling ? nullptr : cut();
    const auto surface = drilling ? QString("drill") : selectedCut;
    const auto assignedId = assignedTool();
    const auto* assigned = profile.tool(assignedId);
    QList<QPair<QString, QString>> suitable;
    for (const auto& tool : std::as_const(profile.tools))
    {
        auto title = QString("T%1 D%2 — %3").arg(tool.number).arg(tool.corrector).arg(tool.name);
        if (tool.drill && !tool.name.endsWith(toolSize(tool)))
            title += " " + toolSize(tool);
        if (profile.matchesToolType(surface, tool))
            suitable.append({tool.id, title});
        else if (current && current->usesTool(tool.id))
            suitable.append({tool.id, tr("T%1 D%2 — неподходящий тип").arg(tool.number).arg(tool.corrector)});
    }
    const auto different = [&](bool finishing, const QString& id)
    {
        return !groupCuts.isEmpty() && std::any_of(profile.cuts.cbegin(), profile.cuts.cend(), [&](const SurfaceCut& c) {
            return groupCuts.contains(c.surface) && (finishing ? c.finishTool : c.tool) != id;
        });
    };
    const auto fill = [&](QComboBox* box, const QString& id, bool finishing)
    {
        auto items = suitable;
        if (finishing)
        {
            const bool same = assigned && !different(false, assignedId);
            if (same)
                items.removeIf([&](const auto& item) { return item.first == assignedId && item.first != id; });
            items.prepend({QString{}, same ? tr("Тем же резцом · T%1").arg(assigned->number) : tr("Тем же резцом")});
        }
        else if (items.isEmpty() || (drilling && !assigned))
            items.prepend({QString{}, drilling ? tr("Выбрать сверло…") : tr("Выбрать инструмент…")});
        choices(box, items, id);
        box->setIconSize({30, 20});
        for (int i = 0; i < box->count(); ++i)
            if (const auto* candidate = profile.tool(box->itemData(i).toString()))
            {
                box->setItemIcon(i, toolIcon(toolKind(*candidate)));
                if (profile.matchesToolType(surface, *candidate))
                {
                    const auto t = "T" + QString::number(candidate->number);
                    const auto td = t + " D" + QString::number(candidate->corrector);
                    const auto size = toolSize(*candidate);
                    QStringList labels;
                    // Keep the distinction between the two standard outside tools even
                    // when their identical nose radii would be the only visible detail.
                    auto name = candidate->name;
                    if (name.startsWith(tr("Наружный ")))
                    {
                        name.remove(0, tr("Наружный ").size());
                        if (!name.isEmpty())
                            name[0] = name[0].toUpper();
                    }
                    if (!name.isEmpty())
                        labels << td + "  " + name;
                    labels << td + "  " + size << t + "  " + size << td << t;
                    box->setItemData(i, labels, ChoiceList::CompactLabelRole);
                }
            }
        const bool mixed = different(finishing, id);
        box->setPlaceholderText(mixed ? tr("Разные") : drilling ? tr("Выбрать сверло…") : tr("Выбрать инструмент…"));
        if (mixed)
            box->setCurrentIndex(-1);
        const bool shortened = box->fontMetrics().horizontalAdvance(box->currentText()) + 64 > box->width();
        box->setToolTip(shortened ? box->currentText() + "\n" + toolCorrectorHint() : toolCorrectorHint());
    };
    fill(cutTool, assignedId, false);
    if (current && current->finishPass)
        fill(finishTool, current->finishTool, true);
    QString blocked;
    if (current)
        for (const auto& id : current->assignedTools())
            if (const auto* tool = profile.tool(id); tool && needsHolder(profile, *current, *tool, params, calc, split))
            {
                blocked = tool->id;
                replaceHolder->setText(tr("Подобрать оправку вместо T%1…").arg(tool->number));
                break;
            }
    replaceHolder->setProperty("toolId", blocked);
    replaceHolder->setVisible(!blocked.isEmpty() && groupCuts.isEmpty());

    if (!catalog)
        return;
    const auto* t = profile.tool(selectedTool);
    refreshToolHeading();
    if (library->selectionModel()->selectedRows().size() > 1)
    {
        toolSheet->hide();
        toolUses->hide();
        pickHolder->hide();
        assignDrill->hide();
        drillSettings->hide();
        updateToolRemoval();
        return;
    }
    const auto row = [this](QDoubleSpinBox* field, bool visible)
    {
        field->setVisible(visible);
        toolLabels[field]->setVisible(visible);
    };
    toolSheet->setVisible(t != nullptr);
    row(nose, t && !t->drill);

    row(drillDiameter, t && t->drill);
    row(pointAngle, t && t->drill);
    row(minBore, t && t->internal);
    row(reach, t && (t->drill || t->internal || t->grooveWidth > 0));
    row(grooveWidth, t && t->grooveWidth > 0);
    if (t)
    {
        QWidget* previous = toolName;
        for (auto* field : {nose, drillDiameter, minBore, pointAngle, grooveWidth, reach})
            if (!field->isHidden())
            {
                setTabOrder(previous, field);
                previous = field;
            }
    }
    const auto fm = toolLabels[minBore]->fontMetrics();
    const int labelWidth = std::max({fm.horizontalAdvance(toolReachText(ToolKind::Boring).label),
                                     fm.horizontalAdvance(toolReachText(ToolKind::Drill).label),
                                     fm.horizontalAdvance(toolReachText(ToolKind::Grooving).label)}) + 2;
    toolLabels[minBore]->setMinimumWidth(labelWidth);
    toolLabels[nose]->setMinimumWidth(labelWidth);
    toolLabels[drillDiameter]->setMinimumWidth(labelWidth);
    if (!t)
    {
        removeTool->setEnabled(false);
        toolUses->hide();
        assignDrill->hide();
        drillSettings->hide();
        pickHolder->hide();
        return;
    }
    if (toolName->text() != t->name)
    {
        toolName->setText(t->name);
        toolName->setCursorPosition(0);
    }
    if (!toolName->hasFocus())
        toolName->deselect();
    toolName->setToolTip(toolName->fontMetrics().horizontalAdvance(t->name) + 4 > toolName->width()
                             ? t->name.toHtmlEscaped() : QString{});
    toolNo->setValue(t->number);
    corrector->setValue(t->corrector);
    nose->setValue(t->noseRadius);
    minBore->setValue(t->minBore);
    reach->setValue(t->reach);
    grooveWidth->setValue(t->grooveWidth);
    if (t->drill)
    {
        drillDiameter->setValue(t->drill->diameter);
        pointAngle->setValue(t->drill->angle);
    }
    for (auto* cell : {toolNo, corrector, nose, drillDiameter})
        if (!cell->hasFocus())
            cell->findChild<QLineEdit*>()->deselect();

    auto* reachLabel = toolLabels[reach];
    const auto limit = toolReachText(toolKind(*t));
    reachLabel->setText(limit.label);
    reach->setAccessibleName(limit.label);
    reachLabel->setToolTip(limit.hint);

    auto fit = describeToolFit(*t, profile, params, calc, split);
    if (catalog && !catalogOpen())
        updateToolSelection(*t, split);
    assignDrill->setVisible(catalog && t->drill && !fit.uses && profile.needsDrilling(params));
    drillSettings->setVisible(catalog && t->drill && fit.uses && profile.needsDrilling(params));
    if (t->drill && !fit.uses)
    {
        const auto* previous = profile.tool(profile.drilling.tool);
        assignDrill->setText(previous ? tr("Сверление · заменить T%1 на T%2").arg(previous->number).arg(t->number)
                                      : tr("Использовать T%1 для сверления").arg(t->number));
    }
    updateToolRemoval();
    pickHolder->setVisible(fit.offersReplacement);
    // Compare the pending target as well, without changing how many
    // assignments the tool actually has or permitting a used tool's removal.
    const auto targets = toolUses->preview();
    if (catalog && !catalogOpen() && !t->drill && !targets.isEmpty())
    {
        auto proposal = profile;
        for (auto& step : proposal.cuts)
            if (targets.contains(step.surface))
                step.tool = t->id;
        fit = describeToolFit(*t, proposal, params, calc, split);
    }
    const auto check = (fit.summary + '\n' + fit.details).trimmed();
    reach->setToolTip(check.isEmpty() ? reachLabel->toolTip() : check);
    for (auto* field : {minBore, grooveWidth})
        field->setToolTip(check.isEmpty() ? toolLabels[field]->toolTip() : check);
    const auto comparison = [&](QLabel* label, double value, double margin, const QString& caption)
    {
        label->setVisible(value > 0);
        const auto missing = roundTo(-margin, 4);
        label->setText(missing > 0 ? tr("Не хватает %1 мм").arg(localized(missing)) : caption.arg(localized(value)));
        auto colors = label->palette();
        colors.setColor(QPalette::WindowText, missing > 0 ? rapidColor() : muted());
        label->setPalette(colors);
        label->setToolTip(check);
    };
    comparison(widthCheck, fit.openingOrWidth, fit.openingOrWidth - (t->internal ? t->minBore : t->grooveWidth),
               t->internal ? tr("С отводом Ø%1") : tr("Канавка %1 мм"));
    comparison(depthCheck, fit.requiredDepth, t->reach - fit.requiredDepth, tr("Нужно %1 мм"));
}
} // namespace pf::ui
