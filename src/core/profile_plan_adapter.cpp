#include "profile_plan_adapter.h"
#include "card_additions.h"
#include "geometry.h"
#include "turning_profile.h"

namespace pf
{
namespace
{
compute::ProfileSetup nativeProfileStock(const Calculations& c)
{
    return {
        .stockLength = c.stockLength,
        .cutLength = c.cutLength,
        .clearOut = c.clearOut,
        .clearIn = c.clearIn,
        .boreEntryDiameter = c.boreEntryDiameter,
        .drillDepth = c.drillDepth,
        .targetBoreDiameter = c.targetBoreDiameter,
        .targetFlangeDiameter = c.targetFlangeDiameter,
        .targetLength = c.targetLength,
        .cutoffWidth = c.cutoffWidth,
        .partingFrontZ = c.partingFrontZ,
        .partingBackZ = c.partingBackZ,
        .jawsFrontZ = c.jawsFrontZ,
        .rawStockLength = c.rawStockLength,
        .stockOverhang = c.stockOverhang,
        .gripLength = c.gripLength,
        .chuckClearance = c.chuckClearance,
        .secondClampStart = c.secondClampStart,
        .secondClampEnd = c.secondClampEnd,
        .availableSecondGrip = c.availableSecondGrip,
        .firstGripLand = static_cast<std::ptrdiff_t>(c.firstGripLand),
        .lastGripLand = static_cast<std::ptrdiff_t>(c.lastGripLand),
        .softJawPocketDiameter = c.softJawPocketDiameter,
        .softJawPocketDepth = c.softJawPocketDepth,
        .targetBodyDiameter = c.targetBodyDiameter,
    };
}
} // namespace

compute::ProfilePlanInput makeProfilePlanInput(const Parameters& p, const Calculations& c)
{
    auto pr = profileOf(p);
    const auto split = splitBores(pr, p, c);
    if (!split.isEmpty())
    {
        const auto assigned = pr.cuts;
        for (auto cut : assigned)
            if (split.contains(cut.surface))
            {
                cut.setup = cut.setup == "010" ? "020" : "010";
                pr.cuts.append(cut);
            }
        pr.orderCuts();
    }

    compute::ProfilePlanInput input;
    auto& model = input.model;
    model.geometry = geometry_detail::axialProfile(pr);
    model.tools.reserve(static_cast<std::size_t>(pr.tools.size()));
    for (const auto& t : pr.tools)
    {
        std::optional<compute::ProfileDrillPoint> drill;
        if (t.drill)
            drill = compute::ProfileDrillPoint{t.drill->diameter, t.drill->angle};
        model.tools.push_back({t.id.toStdString(), t.name.toStdString(), t.internal, t.number, t.corrector,
                               t.minBore, t.reach, t.noseRadius, t.grooveWidth, drill});
    }
    model.cuts.reserve(static_cast<std::size_t>(pr.cuts.size()));
    for (const auto& cut : pr.cuts)
    {
        model.cuts.push_back({cut.surface.toStdString(), cut.setup.toStdString(), cut.tool.toStdString(),
                              cut.finishPass, cut.depth, cut.feed, cut.finishFeed, cut.speed,
                              cut.finishTool.toStdString(), cut.fixedRpm});
        // Evaluate this against the expanded route, not the pre-expansion assignments.
        if (pr.continuesToPartingPlane(cut))
            model.toPartingFromFirst.push_back(model.cuts.back().surface);
    }
    model.drilling = {pr.drilling.tool.toStdString(), pr.drilling.feed, pr.drilling.rpm, pr.drilling.speed};
    model.labels.reserve(model.geometry.outer.size() + model.geometry.inner.size() + 3);
    const auto addLabel = [&](const QString& id) { model.labels.emplace(id.toStdString(), pr.label(id).toStdString()); };
    for (const auto id : {"front", "back", "drill"})
        addLabel(QString::fromLatin1(id));
    for (const auto* chain : {&pr.outer, &pr.inner})
        for (const auto& land : *chain)
            addLabel(land.id);

    input.split.reserve(static_cast<std::size_t>(split.size()));
    for (auto it = split.cbegin(); it != split.cend(); ++it)
        input.split.emplace(it.key().toStdString(), compute::ProfileSplitBore{it->frontDepth, it->backDepth, it->overlap});
    input.stock = nativeProfileStock(c);
    input.firstSetupId = operationNumber(p, "010").toStdString();
    input.secondSetupId = operationNumber(p, "020").toStdString();
    input.stockDiameter = p.n("stockDiameter");
    input.stockBore = p.n("stockBore");
    input.trimAllowance = p.n("trimAllowance");
    input.frontFacingAllowance = p.n("frontFacingAllowance");
    input.clearanceX = p.n("clearanceX");
    input.clearanceZ = p.n("clearanceZ");
    input.finishAllowance = p.n("finishAllowance");
    input.rpmMax = p.n("rpmMax");
    input.simulationBlank = p.b("simulationBlank");
    return input;
}
} // namespace pf
