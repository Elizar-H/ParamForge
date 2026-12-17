#include "window.h"
#include "analytic_step_view.h"
#include "files/analytic_machining.h"
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QScreen>
#include <QScrollArea>
#include <QScopedValueRollback>
#include <QSettings>
#include <QStackedWidget>
#include <QTabWidget>
#include <QVBoxLayout>
#include <QtConcurrent>
#include <algorithm>
#include <cmath>
#include <limits>

namespace pf::ui
{
namespace
{
namespace arc = compute::qualified_job;
using TextFields = QHash<QString, QString>;
using Confirmations = QSet<QString>;

// Keep entered physical quantities exact. No locale grouping or rounding of
// a clamp, travel limit, or the tool calibration onto the motion grid.
std::optional<std::int64_t> fixedPoint(QString value, int resolution)
{
    value = value.trimmed();
    const bool negative = value.startsWith('-');
    if (negative || value.startsWith('+'))
        value.remove(0, 1);
    value.replace(',', '.');
    const auto parts = value.split('.');
    if (parts.size() > 2 || value.isEmpty() || value == "." || parts.first().size() > 10)
        return {};
    const auto digits = [](QStringView text)
    {
        return std::ranges::all_of(text, [](QChar digit) { return digit >= u'0' && digit <= u'9'; });
    };
    auto fraction = parts.value(1);
    if (!digits(parts.first()) || !digits(fraction))
        return {};
    while (fraction.endsWith('0'))
        fraction.chop(1);
    if (fraction.size() > 5)
        return {};
    std::int64_t denominator = 1;
    for (qsizetype i = 0; i < fraction.size(); ++i)
        denominator *= 10;
    const auto sub = fraction.toLongLong() * resolution;
    if (sub % denominator)
        return {};
    const auto result = parts.first().toLongLong() * resolution + sub / denominator;
    const auto limit = resolution == 1 ? std::numeric_limits<int>::max() : compute::ArcPhysicalCoordinateLimit;
    if (result > limit)
        return {};
    return negative ? -result : result;
}

struct InvalidForm
{
    QWidget* input;
    QString message;
};

class AnalyticSetupDialog final : public QDialog
{
  public:
    AnalyticSetupDialog(QWidget* parent, const TextFields& values, const Confirmations& confirmations,
                        const QString& controller, const QString& modelName)
        : QDialog(parent)
    {
        setObjectName("arcMachiningSettings");
        setWindowTitle(tr("Обработка скругления"));
        setAttribute(Qt::WA_DeleteOnClose);
        auto* body = new QVBoxLayout(this);
        auto* model = new QLabel(tr("%1  ·  %2").arg(modelName, controller), this);
        model->setTextFormat(Qt::PlainText);
        body->addWidget(model);
        tabs = new QTabWidget(this);
        tabs->setObjectName("arcMachiningTabs");
        body->addWidget(tabs, 1);
        const auto addPage = [&](const QString& title)
        {
            auto* area = new QScrollArea(tabs);
            area->setFrameShape(QFrame::NoFrame);
            area->setWidgetResizable(true);
            auto* panel = new QWidget(area);
            area->setWidget(panel);
            pages.append(panel);
            tabs->addTab(area, title);
            return new QVBoxLayout(panel);
        };
        auto* general = addPage(tr("Заготовка и деталь"));
        auto* metadata = group(general, tr("Деталь"));
        field(metadata, 0, 0, "arcPartName", tr("Наименование"));
        field(metadata, 0, 1, "arcMaterial", tr("Материал"));
        check(general, "arcNominalConfirmed", tr("Показанный контур — целевой размер"),
              tr("Для этого маршрута не рассчитывается отдельная коррекция по допускам."));
        auto* stock = group(general, tr("Подготовленная заготовка · мм"));
        field(stock, 0, 0, "arcAllowance", tr("Нормальный припуск на R"));
        field(stock, 0, 1, "arcRearTail", tr("Осевой припуск заднего торца"));
        field(stock, 1, 0, "arcCoatedBefore", tr("Слой на цилиндре"));
        field(stock, 1, 1, "arcCoatedAfter", tr("Слой на уступе"));
        field(stock, 2, 0, "arcLeadBefore", tr("Рабочий ход на цилиндре"));
        field(stock, 2, 1, "arcLeadAfter", tr("Рабочий ход на уступе"));
        check(general, "arcStockConfirmed", tr("Подготовка заготовки и переворот подтверждены"),
              tr("Равномерный припуск есть только по нормали к указанной дуге и на соседних участках; "
                 "остальной профиль совпадает с целевым, кроме заднего торцевого припуска. "
                 "Отрезка и переворот выполняются вручную."));
        general->addStretch();
        setupPage(addPage(tr("Установ 010")), "arcFront", true);
        setupPage(addPage(tr("Установ 020")), "arcRear", false);

        for (auto it = inputs.cbegin(); it != inputs.cend(); ++it)
            it.value()->setText(values.value(it.key()));
        for (auto it = checks.cbegin(); it != checks.cend(); ++it)
            it.value()->setChecked(confirmations.contains(it.key()));
        for (auto it = inputs.cbegin(); it != inputs.cend(); ++it)
        {
            const auto key = it.key();
            connect(it.value(), &QLineEdit::textEdited, this, [this, key]
            {
                if (key.startsWith("arcFront"))
                {
                    checks.value("arcFrontConfirmed")->setChecked(false);
                    checks.value("arcBidirectionalTool")->setChecked(false);
                }
                else if (key.startsWith("arcRear") && key != "arcRearTail")
                    checks.value("arcRearConfirmed")->setChecked(false);
                else if (key != "arcPartName" && key != "arcMaterial")
                    checks.value("arcStockConfirmed")->setChecked(false);
            });
        }
        error = new QLabel(this);
        error->setObjectName("arcMachiningError");
        error->setWordWrap(true);
        error->setTextFormat(Qt::PlainText);
        error->hide();
        body->addWidget(error);
        auto* buttons = new QDialogButtonBox(this);
        calculate = buttons->addButton(tr("Рассчитать"), QDialogButtonBox::AcceptRole);
        calculate->setObjectName("arcMachiningCalculate");
        calculate->setDefault(true);
        auto* cancel = buttons->addButton(tr("Отмена"), QDialogButtonBox::RejectRole);
        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
        body->addWidget(buttons);
        setMinimumWidth(530);
        const auto room = parent->screen()->availableGeometry().size();
        resize(std::clamp(parent->width() - 70, 530, 720), std::clamp(room.height() - 100, 435, 680));
    }

