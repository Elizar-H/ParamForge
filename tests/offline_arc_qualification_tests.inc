#include "compute/qualified_arc_post.h"
#include "compute/qualified_arc_verify.h"
#include "files/qualified_arc_kit.h"
#include <future>
#include <latch>
#include <numbers>

namespace
{
namespace qaArc = pf::compute::qualified_job;

QByteArray qualificationSha(const QByteArray& bytes)
{
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}

qaArc::ArcPlanningInput qualificationEvidence(pf::compute::XzArcContract controller, const QByteArray& sourceSha)
{
    namespace c = pf::compute;
    namespace q = qaArc;
    q::ArcPlanningInput input;
    input.controller = controller;
    input.sourceSha256 = sourceSha.toStdString();
    input.qualificationId = "offline-civilian-shaft-l70-r15";
    input.outerEdgeId = "cad.fillet.1";
    input.leadBefore = 20'000;
    input.leadAfter = 40'000;
    // All physical fields are exact 1/20000 mm. These are specified offline
    // premises, not measured machine data and not defaults for any user file.
    input.stock = {q::ArcStockPreparation::LocalizedNormalShellAndRearTail, q::ArcHandling::ManualPartAndTurnOverWithRearTail,
        2'000, 10'000, 30'000, 4'000};
    const auto setup = [](bool front)
    {
        q::ArcSetupEvidence s;
        s.datum = front ? q::ArcSetupDatum::FrontAimAtZZero : q::ArcSetupDatum::ReflectedRearAimAtZZero;
        s.park = s.knownStart = c::XzTickPoint{100'000, 800'000};
        s.travel = {-1'500'000, 200'000, 0, 900'000};
        s.clearEnvelope = q::Bounds{-1'500'000, 200'000, front ? 0 : -20'000, 900'000};
        s.jawFrontZ = front ? -890'000 : -900'000;
        s.gripLength = s.minimumGrip = 500'000;
        s.gripRadius = front ? 540'000 : 360'000;
        s.clearance = 3'000;
        s.tool = {front ? "synthetic-od-t2" : "synthetic-facing-t4", front ? 2 : 4, 1, front ? 1000 : 800, 1500,
            front ? 2000 : 1500, 2500, 6000, 10000,
            front ? q::ArcNoseSector::OdSouthWest210Degrees : q::ArcNoseSector::FacingNegativeZHalf,
            c::XzTickPoint{-10000, front ? -10000 : 0}, q::Bounds{20000, 60000, 20000, 60000}};
        return s;
    };
    input.front = setup(true);
    input.rear = setup(false);
    return input;
}

QByteArray stampedEvidence(qaArc::ArcPlanningInput& input)
{
    const auto bytes = pf::offlineArcEvidenceBytes(input);
    input.evidenceSha256 = qualificationSha(bytes).toStdString();
    return bytes;
}
} // namespace

void CoreTests::offlineArcQualificationPublishesWholeVerifiedKit()
{
    namespace c = pf::compute;
    namespace q = qaArc;
    const QByteArray sha("dba3817a6cfa19bd510143e3d4093c6651008c993e31ce31bb53104bafb6d1d4");
    const auto fixture = QFINDTESTDATA("fixtures/analytic/shaft-r15-qualification.step");
    QVERIFY(!fixture.isEmpty());
    QFile sourceFile(fixture);
    QVERIFY(sourceFile.open(QIODevice::ReadOnly));
    const auto source = sourceFile.readAll();
    sourceFile.close();
    QCOMPARE(qualificationSha(source), sha);
    const auto cad = pf::inspectAnalyticStepSource(source);
    QVERIFY(cad.analyticProfile && cad.analyticPreview);
    QVERIFY(std::abs(c::meridianVolume(*cad.analyticProfile) -
        std::numbers::pi * (37346.625 - 21.9375 * std::numbers::pi)) < 1.e-7);
    // The automatic raw-stock job must not manufacture a pre-turned qualification receipt.
    const auto ordinary = pf::generate(pf::importStep(fixture));
    QVERIFY(ordinary.ok() && !ordinary.project->analyticMachining);
    QVERIFY(ordinary.project->programs.front().text.contains(" K0 "));

    const auto artifactParent = qEnvironmentVariable("PARAMFORGE_RETAIN_OFFLINE_QA");
    QTemporaryDir temp(artifactParent.isEmpty() ? QDir::temp().filePath("offline-arc-XXXXXX") :
        QDir(artifactParent).filePath("offline-arc-XXXXXX"));
    QVERIFY(temp.isValid());
    const QDir base(temp.path());
    const auto noArtifacts = [&](const QDir& dir) { return dir.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty(); };
    const auto read = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    };
    auto blank = qualificationEvidence(c::XzArcContract::Axioma67014RelativeIK, sha);
    const auto sealed = stampedEvidence(blank);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::certifyOfflineArcQualification(source, QByteArray{}, blank));
    auto staleEvidence = blank;
    ++staleEvidence.front.tool.holderFromCenter->maxR;
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::certifyOfflineArcQualification(source, sealed, staleEvidence));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::certifyOfflineArcQualification(source + 'x', sealed, blank));
    auto failedRear = blank;
    failedRear.rear.datum = q::ArcSetupDatum::Undeclared;
    const auto failedRearEvidence = stampedEvidence(failedRear);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::certifyOfflineArcQualification(source, failedRearEvidence, failedRear));
    auto wrongStock = blank;
    wrongStock.stock.coatedAfter += 10000;
    const auto wrongStockEvidence = stampedEvidence(wrongStock);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::certifyOfflineArcQualification(source, wrongStockEvidence, wrongStock));
    QVERIFY(noArtifacts(base));

    for (const auto contract : {c::XzArcContract::Axioma67014RelativeIK, c::XzArcContract::Siemens840Dsl491RelativeIK})
    {
        const bool ax = contract == c::XzArcContract::Axioma67014RelativeIK;
        const auto sub = QString::fromLatin1(ax ? "axioma" : "siemens");
        QVERIFY(base.mkdir(sub));
        const QDir controllerDir(base.filePath(sub));
        auto input = qualificationEvidence(contract, sha);
        const auto evidence = stampedEvidence(input);
        const auto qualified = pf::certifyOfflineArcQualification(source, evidence, input);
        const auto& plan = qualified.plan();
        const auto programs = q::post(plan);
        const auto verification = q::verify(plan, programs);
        QVERIFY2(verification, verification.diagnostic.c_str());
        QCOMPARE(verification.moves[0].size(), std::size_t{9});
        QCOMPARE(verification.moves[1].size(), std::size_t{5});
        QVERIFY(std::abs(verification.cuttingMinutes[0] - (3. + std::numbers::pi / 2.) / 200.) < 1.e-12);
        QVERIFY(std::abs(verification.cuttingMinutes[1] - 40. / 120.) < 1.e-12);
        const auto& cut = verification.moves[0][4];
        QVERIFY(cut.kind == q::MotionKind::CircularCw &&
            cut.from == (c::XzTickPoint{-660'000, 360'000}) &&
            cut.to == (c::XzTickPoint{-680'000, 380'000}) &&
            cut.center == (c::XzTickPoint{-660'000, 380'000}));
        QVERIFY(programs.text[0].find(ax ? "N160 G191 G02 X38 Z-34 I1 K0 F0.2\r\n" :
                                          "N150 G2 X38 Z-34 I1 K0 F0.2\r\n") != std::string::npos);
        QVERIFY(programs.text[1].find(" I") == std::string::npos);
        auto forged = programs;
        const auto feed = forged.text[1].find("F0.15");
        QVERIFY(feed != std::string::npos);
        forged.text[1].replace(feed, 5, "F0.16");
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,
            pf::publishOfflineArcQualification(controllerDir.absolutePath(), qualified, forged));
        QVERIFY(noArtifacts(controllerDir));
        std::stop_source cancelled;
        cancelled.request_stop();
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,
            pf::publishOfflineArcQualification(controllerDir.absolutePath(), qualified, programs, cancelled.get_token()));
        QVERIFY(noArtifacts(controllerDir));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,
            pf::publishOfflineArcQualification(controllerDir.absolutePath(), qualified, programs, {}, 1));
        QVERIFY(noArtifacts(controllerDir));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,
            pf::publishOfflineArcQualification(controllerDir.absolutePath(), qualified, programs, {}, 3));
        QVERIFY(noArtifacts(controllerDir));

        const auto published = pf::publishOfflineArcQualification(controllerDir.absolutePath(), qualified, programs);
        const auto revision = QByteArray::fromStdString(programs.revision);
        QCOMPARE(QFileInfo(published.directory).fileName(), QStringLiteral("offline-arc-") + QString::fromLatin1(revision));
        QCOMPARE(published.files.size(), 4);
        const auto entries = QDir(published.directory).entryList(QDir::Files | QDir::Hidden);
        QCOMPARE(entries.size(), 4);
        QVERIFY(entries.contains(ax ? "010.nc" : "010.MPF"));
        QVERIFY(entries.contains(ax ? "020.nc" : "020.MPF"));
        QVERIFY(entries.contains(QStringLiteral("МК.docx")) && entries.contains(QStringLiteral("ОК.docx")));
        const auto frontBytes = read(published.files[0]), rearBytes = read(published.files[1]);
        QCOMPARE(frontBytes, QByteArray::fromStdString(programs.text[0]));
        QCOMPARE(rearBytes, QByteArray::fromStdString(programs.text[1]));
        const auto routeDoc = read(published.files[2]), processDoc = read(published.files[3]);
        QVERIFY(routeDoc != processDoc);
        for (const auto& document : {routeDoc, processDoc})
        {
            const auto xmlBytes = wordXml(document);
            QVERIFY(xmlBytes.contains(revision) && xmlBytes.contains(qualificationSha(frontBytes)) &&
                xmlBytes.contains(qualificationSha(rearBytes)));
            QVERIFY(xmlBytes.contains(QByteArray::fromStdString(input.evidenceSha256)));
            QVERIFY(xmlBytes.contains(sha));
            QVERIFY(xmlBytes.contains(QStringLiteral("НЕ ДЛЯ СТАНКА").toUtf8()));
            QXmlStreamReader xml(xmlBytes);
            int tables = 0, editableCells = 0, rowsInTable = 0;
            while (!xml.atEnd())
            {
                xml.readNext();
                if (xml.isStartElement() && xml.name() == QStringLiteral("tbl"))
                {
                    ++tables;
                    rowsInTable = 0;
                }
                if (xml.isStartElement() && xml.name() == QStringLiteral("tr"))
                    ++rowsInTable;
                if (xml.isEndElement() && xml.name() == QStringLiteral("tbl"))
                    QVERIFY(rowsInTable > 0);
                if (xml.isStartElement() && xml.name() == QStringLiteral("tc"))
                    ++editableCells;
            }
            QVERIFY(!xml.hasError() && tables > 0 && editableCells >= 15);
        }
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,
            pf::publishOfflineArcQualification(controllerDir.absolutePath(), qualified, programs));
        QCOMPARE(read(published.files[2]), routeDoc);
        QCOMPARE(read(published.files[3]), processDoc);
        QCOMPARE(controllerDir.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).size(), 1);

        if (ax)
        {
            QVERIFY(base.mkdir("race"));
            const QDir race(base.filePath("race"));
            std::latch ready(2);
            const auto attempt = [&] {
                ready.arrive_and_wait();
                try { return pf::publishOfflineArcQualification(race.absolutePath(), qualified, programs).files.size() == 4; }
                catch (const std::runtime_error&) { return false; }
            };
            auto first = std::async(std::launch::async, attempt);
            auto second = std::async(std::launch::async, attempt);
            QVERIFY(first.get() != second.get());
            QCOMPARE(race.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).size(), 1);
        }
    }
    QCOMPARE(read(fixture), source);
    if (!artifactParent.isEmpty())
        temp.setAutoRemove(false);
}
