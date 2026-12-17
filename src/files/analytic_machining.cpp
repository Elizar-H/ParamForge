#include "analytic_machining.h"
#include "compute/qualified_arc_clearance.h"
#include "compute/qualified_arc_post.h"
#include "compute/qualified_arc_verify.h"
#include "projects.h"
#include "qualified_arc_cards.h"
#include <QCryptographicHash>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace pf
{
namespace c = compute;
namespace q = compute::qualified_job;
namespace
{
class AdmissionError final : public std::runtime_error
{
  public:
    AdmissionError(QString field, const QString& message) : std::runtime_error(message.toStdString()), field(std::move(field)) {}
    QString field;
};

double mm(std::int64_t ticks) { return static_cast<double>(ticks) / c::ArcPhysicalTicksPerMillimetre; }
double feedMm(std::int64_t ticks) { return static_cast<double>(ticks) / c::ArcWireTicksPerMillimetre; }

QString planningProblem(q::ArcPlanningIssueCode code)
{
    using E = q::ArcPlanningIssueCode;
    switch (code)
    {
    case E::UnsupportedController: return QStringLiteral("Выберите поддерживаемую версию ЧПУ.");
    case E::UnsupportedTraversal: return QStringLiteral("Обратный проход G3 допустим только с подтверждённой чистовой подачей резца в обе стороны.");
    case E::MissingQualificationIdentity: return QStringLiteral("Не удалось связать исходный STEP и параметры обработки.");
    case E::UnsupportedAim: return QStringLiteral("Поддерживается одна вогнутая четверть окружности между наружным цилиндром и уступом сплошного вала.");
    case E::UnrepresentableGeometry: return QStringLiteral("Радиус, припуски или смещение инструмента нельзя точно задать в координатах УП.");
    case E::MissingStockOrTransfer: return QStringLiteral("Требуются предварительная обточка с местным припуском и ручное отделение с переворотом.");
    case E::InvalidDatum: return QStringLiteral("Подтвердите ноль Z на целевом торце этого установа.");
    case E::UnsupportedTool: return QStringLiteral("Проверьте калибровку точки резца, сектор кромки, габарит державки и предельные режимы.");
    case E::InsufficientGrip: return QStringLiteral("Зажим должен полностью лежать на цилиндрическом поясе и иметь заданную минимальную длину.");
    case E::InvalidStartOrTravel: return QStringLiteral("Укажите достоверную стартовую точку и свободный коридор; проверьте пределы перемещений.");
    case E::UnsupportedStockAmount: return QStringLiteral("Припуск превышает заданную глубину чистового реза или радиус галтели.");
    case E::InsufficientLeads: return QStringLiteral("Не хватает прямых участков для подвода и выхода из скругления.");
    case E::UnprovedNoseSector: return QStringLiteral("С заданным припуском и радиусом нельзя подтвердить зазор нерабочей кромки.");
    case E::UnprovedClearance: return QStringLiteral("Не подтверждён свободный проход резца и державки мимо заготовки или кулачков.");
    case E::OffGridOrOutOfTravel: return QStringLiteral("Координата не представима с нужной точностью или выходит за заданный диапазон.");
    }
    return QStringLiteral("Не удалось подготовить обработку скругления.");
}

QString clearanceProblem(q::ArcClearanceError code)
{
    using E = q::ArcClearanceError;
    switch (code)
    {
    case E::UnsupportedAim: return QStringLiteral("Расчётный контур не соответствует подтверждённой дуге и торцам.");
    case E::UnsupportedController: return QStringLiteral("Проверяющий не поддерживает эту версию ЧПУ.");
    case E::UnsupportedTraversal: return QStringLiteral("Для обратного прохода не подтверждена двусторонняя подача.");
    case E::UnsupportedFixture: return QStringLiteral("Объявленная форма заготовки и закрепления не поддерживается.");
    case E::MissingCalibration: return QStringLiteral("Недостаточно данных для проверки установленного инструмента.");
    case E::InvalidGrip: return QStringLiteral("Закрепление не помещается на опорном поясе.");
    case E::InvalidMotion: return QStringLiteral("Восстановленное по УП движение не соответствует точному контуру.");
    case E::UnexpectedPassage: return QStringLiteral("Проверяющий не подтвердил порядок проходов.");
    case E::TravelExceeded: return QStringLiteral("Траектория выходит за заданный диапазон перемещений.");
    case E::EnvelopeExceeded: return QStringLiteral("Габариты резца или державки выходят за свободный коридор.");
    case E::JawOverlap: return QStringLiteral("Не выдержан зазор до кулачков.");
    case E::HolderInterference: return QStringLiteral("Не выдержан зазор между державкой и материалом.");
    case E::UnprovedAir: return QStringLiteral("Не подтверждён свободный ход без контакта с материалом.");
    case E::UnprovedCut: return QStringLiteral("Не подтверждён контакт режущей кромки с расчётным контуром.");
    }
    return QStringLiteral("Условия прохода не подтверждены.");
}

QString setupMessage(const QString& setup, const QString& detail)
{
    return setup.isEmpty() ? detail : QStringLiteral("Установ %1: %2").arg(setup, detail);
}

std::string hash(const QByteArray& bytes)
{
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().toStdString();
}

struct CheckedMachining
{
    Project project;
    q::ArcPlanningInput setup;
    q::Plan plan;
    q::Programs programs;
    q::Verification verified;
};

QString modeOf(q::MotionKind kind)
{
    switch (kind)
    {
    case q::MotionKind::Rapid: return QStringLiteral("G0");
    case q::MotionKind::Line: return QStringLiteral("G1");
    case q::MotionKind::CircularCw: return QStringLiteral("G2");
    case q::MotionKind::CircularCcw: return QStringLiteral("G3");
    }
    throw std::logic_error("Unknown decoded analytic movement");
}

Program projectProgram(const q::Setup& plan, const q::ArcSetupEvidence& evidence, const q::ArcStockEvidence& stock,
                       const q::ArcAimGeometry& shape, const q::Programs& programs, const q::Verification& checked,
                       std::size_t index, bool axioma)
{
    const bool rear = index == 1;
    const auto id = QString::fromStdString(plan.id);
    const auto name = QStringLiteral("PF_%1_%2").arg(QString::fromStdString(programs.revision), id);
    Program output;
    output.setupId = id;
    output.name = name;
    output.fileName = axioma ? QStringLiteral("УП_%1.nc").arg(id) : name + QStringLiteral(".MPF");
    output.text = QString::fromStdString(programs.text[index]);
    output.setup = {id, rear, rear ? mm(stock.rearTail) : 0., mm(evidence.jawFrontZ), mm(evidence.gripLength),
                    2. * mm(evidence.gripRadius), -mm(shape.length) - (rear ? 0. : mm(stock.rearTail))};
    output.verification.ok = true;
    output.verification.cutMinutes = checked.cuttingMinutes[index];

    Transition operation;
    operation.id = QString::fromStdString(plan.transition);
    operation.title = rear ? QStringLiteral("Торцевание после переворота") : QStringLiteral("Чистовая обработка галтели");
    operation.tool = QStringLiteral("T%1").arg(plan.tool);
    operation.corrector = plan.corrector;
    operation.toolName = QString::fromStdString(evidence.tool.installationId);
    operation.kind = rear ? QStringLiteral("face") : QStringLiteral("turn");
    operation.finishing = true;
    operation.diameter = 2. * mm(rear ? shape.largeRadius : shape.smallRadius);
    operation.referenceDiameter = 2. * mm(shape.largeRadius);
    operation.depth = mm(rear ? stock.rearTail : stock.normalAllowance);
    operation.rpm = plan.rpm;
    operation.feed = feedMm(evidence.tool.feedQTicks);
    operation.cutMinutes = output.verification.cutMinutes;

    const auto& motions = checked.moves[index];
    const auto& frames = checked.frames[index];
    if (motions.empty() || motions.size() != frames.size() || !std::isfinite(operation.cutMinutes) ||
        operation.cutMinutes <= 0.)
        throw std::logic_error("Missing verified inspection frames");
    output.moves.reserve(qsizetype(motions.size()));
    output.verification.moves.reserve(qsizetype(motions.size()));
    bool beginsCut = true;
    for (std::size_t i = 0; i != motions.size(); ++i)
    {
        const auto& move = motions[i];
        const auto& frame = frames[i];
        if (frame.physicalLine <= 0 || frame.blockNumber <= 0)
            throw std::logic_error("Missing physical or logical NC frame");
        const auto kind = modeOf(move.kind);
        const auto x = 2. * mm(move.to.r), z = mm(move.to.z);
        const auto feed = move.feedQTicks ? std::optional{feedMm(move.feedQTicks)} : std::nullopt;
        const auto speed = i ? std::optional{static_cast<double>(plan.rpm)} : std::nullopt;
        const auto arc = frame.signedSweepRadians != 0.
            ? std::optional{ParsedCircularArc{mm(move.center.z), mm(move.center.r), frame.signedSweepRadians}}
            : std::nullopt;
        output.verification.moves.append({x, z, kind, frame.blockNumber, frame.physicalLine, plan.tool, feed, speed, arc});
        output.moves.append({x, z, kind, i ? operation.id : QString{}, frame.blockNumber, feed, speed.value_or(0.)});
        if (i != 0)
            operation.blocks.append(frame.blockNumber);
        if (move.passage == q::Passage::Cut)
        {
            if (beginsCut)
                operation.zStart = mm(move.from.z);
            operation.zEnd = z;
            beginsCut = false;
        }
    }
    output.transitions.append(std::move(operation));
    return output;
}

CheckedMachining prepare(const AnalyticMachiningRequest& request, const c::MeridianProfile& nominal)
{
    if (!request.nominalIsAim)
        throw AdmissionError("aim", QStringLiteral("Подтвердите, что размеры STEP задают целевой контур после обработки."));
    const auto name = request.partName.trimmed();
    const auto material = request.material.trimmed();
    if (name.isEmpty() || name.size() > 96 || name.contains('\n') || material.size() > 96 || material.contains('\n'))
        throw AdmissionError("partName", QStringLiteral("Укажите наименование детали. Наименование и материал должны быть одной строкой."));

    auto aim = c::makeMeridianProfile({nominal.length(), c::MeridianProfileRole::Aim,
        {nominal.vertices().begin(), nominal.vertices().end()}, {nominal.outer().begin(), nominal.outer().end()},
        {nominal.inner().begin(), nominal.inner().end()}, nominal.frontFace(), nominal.backFace(), nominal.axis()});
    const auto id = aim.profile ? q::productionArcEdgeId(*aim.profile) : std::nullopt;
    const auto shape = id ? q::resolveProductionArcAim(*aim.profile, *id) : std::nullopt;
    if (!shape)
        throw AdmissionError("aim", planningProblem(q::ArcPlanningIssueCode::UnsupportedAim));

    auto setup = request.setup;
    setup.outerEdgeId = *id;
    setup.sourceSha256 = hash(request.geometry.sourceStep());
    setup.qualificationId = "part-" + setup.sourceSha256.substr(0, 16);
    auto evidence = detail::arcEvidenceBytes(setup, false);
    // Exact grid shape binds an edited radius to its original embedded STEP.
    // These are derived Aim values, never defaults for stock or calibration.
    for (const auto value : {shape->length, shape->smallRadius, shape->largeRadius, shape->filletRadius,
                              shape->arcFrom.z, shape->arcFrom.r, shape->arcTo.z, shape->arcTo.r,
                              shape->arcCenter.z, shape->arcCenter.r})
        evidence += ':' + QByteArray::number(qlonglong(value));
    setup.evidenceSha256 = hash(evidence);

    auto planned = q::planProductionArc(*aim.profile, setup);
    if (!planned.plan)
    {
        if (!planned.issue)
            throw std::logic_error("Missing analytic planning diagnosis");
        const auto setupId = QString::fromStdString(planned.issue->setup);
        throw AdmissionError(setupId, setupMessage(setupId, planningProblem(planned.issue->code)));
    }
    auto& plan = *planned.plan;
    auto programs = q::postProject(plan);
    auto verified = q::verifyProject(plan, programs);
    if (!verified)
        throw AdmissionError("program", QStringLiteral("Независимая сверка двух УП не пройдена: %1")
            .arg(QString::fromStdString(verified.diagnostic)));

    auto decoded = plan.setups;
    for (std::size_t i = 0; i != decoded.size(); ++i)
        decoded[i].moves = verified.moves[i];
    const auto clear = q::verifyProductionArcClearance(*aim.profile, setup, decoded);
    if (!clear)
    {
        const auto setupId = clear.failure->setup == 0 ? QStringLiteral("010") : QStringLiteral("020");
        throw AdmissionError(setupId, setupMessage(setupId, clearanceProblem(clear.failure->reason)));
    }

    Project project;
    project.analyticMachining = true;
    const bool axioma = plan.controller == c::XzArcContract::Axioma67014RelativeIK;
    project.ncRevision = QString::fromStdString(programs.revision);
    project.id = QStringLiteral("PF-ARC-") + project.ncRevision;
    project.parameters.set("controller", axioma ? "axioma" : "sinumerik840dsl");
    project.parameters.set("partName", name);
    project.parameters.set("material", material);
    project.calculations.targetLength = mm(shape->length);
    project.calculations.targetBodyDiameter = 2. * mm(shape->smallRadius);
    project.calculations.targetFlangeDiameter = 2. * mm(shape->largeRadius);
    project.calculations.totalCutMinutes = verified.cuttingMinutes[0] + verified.cuttingMinutes[1];
    for (std::size_t i = 0; i != plan.setups.size(); ++i)
        project.programs.append(projectProgram(plan.setups[i], i == 0 ? setup.front : setup.rear, setup.stock,
                                               *shape, programs, verified, i, axioma));
    return {std::move(project), std::move(setup), std::move(plan), std::move(programs), std::move(verified)};
}
} // namespace

QByteArray detail::arcEvidenceBytes(const q::ArcPlanningInput& input, bool offline)
{
    QByteArray bytes;
    const auto field = [&](const QByteArray& value) { bytes += QByteArray::number(value.size()) + ":" + value; };
    const auto literal = [&](const std::string& value) { field(QByteArray::fromStdString(value)); };
    const auto number = [&](auto value) { literal(std::to_string(value)); };
    const auto box = [&](q::Bounds b) { number(b.minZ); number(b.maxZ); number(b.minR); number(b.maxR); };
    const auto point = [&](c::XzTickPoint p) { number(p.z); number(p.r); };
    const auto optionalPoint = [&](const auto& p) { number(p.has_value()); if (p) point(*p); };
    const auto optionalBox = [&](const auto& b) { number(b.has_value()); if (b) box(*b); };
    field(offline ? "PF-QARC-FIXTURE-EVIDENCE-1" : "PF-ARC-SETUP-EVIDENCE-1");
    if (offline)
        field("OFFLINE ENGINEERING FIXTURE; NOMINAL CAD USED AS AIM; NO MACHINE QUALIFICATION");
    number(static_cast<unsigned>(input.controller));
    literal(input.sourceSha256); literal(input.qualificationId); literal(input.outerEdgeId);
    number(input.leadBefore); number(input.leadAfter);
    number(static_cast<unsigned>(input.stock.preparation)); number(static_cast<unsigned>(input.stock.handling));
    number(input.stock.normalAllowance); number(input.stock.coatedBefore); number(input.stock.coatedAfter);
    number(input.stock.rearTail);
    if (!offline)
        number(static_cast<unsigned>(input.traversal));
    for (const auto* setup : {&input.front, &input.rear})
    {
        number(static_cast<unsigned>(setup->datum));
        optionalPoint(setup->park); optionalPoint(setup->knownStart); box(setup->travel); optionalBox(setup->clearEnvelope);
        number(setup->jawFrontZ); number(setup->gripLength); number(setup->minimumGrip);
        number(setup->gripRadius); number(setup->clearance);
        const auto& tool = setup->tool;
        literal(tool.installationId); number(tool.station); number(tool.corrector); number(tool.rpm); number(tool.maxRpm);
        number(tool.feedQTicks); number(tool.maxFeedQTicks); number(tool.maxFinishDepth); number(tool.noseRadius);
        number(static_cast<unsigned>(tool.cuttingSector)); optionalPoint(tool.centerToCommanded); optionalBox(tool.holderFromCenter);
        if (!offline)
            number(tool.bidirectionalFeed);
    }
    return bytes;
}

Generation calculateAnalyticMachining(const AnalyticMachiningRequest& request, std::stop_token stop)
{
    try
    {
        const auto nominal = request.geometry.replayNominal(stop);
        auto candidate = prepare(request, nominal);
        if (stop.stop_requested())
            throw AdmissionError("analytic", QStringLiteral("Расчёт скругления отменён."));
        return {{}, std::move(candidate.project)};
    }
    catch (const AdmissionError& e)
    {
        return {{{e.field, QString::fromUtf8(e.what())}}, std::nullopt};
    }
    catch (const std::exception& e)
    {
        return {{{"analytic", QStringLiteral("Не удалось рассчитать обработку: %1").arg(QString::fromUtf8(e.what()))}}, std::nullopt};
    }
}

QStringList exportAnalyticMachining(const AnalyticMachiningRequest& request, const Project& previous,
                                   const QString& folder, std::stop_token stop)
{
    if (!previous.analyticMachining)
        throw std::runtime_error("Перед выпуском рассчитайте обработку скругления.");
    auto canonical = prepare(request, request.geometry.replayNominal(stop));
    if (canonical.project != previous)
        throw std::runtime_error("Исходные данные или УП изменились. Выполните расчёт ещё раз.");
    if (stop.stop_requested())
        throw std::runtime_error("Выпуск комплекта отменён.");
    auto cards = analyticMachiningCards(canonical.plan, canonical.programs, canonical.verified, canonical.setup,
                                        canonical.project.parameters.s("partName"), canonical.project.parameters.s("material"));
    QVector<QPair<QString, QByteArray>> artifacts{{QStringLiteral("Маршрутная карта.docx"), std::move(cards[0])},
                                                  {QStringLiteral("Операционная карта.docx"), std::move(cards[1])}};
    for (const auto& program : canonical.project.programs)
        artifacts.append({program.fileName, program.text.toUtf8()});
    if (stop.stop_requested())
        throw std::runtime_error("Выпуск комплекта отменён.");
    return detail::writeVerifiedKit(folder, artifacts, stop);
}
} // namespace pf

