#include "profile_view.h"
#include "core/card_additions.h"
#include "profile_tools.h"
#include "tool_table.h"
#include "tool_pages.h"
#include "tool_catalog.h"
#include "core/geometry.h"
#include "controls.h"
#include "cut_preview.h"
#include "decimal_edit.h"
#include "dimension_panel.h"
#include "numeric_edit.h"
#include "part_3d.h"
#include "profile_dimensions.h"
#include "profile_chamfer_list.h"
#include "profile_length_editor.h"
#include "profile_measures.h"
#include "profile_section.h"
#include "route_list.h"
#include <QButtonGroup>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFormLayout>
#include <QGridLayout>
#include <QHeaderView>
#include <QHelpEvent>
#include <QLabel>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QShortcut>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSignalBlocker>
#include <QStackedLayout>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QWheelEvent>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <optional>

namespace pf::ui
{
namespace
{
bool hasVisibleDeviations(const TurningProfile& profile)
{
    for (const auto* chain : {&profile.outer, &profile.inner})
        for (const auto& land : *chain)
            if (land.diameter.lower || land.diameter.upper || land.length.lower || land.length.upper)
                return true;
    return false;
}

QString cutSurface(const QString& id)
{
    if (id.endsWith("/frontChamfer") || id.endsWith("/backChamfer"))
        return id.left(id.lastIndexOf('/'));
    return id;
}

double initialOpening(const TurningProfile& profile)
{
    if (profile.inner.isEmpty())
        return 10.;
    const auto automatic = profile.suggestedOpening();
    return automatic > 0 ? automatic : std::max(.001, roundTo(profile.smallestBoreTarget() / 2));
}

QComboBox* choice(QWidget* parent = nullptr)
{
    auto* box = new ChoiceList(parent);
    box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    box->setMinimumContentsLength(6);
    box->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    return box;
}
QDoubleSpinBox* numberField(QFormLayout* f, const QString& title, const QString& name, int decimals = 3,
                            double low = .001, double high = 10000)
{
    auto* box = new DecimalEdit(f->parentWidget());
    box->setDecimals(decimals);
    box->setRange(low, high);
    box->setObjectName(name);
    box->setAccessibleName(title);
    f->addRow(title, box);
    return box;
}
// QAbstractSpinBox may report only its caret rectangle. Always reveal both
// edges of the control, including when expanding a group has just moved it.
void revealField(QScrollArea* scroll, QWidget* widget)
{
    const auto top = widget->mapTo(scroll->widget(), QPoint());
    scroll->ensureVisible(top.x(), top.y() + widget->height(), 4, 6);
    scroll->ensureVisible(top.x(), top.y(), 4, 6);
}

class FormScrollArea final : public QScrollArea
{
  public:
    explicit FormScrollArea(QWidget* content)
    {
        setFrameShape(QFrame::NoFrame);
        setWidgetResizable(true);
        setWidget(content);
    }

    QSize minimumSizeHint() const override
    {
        auto hint = QScrollArea::minimumSizeHint();
        // Keep the whole form editable when the splitter reaches its left stop.
        const int formWidth = std::max(widget()->minimumSizeHint().width(), widget()->minimumWidth());
        hint.setWidth(std::max(284, formWidth + style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, this)));
        return hint;
    }

  protected:
    bool eventFilter(QObject* watched, QEvent* e) override
    {
        // The table scrolls within its own viewport. On short screens the form
        // can still clip the current row. Wait for the keyboard move to finish.
        if (e->type() == QEvent::KeyPress ||
            (e->type() == QEvent::FocusIn && static_cast<QFocusEvent*>(e)->reason() != Qt::MouseFocusReason))
        {
            if (auto* table = qobject_cast<QTableWidget*>(watched))
                QTimer::singleShot(0, table, [this, table]
                {
                    if (!table->hasFocus() || !table->currentItem())
                        return;
                    const auto cell = table->visualItemRect(table->currentItem());
                    const auto center = table->viewport()->mapTo(widget(), cell.center());
                    ensureVisible(center.x(), center.y(), 0, cell.height() / 2 + 2);
                });
        }
        const bool contentChanged = watched == widget() && e->type() == QEvent::LayoutRequest;
        const bool handled = QScrollArea::eventFilter(watched, e);
        if (contentChanged && formMinimum != minimumSizeHint().width())
        {
            // The viewport separates the form from the stack's cached minimum.
            formMinimum = minimumSizeHint().width();
            updateGeometry();
        }
        return handled;
    }

  private:
    int formMinimum = -1;
};
// A scroll area may shrink the grid to the height of unwrapped labels.
// Include extra lines in the minimum so a warning remains fully readable.
class ToolGeometrySheet final : public QWidget
{
  public:
    using QWidget::QWidget;

  protected:
    bool event(QEvent* e) override
    {
        const auto result = QWidget::event(e);
        if (layout() && (e->type() == QEvent::Resize || e->type() == QEvent::LayoutRequest))
        {
            const int height = std::max(0, layout()->heightForWidth(width()));
            if (height != minimumHeight())
                setMinimumHeight(height);
        }
        return result;
    }
};

class ToolAction final : public QPushButton
{
  public:
    ToolAction(QWidget* parent, const QString& name, const QString& title, bool plus = true)
        : QPushButton(parent), plus(plus)
    {
        setObjectName(name);
        setProperty("toolAction", true);
        setProperty("flatSelection", true);
        setAccessibleName(title);
        setToolTip(title);
        setCursor(Qt::PointingHandCursor);
        const int side = qMax(26, fontMetrics().height() + 10);
        setFixedSize(side, side);
    }

  protected:
    void paintEvent(QPaintEvent* event) override
    {
        QPushButton::paintEvent(event);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(QRectF(rect()).center());
        const auto color = isEnabled() ? palette().color(QPalette::ButtonText) : palette().color(QPalette::Disabled, QPalette::Text);
        p.setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(-5, 0), QPointF(5, 0));
        if (plus)
            p.drawLine(QPointF(0, -5), QPointF(0, 5));
    }

