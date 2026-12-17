#include "files/analytic_draft_session.h"
#include "files/analytic_step_copy_io.h"
#include "files/part_file.h"
#include <QCryptographicHash>
#include <QTemporaryDir>
#include <cmath>

void CoreTests::analyticDraftRetainsSourceAndEdit()
{
    namespace c = pf::compute;
    const auto bytesAt = [](const QString& path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    };
    const auto fixture = QFINDTESTDATA("fixtures/analytic/shaft-r2.step");
    const auto original = bytesAt(fixture);
    QVERIFY(!original.isEmpty());
    QCOMPARE(QCryptographicHash::hash(original, QCryptographicHash::Sha256).toHex(),
             QByteArray("0b97b2d51fed0a10a7b0c0ec6487d67c9ff2fb6349c462c3964815e238742146"));
    QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto path = scratch.filePath("Пробная галтель.pfarc");
    const pf::AnalyticDraftFile draft{original, "cad.fillet.1", 3.5};
    pf::saveVerifiedAnalyticDraftCopy(path, draft);
    const auto onDisk = bytesAt(path);
    QVERIFY(onDisk.startsWith("PK"));

    const auto opened = pf::readVerifiedAnalyticDraft(path);
    QCOMPARE(opened.file.sourceStep, original);
    QCOMPARE(QString::fromStdString(opened.file.filletId), QStringLiteral("cad.fillet.1"));
    QCOMPARE(opened.file.radiusMm, 3.5);
    QVERIFY(opened.source.analyticProfile);
    QCOMPARE(opened.source.analyticSourceStep, original);
    QCOMPARE(opened.edited.length(), 60.);
    const auto fillet = [](const c::MeridianProfile& profile)
    {
        for (const auto& edge : profile.outer())
            if (edge.id == "cad.fillet.1")
                return std::get_if<c::MeridianArc>(&edge.curve);
        return static_cast<const c::MeridianArc*>(nullptr);
    };
    const auto* stored = fillet(*opened.source.analyticProfile);
    const auto* restored = fillet(opened.edited);
    QVERIFY(stored && restored);
    QVERIFY((stored->from == c::Point{-23.,20.} && stored->to == c::Point{-25.,22.} &&
             restored->from == c::Point{-21.5,20.} && restored->to == c::Point{-25.,23.5} &&
             restored->center == c::Point{-21.5,23.5}));
    QCOMPARE(restored->signedSweepRadians, stored->signedSweepRadians);

    // The ordinary legacy reader must not interpret an analytic archive as
    // default parameters even if handed the file directly or renamed.
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, (void)pf::readPartFile(path));
    const auto oldName = scratch.filePath("renamed.pfpart");
    QVERIFY(QFile::copy(path, oldName));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, (void)pf::readPartFile(oldName));

    const auto refused = scratch.filePath("invalid.pfarc");
    auto wrong = draft;
    wrong.radiusMm = 10.;
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::saveVerifiedAnalyticDraftCopy(refused, wrong));
    QVERIFY(!QFileInfo::exists(refused));
    wrong = draft;
    wrong.filletId = "cad.axis";
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::saveVerifiedAnalyticDraftCopy(refused, wrong));
    QVERIFY(!QFileInfo::exists(refused));
    wrong = draft;
    wrong.radiusMm = 4.;
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::saveVerifiedAnalyticDraftCopy(path, wrong));
    QCOMPARE(bytesAt(path), onDisk);
    QCOMPARE(bytesAt(fixture), original);

    const auto stepPath = scratch.filePath("Галтель R3,5.stp");
    pf::saveAnalyticStepCopy(stepPath, opened.edited);
    const auto cadCopy = bytesAt(stepPath);
    QVERIFY(cadCopy.startsWith("ISO-10303-21;"));
    const auto readCad = pf::inspectAnalyticStepSource(cadCopy);
    const auto* savedArc = fillet(*readCad.analyticProfile);
    QVERIFY(savedArc && *savedArc == *restored);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::saveAnalyticStepCopy(stepPath, opened.edited));
    QCOMPARE(bytesAt(stepPath), cadCopy);
    const auto mirror = c::mirrorMeridianProfile(opened.edited);
    QVERIFY(mirror.profile);
    const auto forbiddenCad = scratch.filePath("unsupported.step");
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::saveAnalyticStepCopy(forbiddenCad, *mirror.profile));
    QVERIFY(!QFileInfo::exists(forbiddenCad));

    std::stop_source cancelled;
    cancelled.request_stop();
    const auto cancelledPath = scratch.filePath("cancelled.pfarc");
    const auto cancelledCopy = scratch.filePath("cancelled.step");
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                              (void)pf::readAnalyticDraftFile(path, cancelled.get_token()));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                              pf::writeAnalyticDraftCopy(cancelledPath, draft, cancelled.get_token()));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                              pf::saveVerifiedAnalyticDraftCopy(cancelledPath, draft, cancelled.get_token()));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                              pf::saveAnalyticStepCopy(cancelledCopy, opened.edited, cancelled.get_token()));
    QVERIFY(!QFileInfo::exists(cancelledPath) && !QFileInfo::exists(cancelledCopy));
}
