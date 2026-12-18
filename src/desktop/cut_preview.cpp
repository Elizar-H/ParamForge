#include "cut_preview.h"
#include "controls.h"
#include "route_list.h"
#include "inspection_view.h"
#include "theme.h"
#include <QHeaderView>
#include <QTableWidget>
#include <QTextDocument>
#include <QLabel>
#include <QResizeEvent>
#include <QToolButton>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <algorithm>

namespace pf::ui
{
namespace
{
constexpr int inlineLabelRole = Qt::UserRole + 3;
constexpr int chamferRole = Qt::UserRole + 4;

QString groupPassName(const TurningProfile& shape, const Transition& step)
{
    if (step.endChamfer)
        return step.kind == "inner" ? QObject::tr("Вн. фаска") : QObject::tr("Нар. фаска");
    if (pathStage(step) == PathStage::Drill)
        return QObject::tr("Сверление");
    if (!step.sharedSurfaces.isEmpty())
        return QObject::tr("Общий проход");
    auto name = shape.label(step.surface);
    const auto holePrefix = QObject::tr("Отверстие ");
    if (name.startsWith(holePrefix))
        name = QObject::tr("Отв. %1").arg(name.sliced(holePrefix.size()));
    if (name == QObject::tr("Передний торец"))
        name = QObject::tr("Пер. торец");
    if (name == QObject::tr("Задний торец"))
        name = QObject::tr("Зад. торец");
    return name;
}
} // namespace

// Keep the controls and the drawing still. Only the readout changes length,
// and its tooltip and accessible name always contain the complete values.
class CutPreview::Summary final : public QLabel
{
  public:
    explicit Summary(QWidget* parent) : QLabel(parent)
    {
        setObjectName("cutPreviewSummary");
        setTextFormat(Qt::RichText);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        setMinimumWidth(32);
    }

    void setVariants(const QStringList& values, const QString& hint = {})
    {
        variants = values;
        measure();
        setToolTip(hint.isEmpty() ? accessibleName() : accessibleName() + "\n" + hint);
    }

  protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QLabel::resizeEvent(event);
        choose();
    }

    void changeEvent(QEvent* event) override
    {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::FontChange && !variants.isEmpty())
            measure();
    }

  private:
    QStringList variants;
    QList<int> widths;

    void measure()
    {
        QTextDocument doc;
        doc.setDefaultFont(font());
        doc.setDocumentMargin(0);
        widths.clear();
        for (const auto& value : variants)
        {
            doc.setHtml(value);
            if (widths.isEmpty())
                setAccessibleName(doc.toPlainText());
            widths.append(qCeil(doc.idealWidth()));
        }
        choose();
    }

    void choose()
    {
        for (qsizetype i = 0; i < widths.size(); ++i)
            if (widths[i] <= contentsRect().width())
                return setText(variants[i]);
        setText("…");
    }
};