  private:
    bool plus;
};
} // namespace
ProfileView::ProfileView(bool process, QWidget* parent) : QWidget(parent), technology(process)
{
    setObjectName(process ? "profileTechnology" : "profilePart");
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    if (process)
    {
        technologySplit = new Splitter(this);
        layout->addWidget(technologySplit);
        auto* leftPane = new QWidget(technologySplit);
        selectionStack = new QStackedLayout(leftPane);
        selectionStack->setContentsMargins(0, 0, 0, 0);
        panels = new QStackedWidget(leftPane);
        selectionStack->addWidget(panels);
        auto* route = new QWidget;
        list = new RouteList(route);
        list->setObjectName("profileSurfaces");
        list->setMinimumHeight(84);
        connect(list, &QListWidget::itemSelectionChanged, this, [this]
        {
            if (loading)
                return;
            const auto ids = list->selectedSurfaces();
            const auto current = list->currentItem() ? list->currentItem()->data(Qt::UserRole).toString() : QString{};
            selectedCut = ids.contains(current) ? current : ids.value(0);
            groupCuts = ids.size() > 1 ? ids : QStringList{};
            refresh();
        });
        connect(list, &RouteList::orderChanged, this, &ProfileView::refresh);
        connect(list, &RouteList::editFeed, this, [this](bool finish)
        {
            if (finish && finishFeed->isHidden())
                return;
            focusEditor(finish ? "finishFeed" : "feed");
        });
        connect(list, &RouteList::editRpm, this, [this] { focusEditor("fixedRpm"); });
        auto* col = new QVBoxLayout(route);
        col->setContentsMargins(ContentSideInset, 0, ContentSideInset, 0);
        col->setSpacing(0);
        col->addWidget(list->createHeader(route));
        col->addWidget(list, 4);
        cutFields = new FormScrollArea(cutBody = cutsPanel());
        col->addWidget(cutFields, 8);
        panels->addWidget(new FormScrollArea(stockPanel()));
        toolCatalog = new ToolCatalog(panels);
        connect(toolCatalog, &ToolCatalog::copyRequested, this, [this](ProfileTool tool)
        {
            const bool selecting = !selectionTarget.isEmpty();
            if (selecting && (selectionTarget != (drillSelected() ? QStringLiteral("drill") : selectedCut) ||
                              !profile.matchesToolType(selectionTarget, tool)))
                return;
            insertTool(tool, selecting);
        });
        connect(toolCatalog, &ToolCatalog::cancelRequested, this, [this]
        {
            leaveCatalogPicker();
            refresh();
            (panels->currentIndex() == 1 ? static_cast<QWidget*>(library) : selectingFinish ? finishTool : cutTool)
                ->setFocus(Qt::OtherFocusReason);
        });
        toolPages = new ToolPages(new FormScrollArea(toolsPanel()), panels, toolCatalog);
        panels->addWidget(toolPages);
        connect(toolPages, &ToolPages::browsingChanged, this, [this]
        {
            if (!loading && panels->currentIndex() == 1 && !profile.outer.isEmpty())
                refresh();
        });
        connect(toolCatalog, &ToolCatalog::selectionChanged, this, [this]
        {
            if (!loading && !selectionTarget.isEmpty())
            {
                previewCatalogTool();
                updateFixture();
            }
        });
        connect(toolUses, &ToolAssignments::programRequested, this, &ProfileView::programRequested);
        panels->addWidget(route);
        panels->addWidget(new FormScrollArea(detailsPanel()));
    }
    else
    {
        dimensions = new ProfileDimensions(this);
        layout->setSpacing(0);
        // Keep the project current for Save, but do not refit the drawing to each prefix of a number.
        drawingDelay = new QTimer(this);
        drawingDelay->setSingleShot(true);
        drawingDelay->setInterval(260);
        connect(drawingDelay, &QTimer::timeout, this, &ProfileView::refreshDrawing);
        connect(dimensions, &DimensionPanel::activeDimensionChanged, this, &ProfileView::finishDrawingEdit);
        connect(dimensions, &DimensionPanel::editorOpened, this, [this]
        {
            connect(dimensions->editor()->nominal, &QLineEdit::editingFinished, this, &ProfileView::finishDrawingEdit);
        });
        connect(dimensions, &ProfileDimensions::sizeEdited, this,
                [this](const QString& id, bool dia, ProfileSize size)
                {
                    if (auto* surface = land(id))
                    {
                        auto& target = dia ? surface->diameter : surface->length;
                        if (target.nominal != size.nominal && dimensions->editor() && dimensions->editor()->nominal->hasFocus())
                            drawingDelay->start();
                        target = size;
                        publish();
                    }
                });
        chamferList = new ProfileChamferList(this);
        chamferList->setFixedWidth(dimensions->minimumWidth());
        layout->addWidget(chamferList);
        chamferList->hide();
        connect(chamferList, &ProfileChamferList::edgeSelected, this, [this](const QString& edge) {
            section->setSelection({edge}, edge, false);
            model->setHighlightedSurfaces({edge});
        });
        connect(chamferList, &ProfileChamferList::sizeEdited, this, &ProfileView::editChamfer);
        connect(dimensions, &ProfileDimensions::draftChanged, this,
                [this](const QString& key, const QString& text, const QString& message)
                {
                    section->setDragAllowed(!dimensions->hasDrafts());
                    Q_EMIT draftChanged(key, text, message);
                });
        connect(dimensions, &ProfileDimensions::renameRequested, this,
                [this](ParameterRow* row, const QString& id)
                {
                    dimensions->focusRow(row);
                    row->beginRename(profile.label(id));
                });
        connect(dimensions, &ProfileDimensions::surfaceRenamed, this,
                [this](const QString& id, const QString& name)
                {
                    if (auto* l = land(id); l && name != profile.label(id) && l->name != name)
                    {
                        l->name = name;
                        publish();
                    }
                });
    }
    auto* right = new QWidget(this);
    if (technologySplit)
    {
        auto* viewport = new QWidget(technologySplit);
        technologySplit->addWidget(viewport);
        auto* stack = new QVBoxLayout(viewport);
        stack->setContentsMargins(0, 0, 0, 0);
        stack->setSpacing(0);
        passes = new CutPreview(viewport);
        stack->addWidget(passes);
        stack->addWidget(right, 1);
    }
    else
        layout->addWidget(right, 1);
    auto* preview = new QGridLayout(right);
    preview->setContentsMargins(0, 0, 0, 0);
    if (!process)
    {
        lengthEditor = new ProfileLengthEditor(dimensions);
        connect(dimensions, &ProfileDimensions::lengthRequested, this,
                [this](const QString& key, const QString& bore)
                {
                    auto* row = dimensions->row(key);
                    if (dimensions->hasDrafts() || (lengthEditor->isVisible() && dimensions->editingRow() == row))
                        return;
                    dimensions->expandRow(row, lengthEditor);
                    lengthEditor->open(profile, bore);
                });
        connect(lengthEditor, &ProfileLengthEditor::committed, this,
                [this](const QString& id, double value)
                {
                    dimensions->closeEditor();
                    if (auto* l = land(id))
                    {
                        l->length.nominal = value;
                        publish();
                    }
                });
        connect(lengthEditor, &ProfileLengthEditor::dismissed, this, [this] { dimensions->closeEditor(); });
    }
    views = new QStackedWidget(right);
    section = new ProfileSection(views);
    connect(section, &ProfileSection::surfacePicked, this, &ProfileView::selectSurface);
    if (dimensions)
        layout->insertWidget(0, dimensions);
    if (lengthEditor)
        connect(lengthEditor, &ProfileLengthEditor::pickingChanged, this, [this](bool open) {
            section->chooseLengthLand(open, lengthEditor->adjustsBore());
        });
    section->setDragAllowed(!technology);
    model = new Part3D(views);
    model->setSurfacePicking(!technology);
    if (dimensions)
    {
        model->installEventFilter(this);
        connect(section, &ProfileSection::backgroundClicked, dimensions, &DimensionPanel::dismissEditor);
        connect(model, &Part3D::backgroundClicked, dimensions, &DimensionPanel::dismissEditor);
    }
    connect(model, &Part3D::surfacePicked, this, [this](const QString& id, Qt::KeyboardModifiers modifiers)
    {
        if (dimensions)
        {
            if (cutSurface(id) != id)
                focusSize(id, false);
        }
        else if (panels && panels->currentIndex() == 0)
        {
            if (id == "back") changeEnd();
        }
        else
            selectSurface(id, modifiers);
    });
    model->setObjectName("profile3D");
    views->addWidget(section);
    views->addWidget(model);
    preview->addWidget(views, 0, 0);
    if (chamferList)
    {
        expandChamfers = makePanelArrow(right, "showChamferList", tr("Показать фаски"), Qt::RightArrow);
        expandChamfers->setFixedSize(expandChamfers->size() + QSize(2 * PanelInset, 2 * PanelInset));
        preview->addWidget(expandChamfers, 0, 0, Qt::AlignLeft | Qt::AlignTop);
        expandChamfers->hide();
        connect(expandChamfers, &QToolButton::clicked, this, [this] { showChamfers(true); });
        connect(chamferList, &ProfileChamferList::collapseRequested, this, [this] {
            // The card preview switches between two tabs in the same panel.
            if (dimensions->parentWidget() == this)
            {
                showChamfers(false);
                Q_EMIT partSectionRequested(false);
                return;
            }
            chamferList->hide();
            expandChamfers->show();
        });
    }
    toolbar = new DrawingToolbar(process ? "processProfile" : "profile", section, model, right);
    connect(toolbar, &DrawingToolbar::modeChanged, views, &QStackedWidget::setCurrentIndex);
    connect(views, &QStackedWidget::currentChanged, toolbar, &DrawingToolbar::selectMode);
    connect(toolbar, &DrawingToolbar::tolerancesChanged, section, &ProfileSection::setShowTolerances);
    if (panels)
    {
        auto* fields = static_cast<QVBoxLayout*>(cutBody->layout());
        fields->insertWidget(fields->count() - 1, passes->passList(), 1);
        passes->passList()->installEventFilter(cutFields);
        connect(passes, &CutPreview::programRequested, this, &ProfileView::programRequested);
        connect(passes, &CutPreview::problemRequested, this, &ProfileView::problemRequested);
        connect(passes, &CutPreview::surfacePicked, this, [this](const QString& id) { selectSurface(id); });
        connect(panels, &QStackedWidget::currentChanged, this, [this]
        {
            if (!profile.outer.isEmpty())
                refresh();
        });
        catalogPreview = toolCatalog->createPreview(right);
        preview->addWidget(catalogPreview, 0, 0);
        preview->setRowStretch(0, 1);
        preview->setSpacing(0);
        connect(section, &ProfileSection::firstEndPicked, this, [this](bool left)
        {
            if (left != profile.firstEndLeft) changeEnd();
        });
        updateFixture();
    }
    if (lengthEditor)
        connect(section, &ProfileSection::lengthLandPicked, this, [this](const QString& id)
        {
            if (!id.isEmpty())
                lengthEditor->selectLand(id);
        });
    if (dimensions)
        connect(dimensions, &ProfileDimensions::selectedSizeChanged, this, [this](const QString& id, bool diameter)
        {
            QStringList surfaces;
            if (id == "total" || (!diameter && profile.outer.size() == 1 && profile.outer.front().id == id))
                surfaces = {"front", "back"};
            else if (!id.isEmpty())
                surfaces = {id};
            section->setSelection(surfaces, id, diameter);
            model->setHighlightedSurfaces(surfaces);
        });
    connect(section, &ProfileSection::dimensionRequested, this,
            [this](const QString& id, bool dia)
            {
                if (!dimensions)
                {
                    selectSurface(id);
                    return;
                }
                focusSize(id, dia);
            });
    if (dimensions)
        connect(section, &ProfileSection::sizePreviewed, dimensions, &ProfileDimensions::setProfile);
    connect(section, &ProfileSection::sizeCommitted, this,
            [this](const QString& id, bool dia, double value)
            {
                const auto* l = profile.land(id);
                if (!l || (dia ? l->diameter : l->length).nominal == value)
                    return;
                if (auto result = profile.movedEdge(id, dia, value))
                {
                    profile = std::move(*result);
                    publish();
                }
            });
    if (technologySplit)
    {
        technologySplit->installEventFilter(this);
        connect(technologySplit, &QSplitter::splitterMoved, this, [this](int pos, int)
        {
            if (projectPaneWidth >= 0)
                catalogPaneWidth = pos;
        });
        technologySplit->setChildrenCollapsible(false);
        technologySplit->setStretchFactor(1, 1);
        technologySplit->setInitialSizes({434, 780});
    }
}
DimensionPanel* ProfileView::dimensionPanel() const
{
    return dimensions;
}
void ProfileView::bindSurfaceEdits(ProfileView* part)
{
    // One edit path for the same surface in the part, tool list and cards.
    // The part panel also owns drafts, grades and calculated bore lengths.
    connect(toolUses, &ToolAssignments::nameEdited, part->dimensions, &ProfileDimensions::surfaceRenamed);
    connect(toolUses, &ToolAssignments::nominalEdited, part->dimensions, &ProfileDimensions::editNominal);
    connect(toolUses, &ToolAssignments::lengthRequested, this, [this](const QString& id)
    {
        toolUses->adjustLength(profile, id);
    });
}

void ProfileView::commitSurfaceEdit()
{
    if (toolUses)
        toolUses->commitEditor();
}

void ProfileView::setDimensionDraft(const QString& key, const QString& text, bool invalid)
{
    if (toolUses)
        toolUses->setDraft(key, text, invalid);
    if (dimensions)
    {
        dimensions->setDraft(key, text, invalid);
        section->setDragAllowed(!dimensions->hasDrafts());
    }
}

void ProfileView::clearDrafts()
{
    groupCuts.clear();
    if (toolUses)
        toolUses->clearDrafts();
    if (dimensions)
    {
        dimensions->clearDrafts();
        section->setDragAllowed(true);
    }
}
void ProfileView::focusSize(const QString& id, bool diameter, const QString& field)
{
    if (cutSurface(id) != id && hasChamfers())
    {
        Q_EMIT partSectionRequested(true);
        showChamfers(true, id);
        return;
    }
    if (chamferSectionActive())
    {
        showChamfers(false);
        Q_EMIT partSectionRequested(false);
    }
    dimensions->openSize(id, diameter, field);
}
void ProfileView::showCardSurfaces(QStringList surfaces)
{
    const bool drilling = surfaces.size() == 1 && surfaces.first() == "drill" && profile.needsDrilling(params);
    section->showFixture(params, drilling ? 0 : -1, drilling ? QStringLiteral("drill") : QString{});
    if (drilling)
        surfaces.append("drill/tip");
    section->setSelection(surfaces);
    model->setHighlightedSurfaces(surfaces);
}

void ProfileView::showDrawingSize(const QString& id, bool diameter)
{
    views->setCurrentIndex(0);
    section->showFixture(params, -1);
    focusSize(id, diameter);
}
bool ProfileView::hasChamfers() const { return chamferList && chamferList->hasEdges(); }

void ProfileView::editChamfer(const QString& edgeId, Chamfer value)
{
    const auto previous = profile;
    auto* surface = land(cutSurface(edgeId));
    if (!surface)
        return;
    auto& edge = edgeId.endsWith("/frontChamfer") ? surface->frontChamfer : surface->backChamfer;
    if (!edge.present())
        return;
    edge = value;
    for (const bool calculated : {false, true})
    {
        const auto issues = profileChamferProblems(profile, calculated);
        if (issues.isEmpty())
            continue;
        const auto before = profileChamferProblems(previous, calculated);
        for (const auto& issue : issues)
        {
            if (issue.field != surface->id && std::any_of(before.cbegin(), before.cend(), [&](const Error& e) {
                    return e.field == issue.field && e.message == issue.message;
                }))
                continue;
            profile = previous;
            chamferList->showProblem(issue.message);
            return;
        }
    }
    chamferList->showProblem({});
    publish();
}

