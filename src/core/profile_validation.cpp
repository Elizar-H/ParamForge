#include "planning.h"
#include "card_additions.h"
#include "compute/profile_dimensions.h"
#include "compute/profile_geometry_validation.h"
#include "compute/profile_shape_readiness.h"
#include "geometry.h"
#include "native_plan_adapter.h"
#include "profile_plan_adapter.h"
#include "profile_prepare_adapter.h"
#include "profile_process_adapter.h"
#include "raw_profile_job.h"
#include "turning_profile.h"
#include <QSet>
#include <cmath>
#include <stdexcept>

namespace pf
{
namespace
{
QString edgeLocation(const TurningProfile& profile, const QString& surface, bool front)
{
    return profile.label(surface) + (front ? QStringLiteral(", правая кромка") : QStringLiteral(", левая кромка"));
}

Error geometryError(const TurningProfile& profile, const compute::GeometryIssue& issue)
{
    using Reason = compute::GeometryIssueReason;
    using Side = compute::GeometryEdge;
    const auto surface = QString::fromStdString(issue.surfaceId);
    const auto edge = [&] { return edgeLocation(profile, surface, issue.edge == Side::Front); };
    switch (issue.reason)
    {
    case Reason::InvalidBlindBore:
        return {surface + "/length/nominal", "Проверьте глухое отверстие. У дна нужен уступ под сверло, "
            "а между конусом сверла и наружным контуром должна остаться стенка с учётом допусков."};
    case Reason::InvalidBoreArc:
        return {surface + "/boreArc/nominal", profile.label(surface) +
            ". Проверьте радиус и длину дуги. Максимум диаметра должен находиться между концами дуги. "
            "Проверьте также длину прямого входа и толщину стенки."};
    case Reason::InvalidShoulderFillet:
        return {surface + "/shoulderRadius/nominal", profile.label(surface) + ". Проверьте галтель у наружного уступа. "
                         "Радиус до 10 мм должен быть меньше длины малой шейки и высоты уступа с учётом допусков."};
    case Reason::InvalidChamferLegs:
        return {surface, edge() + ". В файле детали некорректны катеты фаски."};
    case Reason::ChamferConsumesLand:
    {
        const auto where = issue.edge == Side::Both ? profile.label(surface) + ", фаски на обеих кромках" : edge();
        return {surface, where + ". Осевые катеты занимают всю длину участка (" +
                         localized(issue.length) + " мм). Уменьшите катет фаски или увеличьте длину участка."};
    }
    case Reason::ChamferLeavesNoFlat:
        return {surface, edge() + ". Фаска должна снимать выпуклую кромку и оставлять площадку на торце или уступе."};
    case Reason::ChamferIntersectsWall:
    {
        const auto where = issue.edge == Side::None ? profile.label(surface) : edge();
        return {surface, where + ". После снятия фаски не остаётся стенки между отверстием и наружным контуром."};
    }
    case Reason::ClosingBoreConsumesLength:
        return {surface, QString("Минимальная длина детали минус максимальная суммарная глубина расточки: "
                                 "%1 − %2 = %3 мм. Остаточная длина ступени должна быть положительной.")
                             .arg(localized(issue.minimumLength), localized(issue.maximumDepth), localized(issue.length))};
    case Reason::TolerancedChamferConsumesLand:
        return {surface, profile.label(surface) + ": при заданных допусках осевые катеты фасок занимают всю длину участка (" +
                         localized(issue.length) + " мм)."};
    case Reason::TolerancedChamferAtAxis:
        return {surface, profile.label(surface) + ": при заданных допусках фаска достигает оси детали."};
    case Reason::TolerancedBoreIntersectsOutside:
        return {surface, QStringLiteral("Отверстие пересекает наружную поверхность в пределах заданных допусков.")};
    case Reason::TolerancedShoulderWithoutWall:
        return {surface, QStringLiteral("На общем уступе не остаётся стенки между отверстием и наружным контуром в пределах заданных допусков.")};
    case Reason::TolerancedChamferIntersectsWall:
        return {surface, edge() + ": с учётом допусков после снятия фаски не остаётся стенки между отверстием и наружным контуром."};
    }
    throw std::logic_error("Unknown profile geometry issue");
}

using ShapeReason = compute::ProfileShapeReason;
using ShapeStage = compute::ProfileShapeStage;
using ShapeChain = compute::ProfileLandChain;
using ShapeSide = compute::GeometryEdge;

bool rejectLandName(const Land& land)
{
    return land.name.size() > 45 ||
           std::any_of(land.name.begin(), land.name.end(), [](QChar c) { return !c.isPrint() && !c.isSurrogate(); });
}

Error structuralError(const TurningProfile& profile, ShapeReason reason, const QString& surface = {},
                      ShapeSide edge = ShapeSide::None)
{
    switch (reason)
    {
    case ShapeReason::MissingOuter:
        return {"turning", "У детали нет наружного профиля."};
    case ShapeReason::DuplicateOrReservedSurface:
        return {"turning", "Повторяется обозначение поверхности."};
    case ShapeReason::IntermediateChamfer:
        return {surface, edgeLocation(profile, surface, edge == ShapeSide::Front) +
                         ": фаска промежуточного уступа требует отдельного контурного перехода. "
                         "Программа пока рассчитывает фаски на торцах детали и у входов в отверстие."};
    case ShapeReason::RejectedLandMetadata:
        return {surface, "Название участка должно занимать одну строку до 45 знаков."};
    case ShapeReason::InvalidDiameter:
    case ShapeReason::InvalidLength:
        return {surface, profile.label(surface) + ": проверьте размер и предельные отклонения."};
    case ShapeReason::NonPositiveSpan:
        return {surface, "Длина ступени должна быть положительной."};
    case ShapeReason::TotalOutOfRange:
        return {"turning", "Суммарная длина находится вне диапазона расчёта."};
    }
    throw std::logic_error("Unknown profile shape issue");
}

bool roundTripsShapeIds(const TurningProfile& original, const compute::ProfileGeometry& projected)
{
    if (QString::fromStdString(projected.derivedBoreId) != original.derivedBoreId)
        return false;
    const auto chain = [](const QVector<Land>& raw, const std::vector<compute::AxialLand>& native)
    {
        for (qsizetype i = 0; i < raw.size(); ++i)
            if (QString::fromStdString(native[static_cast<std::size_t>(i)].id) != raw[i].id)
                return false;
        return true;
    };
    return chain(original.outer, projected.outer) && chain(original.inner, projected.inner);
}

void validateShapeWithRawIds(const TurningProfile& pr, const compute::ProfileGeometry& geometry,
                             QSet<QString>& surfaces, QVector<Error>& errors)
{
    // JSON-normalized IDs use the native path. Internally constructed malformed UTF-16
    // must retain QString equality, especially when several keys map to the same UTF-8 replacement.
    errors += profileChamferProblems(pr);
    if (errors.isEmpty())
        errors += profileChamferProblems(pr, true);
    const auto report = [&](ShapeReason reason, const QString& where = {}, ShapeSide edge = ShapeSide::None)
    {
        errors.append(structuralError(pr, reason, where, edge));
    };
    for (const auto* chain : {&pr.outer, &pr.inner})
        for (const auto& land : *chain)
        {
            if (land.id.isEmpty() || land.id == "drill" || surfaces.contains(land.id))
                report(ShapeReason::DuplicateOrReservedSurface);
            surfaces.insert(land.id);
            if (&land != &chain->first() && land.frontChamfer.present())
                report(ShapeReason::IntermediateChamfer, land.id, ShapeSide::Front);
            if (&land != &chain->last() && land.backChamfer.present())
                report(ShapeReason::IntermediateChamfer, land.id, ShapeSide::Back);
            if (rejectLandName(land))
                report(ShapeReason::RejectedLandMetadata, land.id);
            if (!compute::profileSizeWithinRange({land.diameter.nominal, land.diameter.lower, land.diameter.upper}))
                report(ShapeReason::InvalidDiameter, land.id);
            if (!compute::profileSizeWithinRange({land.length.nominal, land.length.lower, land.length.upper}))
                report(ShapeReason::InvalidLength, land.id);
            if (!compute::profileSpanHasPositiveLength(pr.span(land.id)))
                report(ShapeReason::NonPositiveSpan, land.id);
        }
    if (!compute::profileTotalWithinRange(pr.total(true)))
        report(ShapeReason::TotalOutOfRange);
    compute::visitProfileToleranceIssues(geometry, !errors.isEmpty(),
        [&](const compute::GeometryIssue& issue) { errors.append(geometryError(pr, issue)); });
}

void validateShape(const TurningProfile& pr, QSet<QString>& surfaces, QVector<Error>& errors)
{
    const auto geometry = geometry_detail::axialProfile(pr);
    if (!roundTripsShapeIds(pr, geometry))
    {
        validateShapeWithRawIds(pr, geometry, surfaces, errors);
        return;
    }

    const auto landAt = [&](ShapeChain chain, std::size_t index) -> const Land&
    {
        return (chain == ShapeChain::Outer ? pr.outer : pr.inner).at(static_cast<qsizetype>(index));
    };
    QVector<Error> pendingChamfers;
    compute::visitProfileShapeIssues(geometry,
        [&](ShapeStage stage, const compute::ProfileShapeIssue& issue)
        {
            auto& destination = stage == ShapeStage::Inspection ? errors : pendingChamfers;
            if (const auto* frame = std::get_if<compute::GeometryIssue>(&issue))
                destination.append(geometryError(pr, *frame));
            else
            {
                const auto& shape = std::get<compute::ProfileShapeStructuralIssue>(issue);
                const auto where = shape.land ? landAt(shape.land->chain, shape.land->index).id : QString{};
                destination.append(structuralError(pr, shape.reason, where, shape.edge));
            }
        },
        [&](ShapeChain chain, std::size_t index)
        {
            const auto& land = landAt(chain, index);
            surfaces.insert(land.id); // Downstream route checks still consume original QString IDs.
            return rejectLandName(land);
        },
        [&](ShapeStage)
        {
            errors += pendingChamfers;
            pendingChamfers.clear();
        });
}
} // namespace

QVector<Error> profileChamferProblems(const TurningProfile& pr, bool calculated)
{
    QVector<Error> errors;
    compute::visitProfileChamferIssues(geometry_detail::axialProfile(pr), calculated,
        [&](const compute::GeometryIssue& issue) { errors.append(geometryError(pr, issue)); });
    return errors;
}
static QVector<Error> profileMetadataErrors(const Parameters& p)
{
    QVector<Error> errors;
    if (p.s("partName").trimmed().isEmpty() || p.s("partName").size() > 45)
        errors.append(Error{"partName", "Введите наименование детали до 45 знаков."});
    if (p.s("material").trimmed().isEmpty() || p.s("material").size() > 35)
        errors.append(Error{"material", "Введите материал до 35 знаков."});
    const auto valid = [](const QString& text) {
        return std::all_of(text.begin(), text.end(), [](QChar ch) { return ch.isPrint() || ch.isSurrogate(); });
    };
    for (const auto& f : schema()["cardFields"].toArray())
    {
        const auto field = f.toObject();
        const auto key = field["key"].toString();
        if (!valid(p.s(key)) || p.s(key).size() > field["maximum"].toInt())
            errors.append({key, "Реквизит карты слишком длинный или содержит управляющие символы."});
    }
    if (!valid(p.s("partName")) || !valid(p.s("material")))
        errors.append(Error{"partName", "Название и материал должны занимать одну строку."});
    return errors;
}

static Error formatShapeIssue(const TurningProfile& profile, const compute::ProfileShapeIssue& issue)
{
    if (const auto* geometry = std::get_if<compute::GeometryIssue>(&issue))
        return geometryError(profile, *geometry);
    const auto& shape = std::get<compute::ProfileShapeStructuralIssue>(issue);
    const auto surface = shape.land ?
        (shape.land->chain == ShapeChain::Outer ? profile.outer : profile.inner)
            .at(static_cast<qsizetype>(shape.land->index)).id : QString{};
    return structuralError(profile, shape.reason, surface, shape.edge);
}

std::optional<ProfileJob> prepareProfileJob(const Parameters& input)
{
    ProfileJob job;
    try
    {
        const auto raw = profileOf(input);
        const auto request = makeRawProfileInput(input, raw);
        if (!request)
            return std::nullopt;
        const auto metadata = profileMetadataErrors(input);
        job.prepared = compute::prepareProfile(*request, {
            [&](ShapeChain chain, std::size_t i) {
                return rejectLandName((chain == ShapeChain::Outer ? raw.outer : raw.inner).at(static_cast<qsizetype>(i)));
            },
            [&](std::size_t i) { return rejectProfileToolMetadata(raw, i); },
            !metadata.isEmpty()
        });
        if (job.prepared.normalized)
        {
            job.parameters = materializeProfileParameters(input, raw, job.prepared);
            job.stock = desktopProfileStock(job.prepared.normalized->stock);
        }
        const auto& parameters = job.parameters ? *job.parameters : input;
        const auto pr = job.parameters ? profileOf(parameters) : raw;
        for (std::size_t i = 0; i <= job.prepared.issues.size(); ++i)
        {
            if (job.prepared.afterParameterIssues && i == *job.prepared.afterParameterIssues)
                job.errors += metadata;
            if (i == job.prepared.issues.size())
                break;
            const auto& issue = job.prepared.issues[i];
            if (const auto* shape = std::get_if<compute::ProfileShapeIssue>(&issue))
                job.errors.append(formatShapeIssue(pr, *shape));
            else if (const auto* process = std::get_if<compute::ProfileProcessIssue>(&issue))
                job.errors.append(formatProfileProcessIssue(parameters, pr, job.stock, *process));
            else
            {
                const auto& fault = std::get<compute::ProfilePreparationFault>(issue);
                job.errors.append({fault.kind == compute::ProfilePreparationFaultKind::Route ? "route" : "turning",
                                   QString::fromStdString(fault.detail)});
            }
        }
    }
    catch (const std::length_error& e)
    {
        job.errors.append({"route", QString::fromUtf8(e.what())});
    }
    catch (const std::domain_error& e)
    {
        job.errors.append({"route", QString::fromUtf8(e.what())});
    }
    catch (const std::exception& e)
    {
        job.errors.append({"turning", QString::fromUtf8(e.what())});
    }
    return job;
}

QVector<Error> validateProfile(const Parameters& input, QVector<Plan>* plans)
{
    if (const auto job = prepareProfileJob(input))
    {
        if (job->errors.isEmpty() && job->prepared.ok() && plans)
        {
            plans->clear();
            for (const auto& plan : job->prepared.plans)
                plans->append(desktopPlan(plan));
        }
        return job->errors;
    }

    // Only for malformed, in-memory QString identities that cannot round-trip
    // through UTF-8. Physical geometry/stock/route still uses the native leaves.
    QVector<Error> errors;
    try
    {
        const auto p = resolveProfile(input);
        const auto pr = profileOf(p);
        if (pr.outer.isEmpty())
            return {{"turning", "У детали нет наружного профиля."}};
        QSet<QString> surfaces{"front", "back"};
        validateShape(pr, surfaces, errors);
        appendProfileProcessIssues(p, pr, errors, [&] { errors += profileMetadataErrors(p); });
        if (errors.isEmpty())
        {
            auto planned = profilePlans(p, profileCalculations(p, pr));
            if (plans)
                *plans = std::move(planned);
        }
    }
    catch (const std::length_error& e)
    {
        errors.append({"route", QString::fromUtf8(e.what())});
    }
    catch (const std::domain_error& e)
    {
        errors.append({"route", QString::fromUtf8(e.what())});
    }
    catch (const std::exception& e)
    {
        errors.append({"turning", QString::fromUtf8(e.what())});
    }
    return errors;
}

QStringList TurningProfile::boresUsing(const QString& toolId) const
{
    QSet<QString> assigned;
    for (const auto& cut : cuts)
        if (cut.usesTool(toolId))
            assigned.insert(cut.surface);
    QStringList result;
    for (const auto& bore : inner)
        if (assigned.contains(bore.id))
            result.append(bore.id);
    return result;
}

QString boringReplacementProblem(const Parameters& p, const QString& oldId, const ProfileTool& next, TurningProfile* updated)
{
    auto trial = profileOf(p);
    const auto affected = trial.boresUsing(oldId);
    if (affected.isEmpty() || !next.internal || next.id == oldId || next.id.isEmpty())
        return QStringLiteral("Выберите другую расточную оправку для этих отверстий.");
    if (!trial.tool(next.id))
        trial.tools.append(next);
    for (const auto& tool : trial.tools)
        if (tool.id != next.id && tool.number == next.number)
            return QString("Номер T%1 занят инструментом «%2». Выберите свободный номер.").arg(next.number).arg(tool.name);
    for (auto& cut : trial.cuts)
        if (affected.contains(cut.surface))
        {
            if (cut.tool == oldId)
                cut.tool = next.id;
            if (cut.finishTool == oldId)
                cut.finishTool = next.id;
        }
    auto candidate = p;
    candidate.set("turning", trial.json());
    // The validator uses the same resolved route, reach, overlap and jaw clearance as the generated program.
    for (const auto& error : validateProfile(candidate))
        if (error.toolId == next.id || affected.contains(error.field) || error.field == "route" || error.field == "turning")
            return error.message;
    if (updated)
        *updated = std::move(trial);
    return {};
}
} // namespace pf