    TextFields textFields() const
    {
        TextFields values;
        for (auto it = inputs.cbegin(); it != inputs.cend(); ++it)
            values.insert(it.key(), it.value()->text());
        return values;
    }

    Confirmations checkedFields() const
    {
        Confirmations values;
        for (auto it = checks.cbegin(); it != checks.cend(); ++it)
            if (it.value()->isChecked())
                values.insert(it.key());
        return values;
    }

    AnalyticMachiningRequest request(AnalyticMachiningGeometry geometry, const QString& selectedController) const
    {
        const auto text = [&](const QString& key, bool required = true)
        {
            const auto value = inputs.value(key)->text().trimmed();
            if (required && value.isEmpty())
                throw InvalidForm{inputs.value(key), tr("Заполните поле «%1».").arg(inputs.value(key)->accessibleName())};
            return value;
        };
        const auto number = [&](const QString& key, int resolution = compute::ArcPhysicalTicksPerMillimetre)
        {
            const auto value = fixedPoint(text(key), resolution);
            if (!value)
                throw InvalidForm{inputs.value(key),
                                  tr("Проверьте число в поле «%1». Значение должно быть точным без округления.")
                                      .arg(inputs.value(key)->accessibleName())};
            return *value;
        };
        const auto require = [&](const QString& key)
        {
            auto* check = checks.value(key);
            if (!check->isChecked())
                throw InvalidForm{check, tr("Подтвердите: %1.").arg(check->text())};
        };
        const auto point = [&](const QString& key) -> compute::XzTickPoint
        { return {number(key + "Z"), number(key + "R")}; };
        const auto box = [&](const QString& key) -> arc::Bounds
        { return {number(key + "ZMin"), number(key + "ZMax"), number(key + "RMin"), number(key + "RMax")}; };
        const auto setup = [&](const QString& key, bool front)
        {
            arc::ArcSetupEvidence s;
            s.datum = front ? arc::ArcSetupDatum::FrontAimAtZZero : arc::ArcSetupDatum::ReflectedRearAimAtZZero;
            s.park = s.knownStart = point(key + "Park");
            s.travel = box(key + "Travel");
            s.clearEnvelope = box(key + "Envelope");
            s.jawFrontZ = number(key + "JawZ");
            s.gripLength = number(key + "GripLength");
            s.minimumGrip = number(key + "MinGrip");
            s.gripRadius = number(key + "GripRadius");
            s.clearance = number(key + "Clearance");
            auto& tool = s.tool;
            tool.installationId = text(key + "Installation").toStdString();
            tool.station = int(number(key + "Station", 1));
            tool.corrector = int(number(key + "Corrector", 1));
            tool.rpm = int(number(key + "Rpm", 1));
            tool.maxRpm = int(number(key + "MaxRpm", 1));
            tool.feedQTicks = number(key + "Feed", compute::ArcWireTicksPerMillimetre);
            tool.maxFeedQTicks = number(key + "MaxFeed", compute::ArcWireTicksPerMillimetre);
            tool.maxFinishDepth = number(key + "MaxDepth");
            tool.noseRadius = number(key + "NoseRadius");
            tool.cuttingSector = front ? arc::ArcNoseSector::OdSouthWest210Degrees : arc::ArcNoseSector::FacingNegativeZHalf;
            tool.centerToCommanded = point(key + "Offset");
            tool.holderFromCenter = box(key + "Holder");
            require(key + "Confirmed");
            return s;
        };

        arc::ArcPlanningInput evidence;
        if (selectedController == "axioma")
            evidence.controller = compute::XzArcContract::Axioma67014RelativeIK;
        else if (selectedController == "sinumerik840dsl")
            evidence.controller = compute::XzArcContract::Siemens840Dsl491RelativeIK;
        const auto edge = arc::productionArcEdgeId(geometry.nominal());
        if (!edge)
            throw InvalidForm{nullptr, tr("Для этого точного контура нет проверенного маршрута.")};
        evidence.outerEdgeId = *edge;
        const auto partName = text("arcPartName");
        require("arcNominalConfirmed");
        evidence.stock.preparation = arc::ArcStockPreparation::LocalizedNormalShellAndRearTail;
        evidence.stock.handling = arc::ArcHandling::ManualPartAndTurnOverWithRearTail;
        evidence.stock.normalAllowance = number("arcAllowance");
        evidence.stock.coatedBefore = number("arcCoatedBefore");
        evidence.stock.coatedAfter = number("arcCoatedAfter");
        evidence.stock.rearTail = number("arcRearTail");
        evidence.leadBefore = number("arcLeadBefore");
        evidence.leadAfter = number("arcLeadAfter");
        require("arcStockConfirmed");
        evidence.front = setup("arcFront", true);
        evidence.rear = setup("arcRear", false);
        if (checks.value("arcReverseTraversal")->isChecked())
        {
            require("arcBidirectionalTool");
            evidence.traversal = arc::ArcTraversal::ShoulderToCylinder;
        }
        evidence.front.tool.bidirectionalFeed = checks.value("arcBidirectionalTool")->isChecked();
        return {std::move(geometry), std::move(evidence), partName, text("arcMaterial", false), true};
    }