bool ProfileView::chamferSectionActive() const
{
    return chamferList && (!chamferList->isHidden() || !expandChamfers->isHidden());
}

void ProfileView::showChamfers(bool show, const QString& edge)
{
    if (!chamferList || (!show && !chamferSectionActive()))
        return;
    expandChamfers->hide();
    show = show && hasChamfers();
    if (show)
        dimensions->closeEditor(false);
    // The card preview keeps the dimension panel next to its drawing.
    if (dimensions->parentWidget() == this)
        dimensions->setVisible(!show);
    chamferList->setVisible(show);
    const auto selected = show ? chamferList->selectEdge(edge) : QString();
    const auto surfaces = selected.isEmpty() ? QStringList{} : QStringList{selected};
    section->setSelection(surfaces, selected, false);
    model->setHighlightedSurfaces(surfaces);
}
void ProfileView::resetView()
{
    views->setCurrentIndex(0);
    if (passes)
        passes->resetView();
    model->resetView();
    section->resetFit();
    selectedCut.clear();
    groupCuts.clear();
    manualOpening = 0;
    if (dimensions)
        dimensions->closeEditor(false);
    if (panels)
    {
        leaveCatalogPicker();
        clearToolFilter();
        toolPages->showEditor();
        selectedTool.clear();
        selectedUses.clear();
        previewFixture(0);
        setSection(0);
    }
}
void ProfileView::focusFirstEnd()
{
    setSection(0);
    views->setCurrentIndex(0);
    previewFixture(1);
    endChoices[profile.firstEndLeft]->setFocus(Qt::OtherFocusReason);
}
bool ProfileView::isProcessingField(const QString& key) const
{
    const auto* box = stock.value(key);
    return box && cutBody->isAncestorOf(box);
}
void ProfileView::focusStockField(const QString& key)
{
    auto* box = stock.value(key);
    if (!box)
        return;
    const bool common = isProcessingField(key);
    setSection(common ? 2 : 0);
    if (!common)
    {
        views->setCurrentIndex(0);
        previewFixture(0);
    }
    auto* scroll = common ? cutFields : qobject_cast<QScrollArea*>(panels->currentWidget());
    if (auto* group = stockGroups.value(key))
        group->setChecked(true);
    revealField(scroll, box);
    QTimer::singleShot(0, box, [scroll, box] {
        if (box->hasFocus() && scroll->isAncestorOf(box))
            revealField(scroll, box);
    });
    box->setFocus(Qt::OtherFocusReason);
    box->selectAll();
}
void ProfileView::focusToolField(const QString& id, const QString& key)
{
    if (!profile.tool(id))
        return;
    setSection(1);
    toolPages->showEditor();
    clearToolFilter();
    selectedTool = id;
    selectedUses.clear();
    refresh();
    focusEditor(key);
}
bool ProfileView::focusActiveOperation(const QString& id, const QString& key)
{
    if (!cutBody->isVisible())
        return false;
    if (!id.isEmpty() || !drillSelected() ||
        (key != "drill" && key != "drillFeed" && key != "drillRpm" && key != "drillSpeed"))
        return false;
    focusEditor(key);
    return true;
}
void ProfileView::focusEditor(const QString& key)
{
    const QMap<QString, QWidget*> fields{{"name", toolName}, {"number", toolNo}, {"corrector", corrector},
        {"minBore", minBore}, {"reach", reach}, {"noseRadius", nose}, {"grooveWidth", grooveWidth},
        {"drillDiameter", drillDiameter}, {"pointAngle", pointAngle}, {"drillFeed", feed}, {"drillRpm", fixedRpm},
        {"drillSpeed", speed},
        {"drill", cutTool}, {"feed", feed}, {"finishFeed", finishFeed}, {"speed", speed->isEnabled() ? speed : fixedRpm},
                                         {"fixedRpm", fixedRpm}};
    auto* widget = fields.value(key, library);
    for (auto* parent = widget->parentWidget(); parent; parent = parent->parentWidget())
        if (auto* scroll = qobject_cast<QScrollArea*>(parent))
        {
            revealField(scroll, widget);
            QTimer::singleShot(0, widget, [scroll, widget]
            {
                if (widget->hasFocus() && scroll->isAncestorOf(widget))
                    revealField(scroll, widget);
            });
            break;
        }
    widget->setFocus(Qt::OtherFocusReason);
    if (auto* box = qobject_cast<QDoubleSpinBox*>(widget))
        box->selectAll();
    else if (auto* text = qobject_cast<QLineEdit*>(widget))
        text->selectAll();
}
void ProfileView::changeEnd()
{
    if (loading || profile.outer.isEmpty())
        return;
    auto other = profile;
    try
    {
        other.changeFirstEnd(params);
    }
    catch (const std::exception& e)
    {
        refresh();
        datumNote->setText("Не удалось сменить первый торец. " + QString::fromUtf8(e.what()));
        datumNote->show();
        return;
    }
    profile = std::move(other);
    groupCuts.clear();
    selectedCut = profile.outer.first().id;
    previewSetup = 0;
    activeStockField.clear();
    publish();
}
bool ProfileView::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == technologySplit && projectPaneWidth >= 0 && event->type() == QEvent::Resize)
        sizeCatalog();
    // Pick only after the pointer has paused. Rotating the view does not
    // need a mesh intersection or a permanent layer of labels.
    if (watched == model && event->type() == QEvent::ToolTip && model->toolTip().isEmpty())
    {
        const auto* help = static_cast<QHelpEvent*>(event);
        const auto* land = profile.land(model->surfaceAt(help->pos()));
        if (!land)
            QToolTip::hideText();
        else
        {
            QToolTip::showText(help->globalPos(), surfaceDimensions(profile, *land, true), model,
                               QRect(help->pos() - QPoint(2, 2), QSize(5, 5)));
        }
        return true;
    }
    if (technology && event->type() == QEvent::FocusIn)
    {
        const auto key = watched->property("stockField").isValid() ? watched->property("stockField") :
                         watched->parent() ? watched->parent()->property("stockField") : QVariant{};
        if (!key.isValid()) return QWidget::eventFilter(watched, event);
        activeStockField = key.toString();
        views->setCurrentIndex(0);
        if (previewSetup == 0)
            updateFixture();
        else
        {
            previewSetup = 0;
            refresh();
        }
    }
    return QWidget::eventFilter(watched, event);
}
void ProfileView::setSection(int index)
{
    if (!panels || index < 0 || index >= 3)
        return;
    const bool closingPicker = !selectionTarget.isEmpty();
    if (closingPicker)
        leaveCatalogPicker();
    if (closingPicker && panels->currentIndex() == index)
        refresh();
    panels->setCurrentIndex(index);
}
QWidget* ProfileView::takeMetadataPage()
{
    auto* metadata = panels ? panels->widget(3) : nullptr;
    if (metadata)
        panels->removeWidget(metadata);
    return metadata;
}
Land* ProfileView::land(const QString& id)
{
    for (auto* chain : {&profile.outer, &profile.inner})
        for (auto& l : *chain)
            if (l.id == id)
                return &l;
    return nullptr;
}
QStringList ProfileView::editSurfaces() const
{
    if (!groupCuts.isEmpty())
        return groupCuts;
    return selectedCut.isEmpty() ? QStringList{} : QStringList{selectedCut};
}

SurfaceCut* ProfileView::cut()
{
    for (auto& c : profile.cuts)
        if (c.surface == selectedCut)
            return &c;
    return nullptr;
}
void ProfileView::setParameters(const Parameters& p)
{
    if (drawingDelay)
        drawingDelay->stop();
    if (lengthEditor && lengthEditor->isVisible() && p.json().value("turning") != params.json().value("turning"))
        dimensions->closeEditor(false);
    params = p;
    profile = profileOf(p);
    if (technology && !profile.land(selectedCut) && selectedCut != "front" && selectedCut != "back" &&
        !(selectedCut == "drill" && profile.needsDrilling(params)))
        selectedCut = profile.outer.isEmpty() ? QString() : profile.outer.front().id;
    refresh();
}
void ProfileView::selectCut(const QString& id)
{
    const auto surface = id == "drillFeed" || id == "drillRpm" || id == "drillSpeed" ? QString("drill") : cutSurface(id);
    if (!technology || (!profile.land(surface) && surface != "front" && surface != "back" &&
                        !(surface == "drill" && profile.needsDrilling(params))))
        return;
    groupCuts.clear();
    selectedCut = surface;
    setSection(2);
    refresh();
    if (surface == "drill")
        focusEditor(id == "drill" ? (profile.tool(profile.drilling.tool) ? "drillFeed" : "drill") : id);
    else if (const auto* c = cut(); c && c->fixedRpm > params.n("rpmMax"))
        focusEditor("fixedRpm");
}
void ProfileView::editCut(const QString& setupId, const QString& surface, int line, const QString& field)
{
    selectCut(surface);
    passes->selectBlock(setupId, line);
    focusEditor(field);
}

void ProfileView::publish()
{
    if (loading)
        return;
    params.set("turning", profile.json());
    // Keep an editable draft if a changed size crosses the limits of a selected standard grade.
    try
    {
        params = resolveProfile(params);
        profile = profileOf(params);
    }
    catch (const std::exception&)
    {
    }
    refresh();
    Q_EMIT changed(params);
}
QWidget* ProfileView::detailsPanel()
{
    auto* panel = new QWidget;
    auto* form = new QFormLayout(panel);
    form->setContentsMargins(ContentSideInset, -1, ContentSideInset, -1);
    auto add = [&](const QString& key, const QString& label, int limit)
    {
        if (cardFields.contains(key))
            return;
        auto* input = new QLineEdit(panel);
        input->setObjectName("profileCard_" + key);
        input->setMaxLength(limit);
        input->setAccessibleName(label);
        cardFields.insert(key, input);
        form->addRow(label, input);
        connect(input, &QLineEdit::textEdited, this,
                [this, key](const QString& text)
                {
                    if (!loading && params.s(key) != text)
                    {
                        params.set(key, text);
                        Q_EMIT changed(params);
                    }
                });
    };
    add("partName", "Деталь", 45);
    add("material", "Материал", 35);
    for (const auto& item : schema()["cardFields"].toArray())
    {
        const auto field = item.toObject();
        add(field["key"].toString(), field["label"].toString(), field["maximum"].toInt());
    }
    return panel;
}
static QToolButton* addGroup(QFormLayout* form, const QString& name, const QString& title)
{
    auto* button = new QToolButton(form->parentWidget());
    button->setObjectName(name);
    button->setText(title);
    button->setProperty("flatSelection", true);
    button->setProperty("stockGroup", true);
    button->setCheckable(true);
    button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    button->setArrowType(Qt::RightArrow);
    button->setCursor(Qt::PointingHandCursor);
    form->addRow(button);
    QObject::connect(button, &QToolButton::toggled, button,
                     [button](bool open) { button->setArrowType(open ? Qt::DownArrow : Qt::RightArrow); });
    return button;
}

