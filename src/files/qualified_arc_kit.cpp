#include "qualified_arc_kit.h"
#include "qualified_arc_cards.h"
#include "step_import.h"
#include "compute/qualified_arc_clearance.h"
#include "compute/qualified_arc_identity.h"
#include "compute/qualified_arc_verify.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <array>
#include <numbers>
#include <stdexcept>
#include <utility>
#ifdef Q_OS_WIN
#include <Windows.h>
#include <io.h>
#endif

namespace pf
{
namespace q = compute::qualified_job;
namespace
{
void require(bool condition, const char* error)
{
    if (!condition)
        throw std::runtime_error(error);
}
void writeChecked(const QString& path, const QByteArray& content)
{
    require(!content.isEmpty(), "Offline arc qualification artifact is empty.");
    QFile file(path);
    require(file.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
            file.write(content) == content.size() && file.flush(), "Could not stage a qualification artifact.");
#ifdef Q_OS_WIN
    const auto handle = _get_osfhandle(file.handle());
    require(handle != -1 && ::FlushFileBuffers(reinterpret_cast<HANDLE>(handle)),
            "Could not flush a staged qualification artifact.");
#endif
    file.close();
    require(file.error() == QFileDevice::NoError && file.open(QIODevice::ReadOnly) && file.readAll() == content &&
            file.error() == QFileDevice::NoError, "Staged qualification artifact differs after readback.");
}
} // namespace

QByteArray offlineArcEvidenceBytes(const q::ArcPlanningInput& input)
{
    QByteArray bytes;
    const auto field = [&](const QByteArray& value) { bytes += QByteArray::number(value.size()) + ":" + value; };
    const auto literal = [&](const std::string& value) { field(QByteArray::fromStdString(value)); };
    const auto number = [&](auto value) { field(QByteArray::fromStdString(std::to_string(value))); };
    const auto box = [&](q::Bounds b) { number(b.minZ); number(b.maxZ); number(b.minR); number(b.maxR); };
    const auto point = [&](compute::XzTickPoint p) { number(p.z); number(p.r); };
    const auto optionalPoint = [&](auto p) { number(p.has_value()); if (p) point(*p); };
    const auto optionalBox = [&](auto b) { number(b.has_value()); if (b) box(*b); };
    field("PF-QARC-FIXTURE-EVIDENCE-1");
    field("OFFLINE ENGINEERING FIXTURE; NOMINAL CAD USED AS AIM; NO MACHINE QUALIFICATION");
    number(static_cast<unsigned>(input.controller));
    literal(input.sourceSha256); literal(input.qualificationId); literal(input.outerEdgeId);
    number(input.leadBefore); number(input.leadAfter);
    number(static_cast<unsigned>(input.stock.preparation)); number(static_cast<unsigned>(input.stock.handling));
    number(input.stock.normalAllowance); number(input.stock.coatedBefore); number(input.stock.coatedAfter);
    number(input.stock.rearTail);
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
    }
    return bytes;
}

OfflineArcQualification::OfflineArcQualification(q::Plan plan) : prepared(std::move(plan)) {}

OfflineArcQualification certifyOfflineArcQualification(const QByteArray& sourceStep, const QByteArray& explicitEvidence,
    const q::ArcPlanningInput& input)
{
    namespace c = compute;
    const auto digest = [](const QByteArray& bytes) {
        return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().toStdString();
    };
    require(!sourceStep.isEmpty() && digest(sourceStep) == input.sourceSha256 &&
            explicitEvidence == offlineArcEvidenceBytes(input) && digest(explicitEvidence) == input.evidenceSha256,
            "Explicit source or physical setup evidence is missing or stale.");
    const auto inspected = inspectAnalyticStepSource(sourceStep);
    require(inspected.analyticProfile.has_value(), "Qualified analytic STEP shape unavailable.");
    const auto& nominal = *inspected.analyticProfile;
    const auto outer = nominal.outer();
    const auto* arc = outer.size() == 4 ? std::get_if<c::MeridianArc>(&outer[1].curve) : nullptr;
    require(nominal.length() == 70. && arc && arc->from == c::Point{-32.5, 18.} &&
            arc->to == c::Point{-34., 19.5} && arc->center == c::Point{-32.5, 19.5} &&
            arc->signedSweepRadians == -std::numbers::pi / 2.,
            "This physical proof is scoped to the explicit L70/R1.5 reference shape.");
    auto aim = c::makeMeridianProfile({nominal.length(), c::MeridianProfileRole::Aim,
        {nominal.vertices().begin(), nominal.vertices().end()}, {outer.begin(), outer.end()}, {},
        nominal.frontFace(), nominal.backFace(), nominal.axis()});
    require(aim.profile.has_value(), "Could not reconstruct the declared immutable aim.");
    auto planning = q::planOfflineQualifiedArc(*aim.profile, input);
    if (!planning.plan)
        throw std::runtime_error("The declared physical job did not plan: " +
            std::to_string(planning.issue ? static_cast<unsigned>(planning.issue->code) : 0u));
    const auto clearance = q::verifyOfflineArcClearance(planning.plan->setups, q::fixedOfflineArcClearanceFixture(input));
    if (!clearance)
        throw std::runtime_error("Independent continuous clearance refused the planned job: " +
            std::to_string(static_cast<unsigned>(clearance.failure->reason)));
    return OfflineArcQualification(std::move(*planning.plan));
}