    void feedback(const QString& message, QWidget* input = nullptr)
    {
        error->setText(message);
        error->setVisible(!message.isEmpty());
        if (input)
            for (qsizetype i = 0; i < pages.size(); ++i)
                if (pages[i]->isAncestorOf(input))
                {
                    tabs->setCurrentIndex(int(i));
                    static_cast<QScrollArea*>(tabs->widget(int(i)))->ensureWidgetVisible(input);
                    input->setFocus();
                    break;
                }
    }

    void waitForCalculation(bool waiting)
    {
        tabs->setEnabled(!waiting);
        calculate->setEnabled(!waiting);
        feedback(waiting ? tr("Проверка модели, двух установов и обеих УП…") : QString{});
    }

    QPushButton* calculate = nullptr;

  private:
    QTabWidget* tabs = nullptr;
    QLabel* error = nullptr;
    QList<QWidget*> pages;
    QHash<QString, QLineEdit*> inputs;
    QHash<QString, QCheckBox*> checks;

    static QGridLayout* group(QVBoxLayout* page, const QString& title)
    {
        auto* section = new QGroupBox(title);
        auto* layout = new QGridLayout(section);
        layout->setColumnStretch(1, 1);
        layout->setColumnStretch(3, 1);
        page->addWidget(section);
        return layout;
    }