QWidget* ProfileView::cutsPanel()
{
    auto* w = new QWidget;
    auto* col = new QVBoxLayout(w);
    // When the pass table arrives during expansion, keep space for the fields above it.
    // Otherwise the scroll area can reveal a compressed form that jumps on the next event.
    col->setSizeConstraint(QLayout::SetMinimumSize);
    col->setContentsMargins(0, -1, 0, -1);

    auto* f = cutForm = new QFormLayout;
    col->addLayout(f);
    f->setRowWrapPolicy(QFormLayout::WrapLongRows);
    setup = new QLabel(w);
    setup->setObjectName("assignedOperation");
    setup->setWordWrap(true);
    f->addRow(setup);
    const auto picker = [&](const QString& name, const QString& label, bool finishing) {
        auto* box = createToolPicker(w, finishing);
        box->setObjectName(name);
        box->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        box->setMinimumWidth(85);
        box->setFixedHeight(std::max(26, fontMetrics().height() + 10));
        box->setAccessibleName(label);
        f->addRow(label, box);
        return box;
    };
    passOptions = new QWidget(w);
    auto* options = new QHBoxLayout(passOptions);
    options->setContentsMargins(0, 0, 0, 0);
    options->setSpacing(0);
    auto* passGroup = new QButtonGroup(passOptions);
    const auto option = [&](const QString& name, const QString& text) {
        auto* button = new SelectionButton(passOptions);
        button->setText(text);
        button->setObjectName(name);
        button->setAccessibleName(tr("Проходы · %1").arg(text));
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::StrongFocus);
        passGroup->addButton(button);
        options->addWidget(button);
        return button;
    };
    noFinish = option("profileNoFinish", tr("Без чистового"));
    noFinish->setToolTip(tr("Обработать до заданного размера без отдельного чистового прохода"));
    finishPass = option("profileFinishPass", tr("С чистовым"));
    options->addStretch();
    f->addRow(tr("Проходы"), passOptions);
    cutTool = picker("profileCutTool", tr("Инструмент"), false);
    replaceHolder = new QPushButton(tr("Подобрать оправку в «Инструментах»…"), w);
    replaceHolder->setProperty("toolbarAction", true);
    replaceHolder->setObjectName("replaceBoringTool");
    f->addRow(replaceHolder);
    connect(replaceHolder, &QPushButton::clicked, this, [this]
    {
        if (cut())
        {
            const auto id = replaceHolder->property("toolId").toString();
            Q_EMIT toolsRequested();
            focusToolField(id, {});
            chooseBoringTool(id);
        }
    });
    depth = numberField(f, tr("Глубина прохода, мм"), "profileDepth");
    feed = numberField(f, tr("Подача, мм/об"), "profileFeed");
    speed = numberField(f, tr("Скорость резания, м/мин"), "profileSpeed");
    rpmRow = new QWidget(w);
    auto* rpmLayout = new QHBoxLayout(rpmRow);
    rpmLayout->setContentsMargins(0, 0, 0, 0);
    fixedRpm = new DecimalEdit(rpmRow);
    fixedRpm->setDecimals(0);
    fixedRpm->setRange(0, 10000);
    fixedRpm->setSpecialValueText(tr("Авто"));
    fixedRpm->setObjectName("profileFixedRpm");
    fixedRpm->setAccessibleName(tr("Обороты шпинделя, об/мин"));
    rpmLayout->addWidget(fixedRpm, 1);
    autoRpm = new QPushButton(tr("Авто"), rpmRow);
    autoRpm->setObjectName("profileAutoRpm");
    autoRpm->setToolTip(tr("Снова рассчитывать обороты по скорости резания и диаметру"));
    autoRpm->setProperty("toolbarAction", true);
    rpmLayout->addWidget(autoRpm);
    f->addRow(tr("Обороты, об/мин"), rpmRow);
    connect(autoRpm, &QPushButton::clicked, this, [this] { fixedRpm->setValue(0); });
    finishTool = picker("profileFinishTool", tr("Чистовой резец"), true);
    finishFeed = numberField(f, tr("Чистовая подача, мм/об"), "profileFinishFeed");
    depth->setSingleStep(.1);
    feed->setSingleStep(.01);
    finishFeed->setSingleStep(.01);
    speed->findChild<QLineEdit*>()->setPlaceholderText("0,1 – 3000");
    feed->findChild<QLineEdit*>()->setPlaceholderText("0,001 – 10");
    const auto change = [this](QWidget* source) { changeCutField(source); };
    for (auto* stage : {noFinish, finishPass})
        connect(stage, &QToolButton::clicked, this, [change, stage] { change(stage); });
    connect(cutTool, &QComboBox::currentIndexChanged, this, [this, change]
    {
        if (!loading && profile.tool(cutTool->currentData().toString()))
            change(cutTool);
    });
    connect(finishTool, &QComboBox::currentIndexChanged, this, [this, change](int row)
    {
        if (!loading && row >= 0)
            change(finishTool);
    });
    for (auto* box : {depth, feed, finishFeed, speed, fixedRpm})
        connect(box, &QDoubleSpinBox::valueChanged, this, [box, change] { change(box); });

    auto* group = addGroup(f, "motionGroup", tr("Общие параметры детали"));
    group->setToolTip(tr("Для всех поверхностей детали и обоих установов"));
    const auto shared = [this, f, group](const QString& key, const QString& label)
    {
        auto* box = numberField(f, label, "profile_" + key, key == "rpmMax" ? 0 : 3);
        stock.insert(key, box);
        stockGroups.insert(key, group);
        f->setRowVisible(box, false);
        connect(group, &QToolButton::toggled, box, [f, box](bool open) { f->setRowVisible(box, open); });
        connect(box, &QDoubleSpinBox::valueChanged, this, [this, key](double value) {
            if (loading) return;
            params.set(key, value);
            publish();
        });
        return box;
    };
    auto* allowance = shared("finishAllowance", tr("Чистовой припуск, мм"));
    allowance->setSingleStep(.05);
    allowance->setToolTip(tr("Сколько оставить после черновых проходов на всех поверхностях с чистовой обработкой. "
                             "Для диаметра — на сторону, для торца — вдоль оси Z."));
    f->labelForField(allowance)->setToolTip(allowance->toolTip());
    shared("clearanceX", tr("Отвод X на сторону, мм"));
    shared("clearanceZ", tr("Отвод Z, мм"));
    stock["clearanceX"]->setToolTip(tr("Зазор на сторону. При возврате G0 между наружными черновыми проходами "
                                       "отсчитывается от только что проточенной поверхности."));
    stock["clearanceZ"]->setToolTip(tr("Осевой отвод"));
    shared("rpmMax", tr("Предел оборотов, об/мин"))->setToolTip(
        tr("Для всей детали. Автоматический расчёт ограничивает обороты этим значением. "
           "При ручном превышении программа покажет ошибку."));
    connect(group, &QToolButton::clicked, this, [this, group](bool open)
    {
        if (open)
            QTimer::singleShot(0, this, [this, group] {
                if (!group->isChecked() || !group->isVisible())
                    return;
                revealField(cutFields, stock.value("rpmMax"));
                revealField(cutFields, group);
            });
    });
    col->addStretch();
    return w;
}
void ProfileView::changeCutField(QWidget* source)
{
    if (loading || !source->isEnabled() || source->isHidden())
        return;
    const auto ids = editSurfaces();
    if (ids.isEmpty())
        return;
    if (auto* field = qobject_cast<QDoubleSpinBox*>(source))
    {
        if (field->value() < 0 ||
            (field->value() == 0 && field != fixedRpm && (ids.size() > 1 || !drillSelected())))
        {
            refresh();
            return;
        }
    }
    // One edit updates one property. Never broadcast the other fields of the current row.
    if (ids.contains("drill"))
    {
        if (source == cutTool) profile.drilling.tool = cutTool->currentData().toString();
        if (source == feed) profile.drilling.feed = feed->value();
        if (source == speed) profile.drilling.speed = speed->value();
        if (source == fixedRpm) profile.setDrillRpm(int(fixedRpm->value()));
    }
    for (auto& c : profile.cuts)
    {
        if (!ids.contains(c.surface))
            continue;
        if (source == finishPass || source == noFinish) c.finishPass = finishPass->isChecked();
        if (source == cutTool) c.tool = cutTool->currentData().toString();
        if (source == finishTool && c.finishPass) c.finishTool = finishTool->currentData().toString();
        if (source == depth) c.depth = depth->value();
        if (source == feed) c.feed = feed->value();
        if (source == finishFeed && c.finishPass) c.finishFeed = finishFeed->value();
        if (source == speed) c.speed = speed->value();
        if (source == fixedRpm) c.fixedRpm = int(fixedRpm->value());
    }
    publish();
}

