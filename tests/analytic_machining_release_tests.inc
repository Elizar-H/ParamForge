#include "files/analytic_machining.h"
#include "files/projects.h"
#include "test_word_xml.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <stop_token>

namespace
{
struct ArcReleaseCard
{
    bool valid = false;
    QStringList text;
    QVector<QStringList> rows;
};

ArcReleaseCard readArcReleaseCard(const QByteArray& file)
{
    ArcReleaseCard result;
    QXmlStreamReader xml(wordXml(file));
    QString cell;
    QStringList row;
    bool inCell = false;
    while (!xml.atEnd())
    {
        xml.readNext();
        const auto name = xml.name();
        if (xml.isStartElement() && name == u"tr")
            row.clear();
        else if (xml.isStartElement() && name == u"tc")
        {
            inCell = true;
            cell.clear();
        }
        else if (xml.isStartElement() && name == u"t")
        {
            const auto part = xml.readElementText();
            result.text.append(part);
            if (inCell)
                cell += part;
        }
        else if (xml.isEndElement() && name == u"tc")
        {
            row.append(cell);
            inCell = false;
        }
        else if (xml.isEndElement() && name == u"tr")
            result.rows.append(row);
    }
    result.valid = !xml.hasError() && !result.rows.isEmpty();
    return result;
}

pf::compute::qualified_job::ArcPlanningInput l84R3ReleaseEvidence(pf::compute::XzArcContract controller)
{
    namespace c = pf::compute;
    namespace q = pf::compute::qualified_job;
    const auto t = [](double mm) { return std::int64_t(std::llround(mm * 20'000)); };
    const auto p = [&](double z, double r) { return c::XzTickPoint{t(z), t(r)}; };
    const auto box = [&](double z0, double z1, double r0, double r1) {
        return q::Bounds{t(z0), t(z1), t(r0), t(r1)};
    };
    q::ArcPlanningInput input;
    input.controller = controller;
    input.leadBefore = t(1.25);
    input.leadAfter = t(2.1);
    // Test premises, not measurements or defaults. The localized shell and
    // manual transfer are declared independently of the finished STEP.
    input.stock = {q::ArcStockPreparation::LocalizedNormalShellAndRearTail,
                   q::ArcHandling::ManualPartAndTurnOverWithRearTail, t(.12), t(.4), t(.95), t(.24)};
    input.front = {q::ArcSetupDatum::FrontAimAtZZero, p(8., 44.), p(8., 44.), box(-90., 13., 0., 51.),
                   box(-88., 12., 0., 50.), t(-51.), t(25.), t(23.), t(31.), t(.15),
                   {"qa-od-calibration", 7, 2, 900, 1500, 1700, 2400, t(.4), t(.6),
                    q::ArcNoseSector::OdSouthWest210Degrees, p(-.7, -.35), box(.95, 2.5, .8, 2.8)}};
    input.rear = {q::ArcSetupDatum::ReflectedRearAimAtZZero, p(7., 41.), p(7., 41.), box(-89., 12., 0., 50.),
                  box(-87., 11., -1., 49.), t(-56.), t(24.), t(22.), t(19.), t(.15),
                  {"qa-face-calibration", 12, 3, 700, 1400, 1250, 2300, t(.42), t(.45),
                   q::ArcNoseSector::FacingNegativeZHalf, p(-.6, 0.), box(.92, 2.4, .75, 2.7)}};
    return input;
}
} // namespace

void CoreTests::analyticMachiningReleasesVerifiedPair()
{
    using Controller = pf::compute::XzArcContract;
    constexpr auto ax = Controller::Axioma67014RelativeIK;
    constexpr auto si = Controller::Siemens840Dsl491RelativeIK;
    const auto read = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    };
    const auto write = [](const QString& path, const QByteArray& bytes) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(bytes) == bytes.size() && file.flush();
    };
    const auto entries = [](const QDir& folder) {
        return folder.entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    };
    QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto step = makeL84R3();
    const auto path = scratch.filePath("Вал L84-R3.step");
    QVERIFY(write(path, step));
    const auto geometry = [&] {
        try { (void)pf::importStep(path); }
        catch (const pf::StepGeometryError& snapshot) { return pf::AnalyticMachiningGeometry::fromFullStep(snapshot); }
        throw std::logic_error("The analytic shaft was admitted as a linear part.");
    }();
    QCOMPARE(geometry.sourceStep(), step);
    QCOMPARE(geometry.nominal().length(), 84.);
    QVERIFY((std::get<pf::compute::MeridianArc>(geometry.nominal().outer()[1].curve).center ==
             pf::compute::Point{-34., 22.}));

    for (const auto controller : {ax, si})
    {
        const bool axioma = controller == ax;
        const QDir output(scratch.filePath(axioma ? "AxiOMA" : "SINUMERIK"));
        QVERIFY(QDir().mkpath(output.absolutePath()));
        const pf::AnalyticMachiningRequest request{geometry, l84R3ReleaseEvidence(controller),
                                                  QStringLiteral("Вал контрольный 84"), QStringLiteral("Сталь 45"), true};
        const auto calculated = pf::calculateAnalyticMachining(request);
        QVERIFY2(calculated.ok(), calculated.errors.isEmpty() ? "No project" : qPrintable(calculated.errors.front().message));
        QVERIFY(entries(output).isEmpty()); // Calculate and inspect are not publication.
        const auto& project = *calculated.project;
        QVERIFY(project.analyticMachining);
        QCOMPARE(project.calculations.targetLength, 84.);
        QCOMPARE(project.calculations.targetBodyDiameter, 38.);
        QCOMPARE(project.calculations.targetFlangeDiameter, 62.);
        QCOMPARE(project.programs.size(), 2);
        const auto& front = project.programs[0];
        const auto& rear = project.programs[1];
        QCOMPARE(front.setupId, QString("010"));
        QCOMPARE(rear.setupId, QString("020"));
        QVERIFY(front.verification.ok && rear.verification.ok);
        QCOMPARE(front.verification.moves.size(), 9);
        QCOMPARE(rear.verification.moves.size(), 5);
        const auto& start = front.verification.moves[3];
        const auto& arc = front.verification.moves[4];
        const auto& face = rear.verification.moves[2];
        const auto arcN = axioma ? 160 : 150;
        const auto faceN = axioma ? 140 : 130;
        QCOMPARE(arc.line, arcN);
        QCOMPARE(arc.physicalLine, axioma ? 20 : 18);
        QCOMPARE(face.line, faceN);
        QCOMPARE(face.physicalLine, axioma ? 18 : 16);
        QCOMPARE(start.z, -34.7);
        QCOMPARE(start.x, 38.5);
        QCOMPARE(arc.z, -37.1);
        QCOMPARE(arc.x, 43.3);
        QCOMPARE(arc.mode, QString("G2"));
        QVERIFY(arc.circle);
        QCOMPARE(arc.circle->z, -34.7);
        QCOMPARE(arc.circle->r, 21.65);
        QCOMPARE(arc.circle->signedSweepRadians, -std::numbers::pi / 2.);
        QCOMPARE(face.mode, QString("G1"));
        QCOMPARE(face.z, -.15);
        QCOMPARE(face.x, 0.);
        QVERIFY(!face.circle);
        QCOMPARE(front.transitions.size(), 1);
        QCOMPARE(rear.transitions.size(), 1);
        QVERIFY(front.transitions[0].blocks.contains(arcN) && rear.transitions[0].blocks.contains(faceN));
        const auto exactArcBlock = axioma ? "N160 G191 G02 X43.3 Z-37.1 I2.4 K0 F0.17" :
                                          "N150 G2 X43.3 Z-37.1 I2.4 K0 F0.17";
        const auto exactFaceBlock = axioma ? "N140 G1 X0 Z-0.15 F0.125" : "N130 G1 X0 Z-0.15 F0.125";
        QCOMPARE(front.text.split("\r\n").at(arc.physicalLine - 1), QString(exactArcBlock));
        QCOMPARE(rear.text.split("\r\n").at(face.physicalLine - 1), QString(exactFaceBlock));
        QVERIFY(std::abs(front.verification.cutMinutes - (1.25 + 2.1 + 2.4 * std::numbers::pi / 2.) / (.17 * 900.)) < 1.e-12);
        QVERIFY(std::abs(rear.verification.cutMinutes - 41. / (.125 * 700.)) < 1.e-12);

        const auto published = pf::exportAnalyticMachining(request, project, output.absolutePath());
        const QDir kit(output.filePath("Комплект 1"));
        const auto expectedNcName = [&](const QString& id) {
            return axioma ? QStringLiteral("УП_%1.nc").arg(id) :
                            QStringLiteral("PF_%1_%2.MPF").arg(project.ncRevision, id);
        };
        const QStringList expected{kit.filePath("Маршрутная карта.docx"), kit.filePath("Операционная карта.docx"),
                                   kit.filePath(expectedNcName("010")), kit.filePath(expectedNcName("020"))};
        QCOMPARE(published, expected);
        QCOMPARE(entries(kit).size(), 4);
        QCOMPARE(entries(output), QStringList{"Комплект 1"});
        const std::array saved{read(published[0]), read(published[1]), read(published[2]), read(published[3])};
        QCOMPARE(saved[2], front.text.toUtf8());
        QCOMPARE(saved[3], rear.text.toUtf8());
        for (const auto& text : {saved[2], saved[3]})
            QVERIFY(text.contains("NOT VERIFIED ON A MACHINE") && !text.contains("OFFLINE QUALIFICATION"));
        const auto route = readArcReleaseCard(saved[0]);
        const auto operations = readArcReleaseCard(saved[1]);
        QVERIFY(route.valid && operations.valid);
        for (const auto* card : {&route, &operations})
        {
            const auto visible = card->text.join(u' ');
            QVERIFY(visible.contains("Вал контрольный 84") && visible.contains("Сталь 45"));
            QVERIFY(visible.contains(project.ncRevision) && visible.contains("СТАТИЧЕСКАЯ ПРОВЕРКА"));
            QVERIFY(!visible.contains("офлайн-квалификация", Qt::CaseInsensitive));
            QVERIFY(!visible.contains("испытательный образец", Qt::CaseInsensitive));
        }
        QVERIFY(route.text.join(u' ').contains("Вручную отделить и перевернуть."));
        const QStringList arcRow{QString::number(arcN), "G2", "Резание", "-34,70000 / 19,25000",
                                 "-37,10000 / 21,65000", "-34,70000 / 21,65000", "0,1700", "900"};
        const QStringList faceRow{QString::number(faceN), "G1", "Резание", "-0,15000 / 41,00000",
                                  "-0,15000 / 0,00000", "", "0,1250", "700"};
        QVERIFY(operations.rows.contains(arcRow) && operations.rows.contains(faceRow));

        // Every refusal from now on must leave the entire preceding kit intact,
        // with no new kit, lock, staging directory or loose artifact.
        const auto unchanged = [&] {
            QCOMPARE(entries(output), QStringList{"Комплект 1"});
            QCOMPARE(entries(kit).size(), 4);
            for (qsizetype i = 0; i != published.size(); ++i)
                QCOMPARE(read(published[i]), saved[static_cast<std::size_t>(i)]);
        };
        const auto rejectRequest = [&](const pf::AnalyticMachiningRequest& invalid, const QString& field) {
            const auto failed = pf::calculateAnalyticMachining(invalid);
            QVERIFY(!failed.ok() && !failed.project && !failed.errors.isEmpty());
            if (!field.isEmpty())
                QCOMPARE(failed.errors.front().field, field);
            QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                pf::exportAnalyticMachining(invalid, project, output.absolutePath()));
            unchanged();
        };
        auto invalid = request;
        invalid.nominalIsAim = false;
        rejectRequest(invalid, "aim");
        invalid = request;
        invalid.setup.controller = Controller::Unknown;
        rejectRequest(invalid, {});
        invalid = request;
        invalid.setup.rear.jawFrontZ = -45 * 20'000LL; // Over the radius, not the reflected small cylindrical land.
        rejectRequest(invalid, "020");

        auto changed = request;
        changed.setup.front.tool.feedQTicks = 1800;
        const auto recalculated = pf::calculateAnalyticMachining(changed);
        QVERIFY2(recalculated.ok(), recalculated.errors.isEmpty() ? "No project" : qPrintable(recalculated.errors.front().message));
        QVERIFY(recalculated.project->ncRevision != project.ncRevision);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,
            pf::exportAnalyticMachining(changed, project, output.absolutePath()));
        unchanged();