    void field(QGridLayout* group, int row, int slot, const QString& key, const QString& label)
    {
        auto* input = new QLineEdit(group->parentWidget());
        auto* caption = new QLabel(label, group->parentWidget());
        caption->setBuddy(input);
        input->setObjectName(key);
        input->setAccessibleName(label);
        input->setMaxLength(100);
        input->setMinimumWidth(56);
        group->addWidget(caption, row, slot * 2);
        group->addWidget(input, row, slot * 2 + 1);
        inputs.insert(key, input);
    }

    QCheckBox* check(QVBoxLayout* page, const QString& key, const QString& label, const QString& detail)
    {
        auto* input = new QCheckBox(label);
        input->setObjectName(key);
        input->setToolTip(detail);
        page->addWidget(input);
        checks.insert(key, input);
        return input;
    }

    void setupPage(QVBoxLayout* page, const QString& prefix, bool front)
    {
        const auto add = [&](QGridLayout* section, int row, const char* left, const QString& leftLabel,
                             const char* right, const QString& rightLabel) {
            field(section, row, 0, prefix + QLatin1String(left), leftLabel);
            field(section, row, 1, prefix + QLatin1String(right), rightLabel);
        };
        auto* tool = group(page, front ? tr("Наружный резец") : tr("Торцевой резец"));
        add(tool, 0, "Installation", tr("ID настройки"), "NoseRadius", tr("R вершины, мм"));
        add(tool, 1, "Station", tr("Позиция T"), "Corrector", tr("Корректор D"));
        add(tool, 2, "Rpm", tr("Обороты, об/мин"), "MaxRpm", tr("Макс. обороты"));
        add(tool, 3, "Feed", tr("Подача, мм/об"), "MaxFeed", tr("Макс. подача"));
        add(tool, 4, "MaxDepth", tr("Макс. глубина, мм"), "Clearance", tr("Мин. зазор, мм"));
        add(tool, 5, "OffsetZ", tr("Смещение вершины ΔZ"), "OffsetR", tr("Смещение вершины ΔR"));
        if (front)
        {
            auto* direction = check(page, "arcReverseTraversal", tr("Обход от уступа к цилиндру (G3)"),
                                    tr("Меняет направление прохода по тому же скруглению."));
            auto* suitable = check(page, "arcBidirectionalTool", tr("Резец допускает чистовую подачу в обе стороны"),
                                   tr("Подтвердите возможность работы этой установки в обратном направлении."));
            suitable->hide();
            connect(direction, &QCheckBox::toggled, suitable, &QCheckBox::setVisible);
        }
        auto* holder = group(page, tr("Габариты державки от центра вершины · мм"));
        add(holder, 0, "HolderZMin", tr("Z мин."), "HolderZMax", tr("Z макс."));
        add(holder, 1, "HolderRMin", tr("R мин."), "HolderRMax", tr("R макс."));
        auto* grip = group(page, tr("Зажим и исходная точка · мм"));
        add(grip, 0, "JawZ", tr("Плоскость кулачков Z"), "GripRadius", tr("Радиус зажима"));
        add(grip, 1, "GripLength", tr("Длина зажима"), "MinGrip", tr("Мин. длина зажима"));
        add(grip, 2, "ParkZ", tr("Исходное Z"), "ParkR", tr("Исходное R"));
        auto* travel = group(page, tr("Допустимый ход в системе G54 · мм"));
        add(travel, 0, "TravelZMin", tr("Z мин."), "TravelZMax", tr("Z макс."));
        add(travel, 1, "TravelRMin", tr("R мин."), "TravelRMax", tr("R макс."));
        auto* envelope = group(page, tr("Свободное пространство для инструмента · мм"));
        add(envelope, 0, "EnvelopeZMin", tr("Z мин."), "EnvelopeZMax", tr("Z макс."));
        add(envelope, 1, "EnvelopeRMin", tr("R мин."), "EnvelopeRMax", tr("R макс."));
        check(page, prefix + "Confirmed", tr("Оснастка, сектор резания, G54 и исходная точка подтверждены"),
              front ? tr("Z0 на переднем торце. Рабочий сектор вершины 120°–330° в плоскости (Z,R), "
                         "от +Z к +R. Смещение — от центра вершины к точке УП.")
                    : tr("После поворота детали Z0 на заднем торце. Рабочий сектор вершины — половина со стороны −Z. "
                         "Смещение — от центра вершины к точке УП."));
        page->addStretch();
    }
};
} // namespace

struct Window::AnalyticMachiningSession
{
    std::shared_ptr<const AnalyticMachiningGeometry> base;
    std::shared_ptr<const AnalyticMachiningRequest> request;
    std::optional<Project> ready;
    TextFields values;
    Confirmations confirmations;
    QString controller = QStringLiteral("sinumerik840dsl");
    QString previousWindowTitle;
    quint64 revision = 0;
};

void Window::beginAnalyticMachining(std::shared_ptr<const AnalyticMachiningGeometry> geometry)
{
    if (!geometry || !arc::productionArcEdgeId(geometry->nominal()))
        return;
    analyticMachining = std::make_shared<AnalyticMachiningSession>();
    analyticMachining->base = std::move(geometry);
    inspection->resetDocument();
    const auto model = QFileInfo(rejectedAnalyticPath).completeBaseName();
    analyticMachining->values.insert("arcPartName", model);
    analyticMachining->previousWindowTitle = windowTitle();
    setWindowTitle(tr("%1 — ParamForge").arg(model));
    const QScopedValueRollback noLegacyEdit(loading, true);
    controller->setCurrentIndex(controller->findData(analyticMachining->controller));
}

void Window::clearAnalyticMachining()
{
    if (!analyticMachining)
        return;
    if (analyticSettings)
        analyticSettings->reject();
    analyticSettings.clear();
    if (analyticMachining->ready)
        inspection->resetDocument();
    setWindowTitle(analyticMachining->previousWindowTitle);
    analyticMachining.reset();
}

const Project* Window::analyticMachiningProject() const
{
    return analyticMachining && analyticMachining->request && analyticMachining->ready ? &*analyticMachining->ready : nullptr;
}

void Window::invalidateAnalyticMachining()
{
    if (!analyticMachining)
        return;
    const bool visiblePlan = analyticMachiningProject();
    ++analyticMachining->revision;
    analyticMachining->request.reset();
    analyticMachining->ready.reset();
    if (visiblePlan)
    {
        inspection->resetDocument();
        returnToAnalyticModel();
        setStatusMessage(tr("Данные обновлены. Рассчитайте оба установа снова."));
    }
    updateDocumentActions();
}

void Window::analyticGeometryChanged()
{
    if (!analyticMachining)
        return;
    if (analyticSettings)
        analyticSettings->reject();
    for (const auto& key : {"arcNominalConfirmed", "arcStockConfirmed", "arcFrontConfirmed",
                            "arcRearConfirmed", "arcBidirectionalTool"})
        analyticMachining->confirmations.remove(QLatin1String(key));
    invalidateAnalyticMachining();
}

void Window::selectAnalyticController(const QString& value)
{
    const auto index = controller->findData(value);
    if (!analyticMachining || index < 0 || analyticMachining->controller == value)
        return;
    if (analyticSettings)
        analyticSettings->reject();
    analyticMachining->controller = value;
    for (const auto& key : {"arcFrontConfirmed", "arcRearConfirmed", "arcBidirectionalTool"})
        analyticMachining->confirmations.remove(QLatin1String(key));
    {
        const QScopedValueRollback noLegacyEdit(loading, true);
        controller->setCurrentIndex(index);
    }
    invalidateAnalyticMachining();
}

void Window::showAnalyticInspection()
{
    if (!analyticMachiningProject())
        return;
    pages->setCurrentWidget(inspection);
    updateDocumentActions();
    inspection->setFocus(Qt::OtherFocusReason);
}

void Window::returnToAnalyticModel()
{
    if (!analyticMachining)
        return;
    pages->setCurrentWidget(rejectedPage);
    updateDocumentActions();
    analyticSetupButton->setFocus(Qt::OtherFocusReason);
}

void Window::openAnalyticSettings()
{
    if (!analyticMachining || analyticSettings)
        return;
    const auto session = analyticMachining;
    auto* dialog = new AnalyticSetupDialog(this, session->values, session->confirmations, controller->currentText(),
                                           QFileInfo(rejectedAnalyticPath).fileName());
    analyticSettings = dialog;
    connect(dialog, &QDialog::finished, this, [this, dialog]
    {
        if (analyticSettings == dialog)
            analyticSettings.clear();
    });
    connect(dialog->calculate, &QPushButton::clicked, dialog, [this, dialog, session]
    {
        if (analyticMachining != session)
            return;
        invalidateAnalyticMachining();
        session->values = dialog->textFields();
        session->confirmations = dialog->checkedFields();
        try
        {
            auto geometry = *session->base;
            if (const auto edit = rejectedProfile->radiusEdit())
            {
                for (const auto& edge : geometry.nominal().outer())
                    if (edge.id == edit->edgeId)
                        if (const auto* circle = std::get_if<compute::MeridianArc>(&edge.curve))
                            if (const auto radius = std::hypot(circle->from.z - circle->center.z, circle->from.r - circle->center.r);
                                std::abs(radius - edit->radius) > 1e-10)
                            {
                                geometry = geometry.withFilletEdit(edit->edgeId, edit->radius);
                                break;
                            }
            }
            const auto request = std::make_shared<const AnalyticMachiningRequest>(
                dialog->request(std::move(geometry), session->controller));
            const auto current = session->revision;
            std::stop_source stop;
            connect(dialog, &QDialog::rejected, dialog, [stop]() mutable { stop.request_stop(); });
            auto* task = new QFutureWatcher<Generation>(dialog);
            connect(task, &QFutureWatcher<Generation>::finished, dialog, [this, dialog, task, session, current, request]
            {
                task->deleteLater();
                if (analyticMachining != session || current != session->revision || !dialog->isVisible())
                    return;
                dialog->waitForCalculation(false);
                const auto outcome = task->result();
                if (!outcome.ok())
                {
                    QStringList problems;
                    for (const auto& error : outcome.errors)
                        problems.append(error.message);
                    const auto message = problems.isEmpty() ? tr("УП не прошли проверку.") : problems.join('\n');
                    dialog->feedback(message);
                    setStatusMessage(message, true, outcome.errors);
                    return;
                }
                session->request = request;
                session->ready = *outcome.project;
                inspection->setProject(*session->ready,
                    std::make_shared<const compute::MeridianProfile>(request->geometry.nominal()));
                rememberPart(rejectedAnalyticPath);
                setStatusMessage({});
                dialog->accept();
                showAnalyticInspection();
            });
            dialog->waitForCalculation(true);
            task->setFuture(QtConcurrent::run([request, token = stop.get_token()]
            {
                try
                {
                    return calculateAnalyticMachining(*request, token);
                }
                catch (const std::exception& e)
                {
                    return Generation{{Error{{}, QString::fromUtf8(e.what())}}, {}};
                }
            }));
        }
        catch (const InvalidForm& failure)
        {
            dialog->feedback(failure.message, failure.input);
        }
        catch (const std::exception& failure)
        {
            dialog->feedback(QString::fromUtf8(failure.what()));
        }
    });
    dialog->open();
}

bool Window::exportCurrentAnalyticMachining(const QString& folder)
{
    if (!ensureReady())
        return false;
    try
    {
        exportedFiles = exportAnalyticMachining(*analyticMachining->request, *analyticMachiningProject(), folder);
        QSettings().setValue("files/exportDirectory", QFileInfo(folder).absoluteFilePath());
        setStatusMessage(tr("Комплект сохранён"));
        return true;
    }
    catch (const std::exception& e)
    {
        setStatusMessage(QString::fromUtf8(e.what()), true);
        return false;
    }
}
} // namespace pf::ui