PublishedQualificationKit publishOfflineArcQualification(
    const QString& qaParent, const OfflineArcQualification& qualification, const q::Programs& programs,
    std::stop_token stop, std::optional<std::size_t> faultBeforeFile)
{
#ifndef Q_OS_WIN
    (void)qaParent; (void)qualification; (void)programs; (void)stop; (void)faultBeforeFile;
    throw std::runtime_error("The offline kit test has only a Windows no-replace publication primitive.");
#else
    const auto& plan = qualification.plan();
    require(!stop.stop_requested(), "Offline qualification publication cancelled.");
    const auto verified = q::verify(plan, programs);
    require(verified && q::hasQualificationIdentity(plan) &&
            verified.moves[0] == plan.setups[0].moves && verified.moves[1] == plan.setups[1].moves,
            "Both complete programs must verify independently before publication.");
    require(!stop.stop_requested(), "Offline qualification publication cancelled.");
    require(programs.revision.size() == 16, "Invalid offline NC revision.");

    const QDir base(qaParent);
    require(QFileInfo(qaParent).isAbsolute() && base.exists(), "Offline qualification needs an explicit QA directory.");
    const auto name = "offline-arc-" + QString::fromStdString(programs.revision);
    const auto finalPath = base.absoluteFilePath(name);
    require(!QFileInfo::exists(finalPath) && !QFileInfo(finalPath).isSymLink(),
            "Offline qualification kit already exists.");
    auto cards = qualificationCards(plan, programs, verified);
    const bool ax = plan.controller == compute::XzArcContract::Axioma67014RelativeIK;
    const QString suffix = ax ? ".nc" : ".MPF";
    const std::array names{QStringLiteral("010") + suffix, QStringLiteral("020") + suffix,
                           QStringLiteral("МК.docx"), QStringLiteral("ОК.docx")};
    const std::array artifacts{QByteArray::fromStdString(programs.text[0]), QByteArray::fromStdString(programs.text[1]),
                               std::move(cards[0]), std::move(cards[1])};
    QTemporaryDir staging(base.absoluteFilePath(".pfqa-arc-kit-XXXXXX"));
    require(staging.isValid(), "Could not create an unpublished sibling staging directory.");
    PublishedQualificationKit output{finalPath, {}};
    for (std::size_t i = 0; i != names.size(); ++i)
    {
        require(!stop.stop_requested(), "Offline qualification publication cancelled.");
        require(faultBeforeFile != i, "Injected offline artifact write failure.");
        writeChecked(QDir(staging.path()).absoluteFilePath(names[i]), artifacts[i]);
        output.files.append(QDir(finalPath).absoluteFilePath(names[i]));
    }
    require(!stop.stop_requested(), "Offline qualification publication cancelled.");
    // Both directories are siblings, no COPY_ALLOWED/REPLACE_EXISTING.
    // Every file is present and read back before the namespace change.
    const auto from = QDir::toNativeSeparators(staging.path()).toStdWString();
    const auto to = QDir::toNativeSeparators(finalPath).toStdWString();
    require(::MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH),
            "Could not publish the whole offline qualification kit without replacement.");
    staging.setAutoRemove(false);
    return output;
#endif
}
} // namespace pf
