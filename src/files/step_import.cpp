#include "step_import.h"
#include "core/geometry.h"
#include "compute/shoulder_fillet.h"
#include "core/turning_profile.h"
#include "part_file.h"
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace pf
{
static step_detail::StepReply runStepModule(const QStringList& arguments, const QByteArray& bytes, std::stop_token stop)
{
    if (stop.stop_requested())
        throw std::runtime_error("Обработка STEP отменена.");
    QProcess cad;
    auto program = QDir(QCoreApplication::applicationDirPath()).filePath("cad/ParamForge.Step");
#ifdef Q_OS_WIN
    program += ".exe";
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("PATH", QDir::toNativeSeparators(QCoreApplication::applicationDirPath()) + ";" +
                                   environment.value("PATH"));
    cad.setProcessEnvironment(environment);
#endif
    if (stop.stop_requested())
        throw std::runtime_error("Чтение STEP отменено.");
    cad.start(program, arguments);
    if (!cad.waitForStarted())
        throw std::runtime_error("Не удалось запустить модуль STEP из папки cad.");
    cad.write(bytes);
    cad.closeWriteChannel();
    QElapsedTimer elapsed;
    elapsed.start();
    while (cad.state() != QProcess::NotRunning && !cad.waitForFinished(100))
    {
        if (stop.stop_requested() || elapsed.elapsed() >= 180000)
        {
            cad.kill();
            cad.waitForFinished();
            throw std::runtime_error(stop.stop_requested() ? "Чтение STEP отменено."
                                                           : "Превышено время обработки STEP.");
        }
    }
    const auto out = cad.readAllStandardOutput();
    const auto marker = out.lastIndexOf("\nPF_STEP ");
    if (marker < 0 || cad.exitStatus() != QProcess::NormalExit)
        throw std::runtime_error("Модуль STEP завершился до окончания обработки.");
    const auto data = QJsonDocument::fromJson(out.mid(marker + 9).trimmed()).object();
    auto reply = step_detail::classifyStepReply(data);
    if (arguments == QStringList{"--write-arcs"} && reply.rejection == QStringLiteral("Неизвестная команда модуля STEP."))
        throw std::runtime_error("Для экспорта дуг требуется модуль STEP из той же версии ParamForge.");
    if (!reply.rejection.isEmpty())
        throw StepGeometryError(reply.rejection, std::move(reply.diagnostic), std::move(reply.analytic),
                                std::move(reply.analyticProfile));
    if (cad.exitCode() != 0 || (reply.linear.isEmpty() && !reply.rounded) ||
        (reply.rounded && arguments != QStringList{"--read-part"}))
        throw std::runtime_error("Модуль STEP вернул некорректный результат.");
    return reply;
}

StepGeometryError inspectAnalyticStepSource(const QByteArray& bytes, std::stop_token stop)
{
    if (bytes.isEmpty() || bytes.size() > maximumStepBytes)
        throw std::runtime_error("Недопустимый размер STEP для эскиза.");
    try
    {
        (void)runStepModule({}, bytes, stop);
    }
    catch (const StepGeometryError& result)
    {
        if (result.analyticProfile)
        {
            auto reply = result;
            reply.analyticSourceStep = bytes;
            return reply;
        }
        throw;
    }
    throw std::runtime_error("STEP не содержит поддерживаемого аналитического эскиза со скруглением.");
}

QByteArray buildAnalyticStepCopy(const compute::MeridianProfile& profile, std::stop_token stop)
{
    using c = compute::MeridianBoundaryRole;
    if (profile.role() != compute::MeridianProfileRole::Nominal ||
        profile.capability() != compute::MeridianProfileCapability::CertifiedMonotoneSection ||
        !profile.frontFace() || !profile.backFace() || !profile.axis() || !profile.inner().empty())
        throw std::runtime_error("Копия STEP доступна только для проверенного эскиза сплошного вала.");

    QJsonArray outline;
    const auto point = [](compute::Point p) { return QJsonArray{p.z, p.r}; };
    const auto add = [&](const compute::MeridianEdge& edge, const compute::MeridianCurve& curve)
    {
        const auto surface = [&]() -> QString
        {
            switch (edge.role)
            {
                case c::FrontFace: return "front-end";
                case c::BackFace: return "back-end";
                case c::Axis: return "solid-axis";
                case c::Inner: return {};
                case c::Outer:
                    if (std::holds_alternative<compute::MeridianArc>(curve))
                        return "outer-fillet";
                    const auto& line = std::get<compute::MeridianLine>(curve);
                    if (line.from.z == line.to.z)
                        return "outer-shoulder";
                    if (line.from.r == line.to.r)
                        return "outer-cylinder";
                    return {};
            }
            return {};
        }();
        if (surface.isEmpty())
            throw std::runtime_error("В аналитическом эскизе есть неподдерживаемая поверхность для копии STEP.");
        QJsonObject record{{"id", QString::fromStdString(edge.id)}, {"surface", surface}};
        std::visit([&](const auto& typed)
        {
            record.insert("from", point(typed.from));
            record.insert("to", point(typed.to));
        }, curve);
        if (const auto* arc = std::get_if<compute::MeridianArc>(&curve))
        {
            record.insert("center", point(arc->center));
            record.insert("sweepRadians", arc->signedSweepRadians);
        }
        outline.append(record);
    };
    for (const auto& edge : profile.outer())
        add(edge, edge.curve);
    add(*profile.backFace(), profile.backFace()->curve);
    add(*profile.axis(), compute::reverseMeridianCurve(profile.axis()->curve));
    add(*profile.frontFace(), profile.frontFace()->curve);
    const QJsonObject request{{"version", 1}, {"units", "mm"}, {"scope", "full-meridian"}, {"datum", "cad-end"},
                              {"motionAllowed", false}, {"lengthMm", profile.length()},
                              {"volumeMm3", compute::meridianVolume(profile)}, {"outline", outline}};
    const auto reply = runStepModule({"--write-analytic-preview"}, QJsonDocument(request).toJson(QJsonDocument::Compact), stop);
    const auto result = reply.linear.value("step").toString().toLatin1();
    if (result.size() > maximumStepBytes || !result.startsWith("ISO-10303-21;"))
        throw std::runtime_error("CAD-модуль не вернул аналитическую копию STEP.");
    return result;
}

Parameters importStep(const QString& path, QByteArray* source, std::stop_token stop)
{
    const QFileInfo info(path);
    if (!info.isFile() || !info.isReadable())
        throw std::runtime_error("Файл STEP недоступен.");
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly) || input.size() > maximumStepBytes)
        throw std::runtime_error("Файл STEP недоступен или превышает 128 МБ.");
    const auto bytes = input.read(maximumStepBytes + 1);
    if (bytes.isEmpty() || bytes.size() > maximumStepBytes || input.error() != QFileDevice::NoError)
        throw std::runtime_error("Не удалось прочитать исходную модель STEP.");
    const auto reply = runStepModule({"--read-part"}, bytes, stop);
    const auto& data = reply.linear;
    TurningProfile pr;
    if (data.contains("blind"))
    {
        const auto point = data["blind"].toObject();
        pr.blind = compute::ProfileDrillPoint{point["diameter"].toDouble(), point["angle"].toDouble()};
        if (!pr.blind->valid() || data["inner"].toArray().isEmpty())
            throw std::runtime_error("Не удалось определить конус на дне глухого отверстия.");
    }
    if (reply.rounded)
        for (const auto& land : reply.rounded->outer)
            pr.outer.append({QString::fromStdString(land.id), {land.diameter.nominal}, {land.length.nominal},
                             {}, {}, {}, land.shoulderRadius});
    if (pr.outer.isEmpty() && data["outer"].toArray().isEmpty())
        throw std::runtime_error("В STEP отсутствует распознанный профиль.");
    for (bool internal : {false, true})
    {
        auto& chain = internal ? pr.inner : pr.outer;
        for (const auto& item : data[internal ? "inner" : "outer"].toArray())
        {
            const auto obj = item.toObject();
            const double dia = obj["diameter"].toDouble(), len = obj["length"].toDouble();
            if (dia <= 0 || len <= 0 || std::abs(roundTo(dia) - dia) > .00001 || std::abs(roundTo(len) - len) > .00001)
                throw std::runtime_error("Размер из STEP нельзя представить с точностью программы 0,001 мм.");
            const auto readChamfer = [&](const char* key) -> Chamfer
            {
                if (!obj.contains(key))
                    return {};
                const auto c = obj.value(key).toObject();
                const auto z = c["axial"].toDouble(), r = c["radial"].toDouble();
                if (z <= 0 || r <= 0 || std::abs(roundTo(z) - z) > .00001 || std::abs(roundTo(r) - r) > .00001 ||
                    roundTo(z) <= 0 || roundTo(r) <= 0)
                    throw std::runtime_error("Катеты фаски STEP нельзя представить с точностью 0,001 мм.");
                return {roundTo(z), roundTo(r)};
            };
            const auto arcSize = [](const QJsonValue& value) {
                const double size = value.toDouble();
                if (size <= 0 || roundTo(size) <= 0 || std::abs(size - roundTo(size)) > .00001)
                    throw std::runtime_error("Размер дуги STEP нельзя представить с точностью 0,001 мм.");
                return roundTo(size);
            };
            const auto arc = obj.value("boreArc").toObject();
            if ((internal && obj.contains("shoulderRadius")) || (!internal && obj.contains("boreArc")))
                throw std::runtime_error("Дуга привязана к неверному участку контура STEP.");
            chain.append({QString(internal ? "id%1" : "od%1").arg(chain.size() + 1),
                          {roundTo(dia), 0, 0, {}},
                          {roundTo(len), 0, 0, {}}, {}, readChamfer("frontChamfer"), readChamfer("backChamfer"),
                          obj.contains("shoulderRadius") ? arcSize(obj["shoulderRadius"]) : 0.,
                          obj.contains("boreArc") ? compute::BoreArcSpec{arcSize(arc["axial"]), arcSize(arc["radius"])}
                                                  : compute::BoreArcSpec{}});
        }
    }
    Parameters p;
    p.set("partName", info.completeBaseName().left(45));
    p.set("drawingNumber", "");
    proposeRoute(pr, p);
    if (!pr.blind && profileCalculations(p, pr).secondClampEnd == 0)
    {
        auto other = pr;
        // For a new drawing, place the first workable end on the right, with positive Z pointing outward.
        other.reverseGeometry();
        proposeRoute(other, p);
        if (profileCalculations(p, other).secondClampEnd > 0)
            pr = std::move(other);
    }
    if (!pr.blind && pr.inner.size() > 1)
    {
        // Keep counterbore depths dimensioned from their own faces. The smallest
        // through bore absorbs changes in overall length; prefer the longest equal land.
        const auto bore = std::min_element(pr.inner.cbegin(), pr.inner.cend(), [](const Land& a, const Land& b)
        {
            return a.diameter.nominal != b.diameter.nominal ? a.diameter.nominal < b.diameter.nominal :
                                                              a.length.nominal > b.length.nominal;
        });
        pr.derivedBoreId = bore->id;
    }
    proposeInitialStock(pr, p);
    p.set("turning", pr.json());
    auto result = resolveProfile(p);
    if (source)
        *source = bytes;
    return result;
}