void ProfileView::refreshCutFields(const Calculations& calc, const QHash<QString, SplitBore>& split)
{
    const auto ids = editSurfaces();
    const bool multiple = ids.size() > 1;
    const bool drill = ids.contains("drill");
    const bool turning = !ids.isEmpty() && !drill;
    const bool compatible = !ids.isEmpty() && std::all_of(ids.cbegin(), ids.cend(), [&](const QString& id) {
        return requiredToolKind(profile, id) == requiredToolKind(profile, selectedCut);
    });
    QList<const SurfaceCut*> cuts;
    const auto drillCut = profile.drilling.asCut();
    if (drill)
        cuts << &drillCut;
    for (const auto& step : std::as_const(profile.cuts))
        if (ids.contains(step.surface))
            cuts << &step;
    const auto* c = cuts.value(0);
    const bool finishing = turning && c && std::all_of(cuts.cbegin(), cuts.cend(), [](auto* step) { return step->finishPass; });
    const bool plain = turning && c && std::none_of(cuts.cbegin(), cuts.cend(), [](auto* step) { return step->finishPass; });
    cutForm->setRowVisible(setup, multiple || (turning && split.contains(selectedCut)));
    const auto label = drill ? tr("Сверло") : finishing ? tr("Черновой резец") : tr("Резец");
    cutTool->setAccessibleName(label);
    static_cast<QLabel*>(cutForm->labelForField(cutTool))->setText(label);
    cutForm->setRowVisible(cutTool, compatible);
    cutForm->setRowVisible(finishTool, compatible && finishing);
    cutForm->setRowVisible(passOptions, turning);
    cutForm->setRowVisible(depth, turning);
    for (auto* field : QList<QWidget*>{feed, speed, rpmRow})
        cutForm->setRowVisible(field, !ids.isEmpty());
    cutForm->setRowVisible(finishFeed, finishing);
    const auto feedTitle = finishing ? tr("Черновая подача, мм/об") : tr("Подача, мм/об");
    static_cast<QLabel*>(cutForm->labelForField(feed))->setText(feedTitle);
    feed->setAccessibleName(feedTitle);
    feed->setToolTip(tr("Подача за один оборот шпинделя. Не меняет обороты."));
    const auto front = operationNumber(params, "010");
    setup->setToolTip({});
    if (multiple)
    {
        setup->setText(tr("Общая правка · %1 из %2").arg(ids.size()).arg(list->count()));
        QStringList names;
        for (const auto& id : ids)
            names << profile.label(id);
        setup->setToolTip(names.join('\n') + tr("\nПравка применяется ко всем выделенным строкам."));
    }
    else if (drill)
    {
        setup->setText(tr("Сверление  ·  %1").arg(front));
        setup->setToolTip(calc.drillDepth > 0 ? tr("Ø%1 × %2 мм\nДо вершины %3 мм")
            .arg(localized(calc.boreEntryDiameter), localized(calc.cutLength), localized(calc.drillDepth)) : QString{});
    }
    else if (c)
    {
        const auto depths = split.constFind(c->surface);
        if (depths != split.cend())
            setup->setText(tr("Операция %1 — %2 мм\nОперация %3 — %4 мм")
                .arg(front, localized(depths->frontDepth), operationNumber(params, "020"), localized(depths->backDepth)));
        else
            setup->setText(c->setup == "010" || c->setup == "020" ? tr("Операция %1").arg(operationNumber(params, c->setup))
                                                                   : tr("Нет доступного установа"));
    }
    if (!c)
        return;
    // The sentinel is below the valid range. Typing even the first row's value commits to all selected rows.
    const auto fill = [&](QDoubleSpinBox* box, auto member, double minimum)
    {
        const double value = c->*member;
        const bool different = std::any_of(cuts.cbegin(), cuts.cend(), [&](auto* step) {
            return double(step->*member) != value;
        });
        const double sentinel = minimum > 0 ? 0. : -1.;
        box->setMinimum(different ? sentinel : minimum);
        box->setSpecialValueText(different ? tr("Разные") : box == fixedRpm ? tr("Авто") : QString{});
        box->setValue(different ? sentinel : value);
    };
    fill(feed, &SurfaceCut::feed, drill && !multiple ? 0. : .001);
    fill(fixedRpm, &SurfaceCut::fixedRpm, 0.);
    const bool automatic = fixedRpm->value() == 0;
    if (automatic)
        fill(speed, &SurfaceCut::speed, drill && !multiple ? 0. : .001);
    else
    {
        // The stored speed is for a future return to auto, not the current cutting speed.
        speed->setMinimum(0);
        speed->setSpecialValueText("—");
        speed->setValue(0);
    }
    speed->setEnabled(automatic);
    autoRpm->setVisible(!automatic);
    const auto hint = tr("Авто · обороты рассчитываются по скорости резания и диаметру каждого перехода.\n"
                         "Введите число, чтобы задать одинаковые обороты на всех проходах. Предел %1 об/мин.")
                          .arg(localized(params.n("rpmMax")));
    fixedRpm->setToolTip(hint);
    cutForm->labelForField(rpmRow)->setToolTip(hint);
    speed->setToolTip(automatic ? hint : tr("Для расчёта по скорости резания выберите «Авто» в строке оборотов."));
    if (!turning)
        return;
    auto* stages = finishPass->group();
    stages->setExclusive(false);
    finishPass->setChecked(finishing);
    noFinish->setChecked(plain);
    stages->setExclusive(true);
    const auto allowance = params.n("finishAllowance");
    finishPass->setToolTip((multiple ? tr("Добавить чистовой проход для всех выбранных поверхностей.") :
        profile.land(c->surface)
            ? tr("Оставить %1 мм на сторону (%2 мм по диаметру) для чистового прохода.").arg(localized(allowance), localized(2 * allowance))
            : tr("Оставить %1 мм вдоль оси Z для чистового прохода.").arg(localized(allowance))) +
        tr("\nПрипуск задаётся в общих параметрах обработки."));
    cutForm->labelForField(passOptions)->setToolTip(
        finishing ? finishPass->toolTip() : plain ? noFinish->toolTip() : tr("У выбранных поверхностей разные проходы."));
    fill(depth, &SurfaceCut::depth, .001);
    fill(finishFeed, &SurfaceCut::finishFeed, .001);
}

QWidget* ProfileView::stockPanel()
{
    auto* w = new QWidget;
    auto* f = new QFormLayout(w);
    f->setContentsMargins(ContentSideInset, -1, ContentSideInset, -1);
    f->setVerticalSpacing(4);
    f->setRowWrapPolicy(QFormLayout::WrapLongRows);
    setupSelector = new SetupSelector(w);
    setupSelector->setObjectName("fixturePreview");
    setupSelector->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setupSelector->setAccessibleName(tr("Установ"));
    connect(setupSelector, &SetupSelector::currentIndexChanged, this, &ProfileView::previewFixture);
    f->addRow(tr("Установ"), setupSelector);
    auto* faces = new QHBoxLayout;
    faces->setSpacing(0);
    auto* datum = new QButtonGroup(w);
    for (const bool left : {true, false})
    {
        auto* button = endChoices[left] = new SelectionButton(w);
        button->setCursor(Qt::PointingHandCursor);
        datum->addButton(button);
        button->setObjectName(left ? "firstEndLeft" : "firstEndRight");
        button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        faces->addWidget(button);
        connect(button, &QToolButton::clicked, this, [this, left]
        {
            if (left != profile.firstEndLeft) changeEnd();
        });
    }
    faces->addStretch();
    f->addRow(tr("Начать с торца"), faces);
    datumNote = new QPushButton(w);
    datumNote->setObjectName("gripProblem");
    datumNote->setFlat(true);
    datumNote->setCursor(Qt::PointingHandCursor);
    datumNote->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    f->addRow(datumNote);
    connect(datumNote, &QPushButton::clicked, this, [this]
    {
        views->setCurrentIndex(0);
        previewFixture(1);
    });
    auto field = [&](const QString& key, const QString& label, QToolButton* group = nullptr)
    {
        auto* box = new DecimalEdit(w);
        box->setObjectName("profile_" + key);
        box->setMinimum(key == "stockBore" ? 0. : .001);
        box->setAccessibleName(label);
        box->setProperty("stockField", key);
        box->installEventFilter(this);
        box->findChild<QLineEdit*>()->installEventFilter(this);
        stock[key] = box;
        if (group)
        {
            stockGroups.insert(key, group);
            f->addRow(label, box);
            f->setRowVisible(box, false);
            connect(group, &QToolButton::toggled, box, [f, box](bool open) { f->setRowVisible(box, open); });
        }
        else
        {
            const auto mode = stockAutoFlag(key);
            auto* row = new QHBoxLayout;
            row->setSpacing(6);
            row->addWidget(box, 1);
            auto* check = new QCheckBox("Авто", w);
            check->setObjectName("profile_" + mode);
            check->setAccessibleName("Авто — " + label);
            row->addWidget(check);
            f->addRow(label, row);
            stockFlags[mode] = check;
            connect(check, &QCheckBox::toggled, this, [this, mode](bool on)
            {
                if (!loading)
                {
                    params.set(mode, on);
                    publish();
                }
            });
        }
        connect(box, &QDoubleSpinBox::valueChanged, this,
                [this, key](double v)
                {
                    if (!loading)
                    {
                        const auto mode = stockAutoFlag(key);
                        if (!mode.isEmpty()) params.set(mode, false);
                        params.set(key, v);
                        publish();
                    }
                });
    };
    stockType = choice(w);
    stockType->setObjectName("profileStockType");
    stockType->addItems({tr("С отверстием"), tr("Сплошной пруток")});
    f->addRow(tr("Заготовка"), stockType);
    field("stockDiameter", "Наружный Ø, мм");
    connect(stockType, &QComboBox::currentIndexChanged, this, [this](int index)
    {
        if (loading)
            return;
        if (index == 1)
        {
            manualOpening = params.b("autoStockBore") ? 0. : params.n("stockBore");
            params.set("autoStockBore", false);
            params.set("stockBore", 0.);
        }
        else
        {
            const bool automatic = manualOpening == 0 && profile.suggestedOpening() > 0;
            params.set("autoStockBore", automatic);
            if (!automatic)
                params.set("stockBore", manualOpening > 0 ? manualOpening : initialOpening(profile));
        }
        publish();
    });
    stockBoreRow = f->rowCount();
    field("stockBore", "Отверстие Ø, мм");
    field("blankLength", "Длина заготовки, мм");
    field("blankOverhang", "Вылет заготовки, мм");
    drillLink = new QPushButton(w);
    drillLink->setObjectName("stockDrilling");
    drillLink->setCursor(Qt::PointingHandCursor);
    drillLink->setProperty("toolbarAction", true);
    auto linkFont = drillLink->font();
    linkFont.setUnderline(true);
    drillLink->setFont(linkFont);
    drillLink->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    drillLink->setToolTip(tr("Перед растачиванием отверстия в сплошном прутке нужно осевое сверление. "
                             "Выберите сверло, подачу и обороты в «Обработке»."));
    f->addRow(tr("Отверстие"), drillLink);
    connect(drillLink, &QPushButton::clicked, this, &ProfileView::drillingRequested);
    auto* limits = addGroup(f, "allowanceGroup", tr("Припуски на торцы и отрезка"));
    field("frontFacingAllowance", tr("Передний торец, мм"), limits);
    field("trimAllowance", tr("Задний торец, мм"), limits);
    field("cutoffWidth", tr("Ширина реза, мм"), limits);
    auto* blank = new QCheckBox(w);
    blank->setAccessibleName(tr("Модель заготовки"));
    blank->setToolTip(tr("Добавить WORKPIECE для моделирования в SINUMERIK"));
    blank->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    blank->setObjectName("profile_simulationBlank");
    stockFlags["simulationBlank"] = blank;
    f->addRow(blank->accessibleName(), blank);
    limits->setChecked(true);
    connect(blank, &QCheckBox::toggled, this, [this](bool on)
    {
        if (!loading)
        {
            params.set("simulationBlank", on);
            publish();
        }
    });
    return w;
}
void ProfileView::chooseFromCatalog(const QString& surface, bool finishing)
{
    if (!selectionTarget.isEmpty() || surface != (drillSelected() ? QStringLiteral("drill") : selectedCut))
        return;
    selectionTarget = surface;
    selectingFinish = finishing;
    toolPages->layout()->removeWidget(toolCatalog);
    selectionStack->addWidget(toolCatalog);
    selectionStack->setCurrentWidget(toolCatalog);
    auto target = surface == "drill" ? tr("Осевое сверление") : profile.label(surface);
    if (!groupCuts.isEmpty())
        target = tr("Выбрано поверхностей · %1").arg(groupCuts.size());
    if (finishing)
        target += tr(" · чистовая");
    else if (surface != "drill" && cut() && cut()->finishPass && !cut()->finishTool.isEmpty())
        target += tr(" · черновая");
    toolCatalog->beginSelection(requiredToolKind(profile, surface), target);
    refresh();
}

