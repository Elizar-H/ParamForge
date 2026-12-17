#include "profile_plan_adapter.h"
#include "card_additions.h"
#include "compute/profile_preparation.h"
#include "geometry.h"
#include "turning_profile.h"

namespace pf
{
namespace
{
void copyProfileTooling(compute::ProfilePlanModel& result, const TurningProfile& profile)
{
    result.tools.reserve(static_cast<std::size_t>(profile.tools.size()));
    for (const auto& tool : profile.tools)
        result.tools.push_back(makeProfilePlanTool(tool));
    const auto& drill = profile.drilling;
    result.drilling = {drill.tool.toStdString(), drill.feed, drill.rpm, drill.speed};
}

compute::ProfilePlanInput profileReleaseFields(const Parameters& p, const Calculations& c)
{
    return {
        .model = {},
        .stock = makeProfileStock(c),
        .split = {},
        .firstSetupId = operationNumber(p, "010").toStdString(),
        .secondSetupId = operationNumber(p, "020").toStdString(),
        .stockDiameter = p.n("stockDiameter"),
        .stockBore = p.n("stockBore"),
        .trimAllowance = p.n("trimAllowance"),
        .frontFacingAllowance = p.n("frontFacingAllowance"),
        .clearanceX = p.n("clearanceX"),
        .clearanceZ = p.n("clearanceZ"),
        .rpmMax = p.n("rpmMax"),
        .simulationBlank = p.b("simulationBlank"),
    };
}
} // namespace

compute::ProfilePlanTool makeProfilePlanTool(const ProfileTool& t)
{
    std::optional<compute::ProfileDrillPoint> drill;
    if (t.drill)
        drill = compute::ProfileDrillPoint{t.drill->diameter, t.drill->angle};
    return {t.id.toStdString(), t.name.toStdString(), t.internal, t.number, t.corrector,
            t.minBore, t.reach, t.noseRadius, t.grooveWidth, drill};
}

compute::ProfilePlanCut makeProfilePlanCut(const SurfaceCut& cut)
{
    return {cut.surface.toStdString(), cut.setup.toStdString(), cut.tool.toStdString(),
            cut.finishPass, cut.depth, cut.feed, cut.finishFeed, cut.speed, cut.finishTool.toStdString(), cut.fixedRpm};
}

compute::ProfilePlanModel makeProfilePlanModel(const TurningProfile& pr, bool includeLabels)
{
    compute::ProfilePlanModel model;
    model.geometry = geometry_detail::axialProfile(pr);
    copyProfileTooling(model, pr);
    model.cuts.reserve(static_cast<std::size_t>(pr.cuts.size()));
    for (const auto& cut : pr.cuts)
        model.cuts.push_back(makeProfilePlanCut(cut));

    if (includeLabels)
    {
        model.labels.reserve(model.geometry.outer.size() + model.geometry.inner.size() + 3);
        const auto addLabel = [&](const QString& id) { model.labels.emplace(id.toStdString(), pr.label(id).toStdString()); };
        for (const auto id : {"front", "back", "drill"})
            addLabel(QString::fromLatin1(id));
        for (const auto* chain : {&pr.outer, &pr.inner})
            for (const auto& land : *chain)
                addLabel(land.id);
    }
    return model;
}

compute::ProfileSetup makeProfileStock(const Calculations& c)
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

Calculations desktopProfileStock(const compute::ProfileSetup& c)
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
        .firstGripLand = static_cast<qsizetype>(c.firstGripLand),
        .lastGripLand = static_cast<qsizetype>(c.lastGripLand),
        .softJawPocketDiameter = c.softJawPocketDiameter,
        .softJawPocketDepth = c.softJawPocketDepth,
        .targetBodyDiameter = c.targetBodyDiameter,
    };
}

compute::ProfilePlanInput makeProfilePlanInput(const Parameters& p, const Calculations& c)
{
    const auto pr = profileOf(p);
    const auto split = splitBores(pr, p, c);
    auto input = profileReleaseFields(p, c);
    input.model = makeProfilePlanModel(pr, true);
    input.finishAllowance = p.n("finishAllowance");

    input.split.reserve(static_cast<std::size_t>(split.size()));
    for (auto it = split.cbegin(); it != split.cend(); ++it)
        input.split.emplace(it.key().toStdString(), compute::ProfileSplitBore{it->frontDepth, it->backDepth, it->overlap});
    compute::expandBoreSplits(input.model, input.split);
    return input;
}

compute::ProfilePlanInput makeProfileReleaseInput(const Parameters& p, const Calculations& c)
{
    // The profile is already validated. Reuse the existing tooling decoder on
    // a local slice without any geometry or route to parse, order or resolve.
    const auto profile = p.json().value("turning").toObject();
    QJsonObject tooling{{"outer", QJsonArray{}}, {"inner", QJsonArray{}}, {"cuts", QJsonArray{}},
                        {"tools", profile.value("tools")}};
    if (profile.contains("drilling"))
        tooling.insert("drilling", profile.value("drilling"));
    auto input = profileReleaseFields(p, c);
    copyProfileTooling(input.model, TurningProfile::fromJson(tooling));
    return input;
}
} // namespace pf
