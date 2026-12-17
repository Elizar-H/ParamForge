#include "analytic_step_view.h"
#include "core/turning_profile.h"
#include "core/tolerances.h"
#include <QLineEdit>
#include "controls.h"
#include "profile_section.h"
#include "navigation_sidebar.h"
#include "files/analytic_draft_session.h"
#include "files/analytic_step_copy_io.h"
#include "files/part_file.h"
#include "files/projects.h"
#include "files/step_import.h"
#include "profile_view.h"
#include "theme.h"
#include "window.h"
#include "documentation_view.h"
#include <QApplication>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>
#include <QProgressDialog>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <tuple>

namespace pf::ui
{
namespace
{
bool isAnalyticDraftFile(const QFileInfo& file)
{
    return file.suffix().compare("pfarc", Qt::CaseInsensitive) == 0;
}
bool isStepFile(const QFileInfo& file)
{
    const auto suffix = file.suffix().toLower();
    return suffix == "step" || suffix == "stp";
}
StepRead readStep(const QString& path, std::stop_token stop = {})
{
    try
    {
        QByteArray source;
        auto parameters = importStep(path, &source, stop);
        return {PartFile{std::move(parameters), std::move(source)}, {}, {}, {}, {}, {}, {}, {}};
    }
    catch (const StepGeometryError& e)
    {
        std::shared_ptr<const AnalyticMachiningGeometry> machining;
        if (e.analyticProfile && !e.analyticSourceStep.isEmpty() && !stop.stop_requested())
            try
            {
                machining = std::make_shared<const AnalyticMachiningGeometry>(AnalyticMachiningGeometry::fromFullStep(e));
            }
            catch (const std::exception&)
            {
                // A CAD diagnostic can still be displayed without an ingress snapshot.
            }
        return {{}, QString::fromUtf8(e.what()), e.preview, e.analyticPreview, e.analyticProfile, e.analyticSourceStep,
                {}, std::move(machining)};
    }
    catch (const std::exception& e)
    {
        return {{}, QString::fromUtf8(e.what()), {}, {}, {}, {}, {}, {}};
    }
}
StepRead readCadDraft(const QString& path, std::stop_token stop = {})
{
    try
    {
        if (stop.stop_requested())
            return {};
        auto draft = readVerifiedAnalyticDraft(path, stop);
        if (stop.stop_requested())
            return {};
        const auto machining = std::make_shared<const AnalyticMachiningGeometry>(
            AnalyticMachiningGeometry::fromVerifiedDraft(draft));
        auto& source = draft.source;
        return {{}, QString::fromUtf8(source.what()), std::move(source.preview), std::move(source.analyticPreview),
                std::move(source.analyticProfile), std::move(draft.file.sourceStep),
                StepRead::DraftEdit{std::move(draft.edited), std::move(draft.file.filletId), draft.file.radiusMm},
                machining};
    }
    catch (const std::exception& e)
    {
        return {{}, QString::fromUtf8(e.what()), {}, {}, {}, {}, {}, {}};
    }
}

QPixmap diagnosticPicture(const QJsonArray& geometry, double dpi, QSize size = {440, 245})
{
    if (geometry.isEmpty())
        return {};
    QVector<std::pair<QPainterPath, bool>> paths;
    QRectF bounds;
    for (const auto& item : geometry)
    {
        const auto record = item.toObject();
        QPolygonF line;
        for (const auto& v : record["points"].toArray())
        {
            const auto xy = v.toArray();
            if (xy.size() == 2)
                line << QPointF(xy[0].toDouble(), xy[1].toDouble());
        }
        if (line.size() < 2)
            continue;
        QPainterPath path;
        path.moveTo(line.first());
        for (qsizetype i = 1; i < line.size(); ++i)
            path.lineTo(line[i]);
        bounds = bounds.united(path.boundingRect());
        paths.append({path, record["highlight"].toBool()});
    }
    QPixmap image(qRound(size.width() * dpi), qRound(size.height() * dpi));
    image.setDevicePixelRatio(dpi);
    image.fill(paper());
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto scale = std::min((size.width() - 34.) / std::max(.001, bounds.width()),
                                (size.height() - 32.) / std::max(.001, bounds.height()));
    painter.translate(size.width() / 2, size.height() / 2);
    painter.scale(scale, scale);
    painter.translate(-bounds.center());
    for (bool highlight : {false, true})
    {
        QPen pen(highlight ? rapidColor() : muted(), highlight ? 3. : 1.);
        pen.setCosmetic(true);
        painter.setPen(pen);
        for (const auto& [path, marked] : paths)
            if (marked == highlight)
                painter.drawPath(path);
    }
    return image;
}
QStringList recentParts()
{
    return QSettings().value("files/recentParts").toStringList();
}
QString modelFileName(const Parameters& p)
{
    auto name = p.s("partName").trimmed();
    name.replace(QRegularExpression(R"([\\/:*?"<>|])"), "_");
    return name.isEmpty() ? QStringLiteral("Деталь") : name;
}
QString modelDirectory(const QString& path)
{
    return path.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
                          : QFileInfo(path).absolutePath();
}
QString chooseAnalyticCopyPath(QWidget* parent, const QString& source, bool step)
{
    const QFileInfo original(source);
    auto name = original.completeBaseName();
    if (name.isEmpty())
        name = QObject::tr("Деталь");
    if (step || isAnalyticDraftFile(original))
        name += QObject::tr(" — копия");
    const auto suffix = step ? QStringLiteral("step") : QStringLiteral("pfarc");
    QFileDialog dialog(parent, step ? QObject::tr("Экспорт модели в STEP") : QObject::tr("Сохранить как"),
                       modelDirectory(source), step ? QObject::tr("Модели STEP (*.step *.stp)")
                                                    : QObject::tr("Черновики ParamForge (*.pfarc)"));
    dialog.setObjectName(step ? "analyticStepCopyDialog" : "analyticDraftSaveAsDialog");
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setOption(QFileDialog::DontConfirmOverwrite);
    dialog.setDefaultSuffix(suffix);
    dialog.selectFile(name + "." + suffix);
    return dialog.exec() == QDialog::Accepted ? dialog.selectedFiles().value(0) : QString();
}
bool differentSizes(const Parameters& a, const Parameters& b)
{
    if (hasProfile(a) != hasProfile(b))
        return true;
    if (!hasProfile(a))
    {
        for (const auto& d : dimensions())
            for (const auto& k : {d.nominal, d.lower, d.upper, d.designation})
                if (a.json()[k] != b.json()[k])
                    return true;
        return false;
    }
    const auto p = profileOf(a);
    auto q = profileOf(b);
    if (p.firstEndLeft != q.firstEndLeft)
        q.reverseGeometry();
    const auto chamfer = [](const Chamfer& c) { return std::tie(c.axial, c.radial); };
    const auto size = [](const ProfileSize& s) { return std::tie(s.nominal, s.lower, s.upper, s.grade); };
    for (bool inner : {false, true})
    {
        const auto& aa = inner ? p.inner : p.outer;
        const auto& bb = inner ? q.inner : q.outer;
        if (aa.size() != bb.size())
            return true;
        for (const auto& land : aa)
        {
            const auto other = std::find_if(bb.begin(), bb.end(), [&](const Land& l) { return l.id == land.id; });
            if (other == bb.end() || size(land.diameter) != size(other->diameter) ||
                size(land.length) != size(other->length) ||
                chamfer(land.frontChamfer) != chamfer(other->frontChamfer) ||
                chamfer(land.backChamfer) != chamfer(other->backChamfer))
                return true;
        }
    }
    return false;
}
} // namespace

// The auxiliary meridian belongs to the rejection page only. It is not a
// section of the editable part, a 3D model or a tool trajectory.
class StepArcPreview final : public QWidget
{
  public:
    explicit StepArcPreview(QWidget* parent) : QWidget(parent)
    {
        setObjectName("rejectedStepAnalyticPreview");
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        setMinimumWidth(184);
        setMaximumWidth(244);
        setFocusPolicy(Qt::NoFocus);
    }