static TurningProfile nominalModel(const Parameters& p)
{
    const bool profiled = hasProfile(p);
    TurningProfile model;
    if (profiled)
    {
        model = profileOf(p);
        if (model.firstEndLeft)
        {
            model.reverseGeometry();
            model.firstEndLeft = false;
        }
    }
    else
    {
        const double length = p.n("length"), flange = p.n("flangeWidth"), depth = p.n("counterboreDepth");
        if (!(length > 0))
            throw StepDimensionError("length", "Общая длина должна быть положительной.");
        model.outer = {{"flangeDiameter", {p.n("flangeDiameter")}, {flange}},
                       {"bodyDiameter", {p.n("bodyDiameter")}, {length - flange}}};
        model.inner = {{"counterboreDiameter", {p.n("counterboreDiameter")}, {depth}},
                       {"boreDiameter", {p.n("boreDiameter")}, {length - depth}}};
    }
    if (model.outer.isEmpty())
        throw StepDimensionError("turning", "У детали нет наружного профиля.");
    // Export nominal geometry, including the bore length determined by the closing dimension.
    if (!model.blind && !model.inner.isEmpty())
    {
        double remaining = model.total();
        const auto closing = model.derivedBoreIndex();
        for (qsizetype i = 0; i < model.inner.size(); ++i)
            if (i != closing)
                remaining -= model.inner[i].length.nominal;
        model.inner[closing].length.nominal = roundTo(remaining);
    }
    for (const auto* chain : {&model.outer, &model.inner})
        for (const auto& land : *chain)
        {
            if (!std::isfinite(land.diameter.nominal) || land.diameter.nominal <= 0)
                throw StepDimensionError(profiled ? land.id + "/diameter/nominal" : land.id,
                                         "Номинальный диаметр должен быть положительным.");
            if (!std::isfinite(land.length.nominal) || land.length.nominal <= 0)
            {
                if (!profiled)
                    throw StepDimensionError(chain == &model.inner ? "counterboreDepth" : "flangeWidth",
                                             "Размер ступени должен быть больше нуля и меньше общей длины.");
                // The remainder at the back is read-only. Point to the editable depth that consumed it.
                const auto& source = chain == &model.inner && &land == &chain->last() && chain->size() > 1
                                         ? chain->at(chain->size() - 2)
                                         : land;
                throw StepDimensionError(source.id + "/length/nominal",
                                         "Проверьте осевые размеры: длина каждой ступени должна быть положительной.");
            }
        }
    qint64 outsideStart = 0;
    for (const auto& outside : model.outer)
    {
        const auto outsideEnd = outsideStart + dimensionTicks(outside.length.nominal);
        qint64 insideStart = model.blind && model.firstEndLeft ? dimensionTicks(model.total() - model.boreDepth()) : 0;
        for (const auto& bore : model.inner)
        {
            const auto insideEnd = insideStart + dimensionTicks(bore.length.nominal);
            if (insideStart <= outsideEnd && outsideStart <= insideEnd &&
                bore.diameter.nominal >= outside.diameter.nominal)
                throw StepDimensionError(
                    profiled ? bore.id + "/diameter/nominal" : bore.id,
                    "Отверстие достигает наружного контура детали. Проверьте номинальный диаметр.");
            insideStart = insideEnd;
        }
        outsideStart = outsideEnd;
    }
    const auto bevelErrors = profileChamferProblems(model);
    if (!bevelErrors.isEmpty())
        throw StepDimensionError(bevelErrors.first().field, bevelErrors.first().message);
    return model;
}

