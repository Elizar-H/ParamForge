#include "profile_prepare.h"
#include "profile_route.h"
#include <exception>
#include <stdexcept>
#include <utility>

namespace pf::compute
{
namespace
{
void fillProfileLabels(ProfilePlanModel& model)
{
    const auto ensure = [&](const std::string& id, std::string fallback) {
        const auto [it, inserted] = model.labels.try_emplace(id, fallback);
        if (!inserted && it->second.empty())
            it->second = std::move(fallback);
    };
    ensure("front", "Передний торец");
    ensure("back", "Задний торец");
    ensure("drill", "Осевое сверление");
    for (std::size_t i = 0; i < model.geometry.outer.size(); ++i)
    {
        const auto& id = model.geometry.outer[i].id;
        if (const auto label = model.labels.find(id); label != model.labels.end() && !label->second.empty())
            continue;
        ensure(id, (externalGroove(model.geometry, id) ? "Канавка " : "Шейка ") + std::to_string(i + 1));
    }
    for (std::size_t i = 0; i < model.geometry.inner.size(); ++i)
        ensure(model.geometry.inner[i].id, "Отверстие " + std::to_string(i + 1));
}
} // namespace
ProfilePreparation prepareProfile(const RawProfileTurning& raw, const ProfilePreparationMetadata& metadata)
{
    ProfilePreparation result;
    auto fail = [&](ProfilePreparationFaultKind kind, const std::exception& error) {
        result.issues.emplace_back(ProfilePreparationFault{kind, error.what()});
    };
    try
    {
        constexpr std::size_t maxRows = 256; // Same bound as an archived raw profile.
        const auto count = [](std::size_t value, std::string_view chain) {
            if (value > maxRows)
                throw std::invalid_argument("Повреждён список профиля " + std::string(chain));
        };
        count(raw.model.geometry.outer.size(), "outer");
        count(raw.model.geometry.inner.size(), "inner");
        count(raw.model.tools.size(), "tools");
        count(raw.model.cuts.size(), "cuts");
        auto model = raw.model;
        resolveProfileDimensions(model.geometry, [&](ProfileLandChain chain, std::size_t index, ProfileSizeSlot slot) {
            const auto& grades = chain == ProfileLandChain::Outer ? raw.outerGrades : raw.innerGrades;
            if (grades.empty())
                return std::optional<ProfileGrade>{};
            if (index >= grades.size())
                throw std::invalid_argument("Не заданы допуски указанного участка.");
            const auto& grade = grades[index][slot == ProfileSizeSlot::Diameter ? 0u : 1u];
            if (grade.malformed)
                throw std::invalid_argument("Недопустимое обозначение допуска для выбранного размера.");
            return grade.setting;
        });
        result.normalized = resolveProfileBlank(std::move(model), raw.blank);
        const auto& shaped = result.normalized->model;
        const auto& stock = result.normalized->stock;
        std::vector<ProfileShapeIssue> pendingChamfers;
        visitProfileShapeIssues(shaped.geometry, [&](ProfileShapeStage step, const ProfileShapeIssue& issue) {
            if (step == ProfileShapeStage::Inspection)
                result.issues.emplace_back(issue);
            else
                pendingChamfers.push_back(issue);
        }, metadata.rejectedLand, [&](ProfileShapeStage) {
            for (auto& issue : pendingChamfers)
                result.issues.emplace_back(std::move(issue));
            pendingChamfers.clear();
        });
        if (shaped.geometry.outer.empty())
            return result;
        if (raw.controller == "axioma")
            result.controller = Controller::AxiomaControl;
        else if (raw.controller == "sinumerik840dsl")
            result.controller = Controller::Sinumerik840Dsl;
        const ProfileProcessInput input{result.normalized->blank, raw.controller, raw.rpmMax, raw.finishAllowance};
        const auto report = [&](const ProfileProcessIssue& issue) { result.issues.emplace_back(issue); };
        visitProfileParameterIssues(shaped, input, report);
        result.afterParameterIssues = result.issues.size();
        visitProfileSpeedLimitIssues(input, report);
        visitProfileStockIssues(shaped, input, stock, report);
        visitProfileToolIssues(shaped, input, report, metadata.rejectedTool);
        auto split = visitProfileRouteIssues(shaped, input, stock, report);
        if (!result.issues.empty() || !result.controller || metadata.blockPlanning)
            return result;

        const auto& blank = result.normalized->blank;
        ProfilePlanInput recipe{
            .model = shaped, .stock = stock, .split = std::move(split),
            .firstSetupId = raw.firstSetupId, .secondSetupId = raw.secondSetupId,
            .stockDiameter = blank.stockDiameter, .stockBore = blank.stockBore,
            .trimAllowance = blank.trimAllowance, .frontFacingAllowance = blank.frontFacingAllowance,
            .clearanceX = blank.clearanceX, .clearanceZ = blank.clearanceZ, .finishAllowance = raw.finishAllowance,
            .rpmMax = raw.rpmMax, .simulationBlank = raw.simulationBlank,
        };
        fillProfileLabels(recipe.model);
        expandBoreSplits(recipe.model, recipe.split);
        result.plans = planProfile(recipe);
        result.recipe = std::move(recipe);
    }
    catch (const std::length_error& error)
    {
        fail(ProfilePreparationFaultKind::Route, error);
    }
    catch (const std::domain_error& error)
    {
        fail(ProfilePreparationFaultKind::Route, error);
    }
    catch (const std::exception& error)
    {
        fail(ProfilePreparationFaultKind::Profile, error);
    }
    return result;
}

RawProfileGeneration generateProfile(const RawProfileTurning& raw, std::string legacyHeading,
                                     const ProfilePreparationMetadata& metadata)
{
    RawProfileGeneration result{prepareProfile(raw, metadata), {}};
    if (result.preparation.ok())
        result.generation = completePrepared({*result.preparation.controller, std::move(legacyHeading),
                                               *result.preparation.recipe}, result.preparation.plans);
    return result;
}
} // namespace pf::compute