CutPreview::CutPreview(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    notice = new QLabel(this);
    notice->setObjectName("cutPreviewNotice");
    notice->setTextFormat(Qt::RichText);
    notice->setTextInteractionFlags(Qt::TextBrowserInteraction);
    notice->setContentsMargins(PanelInset, PanelInset, PanelInset, PanelInset);
    connect(notice, &QLabel::linkActivated, this, &CutPreview::problemRequested);
    notice->setWordWrap(true);
    notice->setAlignment(Qt::AlignCenter);
    layout->addWidget(notice, 1);
    path = new TrajectoryCanvas(this);
    path->setObjectName("cutPreviewPath");
    path->setMinimumSize(120, 110);
    path->showAll(false);
    controls = new QWidget(this);
    layout->addWidget(controls);
    layout->addWidget(path, 1);
    auto* header = new QHBoxLayout(controls);
    header->setSpacing(ToolbarGroupGap);
    header->setContentsMargins(SidebarControlInset, SidebarControlInset, SidebarControlInset, SidebarControlInset);
    auto* row = new QHBoxLayout;
    row->setSpacing(0);
    header->addLayout(row);
    row->addWidget(path->fitButton(controls, "cutPreviewFitSelection", true));
    row->addWidget(path->fitButton(controls, "cutPreviewFitTrajectory", false));
    row->addSpacing(ToolbarGroupGap);
    filters = new TrajectoryFilters(TrajectoryFilters::SelectedSurfaces, controls);
    row->addWidget(filters);
    for (auto it = filters->stageButtons.cbegin(); it != filters->stageButtons.cend(); ++it)
    {
        const auto stage = it.key();
        connect(it.value(), &QToolButton::toggled, path, [this, stage](bool visible) { path->showStage(stage, visible); });
    }
    setups = new SetupSelector(controls);
    setups->setObjectName("cutPreviewSetups");
    header->addWidget(setups);
    pass = new QTableWidget(0, 5, this);
    pass->setObjectName("cutPreviewPass");
    pass->setItemDelegate(new ItemDelegate(pass));
    pass->setAccessibleName(tr("Проходы по кадрам УП"));
    pass->setSelectionBehavior(QAbstractItemView::SelectRows);
    pass->setSelectionMode(QAbstractItemView::SingleSelection);
    pass->setEditTriggers(QAbstractItemView::NoEditTriggers);
    pass->setShowGrid(false);
    pass->setFrameShape(QFrame::NoFrame);
    pass->setWordWrap(false);
    pass->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    pass->setHorizontalHeaderLabels({tr("Проход"), "T", tr("X / Z, мм"), tr("об/мин"), tr("Кадры УП")});
    pass->horizontalHeaderItem(0)->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    pass->horizontalHeader()->setMinimumSectionSize(22);
    pass->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    pass->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    pass->verticalHeader()->hide();
    pass->verticalHeader()->setMinimumSectionSize(20);
    pass->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    pass->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    pass->setIconSize({15, 10});
    connect(pass->horizontalHeader(), &QHeaderView::sectionResized, this, [this](int column, int, int width) {
        if (!column && !pass->signalsBlocked() && pass->rowCount() > 1)
            arrangePassRows(width, false);
    });
    pass->setCursor(Qt::PointingHandCursor);
    pass->hide();
    connect(pass, &QTableWidget::currentCellChanged, this, [this](int row)
    {
        if (row > 0 && pass->item(row, 0))
            filters->stageButtons.value(PathStage(pass->item(row, 0)->data(Qt::UserRole).toInt()))->setChecked(true);
        refresh();
    });
    connect(pass, &QTableWidget::cellClicked, this, [this](int row, int column) {
        if (column == 4) openPass(row);
    });
    connect(pass, &QTableWidget::cellActivated, this, [this](int row, int) {
        openPass(row);
    });
    summary = new Summary(controls);
    header->addWidget(summary, 1);
    filters->bindCanvas(path);
    connect(setups, &SetupSelector::currentIndexChanged, this,
            [this](int index)
            {
                setupId = setups->button(index)->text();
                selectAllPasses();
                path->resetView();
                refresh();
            });
    connect(path, &TrajectoryCanvas::surfacePicked, this, &CutPreview::surfacePicked);
    connect(path, &TrajectoryCanvas::blockClicked, this, &CutPreview::openBlock);
}

QWidget* CutPreview::passList() const { return pass; }

void CutPreview::openPass(int row)
{
    if (pending || row <= 0 || !isVisible() || !pass->item(row, 4))
        return;
    if (const int line = pass->item(row, 4)->data(Qt::UserRole).toInt())
        openBlock(line);
}

void CutPreview::openBlock(int line)
{
    if (pending)
        return;
    if (!line && surfaces.size() == 1)
    {
        Q_EMIT programRequested(setupId, surfaces.first(), 0);
        return;
    }
    for (const auto& program : std::as_const(programs))
        if (program.setupId == setupId)
            for (const auto& step : program.transitions)
                if (const auto id = step.surfaceIn(surfaces); !id.isEmpty() && step.blocks.contains(line))
                {
                    Q_EMIT programRequested(setupId, id, line);
                    return;
                }
}