void exportStep(const Parameters& parameters, const QString& path)
{
    const auto suffix = QFileInfo(path).suffix().toLower();
    if (suffix != "step" && suffix != "stp")
        throw std::runtime_error("Укажите расширение модели .step или .stp.");
    const auto model = nominalModel(parameters);
    QByteArray bytes;
    if (model.hasShoulderFillet() && !model.hasBoreArc())
    {
        const auto exact = compute::filletedShaftMeridian(geometry_detail::axialProfile(model));
        if (!exact)
            throw StepDimensionError("turning", "Не удалось восстановить точную галтель по размерам детали.");
        bytes = buildAnalyticStepCopy(*exact);
    }
    else
    {
        QJsonArray contour;
        const auto outline = profileOutline(model);
        auto arc = outline.arcs.begin();
        for (qsizetype i = 0; i < outline.points.size();)
        {
            const auto& pt = outline.points[i];
            QJsonArray piece{pt.x(), pt.y()};
            if (arc != outline.arcs.end() && arc->first == static_cast<std::size_t>(i))
            {
                // Use the circle's bisector. Never export the drawing facets as cones.
                const auto last = i + static_cast<qsizetype>(arc->count);
                const auto center = QPointF(arc->center.z, arc->center.r);
                const auto sum = pt - center + (outline.points[last % outline.points.size()] - center);
                const auto norm = std::hypot(sum.x(), sum.y());
                if (norm < 1.e-9)
                    throw StepDimensionError(outline.surfaces[i], "Не удалось восстановить дугу STEP.");
                const auto via = center + sum * (std::hypot(pt.x() - center.x(), pt.y() - center.y()) / norm);
                piece.append(via.x());
                piece.append(via.y());
                i = last;
                ++arc;
            }
            else
                ++i;
            contour.append(piece);
        }
        // Old --write helpers silently discard the arc's intermediate point.
        const auto command = outline.arcs.empty() ? "--write" : "--write-arcs";
        const auto reply = runStepModule({command}, QJsonDocument(contour).toJson(QJsonDocument::Compact), {});
        bytes = reply.linear.value("step").toString().toLatin1();
    }
    if (!bytes.startsWith("ISO-10303-21;"))
        throw std::runtime_error("CAD-модуль не вернул модель STEP.");
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        throw std::runtime_error(("Не удалось сохранить STEP. " + file.errorString()).toStdString());
}
} // namespace pf
