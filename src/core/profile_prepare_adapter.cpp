#include "profile_prepare_adapter.h"
#include "card_additions.h"
#include "profile_plan_adapter.h"
#include "profile_process_adapter.h"
#include "turning_profile.h"
#include <QRegularExpression>
#include <algorithm>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace pf
{
namespace
{
bool nativeIdentity(const QString& id)
{
    return QString::fromStdString(id.toStdString()) == id;
}

bool nativeIdentities(const TurningProfile& pr)
{
    if (!nativeIdentity(pr.derivedBoreId) || !nativeIdentity(pr.drilling.tool))
        return false;
    for (const auto* chain : {&pr.outer, &pr.inner})
        for (const auto& land : *chain)
            if (!nativeIdentity(land.id))
                return false;
    for (const auto& tool : pr.tools)
        if (!nativeIdentity(tool.id))
            return false;
    for (const auto& cut : pr.cuts)
        if (!nativeIdentity(cut.surface) || !nativeIdentity(cut.setup) ||
            !nativeIdentity(cut.tool) || !nativeIdentity(cut.finishTool))
            return false;
    return true;
}

compute::RawProfileGrade rawGrade(const QString& designation)
{
    if (designation.isEmpty())
        return {};
    static const QRegularExpression pattern("^(H|h|JS|js|IT)([6-9]|1[0-6])$");
    const auto match = pattern.match(designation);
    // Classify syntax without invoking tolerance arithmetic or failing here:
    // a closing bore's length designation must remain unevaluated.
    if (!match.hasMatch())
        return {std::nullopt, true};
    using Position = compute::TolerancePosition;
    const auto token = match.captured(1);
    const auto position = token == "H" ? Position::Hole
                          : token == "h" ? Position::Shaft
                          : token == "JS" ? Position::SymmetricHole
                          : token == "js" ? Position::SymmetricShaft
                                          : Position::Standard;
    return {compute::ProfileGrade{position, match.captured(2).toInt()}, false};
}

std::vector<compute::RawProfileLandGrades> rawGrades(const QVector<Land>& chain)
{
    std::vector<compute::RawProfileLandGrades> grades;
    grades.reserve(static_cast<std::size_t>(chain.size()));
    for (const auto& land : chain)
        grades.push_back({rawGrade(land.diameter.grade), rawGrade(land.length.grade)});
    return grades;
}

void copyProfileAliases(const TurningProfile& pr, compute::ProfilePlanModel& model)
{
    auto& labels = model.labels;
    const auto count = model.geometry.outer.size() + model.geometry.inner.size();
    labels.reserve(count + 2);
    const auto add = [&](const std::string& id, const QString& label)
    {
        if (!label.isEmpty())
            labels.emplace(id, label.toStdString());
    };
    add("front", pr.firstEndLeft ? pr.leftFaceName : pr.rightFaceName);
    add("back", pr.firstEndLeft ? pr.rightFaceName : pr.leftFaceName);

    std::unordered_set<std::string> seen;
    seen.reserve(count);
    for (const auto* chain : {&pr.outer, &pr.inner})
        for (const auto& land : *chain)
        {
            const auto id = land.id.toStdString();
            if (!id.empty() && id != "front" && id != "back" && id != "drill" && seen.insert(id).second)
                add(id, land.name);
        }
}

void copySize(ProfileSize& qt, const compute::SizeSpec& native)
{
    qt.nominal = native.nominal;
    qt.lower = native.lower;
    qt.upper = native.upper;
}

void copyResolvedChain(QVector<Land>& qt, const std::vector<compute::AxialLand>& native,
                       std::optional<std::size_t> closing = std::nullopt)
{
    if (static_cast<std::size_t>(qt.size()) != native.size())
        throw std::logic_error("Размерные цепочки не соответствуют исходному профилю.");
    for (std::size_t i = 0; i < native.size(); ++i)
    {
        auto& l = qt[static_cast<qsizetype>(i)];
        if (l.id.toStdString() != native[i].id)
            throw std::logic_error("Размеры участка не соответствуют исходному профилю.");
        copySize(l.diameter, native[i].diameter);
        copySize(l.length, native[i].length);
        if (closing == i)
            l.length.grade.clear();
    }
}

void copyResolvedCuts(TurningProfile& qt, const std::vector<compute::ProfilePlanCut>& native)
{
    if (static_cast<std::size_t>(qt.cuts.size()) != native.size())
        throw std::logic_error("Порядок переходов не соответствует исходным поверхностям.");
    std::unordered_map<std::string, std::vector<qsizetype>> bySurface;
    bySurface.reserve(native.size());
    for (qsizetype i = 0; i < qt.cuts.size(); ++i)
        bySurface[qt.cuts[i].surface.toStdString()].push_back(i);

    QVector<SurfaceCut> ordered;
    ordered.reserve(qt.cuts.size());
    for (const auto& cut : native)
    {
        const auto found = bySurface.find(cut.surface);
        if (found == bySurface.end() || found->second.empty())
            throw std::logic_error("Порядок переходов не соответствует исходным поверхностям.");
        auto& candidates = found->second;
        auto chosen = candidates.begin();
        if (candidates.size() > 1)
        {
            const auto same = std::ranges::find_if(candidates, [&](qsizetype index)
            {
                const auto old = makeProfilePlanCut(qt.cuts[index]);
                return old.tool == cut.tool && old.finishPass == cut.finishPass && old.depth == cut.depth &&
                       old.feed == cut.feed && old.finishFeed == cut.finishFeed && old.speed == cut.speed &&
                       old.finishTool == cut.finishTool && old.fixedRpm == cut.fixedRpm;
            });
            if (same != candidates.end())
                chosen = same;
        }
        // Keep all original QStrings and dormant settings; only setup and
        // position in the route are results of normalization.
        auto record = qt.cuts[*chosen];
        candidates.erase(chosen);
        if (record.setup.toStdString() != cut.setup)
            record.setup = QString::fromStdString(cut.setup);
        ordered.append(std::move(record));
    }
    qt.cuts = std::move(ordered);
}
} // namespace

std::optional<compute::RawProfileTurning> makeRawProfileInput(const Parameters& p, const TurningProfile& pr)
{
    if (!nativeIdentities(pr))
        return std::nullopt;

    compute::RawProfileTurning request;
    request.controller = p.s("controller").toStdString();
    const auto process = makeProfileProcessInput(p, request.controller);
    request.blank = process.blank;
    request.rpmMax = process.rpmMax;
    request.finishAllowance = process.finishAllowance;
    request.simulationBlank = p.b("simulationBlank");
    request.firstSetupId = operationNumber(p, "010").toStdString();
    request.secondSetupId = operationNumber(p, "020").toStdString();

    request.model = makeProfilePlanModel(pr);
    copyProfileAliases(pr, request.model);
    request.outerGrades = rawGrades(pr.outer);
    request.innerGrades = rawGrades(pr.inner);
    return request;
}

std::optional<compute::RawProfileTurning> makeRawProfileInput(const Parameters& p)
{
    return makeRawProfileInput(p, profileOf(p));
}

Parameters materializeProfileParameters(const Parameters& original, const TurningProfile& raw,
                                         const compute::ProfilePreparation& result)
{
    if (!result.normalized || !nativeIdentities(raw))
        throw std::logic_error("Не получен нормализованный профиль детали.");

    auto p = original;
    auto pr = raw;
    const auto& prepared = *result.normalized;
    const auto& geometry = prepared.model.geometry;
    if (pr.blind != geometry.blind || pr.firstEndLeft != geometry.firstEndLeft || pr.derivedBoreId.toStdString() != geometry.derivedBoreId)
        throw std::logic_error("Рабочий торец или замыкающая ступень не соответствуют исходному профилю.");
    copyResolvedChain(pr.outer, geometry.outer);
    copyResolvedChain(pr.inner, geometry.inner, compute::closingBoreIndex(geometry));
    copyResolvedCuts(pr, prepared.model.cuts);

    if (!pr.outer.isEmpty())
    {
        if (prepared.blank.autoStockDiameter)
            p.set("stockDiameter", prepared.blank.stockDiameter);
        if (prepared.blank.autoStockBore)
            p.set("stockBore", prepared.blank.stockBore);
    }
    p.set("turning", pr.json());
    if (!pr.outer.isEmpty())
    {
        p.set("blankLength", prepared.blank.blankLength);
        p.set("blankOverhang", prepared.blank.blankOverhang);
    }
    return p;
}
} // namespace pf
