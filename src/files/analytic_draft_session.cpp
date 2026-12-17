#include "analytic_draft_session.h"
#include "compute/meridian_fillet_edit.h"
#include "part_file.h"
#include <algorithm>
#include <string_view>
#include <utility>

namespace pf
{
namespace
{
const compute::MeridianProfile& fullNominal(const StepGeometryError& source)
{
    const auto& profile = source.analyticProfile;
    if (source.analyticSourceStep.isEmpty() || source.analyticSourceStep.size() > maximumStepBytes ||
        !profile || profile->role() != compute::MeridianProfileRole::Nominal ||
        profile->capability() != compute::MeridianProfileCapability::CertifiedMonotoneSection ||
        std::ranges::count_if(profile->outer(), [](const auto& edge) {
            return std::holds_alternative<compute::MeridianArc>(edge.curve);
        }) != 1)
        throw std::runtime_error("Для обработки нужен полный аналитический номинал из исходного STEP.");
    return *profile;
}

bool sameNominal(const compute::MeridianProfile& a, const compute::MeridianProfile& b)
{
    const auto edgeEqual = [](const compute::MeridianEdge& x, const compute::MeridianEdge& y) {
        return x.id == y.id && x.featureId == y.featureId && x.fromVertexId == y.fromVertexId &&
               x.toVertexId == y.toVertexId && x.role == y.role && x.curve == y.curve;
    };
    const auto optionalEdgeEqual = [&](const auto& x, const auto& y) {
        return x.has_value() == y.has_value() && (!x || edgeEqual(*x, *y));
    };
    return a.role() == b.role() && a.capability() == b.capability() && a.length() == b.length() &&
           std::ranges::equal(a.vertices(), b.vertices(), [](const auto& x, const auto& y) {
               return x.id == y.id && x.point == y.point;
           }) &&
           std::ranges::equal(a.outer(), b.outer(), edgeEqual) &&
           std::ranges::equal(a.inner(), b.inner(), edgeEqual) &&
           optionalEdgeEqual(a.frontFace(), b.frontFace()) &&
           optionalEdgeEqual(a.backFace(), b.backFace()) && optionalEdgeEqual(a.axis(), b.axis());
}

compute::MeridianProfile replayFillet(const compute::MeridianProfile& source, std::string_view filletId,
                                     double radiusMm)
{
    auto edited = compute::trialMeridianFilletRadius(source, filletId, radiusMm);
    if (!edited.profile)
        throw std::runtime_error("Не удалось восстановить скругление эскиза из исходного STEP.");
    return std::move(*edited.profile);
}
} // namespace

VerifiedAnalyticDraft verifyAnalyticDraft(AnalyticDraftFile file, std::stop_token stop)
{
    auto source = inspectAnalyticStepSource(file.sourceStep, stop);
    auto edited = replayFillet(*source.analyticProfile, file.filletId, file.radiusMm);
    return {std::move(file), std::move(source), std::move(edited)};
}

VerifiedAnalyticDraft readVerifiedAnalyticDraft(const QString& path, std::stop_token stop)
{
    return verifyAnalyticDraft(readAnalyticDraftFile(path, stop), stop);
}

void saveVerifiedAnalyticDraftCopy(const QString& path, const AnalyticDraftFile& draft, std::stop_token stop)
{
    const auto verified = verifyAnalyticDraft(draft, stop);
    writeAnalyticDraftCopy(path, verified.file, stop);
}

AnalyticMachiningGeometry::AnalyticMachiningGeometry(QByteArray source, compute::MeridianProfile nominal)
    : bytes(std::move(source)), original(std::move(nominal))
{
}

AnalyticMachiningGeometry AnalyticMachiningGeometry::fromFullStep(const StepGeometryError& source)
{
    const auto& nominal = fullNominal(source);
    // Even a raw-data QByteArray cannot outlive or mutate this source snapshot.
    return {QByteArray(source.analyticSourceStep.constData(), source.analyticSourceStep.size()), nominal};
}

AnalyticMachiningGeometry AnalyticMachiningGeometry::fromVerifiedDraft(const VerifiedAnalyticDraft& draft)
{
    auto source = fromFullStep(draft.source);
    if (source.sourceStep() != draft.file.sourceStep)
        throw std::runtime_error("Исходный STEP не совпадает с файлом аналитического черновика.");
    auto result = source.withFilletEdit(draft.file.filletId, draft.file.radiusMm);
    if (!sameNominal(result.nominal(), draft.edited))
        throw std::runtime_error("Скругление не соответствует проверенному аналитическому черновику.");
    return result;
}

AnalyticMachiningGeometry AnalyticMachiningGeometry::withFilletEdit(std::string filletId, double radiusMm) const
{
    auto effective = replayFillet(original, filletId, radiusMm);
    auto result = *this;
    result.edit = FilletEdit{std::move(filletId), radiusMm};
    result.edited = std::move(effective);
    return result;
}

compute::MeridianProfile AnalyticMachiningGeometry::replayNominal(std::stop_token stop) const
{
    const auto source = inspectAnalyticStepSource(bytes, stop);
    const auto& reopened = fullNominal(source);
    if (!sameNominal(reopened, original))
        throw std::runtime_error("Аналитический профиль больше не совпадает с исходным STEP.");
    auto effective = edit ? replayFillet(reopened, edit->filletId, edit->radiusMm) : reopened;
    if (stop.stop_requested())
        throw std::runtime_error("Проверка аналитического профиля отменена.");
    if (!sameNominal(effective, nominal()))
        throw std::runtime_error("Повторная проверка не восстановила текущий аналитический профиль.");
    return effective;
}
} // namespace pf