void ProfileView::leaveCatalogPicker()
{
    if (selectionTarget.isEmpty())
        return;
    selectionTarget.clear();
    selectionStack->setCurrentWidget(panels);
    selectionStack->removeWidget(toolCatalog);
    const QSignalBlocker guard(toolCatalog);
    toolPages->restoreCatalog(toolCatalog);
    toolCatalog->endSelection();
}

void ProfileView::insertTool(ProfileTool source, bool assign)
{
    const auto copy = copyForProject(profile, source);
    if (!copy)
    {
        QMessageBox::information(this, tr("Добавить инструмент"), tr("Все номера T от 1 до 99 заняты."));
        return;
    }
    const auto& tool = *copy;
    if (assign)
        leaveCatalogPicker();
    if (tool.drill)
    {
        if (assign && profile.needsDrilling(params))
            profile.drilling.tool = tool.id;
    }
    else if (assign)
    {
        const auto ids = editSurfaces();
        for (auto& step : profile.cuts)
            if (ids.contains(step.surface))
                (selectingFinish ? step.finishTool : step.tool) = tool.id;
    }
    const bool existing = profile.tool(tool.id) != nullptr;
    if (!existing)
        profile.tools.append(tool);
    selectedTool = tool.id;
    selectedUses = assign ? QStringList{tool.drill ? QStringLiteral("drill") : selectedCut} : QStringList{};
    clearToolFilter();
    if (!assign)
        toolPages->showEditor();
    if (existing && !assign)
        refresh();
    else
        publish();
    (panels->currentIndex() == 1 ? static_cast<QWidget*>(library) : selectingFinish ? finishTool : cutTool)
        ->setFocus(Qt::OtherFocusReason);
}
QWidget* ProfileView::toolsPanel()
{
    auto* w = new QWidget;
    auto* col = new QVBoxLayout(w);
    col->setContentsMargins(ContentSideInset, -1, ContentSideInset, -1);
    auto* actions = new QHBoxLayout;
    actions->setSpacing(4);
    col->addLayout(actions);
    toolSearch = new QLineEdit(w);
    toolSearch->setObjectName("toolSearch");
    toolSearch->setClearButtonEnabled(true);
    toolSearch->setPlaceholderText(tr("Имя или T"));
    toolSearch->setAccessibleName(tr("Поиск по названию или номеру инструмента"));
    toolSearch->setMinimumWidth(60);
    actions->addWidget(toolSearch, 1);
    toolFilter = choice(w);
    toolFilter->setObjectName("toolFilter");
    toolFilter->setAccessibleName(tr("Тип инструмента"));
    toolFilter->addItems({tr("Все типы"), tr("Наружные"), tr("Расточные"), tr("Канавочные"), tr("Свёрла")});
    toolFilter->setIconSize({30, 20});
    toolFilter->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    toolFilter->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    actions->addWidget(toolFilter);
    for (const auto kind : {ToolKind::Outside, ToolKind::Boring, ToolKind::Grooving, ToolKind::Drill})
        toolFilter->setItemIcon(int(kind) + 1, toolIcon(kind));
    auto* add = new ToolAction(w, "profileAddTool", tr("Добавить инструмент в проект"));
    auto* addMenu = new QMenu(add);
    addMenu->setObjectName("addProjectToolMenu");
    addMenu->addAction(tr("Выбрать из каталога…"), this, [this]
    {
        toolPages->showCatalog();
        toolCatalog->browse(toolFilter->currentIndex());
    })->setObjectName("addFromCatalog");
    addMenu->addAction(tr("Создать в проекте…"), this, [this]
    {
        toolCatalog->createForProject(toolFilter->currentIndex());
    })->setObjectName("createProjectTool");
    connect(add, &QPushButton::clicked, addMenu, [addMenu, add] { addMenu->popup(add->mapToGlobal(QPoint(0, add->height()))); });
    actions->addWidget(add);
    removeTool = new ToolAction(w, "profileRemoveTool", tr("Удалить из проекта"), false);
    actions->addWidget(removeTool);
    for (auto* field : QList<QWidget*>{toolFilter, toolSearch})
        field->setFixedHeight(add->height());
    connect(toolSearch, &QLineEdit::textChanged, this, [this] { if (!loading) refresh(); });
    connect(toolFilter, &QComboBox::currentIndexChanged, this, [this] { if (!loading) refresh(); });
    catalogSlot = new QVBoxLayout;
    col->addLayout(catalogSlot, 1);
    emptyTools = new QLabel(tr("Инструменты не найдены"), w);
    emptyTools->setAlignment(Qt::AlignCenter);
    col->addWidget(emptyTools, 1, Qt::AlignTop);
    library = new ToolTable(w);
    catalogSlot->addWidget(library, 1);
    toolSheet = new ToolGeometrySheet(w);
    toolSheet->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
    catalogSlot->addWidget(toolSheet);
    auto* geometry = new QGridLayout(toolSheet);
    geometry->setContentsMargins(0, 0, 0, 0);
    geometry->setVerticalSpacing(4);
    geometry->setColumnStretch(1, 1);
    toolHeader = new QWidget(w);
    auto* heading = new QHBoxLayout(toolHeader);
    heading->setContentsMargins(0, 0, 0, 0);
    toolHeading = new QLabel(toolHeader);
    toolHeading->setObjectName("toolHeading");
    auto font = toolHeading->font();
    font.setBold(true);
    toolHeading->setFont(font);
    toolHeading->setWordWrap(true);
    toolHeading->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    heading->addWidget(toolHeading, 1);
    catalogSlot->insertWidget(1, toolHeader);
    library->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(library, &QTableWidget::customContextMenuRequested, this, [this](QPoint pos)
    {
        if (panels->currentIndex() != 1)
            return;
        const int row = library->rowAt(pos.y());
        if (row < 0 || !library->item(row, 0))
            return;
        const auto id = library->item(row, 0)->data(Qt::UserRole).toString();
        if (library->item(row, 0)->isSelected())
            library->setCurrentCell(row, 2, QItemSelectionModel::NoUpdate);
        else
            library->setCurrentCell(row, 2);
        const auto* tool = profile.tool(id);
        if (!tool || id != selectedTool)
            return;
        auto* menu = new QMenu(library);
        menu->setObjectName("projectToolMenu");
        menu->setAttribute(Qt::WA_DeleteOnClose);
        auto* edit = menu->addAction(tr("Переименовать"), this, [this, id]
        {
            if (id == selectedTool)
                library->focusCell(2);
        });
        edit->setShortcut(Qt::Key_F2);
        edit->setEnabled(library->selectionModel()->selectedRows().size() == 1);
        menu->addSeparator();
        auto* remove = menu->addAction(tr("Удалить из проекта…"), this, [this, id]
        {
            if (id == selectedTool)
                removeTool->click();
        });
        remove->setObjectName("deleteProjectTool");
        remove->setShortcut(Qt::Key_Delete);
        remove->setEnabled(removeTool->isEnabled());
        remove->setToolTip(removeTool->toolTip());
        menu->setToolTipsVisible(!remove->isEnabled());
        menu->popup(library->viewport()->mapToGlobal(pos));
    });
    auto* removeKey = new QShortcut(QKeySequence::Delete, library);
    removeKey->setContext(Qt::WidgetShortcut);
    connect(removeKey, &QShortcut::activated, this, [this]
    {
        if (panels->currentIndex() != 1 || library->currentRow() < 0)
            return;
        if (removeTool->isEnabled())
            removeTool->click();
        else
            QToolTip::showText(library->mapToGlobal(library->rect().center()), removeTool->toolTip(), library);
    });
    connect(removeTool, &QPushButton::clicked, this, [this]
    {
        const auto ids = removableTools();
        if (ids.isEmpty())
            return;
        const auto* t = profile.tool(ids.front());
        QString question = ids.size() == 1 ?
            tr("Удалить T%1 D%2 «%3» из проекта?").arg(t->number).arg(t->corrector).arg(t->name)
            : tr("Удалить из проекта выбранные свободные инструменты (%1)?").arg(ids.size());
        const int keep = int(library->selectionModel()->selectedRows().size() - ids.size());
        if (keep > 0)
            question += tr("\nНазначенные инструменты останутся в проекте (%1).").arg(keep);
        QMessageBox confirm(QMessageBox::Question, tr("Удалить инструмент"), question, QMessageBox::Cancel, this);
        confirm.setTextFormat(Qt::PlainText);
        auto* accept = confirm.addButton(tr("Удалить"), QMessageBox::AcceptRole);
        confirm.button(QMessageBox::Cancel)->setText(tr("Отмена"));
        confirm.setDefaultButton(QMessageBox::Cancel);
        confirm.exec();
        if (confirm.clickedButton() != accept || ids != removableTools())
            return;
        profile.tools.removeIf([&](const ProfileTool& tool) { return ids.contains(tool.id); });
        if (ids.contains(profile.drilling.tool))
            profile.drilling = {};
        for (auto& step : profile.cuts)
            if (ids.contains(step.finishTool))
                step.finishTool.clear();
        if (ids.contains(selectedTool))
            selectedTool.clear();
        library->clearSelection();
        publish();
    });
    toolUses = new ToolAssignments(w);
    catalogSlot->addWidget(toolUses, 1);
    connect(toolUses, &ToolAssignments::surfacesSelected, this, [this](const QStringList& ids)
    {
        selectedUses = ids;
        if (!ids.isEmpty())
        {
            groupCuts.clear();
            selectedCut = ids.first();
        }
        updateFixture();
    });
    connect(toolUses, &ToolAssignments::catalogRequested, this, [this](const QString& id)
    {
        if (panels->currentIndex() != 1)
            return;
        groupCuts.clear();
        selectedUses = {id};
        selectedCut = id;
        chooseFromCatalog(id);
    });
    connect(toolUses, &ToolAssignments::previewChanged, this, [this]
    {
        if (!loading)
            refresh();
    });
    connect(toolUses, &ToolAssignments::assignmentRequested, this, [this](const QStringList& ids)
    {
        const auto* tool = profile.tool(selectedTool);
        if (!tool || ids.isEmpty())
            return;
        // Revalidate the whole selection before changing even one surface.
        for (const auto& id : ids)
            if (!profile.matchesToolType(id, *tool) ||
                std::none_of(profile.cuts.cbegin(), profile.cuts.cend(), [&](const SurfaceCut& step)
                             { return step.surface == id && !step.usesTool(selectedTool); }))
                return;
        for (auto& step : profile.cuts)
            if (ids.contains(step.surface))
                step.tool = selectedTool; // A separate finishing tool stays assigned.
        groupCuts.clear();
        selectedUses = ids;
        selectedCut = ids.first();
        publish();
    });
    assignDrill = new QPushButton(w);
    assignDrill->setObjectName("assignDrill");
    connect(assignDrill, &QPushButton::clicked, this, [this]
    {
        const auto* tool = profile.tool(selectedTool);
        if (!tool || !tool->drill || !profile.needsDrilling(params))
            return;
        profile.drilling.tool = selectedTool;
        groupCuts.clear();
        selectedCut = "drill";
        selectedUses = {selectedCut};
        publish();
    });
    drillSettings = new QPushButton(tr("Параметры сверления…"), w);
    drillSettings->setObjectName("toolDrillSettings");
    drillSettings->setProperty("toolbarAction", true);
    connect(drillSettings, &QPushButton::clicked, this, &ProfileView::drillingRequested);
    toolUses->addDrillingControls(assignDrill, drillSettings);

    auto* nameEdit = new NumericEdit(library->viewport());
    nameEdit->selectOnFocus = true;
    nameEdit->wrapReadout = true;
    nameEdit->setFocusPolicy(Qt::StrongFocus);
    nameEdit->setMinimumWidth(0);
    connect(nameEdit, &NumericEdit::leaveEditor, library, [this] { library->setFocus(); });
    toolName = nameEdit;
    toolName->setObjectName("profileToolName");
    toolName->setAccessibleName(tr("Название инструмента"));
    toolName->setMaxLength(60);
    const auto cell = [&](const QString& name, const QString& hint, int precision, double low, double high)
    {
        auto* box = new DecimalEdit(library->viewport());
        box->setObjectName(name);
        box->setDecimals(precision);
        box->setRange(low, high);
        box->setButtonSymbols(QAbstractSpinBox::NoButtons);
        box->setToolTip(hint);
        box->setAccessibleName(hint);
        return box;
    };
    toolNo = cell("profileToolNo", tr("Номер инструмента T"), 0, 1, 99);
    corrector = cell("profileCorrector", toolCorrectorHint(), 0, 1, 99);
    for (auto* field : QList<QWidget*>{toolName, toolNo, corrector})
    {
        field->setProperty("toolCell", true);
        field->hide();
    }
    // The third column compares the actual entered limit with the part.
    const auto property = [this, geometry](int row, const QString& title, const QString& name,
                                          int precision = 3, double low = .001, double high = 10000.)
    {
        auto* field = new DecimalEdit(toolSheet);
        field->returnOnEscape = library;
        field->setDecimals(precision);
        field->setRange(low, high);
        field->setObjectName(name);
        field->setAccessibleName(title);
        auto* label = toolLabels[field] = new QLabel(title, toolSheet);
        label->setWordWrap(true);
        label->setBuddy(field);
        geometry->addWidget(label, row, 0);
        geometry->addWidget(field, row, 1);
        return field;
    };
    nose = property(0, tr("Радиус вершины, мм"), "profileNose", 3, .001, 10);
    nose->setSingleStep(.1);
    drillDiameter = property(0, tr("Диаметр сверла, мм"), "profileDrillDiameter");
    widthCheck = new QLabel(toolSheet);
    depthCheck = new QLabel(toolSheet);
    widthCheck->setObjectName("toolWidthCheck");
    depthCheck->setObjectName("toolDepthCheck");
    widthCheck->setWordWrap(true);
    depthCheck->setWordWrap(true);
    widthCheck->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    depthCheck->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    geometry->addWidget(widthCheck, 1, 2, Qt::AlignRight);
    geometry->addWidget(depthCheck, 2, 2, Qt::AlignRight);
    minBore = property(1, tr("Мин. Ø отверстия, мм"), "profileMinBore");
    minBore->setToolTip(tr("Минимальный диаметр отверстия для оправки (DMIN), мм"));
    minBore->setToolTip(tr("Минимальный диаметр отверстия по паспорту оправки. Для входа нужен также запас на отвод."));
    toolLabels[minBore]->setToolTip(minBore->toolTip());
    pointAngle = property(1, tr("Угол при вершине, °"), "profileDrillAngle", 2, .01, 179.99);
    grooveWidth = property(1, tr("Ширина резца, мм"), "profileGrooveWidth", 3, .01, 100);
    grooveWidth->setSingleStep(.1);
    grooveWidth->setToolTip(tr("Ширина режущей кромки по паспорту пластины. Сравнивается с самой узкой назначенной канавкой."));
    toolLabels[grooveWidth]->setToolTip(grooveWidth->toolTip());
    reach = property(2, tr("Рабочая глубина, мм"), "profileReach");
    pickHolder = new QPushButton(tr("Подобрать оправку…"), w);
    pickHolder->setObjectName("pickProfileHolder");
    col->addWidget(pickHolder);
    connect(pickHolder, &QPushButton::clicked, this, [this] { chooseBoringTool(selectedTool); });
    catalogSlot->addStretch();
    auto syncToolSelection = [this](bool selectionChanged)
    {
        if (loading || panels->currentIndex() != 1)
            return;
        const auto rows = library->selectionModel()->selectedRows();
        if (rows.isEmpty())
        {
            updateToolRemoval();
            return;
        }
        // Qt can emit selectionChanged before currentCellChanged. A refresh with
        // the previous ID here would select the old row again on keyboard moves.
        if (!library->currentItem() || !library->currentItem()->isSelected())
        {
            const QSignalBlocker guard(library);
            library->setCurrentCell(rows.first().row(), 0, QItemSelectionModel::NoUpdate);
        }
        const auto id = library->item(library->currentRow(), 0)->data(Qt::UserRole).toString();
        if (selectedTool != id)
        {
            selectedTool = id;
            selectedUses.clear();
        }
        else if (!selectionChanged)
            return;
        refresh();
    };
    connect(library, &QTableWidget::itemSelectionChanged, this, [syncToolSelection] { syncToolSelection(true); });
    connect(library, &QTableWidget::currentCellChanged, this, [syncToolSelection] { syncToolSelection(false); });
    auto change = [this](QWidget* source)
    {
        if (loading)
            return;
        const auto id = selectedTool;
        for (auto& t : profile.tools)
            if (t.id == id)
            {
                if (source == toolName) t.name = toolName->text();
                if (source == toolNo)
                {
                    // Keep the result visible when the user renumbers a tool found by its exact T.
                    const auto query = toolSearch->text().trimmed().toUpper();
                    if (query == "T" + QString::number(t.number) || query == "Т" + QString::number(t.number))
                    {
                        const QSignalBlocker sync(toolSearch);
                        toolSearch->setText("T" + QString::number(int(toolNo->value())));
                    }
                    t.number = int(toolNo->value());
                }
                if (source == corrector) t.corrector = int(corrector->value());
                if (source == nose) t.noseRadius = nose->value();
                if (source == grooveWidth) t.grooveWidth = grooveWidth->value();
                if (source == minBore) t.minBore = minBore->value();
                if (source == reach) t.reach = reach->value();
                if (source == drillDiameter && t.drill)
                {
                    if (t.name == drillName(t.drill->diameter) || t.name == toolKindName(ToolKind::Drill))
                        t.name = drillName(drillDiameter->value());
                    t.drill->diameter = drillDiameter->value();
                }
                if (source == pointAngle && t.drill) t.drill->angle = pointAngle->value();
                publish();
                return;
            }
    };
    connect(toolName, &QLineEdit::textEdited, this, [this, change] { change(toolName); });
    for (auto* box : {toolNo, corrector, minBore, reach, nose, grooveWidth, drillDiameter, pointAngle})
        connect(box, &QDoubleSpinBox::valueChanged, this, [box, change] { change(box); });
    return w;
}