void CutPreview::selectAllPasses()
{
    const QSignalBlocker guard(pass);
    if (pass->rowCount())
        pass->setCurrentCell(0, 0);
}

void CutPreview::setProject(const Project* result, const QString& error)
{
    // Keep the last frame in place only for a valid edit of the same view.
    // The pending rows and canvas cannot open a block from the previous NC.
    pending = !result && error.isEmpty() && isVisible() && path->isVisible() && !programs.isEmpty();
    controls->setAttribute(Qt::WA_TransparentForMouseEvents, pending);
    path->setAttribute(Qt::WA_TransparentForMouseEvents, pending);
    pass->setAttribute(Qt::WA_TransparentForMouseEvents, pending);
    if (pending)
    {
        summary->setVariants({tr("Пересчёт проходов…"), tr("Пересчёт…")});
        return;
    }
    const int side = setups->currentIndex();
    programs = result ? result->programs : QVector<Program>{};
    if (result)
    {
        setups->setOperationNumbers(result->parameters);
        if (!setupId.isEmpty())
            setupId = setups->button(side)->text();
        params = result->parameters;
    }
    else
    {
        path->clear();
        pass->hide();
    }
    if (message.isEmpty() != error.isEmpty())
    {
        setSizePolicy(QSizePolicy::Expanding, error.isEmpty() ? QSizePolicy::Expanding : QSizePolicy::Maximum);
        notice->setAlignment(error.isEmpty() ? Qt::AlignCenter : Qt::AlignLeft | Qt::AlignVCenter);
    }
    message = error;
    if (isVisible())
        refresh();
}

void CutPreview::resetView()
{
    pending = false;
    pass->hide();
    selectAllPasses();
    path->resetDocument();
    filters->tip->setChecked(false);
    programs.clear();
    setupId.clear();
    surfaces.clear();
}

void CutPreview::selectSurfaces(const QStringList& ids)
{
    if (surfaces == ids)
        return;
    if (pending)
    {
        programs.clear();
        setProject(nullptr, {});
    }
    surfaces = ids;
    setupId.clear();
    selectAllPasses();
    path->resetView();
    if (isVisible())
        refresh();
}

void CutPreview::selectBlock(const QString& setup, int line)
{
    if (setupId != setup)
        path->resetView();
    setupId = setup;
    refresh(line);
}

void CutPreview::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    refresh();
}

void CutPreview::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event->type() != QEvent::PaletteChange)
        return;
    for (int i = 1; i < pass->rowCount(); ++i)
        if (auto* cell = pass->item(i, 0))
            cell->setIcon(strokeIcon(stageColor(PathStage(cell->data(Qt::UserRole).toInt()))));
}

void CutPreview::refresh(int block)
{
    if (pending)
        return;
    const Program* selected = nullptr;
    int count = 0;
    for (const auto& program : std::as_const(programs))
    {
        if (!program.verification.ok ||
            !std::any_of(program.transitions.cbegin(), program.transitions.cend(),
                         [this](const Transition& step) { return !step.surfaceIn(surfaces).isEmpty() && !step.blocks.isEmpty(); }))
            continue;
        ++count;
        if (!selected || program.setupId == setupId)
            selected = &program;
    }
    setups->setVisible(count > 1);
    path->setVisible(selected != nullptr);
    controls->setVisible(selected != nullptr);
    notice->setVisible(!selected);
    if (!selected)
    {
        pass->hide();
        path->clear();
        if (!message.isEmpty())
            notice->setText(tr("%1 &nbsp; <a href=\"fix\" style=\"color:%2\">Перейти к ошибке</a>")
                                .arg(message.toHtmlEscaped().replace('\n', "<br>"), accentColor().name()));
        else
            notice->setText(surfaces.isEmpty() ? tr("Выберите поверхность.") :
                            programs.isEmpty() ? tr("Расчёт проходов…")
                                               : tr("Для этой поверхности нет отдельных проходов."));
        return;
    }

    setupId = selected->setupId;
    const QSignalBlocker guard(setups);
    setups->setCurrentIndex(selected->setup.flipped);
    showPasses(*selected, block);
}