        auto forged = project;
        forged.programs[1].text.replace("F0.125", "F0.126");
        QVERIFY(forged.programs[1].text != rear.text);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::exportAnalyticMachining(request, forged, output.absolutePath()));
        unchanged();
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::exportProject(project, output.absolutePath()));
        forged = project;
        forged.analyticMachining = false;
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::exportProject(forged, output.absolutePath()));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::exportAnalyticMachining(request, forged, output.absolutePath()));
        unchanged();

        std::stop_source cancelled;
        cancelled.request_stop();
        QVERIFY(!pf::calculateAnalyticMachining(request, cancelled.get_token()).project);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,
            pf::exportAnalyticMachining(request, project, output.absolutePath(), cancelled.get_token()));
        const auto wrongFolder = scratch.filePath(axioma ? "not-a-folder-ax" : "not-a-folder-si");
        QVERIFY(write(wrongFolder, "keep this file"));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::exportAnalyticMachining(request, project, wrongFolder));
        QCOMPARE(read(wrongFolder), QByteArray("keep this file"));
        unchanged();

        if (axioma)
        {
            // A saved CAD edit becomes a different Aim only after the same
            // explicit declaration. Its embedded original STEP stays L84/R3.
            const auto draftPath = scratch.filePath("Та же деталь, R4.pfarc");
            pf::saveVerifiedAnalyticDraftCopy(draftPath, {step, "cad.fillet.1", 4.});
            auto editedRequest = request;
            editedRequest.geometry = pf::AnalyticMachiningGeometry::fromVerifiedDraft(
                pf::readVerifiedAnalyticDraft(draftPath));
            QCOMPARE(editedRequest.geometry.sourceStep(), step);
            const auto afterEdit = pf::calculateAnalyticMachining(editedRequest);
            QVERIFY2(afterEdit.ok(), afterEdit.errors.isEmpty() ? "No project" : qPrintable(afterEdit.errors.front().message));
            QVERIFY(afterEdit.project->ncRevision != project.ncRevision);
            const auto& editedFront = afterEdit.project->programs[0];
            QVERIFY(editedFront.text.contains("N160 G191 G02 X45.3 Z-37.1 I3.4 K0 F0.17\r\n"));
            QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                pf::exportAnalyticMachining(editedRequest, project, output.absolutePath()));
            unchanged();
            const auto afterEditFiles = pf::exportAnalyticMachining(editedRequest, *afterEdit.project, output.absolutePath());
            QCOMPARE(afterEditFiles.size(), 4);
            QCOMPARE(QFileInfo(afterEditFiles[2]).absolutePath(), output.filePath("Комплект 2"));
            QCOMPARE(read(afterEditFiles[2]), editedFront.text.toUtf8());
            QCOMPARE(read(published[2]), saved[2]);
            QCOMPARE(read(path), step);
        }
    }
}