void ProfileView::showStockCalculation(const Calculations& calc)
{
    const auto value = [this](const char* key) { return localized(params.n(key)); };
    const auto result = [this](const char* mode, const char* field)
    {
        return (params.b(mode) ? "Получается " : "Вручную задано ") + localized(params.n(field)) + " мм.";
    };
    QString diameters = QString("Наружный диаметр заготовки\n"
                                "Наибольший Ø с верхним отклонением (%1 мм) + припуск %2 мм.\n"
                                "Округляем вверх до целого миллиметра. %3")
                            .arg(localized(profile.largestOuterLimit()), localized(ProfileOuterStockAllowance),
                                 result("autoStockDiameter", "stockDiameter"));
    stockFlags["autoStockDiameter"]->setToolTip(diameters);
    diameters.clear();
    if (profile.inner.isEmpty())
        diameters += "\nДля сплошного вала исходное отверстие 0 мм.";
    else
        diameters += QString("\nНаименьший расчётный Ø отверстия (%1 мм) − припуск %2 мм.\n"
                             "Округляем вниз до целого миллиметра, минимум 0 мм. %3")
                         .arg(localized(profile.smallestBoreTarget()), localized(ProfileBoreStockAllowance),
                              result("autoStockBore", "stockBore"));
    stockFlags["autoStockBore"]->setToolTip(diameters.trimmed());
    stockFlags["autoBlankLength"]->setToolTip(
        QString("Вылет %1 мм + запас на зажим %2 мм. %3")
            .arg(localized(calc.stockOverhang), value("gripLength"), result("autoBlankLength", "blankLength")));
    stockFlags["autoBlankOverhang"]->setToolTip(
        QString("Длина детали %1 мм + припуски спереди %2 мм и сзади %3 мм\n"
                "+ ширина реза %4 мм + зазор до кулачков %5 мм. %6")
            .arg(localized(calc.targetLength), value("frontFacingAllowance"), value("trimAllowance"),
                 value("cutoffWidth"), value("chuckClearance"), result("autoBlankOverhang", "blankOverhang")));
    if (calc.drillDepth > 0)
    {
        const auto limit = roundTo(calc.drillDepth + params.n("frontFacingAllowance") + params.n("clearanceZ"));
        auto* box = stockFlags["autoBlankOverhang"];
        box->setToolTip(box->toolTip() + tr("\nДля вершины сверла нужен вылет от %1 мм с осевым запасом. "
                                            "Авто выбирает большее из двух значений.").arg(localized(limit)));
    }
}
void ProfileView::previewFixture(int setupIndex)
{
    previewSetup = setupIndex;
    activeStockField.clear();
    refresh();
}
void ProfileView::setPasses(const Project* result, const QString& error)
{
    if (passes)
    {
        const auto hadError = passes->hasError();
        list->setProject(result);
        passes->setProject(result, error);
        toolUses->setProject(result);
        if (!selectionTarget.isEmpty())
            previewCatalogTool();
        showToolPrograms();
        if (panels->currentIndex() == 1 || (panels->currentIndex() == 2 && hadError != passes->hasError()))
            updateFixture();
    }
}
void ProfileView::sizeCatalog()
{
    const int span = std::max(1, technologySplit->width() - technologySplit->handleWidth());
    // Restore the preferred table width after a temporary window shrink.
    const int desired = catalogPaneWidth > 0 ? catalogPaneWidth : std::max(540, 32 * fontMetrics().height());
    const int table = std::clamp(desired, 1, std::max(1, span - 160));
    technologySplit->setSizes({table, span - table});
}