void CutPreview::arrangePassRows(int width, bool newPasses)
{
    const int line = pass->fontMetrics().height();
    const int single = std::max(24, line + 8);
    const bool stacked = width < passLabelWidth;
    const int height = stacked ? single + line : single;
    // Reflow only when the splitter crosses the width needed for an entire group label.
    if (!newPasses && pass->verticalHeader()->defaultSectionSize() == height)
        return;
    const QSignalBlocker guard(pass);
    const int total = pass->rowCount() - 1;
    if (stacked || !newPasses)
        for (int i = 1; i <= total; ++i)
        {
            auto* cell = pass->item(i, 0);
            cell->setText(cell->data(stacked ? int(Qt::AccessibleTextRole) : inlineLabelRole).toString());
        }
    pass->verticalHeader()->setDefaultSectionSize(height);
    const int summaryHeight = total == 1 ? 0 : single;
    if (summaryHeight)
        pass->setRowHeight(0, summaryHeight);
    // Reserve a usable viewport on small screens and let the table consume spare space.
    const int fixedHeight = pass->horizontalHeader()->sizeHint().height() + summaryHeight + 2 * pass->frameWidth();
    const int minimumRows = std::min(total, (8 * single - summaryHeight) / height);
    pass->setMinimumHeight(fixedHeight + height * minimumRows);
    pass->setMaximumHeight(fixedHeight + height * total);
}