    QSize sizeHint() const override { return {244, 180}; }

    void setDetail(const std::optional<step_detail::StepAnalyticPreview>& detail)
    {
        arcs = detail ? detail->curves : std::vector<compute::MeridianArc>{};
        if (arcs.size() == 1)
        {
            const auto& arc = arcs.front();
            const auto radius = std::hypot(arc.from.z - arc.center.z, arc.from.r - arc.center.r);
            title = tr("Скругление · радиус %1 мм").arg(localized(radius));
        }
        else
            title = tr("Фрагмент скругления");
        const auto description = tr("Локальные координаты детали в миллиметрах. Не ноль станка.");
        setAccessibleName(title);
        setAccessibleDescription(description);
        setToolTip(description);
        setVisible(!arcs.empty());
        update();
    }

  protected:
    void paintEvent(QPaintEvent*) override
    {
        if (arcs.empty())
            return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto card = QRectF(rect()).adjusted(.5, .5, -.5, -.5);
        p.setPen(border());
        p.setBrush(paper());
        p.drawRoundedRect(card, 6, 6);

        const QFontMetricsF metrics(p.font());
        const auto row = metrics.height();
        p.setPen(ink());
        p.drawText(card.adjusted(10, 7, -10, 0), Qt::AlignHCenter | Qt::AlignTop,
                   metrics.elidedText(title, Qt::ElideRight, card.width() - 20));
        p.setPen(muted());
        p.drawText(card.adjusted(8, 0, -8, -8), Qt::AlignHCenter | Qt::AlignBottom,
                   tr("Локальные Z и R, мм\nНе ноль станка."));

        const auto plot = card.adjusted(36, row + 15, -29, -3 * row - 17);
        if (plot.width() < 12 || plot.height() < 12)
            return;
        auto bounds = compute::meridianBounds(arcs.front());
        for (const auto& arc : arcs)
        {
            const auto box = compute::meridianBounds(arc);
            bounds.minZ = std::min(bounds.minZ, box.minZ);
            bounds.maxZ = std::max(bounds.maxZ, box.maxZ);
            bounds.minR = std::min(bounds.minR, box.minR);
            bounds.maxR = std::max(bounds.maxR, box.maxR);
        }
        const auto spanZ = bounds.maxZ - bounds.minZ, spanR = bounds.maxR - bounds.minR;
        const auto scale = std::min((plot.width() - 10) / std::max(spanZ, 1.e-8),
                                    (plot.height() - 10) / std::max(spanR, 1.e-8));
        if (!(scale > 0) || !std::isfinite(scale))
            return;
        const auto origin = plot.center();
        const auto pixel = [&](compute::Point pt)
        {
            return origin + QPointF((pt.z - bounds.minZ - spanZ / 2) * scale,
                                    -(pt.r - bounds.minR - spanR / 2) * scale);
        };
        const auto lo = pixel({bounds.minZ, bounds.minR}), hi = pixel({bounds.maxZ, bounds.maxR});
        p.setPen(border());
        p.drawLine(plot.topLeft(), plot.bottomLeft());
        p.drawLine(plot.bottomLeft(), plot.bottomRight());
        if (bounds.minZ <= 0 && bounds.maxZ >= 0)
        {
            const auto z0 = pixel({0, bounds.minR}).x();
            p.setPen(QPen(border(), 1, Qt::DashLine));
            p.drawLine(QPointF(z0, plot.top()), QPointF(z0, plot.bottom()));
        }
        p.setPen(muted());
        const auto tickR = [&](qreal y, double value)
        {
            p.drawText(QRectF(1, y - row / 2, plot.left() - 6, row), Qt::AlignRight | Qt::AlignVCenter,
                       localized(value, 2));
            p.drawLine(QPointF(plot.left() - 3, y), QPointF(plot.left(), y));
        };
        const auto tickZ = [&](qreal x, double value)
        {
            p.drawText(QRectF(x - 21, plot.bottom() + 4, 42, row), Qt::AlignHCenter | Qt::AlignTop,
                       localized(value, 2));
            p.drawLine(QPointF(x, plot.bottom()), QPointF(x, plot.bottom() + 3));
        };
        tickR(hi.y(), bounds.maxR);
        if (lo.y() - hi.y() > row)
            tickR(lo.y(), bounds.minR);
        tickZ(hi.x(), bounds.maxZ);
        if (hi.x() - lo.x() > 35)
            tickZ(lo.x(), bounds.minZ);
        p.drawText(QRectF(plot.left() - 8, plot.top() - row, 16, row), Qt::AlignCenter, "R");
        p.drawText(QRectF(plot.right() + 3, plot.bottom() - row / 2, 18, row), Qt::AlignCenter, "Z");

        p.setPen(QPen(rapidColor(), 2.4, Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        constexpr auto toDegrees = 180. / std::numbers::pi;
        for (const auto& arc : arcs)
        {
            const auto dx = arc.from.z - arc.center.z, dy = arc.from.r - arc.center.r;
            const auto radius = std::hypot(dx, dy) * scale;
            const auto c = pixel(arc.center);
            if (!std::isfinite(radius) || !std::isfinite(c.x()) || !std::isfinite(c.y()))
                continue;
            const QRectF circle(c.x() - radius, c.y() - radius, 2 * radius, 2 * radius);
            // Qt's arc angles are mathematical CCW even though the canvas has Y down.
            const auto start = std::atan2(dy, dx) * toDegrees;
            QPainterPath path;
            path.arcMoveTo(circle, start);
            path.arcTo(circle, start, arc.signedSweepRadians * toDegrees);
            p.drawPath(path);
        }
    }

  private:
    std::vector<compute::MeridianArc> arcs;
    QString title;
};

void Window::recordEdit(const Parameters& before, bool liveInput)
{
    if (loading || !documentOpen || before == working)
        return;

    // Live fields publish each valid prefix. Spin boxes already publish whole values.
    auto* input = liveInput ? qobject_cast<QLineEdit*>(QApplication::focusWidget()) : nullptr;
    if (input && input == typingIn && !undoHistory.isEmpty())
    {
        if (working == undoHistory.last())
        {
            undoHistory.removeLast();
            typingIn.clear();
        }
    }
    else
    {
        if (undoHistory.size() >= 100)
            undoHistory.removeFirst();
        undoHistory.append(before);
        typingIn = input;
    }
    redoHistory.clear();
}

void Window::replayEdit(bool redo)
{
    auto& from = redo ? redoHistory : undoHistory;
    auto& to = redo ? undoHistory : redoHistory;
    if (from.isEmpty() || !documentOpen || !rejectedStep.isEmpty() || interactiveDrag ||
        !invalidDraft.isEmpty() || documentation->hasDraft())
        return;
    for (auto* section : findChildren<ProfileSection*>())
        if (section->movingEdge())
            return;

    // One edit may update several surfaces, tools, stock and card bindings together.
    // Rebuild the derived project from this one snapshot, including both programs.
    typingIn.clear();
    to.append(working);
    working = from.takeLast();
    modified = true;
    refresh();
    schedule();
}

void Window::createStartPage(QAction* create, QAction* open)
{
    startPage = new QWidget(pages);
    startPage->setObjectName("startPage");
    auto* layout = new QVBoxLayout(startPage);
    layout->setAlignment(Qt::AlignCenter);
    layout->setSpacing(10);
    auto* createButton = new QPushButton(create->text(), startPage);
    auto* openButton = new QPushButton("Открыть сохранённую деталь…", startPage);
    connect(createButton, &QPushButton::clicked, create, &QAction::trigger);
    connect(openButton, &QPushButton::clicked, open, &QAction::trigger);
    startPage->setFocusProxy(createButton);
    layout->addWidget(createButton);
    layout->addWidget(openButton);
    startMessage = new QLabel(startPage);
    startMessage->setTextFormat(Qt::PlainText);
    startMessage->setWordWrap(true);
    startMessage->setAlignment(Qt::AlignCenter);
    startMessage->setMaximumWidth(540);
    layout->addWidget(startMessage);
    pages->addWidget(startPage);

    stepDropArea = new QFrame(centralWidget());
    stepDropArea->setObjectName("stepDropArea");
    stepDropArea->setAttribute(Qt::WA_TransparentForMouseEvents);
    stepDropArea->hide();
    auto* dropLayout = new QVBoxLayout(stepDropArea);
    dropLayout->setSpacing(6);
    dropLayout->setAlignment(Qt::AlignCenter);
    dropTitle = new QLabel(stepDropArea);
    dropTitle->setObjectName("stepDropTitle");
    dropTitle->setAlignment(Qt::AlignCenter);
    dropLayout->addWidget(dropTitle);
    stepDropFile = new QLabel(stepDropArea);
    stepDropFile->setObjectName("stepDropFile");
    stepDropFile->setTextFormat(Qt::PlainText);
    stepDropFile->setAlignment(Qt::AlignCenter);
    dropLayout->addWidget(stepDropFile);
}
bool Window::hasUnsavedChanges() const
{
    return (documentation && documentation->hasDraft()) || (modified && (!invalidDraft.isEmpty() || working != savedBase ||
                        QFileInfo(windowFilePath()).suffix().compare("pfpart", Qt::CaseInsensitive) != 0));
}
bool Window::canSaveAnalyticDraft() const
{
    return canCopyAnalyticStep() && rejectedProfile->radiusEdit().has_value();
}

bool Window::canCopyAnalyticStep() const
{
    return !rejectedStep.isEmpty() && !rejectedAnalyticSource.isEmpty() && rejectedProfile &&
           rejectedProfile->displayedProfile();
}

void Window::updateDocumentActions()
{
    if (rejectedStep.isEmpty())
    {
        rejectedAnalyticSource.clear();
        rejectedAnalyticPath.clear();
    }
    const bool editable = documentOpen && rejectedStep.isEmpty();
    const bool analytic = bool(analyticMachining);
    sidebar->setDocumentState(documentOpen && !analytic, editable);
    saveAction->setEnabled(editable && hasUnsavedChanges());
    saveAsAction->setEnabled(editable || canSaveAnalyticDraft());
    stepExportAction->setEnabled(editable || canCopyAnalyticStep());
    const bool analyticReady = analyticMachiningProject() && !stepProgress;
    controller->setVisible(documentOpen || analytic);
    controller->setEnabled(editable || analytic);
    exportButton->setVisible(documentOpen || analytic);
    exportButton->setEnabled(editable || analyticReady);
    if (analyticSetupButton)
        analyticSetupButton->setVisible(analytic);
    if (analyticInspectionButton)
        analyticInspectionButton->setVisible(analyticReady);
    if (analyticBackButton)
        analyticBackButton->setVisible(analyticReady && pages->currentWidget() == inspection);
}
void Window::setPartFile(const QString& path)
{
    const QFileInfo file(path);
    setWindowFilePath(path.isEmpty() ? QString() : file.absoluteFilePath());
    updateDocumentActions();
    const auto name = path.isEmpty() ? working.s("partName") : file.completeBaseName();
    setWindowTitle(documentOpen && !name.isEmpty() ? name + " — ParamForge" : "ParamForge");
}
void Window::showStartPage(const QString& message)
{
    closeCardDimensions();
    clearAnalyticMachining();
    documentOpen = false;
    undoHistory.clear();
    redoHistory.clear();
    typingIn.clear();
    modified = false;
    rejectedStep.clear();
    rejectedAnalyticSource.clear();
    rejectedAnalyticPath.clear();
    generationTimer.stop();
    ++revision;
    project.reset();
    invalidDraft.clear();
    sourceStep.clear();
    setPartFile({});
    showErrors({});
    startMessage->setText(message);
    startMessage->setVisible(!message.isEmpty());
    pages->setCurrentWidget(startPage);
    updateDocumentActions();
    startPage->setFocus();
}
InitialPart::InitialPart(const QString& file) : path(file.isEmpty() ? recentParts().value(0) : file)
{
    const QFileInfo info(path);
    const bool draft = isAnalyticDraftFile(info);
    if (draft || isStepFile(info))
        step = QtConcurrent::run([filePath = path, token = stop.get_token(), draft]
        {
            return draft ? readCadDraft(filePath, token) : readStep(filePath, token);
        });
}

bool Window::openInitialPart(const InitialPart& input)
{
    const auto& path = input.path;
    if (path.isEmpty())
        return false;
    if (!QFileInfo(path).isFile())
        showStartPage(QString("Файл «%1» не найден.").arg(QDir::toNativeSeparators(path)));
    else if (input.step.isValid())
    {
        startStepImport(input);
        return true;
    }
    else if (openProject(path))
        return true;
    else if (rejectedStep.isEmpty())
        showStartPage(QString("Не удалось открыть «%1».\n%2").arg(QFileInfo(path).fileName(), status->text()));
    return false;
}
void Window::rememberPart(const QString& path)
{
    const auto resolved = QFileInfo(path).canonicalFilePath();
    if (resolved.isEmpty())
        return;
    auto paths = recentParts();
    paths.removeIf([&](const QString& p) { return QFileInfo(p) == QFileInfo(resolved); });
    paths.prepend(resolved);
    QSettings().setValue("files/recentParts", paths);
}
void Window::installRecentMenu(QMenu* menu)
{
    recentMenu = menu->addMenu("Последние детали");
    recentMenu->setObjectName("recentParts");
    recentMenu->installEventFilter(this);
    connect(recentMenu, &QMenu::aboutToShow, this,
            [this]
            {
                recentMenu->clear();
                const auto paths = recentParts();
                for (const auto& path : paths.mid(0, 10))
                {
                    const QFileInfo file(path);
                    auto* a = recentMenu->addAction(file.fileName().replace('&', "&&"));
                    a->setToolTip(path);
                    connect(a, &QAction::triggered, this, [this, path] { openRecent(path); });
                }
                if (!paths.isEmpty())
                    recentMenu->addSeparator();
                auto* all = recentMenu->addAction("Все ранее открытые…");
                all->setEnabled(!paths.isEmpty());
                connect(all, &QAction::triggered, this, &Window::showAllParts);
            });
}
void Window::openRecent(const QString& path)
{
    auto chosen = path;
    if (!QFileInfo::exists(chosen))
    {
        chosen = QFileDialog::getOpenFileName(this, "Указать расположение детали", QFileInfo(path).absolutePath(),
                                              "Модели и детали (*.pfpart *.pfarc *.json *.step *.stp)");
        if (chosen.isEmpty())
            return;
    }
    const auto replaced = chosen != path ? path : QString();
    if (!openChosenFile(chosen, replaced))
        return;
    if (!replaced.isEmpty() && !isStepFile(QFileInfo(chosen)) && !isAnalyticDraftFile(QFileInfo(chosen)))
    {
        auto list = recentParts();
        list.removeAll(path);
        QSettings().setValue("files/recentParts", list);
    }
}
void Window::showAllParts()
{
    QDialog dialog(this);
    dialog.setWindowTitle("Ранее открытые детали");
    dialog.resize(560, 380);
    auto* layout = new QVBoxLayout(&dialog);
    auto* list = new QListWidget(&dialog);
    list->setItemDelegate(new ItemDelegate(list));
    layout->addWidget(list);
    for (const auto& path : recentParts())
    {
        auto* item =
            new QListWidgetItem(QFileInfo(path).fileName() + "\n" + QDir::toNativeSeparators(path), list);
        item->setData(Qt::UserRole, path);
    }
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Open | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(list, &QListWidget::itemDoubleClicked, &dialog, &QDialog::accept);
    list->setCurrentRow(0);
    if (dialog.exec() == QDialog::Accepted && list->currentItem())
        openRecent(list->currentItem()->data(Qt::UserRole).toString());
}
bool Window::storeProject(const QString& path)
{
    commitFocusedInput();
    documentation->commitEdit();
    const auto suffix = QFileInfo(path).suffix().toLower();
    const bool partFile = suffix == "pfpart";
    if (!partFile && suffix != "json")
    {
        setStatusMessage("Укажите имя файла детали с расширением .pfpart.", true);
        return false;
    }
    if (!invalidDraft.isEmpty())
    {
        showErrors(currentErrors());
        return false;
    }
    if (!documentOpen || !rejectedStep.isEmpty() || (!hasProfile(working) && !ensureReady()))
        return false;
    try
    {
        if (partFile)
            writePartFile(path, {working, sourceStep});
        else if (hasProfile(working))
            saveProfileParameters(working, path);
        else
            saveParameters(*project, path);
        setPartFile(path);
        savedBase = working;
        typingIn.clear();
        modified = false;
        updateDocumentActions();
        rememberPart(path);
        return true;
    }
    catch (const std::exception& e)
    {
        setStatusMessage(QString::fromUtf8(e.what()), true);
        return false;
    }
}
bool Window::saveProject(const QString& path)
{
    if (!rejectedStep.isEmpty() && isAnalyticDraftFile(QFileInfo(path)))
    {
        if (!canSaveAnalyticDraft())
            return false;
        const auto edit = *rejectedProfile->radiusEdit();
        try
        {
            saveVerifiedAnalyticDraftCopy(path, {rejectedAnalyticSource, edit.edgeId, edit.radius});
            rememberPart(path);
            setStatusMessage(tr("Черновик сохранён"));
            return true;
        }
        catch (const std::exception& e)
        {
            setStatusMessage(QString::fromUtf8(e.what()), true);
            return false;
        }
    }
    return storeProject(path);
}
bool Window::openProject(const QString& path)
{
    cancelStepImport();
    const QFileInfo file(path);
    if (isStepFile(file))
    {
        auto result = readStep(path);
        if (!result.part)
        {
            rejectStep(path, result);
            return false;
        }
        acceptStep(path, result.part->parameters, std::move(result.part->sourceStep));
        return true;
    }
    try
    {
        if (isAnalyticDraftFile(file))
            return acceptAnalyticDraft(path, readCadDraft(path));
        auto doc = file.suffix().compare("pfpart", Qt::CaseInsensitive) == 0 ? readPartFile(path)
                                                                            : PartFile{importParameters(path), {}};
        setParameters(doc.parameters, false);
        sourceStep = std::move(doc.sourceStep);
        savedBase = working;
        if (hasProfile(working))
        {
            profilePart->resetView();
            profileProcess->resetView();
            refresh();
        }
        setPartFile(path);
        selectPage(0);
        rememberPart(path);
        return true;
    }
    catch (const std::exception& e)
    {
        setStatusMessage(QString::fromUtf8(e.what()), true);
    }
    return false;
}
void Window::acceptStep(const QString& path, const Parameters& parameters, QByteArray source)
{
    sourceStep = std::move(source);
    setParameters(parameters, true);
    setPartFile(path);
    profilePart->resetView();
    profileProcess->resetView();
    refresh();
    savedBase = working;
    selectPage(0);
    rememberPart(path);
}
bool Window::acceptAnalyticDraft(const QString& path, const StepRead& draft)
{
    if (!draft.draftEdit || !draft.analyticProfile || draft.analyticSourceStep.isEmpty())
    {
        setStatusMessage(draft.error.isEmpty() ? tr("Не удалось открыть аналитический черновик.") : draft.error, true);
        return false;
    }
    rejectStep(path, draft);
    const auto& edit = *draft.draftEdit;
    if (!rejectedProfile->showVerifiedDraft(edit.profile, edit.filletId, edit.radius))
    {
        setStatusMessage(tr("Изменения черновика не удалось показать."), true);
        return false;
    }
    rememberPart(path);
    updateDocumentActions();
    return true;
}

void Window::showFileProgress(const QString& name, const QString& title, const QString& label)
{
    stepProgress = new QProgressDialog(label, tr("Отмена"), 0, 0, this);
    stepProgress->setObjectName(name);
    stepProgress->setWindowTitle(title);
    stepProgress->setWindowModality(Qt::WindowModal);
    if (auto* message = stepProgress->findChild<QLabel*>())
        message->setTextFormat(Qt::PlainText);
    connect(stepProgress, &QProgressDialog::canceled, this, &Window::cancelStepImport);
    if (analyticMachining)
        updateDocumentActions();
}

void Window::startAnalyticCopy(const QString& title, const QString& path, const QString& success, bool remember,
                               std::function<void(std::stop_token)> copy)
{
    cancelStepImport();
    stepStop = std::stop_source{};
    const auto token = stepStop.get_token();
    showFileProgress("analyticCopyProgress", title, title + "\n" + QFileInfo(path).fileName());
    stepProgress->show();
    auto* task = new QFutureWatcher<QString>(this);
    connect(task, &QFutureWatcher<QString>::finished, this, [this, task, token, path, success, remember]
    {
        task->deleteLater();
        if (token.stop_requested())
            return;
        const auto error = task->result();
        cancelStepImport();
        if (error.isEmpty() && remember)
            rememberPart(path);
        setStatusMessage(error.isEmpty() ? success : error, !error.isEmpty());
    });
    task->setFuture(QtConcurrent::run([token, copy = std::move(copy)]
    {
        try
        {
            if (!token.stop_requested())
                copy(token);
            return QString{};
        }
        catch (const std::exception& error)
        {
            return QString::fromUtf8(error.what());
        }
    }));
}

void Window::cancelStepImport()
{
    stepStop.request_stop();
    if (stepProgress)
    {
        disconnect(stepProgress, nullptr, this, nullptr);
        stepProgress->hide();
        stepProgress->deleteLater();
        stepProgress = nullptr;
        if (analyticMachining)
            updateDocumentActions();
    }
}
void Window::startStepImport(const InitialPart& input, const QString& replacedRecent)
{
    cancelStepImport();
    const auto path = input.path;
    if (!isVisible() && input.step.isFinished())
    {
        finishStepImport(path, input.step.result(), replacedRecent);
        return;
    }
    stepStop = input.stop;
    const auto token = stepStop.get_token();
    const bool draft = isAnalyticDraftFile(QFileInfo(path));
    showFileProgress(draft ? "analyticOpenProgress" : "stepImportProgress",
                     draft ? tr("Чтение черновика ParamForge") : tr("Импорт STEP"),
                     (draft ? tr("Чтение черновика ") : tr("Чтение модели ")) + QFileInfo(path).fileName());
    if (isVisible())
        stepProgress->show();
    else
        QTimer::singleShot(0, stepProgress, [this, token, future = input.step]
        {
            if (!token.stop_requested() && !future.isFinished())
                stepProgress->show();
        });
    auto* task = new QFutureWatcher<StepRead>(this);
    connect(task, &QFutureWatcher<StepRead>::finished, this, [this, task, path, token, replacedRecent]
    {
        task->deleteLater();
        if (token.stop_requested())
            return;
        auto result = task->result();
        cancelStepImport();
        finishStepImport(path, std::move(result), replacedRecent);
    });
    task->setFuture(input.step);
}
void Window::finishStepImport(const QString& path, StepRead result, const QString& replacedRecent)
{
    if (isAnalyticDraftFile(QFileInfo(path)))
    {
        if (!acceptAnalyticDraft(path, result))
        {
            if (!documentOpen && rejectedStep.isEmpty())
                showStartPage(tr("Не удалось открыть «%1».\n%2").arg(QFileInfo(path).fileName(), status->text()));
            return;
        }
    }
    else if (!result.part)
    {
        rejectStep(path, result);
        return;
    }
    else
        acceptStep(path, result.part->parameters, std::move(result.part->sourceStep));
    if (!replacedRecent.isEmpty())
    {
        auto paths = recentParts();
        paths.removeAll(replacedRecent);
        QSettings().setValue("files/recentParts", paths);
    }
}
void Window::rejectStep(const QString& file, const StepRead& result)
{
    closeCardDimensions();
    clearAnalyticMachining();
    rejectedStep = result.error.trimmed().isEmpty() ? tr("Не удалось открыть модель STEP.") : result.error;
    ++revision;
    generationTimer.stop();
    project.reset();
    inspection->setPending();
    if (!rejectedPage)
    {
        rejectedPage = new QWidget(pages);
        auto* layout = new QVBoxLayout(rejectedPage);
        layout->addStretch();
        rejectedPictures = new QWidget(rejectedPage);
        auto* pictures = new QHBoxLayout(rejectedPictures);
        pictures->setContentsMargins(0, 0, 0, 0);
        pictures->setSpacing(10);
        pictures->addStretch();
        rejectedGeometry = new QLabel(rejectedPictures);
        rejectedGeometry->setObjectName("rejectedStepGeometry");
        rejectedGeometry->setAccessibleName(tr("Рёбра исходной модели STEP"));
        rejectedGeometry->setAlignment(Qt::AlignCenter);
        pictures->addWidget(rejectedGeometry);
        rejectedAnalytic = new StepArcPreview(rejectedPictures);
        pictures->addWidget(rejectedAnalytic, 0, Qt::AlignVCenter);
        pictures->addStretch();
        layout->addWidget(rejectedPictures);
        rejectedProfile = new AnalyticStepView(rejectedPage);
        layout->addWidget(rejectedProfile, 1, Qt::AlignHCenter);
        connect(rejectedProfile, &AnalyticStepView::geometryChanged, this, &Window::analyticGeometryChanged);
        rejectedDiagnosticToggle = new QToolButton(rejectedPage);
        rejectedDiagnosticToggle->setObjectName("rejectedStepDiagnosticToggle");
        rejectedDiagnosticToggle->setCheckable(true);
        layout->addWidget(rejectedDiagnosticToggle, 0, Qt::AlignCenter);
        connect(rejectedDiagnosticToggle, &QToolButton::clicked, this, [this](bool diagnostics)
        {
            rejectedPictures->setVisible(diagnostics);
            rejectedProfile->setVisible(!diagnostics);
            rejectedDiagnosticToggle->setText(diagnostics ? tr("К профилю STEP") : tr("Диагностика исходной модели"));
        });
        rejectedMessage = new QLabel(rejectedPage);
        rejectedMessage->setTextFormat(Qt::PlainText);
        rejectedMessage->setWordWrap(true);
        rejectedMessage->setAlignment(Qt::AlignCenter);
        layout->addWidget(rejectedMessage);
        auto* machining = new QHBoxLayout;
        machining->addStretch();
        analyticSetupButton = new QPushButton(tr("Настроить обработку…"), rejectedPage);
        analyticSetupButton->setObjectName("arcMachiningSetup");
        analyticInspectionButton = new QPushButton(tr("Код и траектория"), rejectedPage);
        analyticInspectionButton->setObjectName("arcMachiningInspection");
        machining->addWidget(analyticSetupButton);
        machining->addWidget(analyticInspectionButton);
        machining->addStretch();
        layout->addLayout(machining);
        connect(analyticSetupButton, &QPushButton::clicked, this, &Window::openAnalyticSettings);
        connect(analyticInspectionButton, &QPushButton::clicked, this, &Window::showAnalyticInspection);
        auto* back = new QPushButton("Назад", rejectedPage);
        layout->addWidget(back, 0, Qt::AlignCenter);
        layout->addStretch();
        back->setObjectName("backFromStepError");
        connect(back, &QPushButton::clicked, this, &Window::dismissStepError);
        pages->addWidget(rejectedPage);
    }
    const bool hasDetail = result.analyticPreview && !result.analyticPreview->curves.empty();
    rejectedGeometry->setPixmap(diagnosticPicture(result.preview, devicePixelRatioF(),
                                                  hasDetail ? QSize(244, 180) : QSize(440, 245)));
    rejectedGeometry->setVisible(!result.preview.isEmpty());
    rejectedAnalytic->setDetail(result.analyticPreview);
    if (!result.analyticProfile)
        rejectedProfile->clear();
    const bool full = result.analyticProfile && rejectedProfile->setProfile(*result.analyticProfile);
    rejectedAnalyticSource = full ? result.analyticSourceStep : QByteArray{};
    rejectedAnalyticPath = full ? QFileInfo(file).absoluteFilePath() : QString{};
    beginAnalyticMachining(full ? result.machiningGeometry : nullptr);
    const bool diagnostics = hasDetail || !result.preview.isEmpty();
    rejectedProfile->setVisible(full);
    rejectedPictures->setVisible(!full && diagnostics);
    rejectedDiagnosticToggle->setChecked(false);
    rejectedDiagnosticToggle->setText(tr("Диагностика исходной модели"));
    rejectedDiagnosticToggle->setVisible(full && diagnostics);
    rejectedMessage->setText(analyticMachining ? QFileInfo(file).fileName() : QFileInfo(file).fileName() + "\n" + rejectedStep);
    pages->setCurrentWidget(rejectedPage);
    updateDocumentActions();
    if (analyticMachining)
        setStatusMessage({});
    else
        setStatusMessage(rejectedStep, true);
}

void Window::dismissStepError()
{
    if (rejectedStep.isEmpty())
        return;
    if (!documentOpen)
    {
        showStartPage();
        return;
    }
    clearAnalyticMachining();
    rejectedStep.clear();
    rejectedAnalyticSource.clear();
    rejectedAnalyticPath.clear();
    updateDocumentActions();
    showSection();
    refresh();
    schedule();
}

void Window::openDialog(bool stepOnly)
{
    const auto folder = windowFilePath().isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
                                                   : QFileInfo(windowFilePath()).absolutePath();
    const QString stepFilter = "Модели STEP (*.step *.stp)";
    const auto path = QFileDialog::getOpenFileName(this, stepOnly ? "Новая деталь из STEP" : "Открыть деталь", folder,
                                                   stepOnly ? stepFilter
                                                            : "Детали ParamForge (*.pfpart *.pfarc *.json);;" + stepFilter +
                                                                  ";;Модели и детали (*.pfpart *.pfarc *.json *.step *.stp)");
    openChosenFile(path);
}
bool Window::openChosenFile(const QString& path, const QString& replacedRecent)
{
    if (path.isEmpty() || !confirmSave())
        return false;
    const QFileInfo file(path);
    if (isStepFile(file) || isAnalyticDraftFile(file))
    {
        startStepImport(InitialPart(path), replacedRecent);
        return true;
    }
    if (openProject(path))
        return true;
    if (rejectedStep.isEmpty())
        QMessageBox::information(this, "Файл не открыт", status->text());
    return false;
}
bool Window::handleFileDrop(QEvent* event)
{
    const auto type = event->type();
    if (type == QEvent::DragLeave && stepDropArea->isVisible())
    {
        stepDropArea->hide();
        event->accept();
        return true;
    }
    if (type != QEvent::DragEnter && type != QEvent::DragMove && type != QEvent::Drop)
        return false;
    auto* drag = static_cast<QDropEvent*>(event);
    if (!drag->mimeData()->hasUrls() || drag->source())
        return false;
    drag->ignore();
    if (type == QEvent::DragMove)
    {
        if (stepDropArea->isVisible() && drag->possibleActions().testFlag(Qt::CopyAction))
        {
            drag->setDropAction(Qt::CopyAction);
            drag->accept();
        }
        return true;
    }
    stepDropArea->hide();
    const auto urls = drag->mimeData()->urls();
    if (urls.size() != 1 || !urls.first().isLocalFile() || !drag->possibleActions().testFlag(Qt::CopyAction) ||
        QApplication::activeModalWidget())
        return true;
    const QFileInfo file(urls.first().toLocalFile());
    const bool step = isStepFile(file);
    if ((!step && !isAnalyticDraftFile(file) && file.suffix().compare("pfpart", Qt::CaseInsensitive) != 0) ||
        !file.isFile())
        return true;
    drag->setDropAction(Qt::CopyAction);
    drag->accept();
    if (type == QEvent::DragEnter)
    {
        // Hide the start buttons behind the drop prompt; over a drawing the theme supplies a translucent fill.
        stepDropArea->setStyleSheet(pages->currentWidget() == startPage
                                        ? QStringLiteral("QFrame#stepDropArea { background-color: palette(window); }")
                                        : QString());
        dropTitle->setText(step ? tr("Отпустите, чтобы создать деталь из STEP") : tr("Отпустите, чтобы открыть деталь"));
        stepDropFile->setText(stepDropFile->fontMetrics().elidedText(file.fileName(), Qt::ElideMiddle, pages->width() - 32));
        stepDropArea->show();
        stepDropArea->raise();
    }
    else
    {
        // Release Explorer's drag before opening the importer or a modal save prompt.
        QTimer::singleShot(0, this, [this, path = file.absoluteFilePath()] { openChosenFile(path); });
    }
    return true;
}
QString Window::choosePartPath(bool variant)
{
    auto name = modelFileName(working);
    if (variant)
        name += " " + localized(hasProfile(working) ? profileOf(working).total() : working.n("length")) + " мм";
    const auto currentPath = windowFilePath();
    const auto folder = modelDirectory(currentPath);
    if (variant && QFileInfo(QDir(folder).filePath(name + ".pfpart")) == QFileInfo(currentPath))
        name += " — исполнение";
    QFileDialog dialog(this, variant ? "Сохранить исполнение" : "Сохранить деталь", folder,
                       "Деталь ParamForge (*.pfpart)");
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix("pfpart");
    dialog.selectFile(name + ".pfpart");
    return dialog.exec() == QDialog::Accepted ? dialog.selectedFiles().value(0) : QString();
}
void Window::saveDialog(bool saveAs)
{
    if (saveAs && canSaveAnalyticDraft())
    {
        const auto edit = *rejectedProfile->radiusEdit();
        const AnalyticDraftFile draft{rejectedAnalyticSource, edit.edgeId, edit.radius};
        const auto path = chooseAnalyticCopyPath(this, rejectedAnalyticPath, false);
        if (!path.isEmpty())
            startAnalyticCopy(tr("Проверка черновика"), path, tr("Черновик сохранён"), true,
                              [path, draft](std::stop_token stop) { saveVerifiedAnalyticDraftCopy(path, draft, stop); });
        return;
    }
    if (!documentOpen || !rejectedStep.isEmpty())
        return;
    if (saveAs)
    {
        // The size-based name must use the same edit that will go into the
        // file, even when the shortcut fires before focus leaves the field.
        commitFocusedInput();
        documentation->commitEdit();
        if (!invalidDraft.isEmpty())
        {
            showErrors(currentErrors());
            return;
        }
    }
    else if (!hasUnsavedChanges())
        return;
    const auto currentPath = windowFilePath();
    const bool variant = saveAs && !currentPath.isEmpty() && differentSizes(working, savedBase);
    auto path = currentPath;
    if (saveAs || path.isEmpty() || QFileInfo(path).suffix().compare("pfpart", Qt::CaseInsensitive) != 0)
        path = choosePartPath(variant);
    if (!path.isEmpty())
        saveProject(path);
}
void Window::exportStepDialog()
{
    if (canCopyAnalyticStep())
    {
        const auto model = *rejectedProfile->displayedProfile();
        const auto path = chooseAnalyticCopyPath(this, rejectedAnalyticPath, true);
        if (path.isEmpty())
            return;
        startAnalyticCopy(tr("Проверка копии STEP"), path, tr("Копия STEP сохранена"), false,
                          [path, model](std::stop_token stop) { saveAnalyticStepCopy(path, model, stop); });
        return;
    }
    if (!documentOpen || !rejectedStep.isEmpty())
        return;
    for (auto item = invalidDraft.cbegin(); item != invalidDraft.cend(); ++item)
    {
        const auto& key = item.key();
        const auto& dims = dimensions();
        if (key.endsWith("/nominal") ||
            std::any_of(dims.cbegin(), dims.cend(), [&](const Dimension& d) { return d.nominal == key; }))
        {
            const auto message = item.value().message;
            focusErrorField({key, message});
            setStatusMessage(message, true, {{key, message}});
            return;
        }
    }
    QFileDialog dialog(this, "Экспорт модели в STEP", modelDirectory(windowFilePath()), "Модель STEP (*.step *.stp)");
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix("step");
    dialog.selectFile(modelFileName(working) + " — модель.step");
    if (dialog.exec() != QDialog::Accepted)
        return;
    try
    {
        exportStep(working, dialog.selectedFiles().first());
        if (errors.isEmpty())
            setStatusMessage("Модель STEP сохранена");
        else
            showErrors(errors);
    }
    catch (const StepDimensionError& e)
    {
        const auto message = QString::fromUtf8(e.what());
        focusErrorField({e.field, message});
        setStatusMessage(message, true, {{e.field, message}});
    }
    catch (const std::exception& e)
    {
        setStatusMessage(QString::fromUtf8(e.what()), true);
    }
}
} // namespace pf::ui