void ProfileView::showCatalogPreview(bool browsing)
{
    catalogPreview->setVisible(browsing);
    if (browsing == (projectPaneWidth >= 0))
        return;

    // The catalog compares tools across columns, the project edits one tool.
    // Preserve the user's project splitter position across a catalog visit.
    const int span = std::max(1, technologySplit->width() - technologySplit->handleWidth());
    if (browsing)
    {
        projectPaneWidth = technologySplit->sizes().first();
        technologySplit->initialHandlePosition();
        sizeCatalog();
    }
    else
    {
        technologySplit->setSizes({projectPaneWidth, std::max(1, span - projectPaneWidth)});
        projectPaneWidth = -1;
    }
}

void ProfileView::updateFixture()
{
    const bool stockPage = panels->currentIndex() == 0;
    const bool transitions = panels->currentIndex() == 2 && selectionTarget.isEmpty();
    if (transitions)
        passes->selectSurfaces(editSurfaces());
    passes->setVisible(transitions);
    const int side = stockPage && !profile.outer.isEmpty() && drawableSetup(params) ? previewSetup : -1;
    const QSignalBlocker sync(setupSelector);
    setupSelector->setCurrentIndex(previewSetup);
    model->setSetupFlipped(side == 1);
    QStringList surfaces;
    const bool picking = !selectionTarget.isEmpty();
    const bool browsing = panels->currentIndex() == 1 && toolPages->browsing() && !picking;
    const bool projectTool = panels->currentIndex() == 1 && !browsing && !picking && !selectedTool.isEmpty();
    showCatalogPreview(browsing);
    // A missing bit or an invalid feed invalidates the path, not the part.
    views->parentWidget()->setVisible(!transitions || passes->hasError());
    views->setVisible(!browsing);
    toolbar->setVisible(!browsing);
    section->setSurfaceTable(projectTool);
    const auto selected = projectTool ? selectedToolIds() : QStringList{};
    const bool single = projectTool && selected.size() == 1;
    toolUses->setVisible(single);
    toolUses->showDrillingControls(single && profile.tool(selectedTool) && profile.tool(selectedTool)->drill);
    if (browsing)
        return;
    if (picking)
        surfaces = editSurfaces();
    else if (projectTool)
    {
        if (profile.needsDrilling(params) && selected.contains(profile.drilling.tool))
            surfaces << "drill";
        for (const auto& cut : std::as_const(profile.cuts))
            for (const auto& tool : selected)
                if (cut.usesTool(tool))
                {
                    surfaces << cut.surface;
                    break;
                }
        if (single)
        {
            selectedUses.removeIf([&](const QString& id) { return !surfaces.contains(id); });
            const auto targets = toolUses->preview();
            if (!targets.isEmpty())
                surfaces = targets;
            else if (!selectedUses.isEmpty())
                surfaces = selectedUses;
        }
        else
            selectedUses.clear();
        surfaces.append(toolUses->additionalEdges(selected, surfaces));
    }
    else if (panels->currentIndex() == 2 && !selectedCut.isEmpty())
        surfaces = editSurfaces();
    if (previewStock)
        surfaces = {"drill"};
    const bool drilling = surfaces.contains("drill") && profile.needsDrilling(params) &&
                          !drilledStock(params, previewStock ? *previewStock : profileCalculations(params, profile)).points.isEmpty();
    if (drilling)
        surfaces << "drill/tip";
    section->showFixture(params, drilling ? 0 : side, drilling ? QStringLiteral("drill") : activeStockField, previewStock);
    section->setSurfacePicking(selectionTarget.isEmpty() && !stockPage && !drilling);
    model->setSurfacePicking(selectionTarget.isEmpty() && !drilling);
    toolbar->setDimensionOptions(hasVisibleDeviations(profile), !stockPage && !drilling);
    toolbar->revealInterior((projectTool || picking) && (drilling || std::any_of(profile.inner.cbegin(), profile.inner.cend(),
        [&](const Land& bore) { return surfaces.contains(bore.id); })));
    section->setSelection(surfaces);
    model->setHighlightedSurfaces(surfaces, previewStock);
}
void ProfileView::refresh()
{
    loading = true;
    if (!technology)
    {
        dimensions->setProfile(profile);
        chamferList->setProfile(profile);
        toolbar->setDimensionOptions(hasVisibleDeviations(profile));
    }
    else
    {
        const auto calc = profileCalculations(params, profile);
        const auto split = splitBores(profile, params, calc);
        const bool drilling = profile.needsDrilling(params);
        if (!drilling && selectedCut == "drill")
            selectedCut = "front";
        const auto frontNumber = operationNumber(params, "010");
        const auto backNumber = operationNumber(params, "020");
        setupSelector->setOperationNumbers(params);
        groupCuts.removeIf([&](const auto& id) {
            return id == "drill" ? !drilling : std::none_of(profile.cuts.cbegin(), profile.cuts.cend(),
                                                           [&](const auto& c) { return c.surface == id; });
        });
        if (groupCuts.size() < 2)
            groupCuts.clear();
        else if (!groupCuts.contains(selectedCut))
            selectedCut = groupCuts.first();
        list->setRoute(profile, selectedCut, split, drilling, params, groupCuts);
        for (auto it = cardFields.begin(); it != cardFields.end(); ++it)
            if (it.value()->text() != params.s(it.key()))
                it.value()->setText(params.s(it.key()));
        if (!profile.outer.isEmpty())
        {
            const auto alternative = oppositeGrip(profile, params);
            const auto option = [&](bool left)
            {
                const bool current = profile.firstEndLeft == left;
                const auto& end = current ? profile.outer.first() : profile.outer.last();
                auto text = (left ? QString("Левый  Ø") : QString("Правый  Ø")) + localized(end.diameter.nominal);
                const Calculations* grip = current ? &calc : (alternative ? &*alternative : nullptr);
                if (!grip)
                    return text + "\nПояс не рассчитан";
                text += "\nПояс " + localized(grip->availableSecondGrip) + "/" + localized(ProfileGripLength) + " мм";
                if (grip->availableSecondGrip < ProfileGripLength)
                    text += " (−" + localized(ProfileGripLength - grip->availableSecondGrip) + ")";
                return text;
            };
            const auto left = option(true), right = option(false);
            section->setFaceHints(left, right);
            endChoices[true]->setText(left.section('\n', 0, 0));
            endChoices[false]->setText(right.section('\n', 0, 0));
            endChoices[profile.firstEndLeft]->setChecked(true);
            const bool missing = calc.secondClampEnd == 0;
            if (missing)
            {
                const auto note = QString("Зажим " + backNumber + " · Не хватает %1 мм")
                    .arg(localized(roundTo(ProfileGripLength - calc.availableSecondGrip)));
                datumNote->setText(note);
                datumNote->setToolTip(profileGripProblem(profile, calc, alternative, backNumber));
            }
            datumNote->setVisible(missing);
            for (const bool faceLeft : {false, true})
            {
                const auto* grip = faceLeft == profile.firstEndLeft ? &calc : (alternative ? &*alternative : nullptr);
                auto* button = endChoices[faceLeft];
                const auto hint = grip && grip->availableSecondGrip < ProfileGripLength
                    ? QString("Для зажима в " + backNumber + " не хватает %1 мм").arg(localized(ProfileGripLength - grip->availableSecondGrip))
                    : tr("Выбрать готовый торец для Z0 операции %1").arg(frontNumber);
                button->setToolTip((faceLeft ? left : right) + "\n" + hint);
                button->setAccessibleName(button->text());
                button->setAccessibleDescription(button->toolTip().simplified());
            }
            const auto inserted = std::max(0., calc.gripLength);
            const auto contact = std::min(inserted, std::max(0., params.n("gripLength")));
            setupSelector->button(0)->setToolTip(tr("Z0 — %1\nВылет %2 мм\nВ патроне %3 мм\nКонтакт %4 мм")
                .arg(profile.datumCaption(false), localized(calc.stockOverhang), localized(inserted), localized(contact)));
            const auto grip = !missing
                ? tr("Зажим Ø%1 × %2 мм").arg(localized(calc.softJawPocketDiameter),
                                               localized(calc.secondClampEnd - calc.secondClampStart))
                : tr("Недостаточный зажим · %1 из %2 мм").arg(localized(calc.availableSecondGrip), localized(ProfileGripLength));
            setupSelector->button(1)->setToolTip(tr("Z0 — %1\n%2").arg(profile.datumCaption(true), grip));
        }
        toolCatalog->setDrillDefault(initialOpening(profile));
        refreshTools(calc, split);
        updateFixture();
        for (auto it = stock.begin(); it != stock.end(); ++it)
            it.value()->setValue(params.n(it.key()));
        for (auto it = stockFlags.begin(); it != stockFlags.end(); ++it)
            it.value()->setChecked(params.b(it.key()));
        auto* stockForm = static_cast<QFormLayout*>(stockType->parentWidget()->layout());
        stockForm->setRowVisible(stockType, !profile.inner.isEmpty());
        stockType->setCurrentIndex(drilling ? 1 : 0);
        stockForm->setRowVisible(stockBoreRow, !drilling && (!profile.inner.isEmpty() || params.n("stockBore") > 0));
        showStockCalculation(calc);
        stockForm->setRowVisible(stockFlags["simulationBlank"], params.s("controller") == "sinumerik840dsl");
        stockForm->setRowVisible(drillLink, drilling);
        if (drilling)
        {
            const auto* bit = profile.tool(profile.drilling.tool);
            drillLink->setText(!bit || !bit->drill ? tr("Задать сверление в «Обработке»…")
                : tr("Сверление · T%1 · Ø%2 мм").arg(bit->number).arg(localized(bit->drill->diameter)));
        }
        refreshCutFields(calc, split);
    }
    if (!drawingDelay || !drawingDelay->isActive())
        refreshDrawing();
    loading = false;
}
void ProfileView::finishDrawingEdit()
{
    if (drawingDelay && drawingDelay->isActive())
    {
        drawingDelay->stop();
        refreshDrawing();
    }
}
void ProfileView::refreshDrawing()
{
    model->setParameters(params);
    section->showProfile(profile);
}
} // namespace pf::ui