void CutPreview::showPasses(const Program& program, int requestedBlock)
{
    const auto shape = profileOf(params);
    const bool multiple = surfaces.size() > 1;
    QSet<QString> visible;
    QSet<int> surfaceBlocks;
    int total = 0;
    double minutes = 0, maxDepth = 0;
    double minRpm = 0, maxRpm = 0;
    for (const auto& step : program.transitions)
    {
        if (step.surfaceIn(surfaces).isEmpty())
            continue;
        for (const auto& id : step.coveredSurfaces())
            if (surfaces.contains(id))
                visible.insert(id);
        surfaceBlocks.unite(QSet<int>(step.blocks.cbegin(), step.blocks.cend()));
        minutes += step.cutMinutes;
        minRpm = minRpm > 0 ? std::min(minRpm, step.rpm) : step.rpm;
        maxRpm = std::max(maxRpm, step.rpm);
        total += step.passCount();
        maxDepth = std::max(maxDepth, step.kind == "drill" ? -step.zEnd : step.actualMaximumDepth());
    }
    // A changed allowance or depth can shift the finishing pass to a new row.
    const QSignalBlocker sync(pass);
    // A single visible stroke is the whole surface, not a user-selected filter.
    const auto* previous = pass->rowCount() > 2 ? pass->item(pass->currentRow(), 0) : nullptr;
    const auto previousSurface = previous ? previous->data(Qt::UserRole + 2).toString() : QString{};
    const int previousStage = previous ? previous->data(Qt::UserRole).toInt() : -1;
    const int previousOrdinal = previous ? previous->data(Qt::UserRole + 1).toInt() : 0;
    // A land and its chamfer share a surface id. Count their passes independently.
    const bool previousChamfer = previous && previous->data(chamferRole).toBool();
    QHash<QPair<QString, bool>, QHash<PathStage, int>> ordinals;
    QSet<PathStage> shownStages;
    int chosen = 0;
    const auto cell = [this](int row, int column, const QString& text)
    {
        auto* entry = pass->item(row, column);
        if (!entry)
        {
            entry = new QTableWidgetItem;
            if (column)
                entry->setTextAlignment(Qt::AlignCenter);
            pass->setItem(row, column, entry);
        }
        entry->setText(text);
        return entry;
    };
    if (pass->rowCount() != total + 1)
    {
        pass->clearSpans();
        pass->setRowCount(total + 1);
        pass->setSpan(0, 0, 1, pass->columnCount());
    }
    cell(0, 0, tr("Все проходы (%1)").arg(total));
    pass->setRowHidden(0, total == 1);
    const auto fm = pass->fontMetrics();
    passLabelWidth = 0;
    int item = 1;
    for (const auto& step : program.transitions)
    {
        const auto surface = step.surfaceIn(surfaces);
        if (surface.isEmpty())
            continue;
        const auto stage = pathStage(step);
        const auto icon = strokeIcon(stageColor(stage));
        const auto rpmHint = spindleHint(shape, step, params.n("rpmMax"));
        const auto caption = multiple ? groupPassName(shape, step) : stageLabel(stage, step.endChamfer);
        auto& passNumber = ordinals[{surface, step.endChamfer}][stage];
        int block = 0;
        for (int n = 0; n < step.passCount(); ++n, ++item)
        {
            auto label = tr("%1. %2").arg(item).arg(caption);
            auto fullLabel = label;
            if (multiple && (stage == PathStage::Finish || stage == PathStage::Rough))
            {
                label += stage == PathStage::Finish ? tr(" · чист.") : tr(" · черн.");
                fullLabel += "\n" + stageLabel(stage);
                passLabelWidth = std::max(passLabelWidth, fm.horizontalAdvance(label) + pass->iconSize().width() + 18);
            }
            shownStages.insert(stage);
            const int ordinal = ++passNumber;
            auto* entry = cell(item, 0, label);
            entry->setData(inlineLabelRole, label);
            entry->setData(Qt::AccessibleTextRole, fullLabel);
            entry->setIcon(icon);
            entry->setData(Qt::UserRole, int(stage));
            entry->setData(Qt::UserRole + 1, ordinal);
            entry->setData(Qt::UserRole + 2, surface);
            entry->setData(chamferRole, step.endChamfer);
            if (!requestedBlock && previousSurface == surface && previousChamfer == step.endChamfer &&
                previousOrdinal == ordinal && previousStage == int(stage))
                chosen = item;
            cell(item, 1, step.tool.mid(1))->setToolTip(step.tool + " D" + QString::number(step.corrector) + " — " + step.toolName);
            cell(item, 3, localized(step.rpm))->setToolTip(rpmHint);
            QString position, frames;
            int first = 0;
            if (n < step.strokes.size())
            {
                const auto& stroke = step.strokes[n];
                const auto axis = step.kind == "face" || step.kind == "drill" ? "Z " : "X ";
                position = axis + localized(stroke.coordinate);
                if (stroke.moveCount > 0 && block + stroke.moveCount <= step.blocks.size())
                {
                    const auto range = step.blocks.mid(block, stroke.moveCount);
                    if (requestedBlock && range.contains(requestedBlock))
                        chosen = item;
                    first = range.first();
                    frames = tr("N%1–N%2").arg(first).arg(range.last());
                }
                block += stroke.moveCount;
            }
            cell(item, 2, position);
            auto* link = cell(item, 4, frames);
            link->setData(Qt::UserRole, first);
            auto font = pass->font();
            font.setUnderline(true);
            link->setFont(font);
            link->setToolTip(tr("Открыть %1 в УП %2").arg(frames, program.setupId));
            entry->setToolTip((multiple ? step.id + " · " + step.title + "\n" : QString{}) +
                              label + " · " + step.tool + " · " + position + tr(" мм · ") + frames);
        }
    }
    if (total == 1)
        chosen = 1;
    if (pass->currentRow() != chosen)
        pass->setCurrentCell(chosen, 0);
    pass->setVisible(total > 0);
    auto title = pass->horizontalHeader()->font();
    title.setBold(true);
    const QFontMetrics headings(title);
    // Reserve room for bold headings and the actual numbers. Leave the rest for the
    // surface name, even in a narrow pane with a scrollbar of its own.
    for (int column = 1; column < pass->columnCount(); ++column)
    {
        const auto label = pass->horizontalHeaderItem(column)->text();
        int width = std::max(pass->horizontalHeader()->sectionSizeHint(column), headings.horizontalAdvance(label) + 12);
        for (int row = 1; row <= total; ++row)
            width = std::max(width, fm.horizontalAdvance(pass->item(row, column)->text()) + 12);
        pass->setColumnWidth(column, width);
    }
    arrangePassRows(pass->columnWidth(0), true);
    pass->scrollToItem(pass->item(chosen, 0));
    filters->setStages(shownStages);
    if (requestedBlock && chosen > 0)
        filters->stageButtons.value(PathStage(pass->item(chosen, 0)->data(Qt::UserRole).toInt()))->setChecked(true);
    QSet<int> shown = surfaceBlocks;
    const auto measure = [](const QString& name, const QString& value) {
        return "<nobr>" + name + " <b>" + value + "</b></nobr>";
    };
    const bool drill = visible.size() == 1 && visible.contains("drill");
    auto value = multiple ? tr("%1 из %2").arg(visible.size()).arg(surfaces.size()) : localized(maxDepth) + tr(" мм");
    auto description = measure(multiple ? tr("Поверхностей") : drill ? tr("До вершины сверла") :
                               total > 1 ? tr("Глубина до") : tr("Глубина"), value);
    auto hint = multiple ? tr("Показаны проходы выбранных поверхностей в этом установе.") :
                drill ? tr("Глубина от торца до вершины сверла.") : tr("Глубина за самый глубокий проход.");
    int wanted = total > 1 ? chosen : 0;
    for (const auto& step : program.transitions)
    {
        if (wanted <= 0)
            break;
        if (step.surfaceIn(surfaces).isEmpty())
            continue;
        int first = 0;
        for (const auto& stroke : step.strokes)
        {
            if (--wanted == 0)
            {
                const auto range = step.blocks.mid(first, stroke.moveCount);
                shown = QSet<int>(range.cbegin(), range.cend());
                minutes = stroke.cutMinutes;
                minRpm = maxRpm = step.rpm;
                const auto axis = step.kind == "face" ? tr("Торец, Z") : step.kind == "drill" ? tr("Вершина, Z") : tr("X");
                value = localized(stroke.coordinate) + tr(" мм");
                description = measure(axis + " =", value);
                value = (step.kind == "face" || step.kind == "drill" ? "Z " : "X ") + value;
                if (step.kind == "face")
                    hint = qFuzzyIsNull(stroke.coordinate) ? tr("Z = 0 совпадает с готовым торцом этого установа.") :
                           tr("До готового торца Z = 0 остаётся %1 мм.").arg(localized(stroke.coordinate));
                else if (step.kind == "drill")
                    hint = tr("Z показывает положение вершины сверла относительно готового торца.");
                else if (step.kind == "groove" && !range.isEmpty())
                    hint = groovePassHint(program, step, range.first(), range.last(), params.n("clearanceX"));
                else if (step.endChamfer)
                    hint = tr("X — координата условной вершины резца в начале фаски по УП.");
                else
                    hint = tr("X показывает диаметр обработки.");
                break;
            }
            first += stroke.moveCount;
        }
    }
    const auto time = localized(minutes, 3) + tr(" мин");
    const auto gap = QStringLiteral(" &nbsp;&nbsp; ");
    QString speed;
    if (maxRpm > 0)
    {
        const auto rpm = minRpm == maxRpm ? localized(maxRpm) : localized(minRpm) + "–" + localized(maxRpm);
        speed = "<b>" + rpm + tr(" об/мин") + "</b>" + gap;
    }
    const auto full = description + gap + speed + measure(tr("На подаче"), time);
    const auto duration = "<b>" + time + "</b>";
    // When comparing setups keep the surface count next to 010/020, even in a narrow pane.
    const bool countOnly = multiple && chosen == 0;
    summary->setVariants({full, value + gap + speed + duration, (countOnly ? value + gap : speed) + duration,
                          countOnly ? value : duration, value},
                         tr("Операция %1\n").arg(setupId) + hint +
                         tr("\nВремя на подаче включает рабочие ходы по прямой и по дуге, в том числе подвод. Фильтры меняют видимость линий."));
    controls->layout()->activate();
    layout()->activate();
    path->setProgram(params, program);
    path->selectBlocks(shown, 0, chosen > 0);
}
} // namespace pf::ui
