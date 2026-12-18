#include "core/documentation.h"
#include "core/card_additions.h"
#include "core/engine.h"
#include "core/geometry.h"
#include "core/model.h"
#include "core/planning.h"
#include "core/postprocessor.h"
#include "core/tolerances.h"
#include "core/turning_profile.h"
#include "core/verifier.h"
#include "files/part_file.h"
#include "files/projects.h"
#include "files/step_import.h"
#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <QtTest>
#include <algorithm>
#include <cmath>
#include <limits>
#include "test_word_xml.h"
#include "step_samples.h"
#include <random>
#include <stdexcept>

class CoreTests final : public QObject
{
    Q_OBJECT
    static pf::TurningProfile doubleCounterbore(const pf::Parameters& parameters)
    {
        pf::TurningProfile profile;
        profile.outer = {{"od1", {82.}, {26.}}, {"od2", {94.}, {13.}}, {"od3", {78.}, {23.}}, {"od4", {68.}, {20.}}};
        profile.inner = {{"front-bore", {66.}, {16.}}, {"through-bore", {52.}, {46.}}, {"back-bore", {58.}, {20.}}};
        pf::proposeRoute(profile, parameters);
        return profile;
    }
    static void verifyStrokeRanges(const pf::Program& program)
    {
        QHash<int, qsizetype> location;
        const auto& moves = program.verification.moves;
        for (qsizetype i = 0; i < moves.size(); ++i)
            location.insert(moves[i].line, i);
        for (const auto& step : program.transitions)
        {
            QVERIFY(!step.strokes.isEmpty());
            if (step.kind != "groove")
                QCOMPARE(step.strokes.size(), step.passes.size());
            qsizetype start = 0;
            double minutes = 0;
            for (const auto& stroke : step.strokes)
            {
                QVERIFY(stroke.moveCount > 0 && start + stroke.moveCount <= step.blocks.size());
                double measured = 0;
                bool reached = false;
                for (int j = 0; j < stroke.moveCount; ++j)
                {
                    const auto i = location.value(step.blocks[start++], -1);
                    QVERIFY(i >= 0);
                    const auto& move = moves[i];
                    if (move.mode == "G0")
                        continue;
                    QVERIFY(i > 0 && move.feed && move.rpm);
                    const auto& previous = moves[i - 1];
                    reached |= (step.kind == "face" || step.kind == "drill" ? move.z : move.x) == stroke.coordinate;
                    QVERIFY((move.mode == "G1" && !move.circle) || ((move.mode == "G2" || move.mode == "G3") && move.circle));
                    const double length = move.circle ? std::abs(move.circle->signedSweepRadians) *
                        std::hypot(previous.z - move.circle->z, previous.x / 2 - move.circle->r) :
                        std::hypot((move.x - previous.x) / 2, move.z - previous.z);
                    measured += length / (*move.feed * *move.rpm);
                }
                QVERIFY(reached);
                QVERIFY(std::abs(stroke.cutMinutes - measured) < 1.e-9);
                minutes += measured;
            }
            QCOMPARE(start, step.blocks.size());
            QVERIFY(std::abs(step.cutMinutes - minutes) < 1.e-9);
        }
    }
  private Q_SLOTS:
    void hollowShaftBoreArc();
    void editedBoreArcs();
    void blindShaftBoreArc();
    void automaticFilletedShaft();
    void translatedFilletedShaft();
    void filletPassesAndSetups();
    void sphereWithBlendsIsNotAShoulder();
    void analyticStepPreviewCannotRelease();
    void fullAnalyticStepCannotRelease();
    void analyticStepCopyPreservesExactCurve();
#ifdef PARAMFORGE_OFFLINE_QUALIFICATION_TESTS
    void offlineArcQualificationPublishesWholeVerifiedKit();
#endif
    void analyticDraftRetainsSourceAndEdit();
    void analyticMachiningGeometryReplaysSources();
    void analyticMachiningReleasesVerifiedPair();
    void verifierRejectsUnsafeVariants()
    {
        for (const auto* controller : {"axioma", "sinumerik840dsl"})
            for (const bool profile : {false, true})
            {
                pf::Parameters input;
                input.set("controller", controller);
                input.set("cardAdditions", pf::encodeCardAdditions({
                    {"qa-manual", "mk/005", {}, "Контроль заготовки", {}, {"Проверить заготовку."}}}));
                if (profile)
                {
                    input.set("autoStock", true);
                    input.set("turning", doubleCounterbore(input).json());
                }
                const auto generated = pf::generate(input);
                QVERIFY2(generated.ok(), generated.errors.isEmpty() ? "No result" :
                    qPrintable(generated.errors.first().message));
                const auto& job = *generated.project;
                QCOMPARE(job.programs.first().setupId, "015");
                QCOMPARE(job.programs.last().setupId, "025");
                for (const auto& program : job.programs)
                {
                    const auto verified = pf::verify(program.text, job.parameters, program.setup);
                    QVERIFY2(verified.ok, qPrintable(verified.errors.join("\n")));
                    auto rows = program.text.split("\r\n");
                    for (auto& row : rows)
                        if (row.startsWith('N'))
                        {
                            const auto end = row.indexOf(' ');
                            QVERIFY(end > 1);
                            row.replace(1, end - 1, QString::number(row.mid(1, end - 1).toInt() + 1000));
                        }
                    QVERIFY(pf::verify(rows.join("\r\n"), job.parameters, program.setup).ok);
                    auto changed = job.parameters;
                    changed.set("controller", "unknown-controller");
                    QVERIFY(!pf::verify(program.text, changed, program.setup).ok);
                    changed = job.parameters;
                    changed.set("turning", QJsonObject{});
                    const auto malformed = pf::verify(program.text, changed, program.setup);
                    QVERIFY(!malformed.ok && !malformed.errors.isEmpty());
                    auto setup = program.setup;
                    setup.id = "999";
                    QVERIFY(!pf::verify(program.text, job.parameters, setup).ok);
                    setup = program.setup;
                    setup.rearZ = std::numeric_limits<double>::quiet_NaN();
                    QVERIFY(!pf::verify(program.text, job.parameters, setup).ok);
                    setup = program.setup;
                    setup.gripLength += 1;
                    QVERIFY(!pf::verify(program.text, job.parameters, setup).ok);
                    if (QString(controller) == "axioma")
                    {
                        auto changedToolMode = program.text;
                        changedToolMode.replace(" M66\r\n", " M6\r\n");
                        QVERIFY(changedToolMode != program.text);
                        QVERIFY(!pf::verify(changedToolMode, job.parameters, program.setup).ok);
                    }
                    const auto cut = std::find_if(verified.moves.cbegin(), verified.moves.cend(), [](const auto& m)
                    {
                        return m.mode == "G1";
                    });
                    QVERIFY(cut != verified.moves.end());
                    QVERIFY(cut->feed);
                    rows = program.text.split("\r\n");
                    auto& block = rows[cut->physicalLine - 1];
                    const auto feed = block.indexOf(" F");
                    QVERIFY(feed >= 0);
                    block.truncate(feed);
                    block += " F" + pf::number(*cut->feed + .01);
                    QVERIFY(!pf::verify(rows.join("\r\n"), job.parameters, program.setup).ok);
                    if (!profile)
                    {
                        const auto plan = program.setup.flipped ? pf::secondSetup(job.parameters, job.calculations) :
                                                                 pf::firstSetup(job.parameters, job.calculations);
                        QVERIFY(!pf::verifyGenerated(rows.join("\r\n"), job.parameters, plan).ok);
                    }
                }
            }
    }

    void separateEdgeAndSplitTools()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        pf::TurningProfile profile;
        profile.outer = {{"front-land", {70.}, {32.}}, {"slot", {60.}, {8.}}, {"rear-land", {70.}, {32.}}};
        profile.outer.first().frontChamfer = {1.5, 1.};
        profile.inner = {{"hole", {30.}, {72.}}};
        pf::proposeRoute(profile, p);
        for (auto& tool : profile.tools)
            if (tool.internal)
                tool.minBore = 14.;
        const auto primary = profile.tools;
        for (auto tool : primary)
        {
            tool.id += "-finish";
            tool.number += 10;
            tool.corrector = 2;
            if (tool.internal)
                tool.reach = 55.; // Only the finishing bar needs access from both ends.
            profile.tools.append(tool);
        }
        for (auto& cut : profile.cuts)
            cut.finishTool = cut.tool + "-finish";
        p.set("turning", profile.json());
        const auto job = pf::generate(p);
        QVERIFY2(job.ok(), job.errors.isEmpty() ? "No project" : qPrintable(job.errors.first().message));
        bool chamfer = false, groove = false;
        int boreFinishes = 0;
        for (const auto& program : job.project->programs)
        {
            QVERIFY(program.verification.ok);
            for (const auto& t : program.transitions)
            {
                const int number = t.kind == "inner" ? 2 : t.kind == "groove" ? 4 : 1;
                QCOMPARE(t.tool, "T" + QString::number(number + (t.finishing ? 10 : 0)));
                QCOMPARE(t.corrector, t.finishing ? 2 : 1);
                if (!t.finishing)
                    continue;
                chamfer |= t.endChamfer;
                groove |= t.kind == "groove";
                if (t.kind == "inner")
                {
                    QVERIFY(t.splitBore);
                    ++boreFinishes;
                }
            }
        }
        QVERIFY(chamfer && groove);
        QCOMPARE(boreFinishes, 2);
        for (auto& tool : profile.tools)
            if (tool.id == "grooving-finish")
                tool.grooveWidth = 9.;
        p.set("turning", profile.json());
        QVERIFY(!pf::generate(p).ok());
    }
    void profileBoundaryMoves()
    {
        pf::TurningProfile base;
        base.outer = {{"body", {91.}, {83.}}, {"flange", {120.}, {30.}}};
        base.inner = {{"bore", {47.3}, {92.}}, {"recess", {75.}, {21.}}};
        base.derivedBoreId = "bore";
        const auto step = base.movedEdge("body", false, 61.);
        QVERIFY(step);
        QCOMPARE(step->total(), 113.);
        QCOMPARE(step->outer.last().length.nominal, 52.);
        QCOMPARE(step->inner.last().length.nominal, 21.);
        const auto end = base.movedEdge("flange", false, 69.);
        QVERIFY(end);
        QCOMPARE(end->total(), 152.);
        QCOMPARE(end->inner.first().length.nominal, 92.);
        QCOMPARE(end->inner.last().length.nominal, 60.);
        const auto hole = base.movedEdge("recess", false, 13.);
        QVERIFY(hole);
        QCOMPARE(hole->total(), 113.);
        QCOMPARE(hole->inner.first().length.nominal, 100.);
        QCOMPARE(hole->outer.last().length.nominal, 30.);
        QVERIFY(!base.movedEdge("body", false, 113.));
        QVERIFY(!base.movedEdge("flange", false, 9.));
        QVERIFY(!base.movedEdge("recess", true, 120.));
        QVERIFY(!base.movedEdge("bore", false, 26.));
        base.outer[1].backChamfer = {2., 2.};
        QVERIFY(!base.movedEdge("body", false, 111.));
        base.outer = {{"a", {92.}, {25.}}, {"b", {78.}, {55.}}, {"c", {88.}, {33.}}};
        base.inner = {{"one", {64.}, {20.}}, {"two", {45.}, {21.}}, {"three", {38.}, {52.}},
                      {"four", {42.}, {10.}}, {"five", {58.}, {10.}}};
        base.derivedBoreId = "three";
        for (const auto& id : {"one", "five"})
        {
            const auto inner = base.movedEdge(id, false, 15.);
            QVERIFY(inner);
            QCOMPARE(inner->inner[2].length.nominal, 52.);
            QCOMPARE(inner->inner[1].length.nominal, id == QString("one") ? 26. : 21.);
            QCOMPARE(inner->inner[3].length.nominal, id == QString("five") ? 5. : 10.);
        }
        base.inner.clear();
        const auto shaft = base.movedEdge("a", false, 34.125);
        QVERIFY(shaft);
        QCOMPARE(shaft->outer[1].length.nominal, 45.875);
        QCOMPARE(shaft->outer[2].length.nominal, 33.);
        QCOMPARE(shaft->total(), 113.);
    }

    void bundledModelsGenerateWithDefaults()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const QStringList examples{
            "Модели/Трёхступенчатый вал.step",
            "Модели/Втулка с расточкой 28 мм.step",
            "Модели/Наружное точение/Приводной вал 148 с двумя фасками.step",
            "Модели/Наружное точение/Вал 70 с галтелью R1,5.step",
            "Модели/Наружное точение/Вал 124 с двумя канавками.step",
            "Модели/Расточка/Втулка с двумя внутренними уступами и канавкой.step",
            "Модели/Расточка/Втулка с расточками с двух торцов.step",
            "Модели/Расточка/Полый вал 118 с внутренней дугой R25.step",
            "Модели/Расточка/Вал 118 с глухой расточкой 64 и дугой R25.step"};
        for (const auto& path : examples)
        {
            QVERIFY2(QFileInfo::exists(root.filePath(path)), qPrintable(path));
            auto parameters = pf::importStep(root.filePath(path));
            for (const auto* controller : {"sinumerik840dsl", "axioma"})
            {
                parameters.set("controller", controller);
                const auto result = pf::generate(parameters);
                QVERIFY2(result.ok(), qUtf8Printable(path + " / " + controller +
                         (result.errors.empty() ? QString() : " / " + result.errors.first().message)));
                QCOMPARE(result.project->programs.size(), 2);
                for (const auto& program : result.project->programs)
                    QVERIFY2(program.verification.ok, qPrintable(path));
            }
        }
    }

    void sampleShouldersStayAtTheirCoordinates()
    {
        const auto files = turningSamples(QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir());
        QVERIFY(!files.isEmpty());
        for (const auto& [file, path] : files.asKeyValueRange())
        {
            auto profile = pf::profileOf(pf::importStep(path));
            for (int end = 0; end < 2; ++end)
            {
                if (end)
                {
                    profile.reverseGeometry();
                    profile.firstEndLeft = !profile.firstEndLeft;
                }
                for (const auto* chain : {&profile.outer, &profile.inner})
                    for (int i = 0; i < chain->size(); ++i)
                    {
                        const auto& land = chain->at(i);
                        if (profile.derivedBoreLength(land.id))
                            continue;
                        const bool start = chain == &profile.inner && (profile.blind ? profile.firstEndLeft : i > profile.derivedBoreIndex());
                        const bool freeEnd = chain == &profile.outer && i == chain->size() - 1;
                        const int moved = start ? i - 1 : i;
                        for (double delta : {-.1, .1})
                        {
                            const auto next = profile.movedEdge(land.id, false, pf::roundTo(land.length.nominal + delta));
                            QVERIFY2(next, qPrintable(file + " · " + land.id));
                            for (const auto* before : {&profile.outer, &profile.inner})
                            {
                                double z = 0, after = 0;
                                for (int j = 0; j < before->size(); ++j)
                                {
                                    const auto& original = before->at(j);
                                    z += original.length.nominal;
                                    after += next->land(original.id)->length.nominal;
                                    const bool movedBack = freeEnd && (!profile.blind || before == &profile.outer) &&
                                                           j == before->size() - 1;
                                    const double expected = moved < 0 && before == chain ? delta
                                        : chain == before && j == moved ? (start ? -delta : delta)
                                        : movedBack ? delta : 0.;
                                    QCOMPARE(pf::roundTo(after - z), expected);
                                }
                            }
                        }
                    }
            }
        }
    }

    void surfaceSpindleModes()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        QByteArray step;
        auto p = pf::importStep(root.filePath("Модели/Втулка с расточкой 28 мм.step"), &step);
        auto profile = pf::profileOf(p);
        auto& sample = profile.cuts.first();
        sample.speed = 80;
        QCOMPARE(sample.spindleRpm(74.6, 2500), 341.);
        QCOMPARE(sample.spindleRpm(74.6, 300), 300.);
        sample.feed = .18;
        QCOMPARE(sample.spindleRpm(74.6, 2500), 341.);
        for (auto& cut : profile.cuts)
            if (cut.surface != "back")
                cut.fixedRpm = 357;
        p.set("turning", profile.json());
        QTemporaryDir folder;
        const auto path = folder.filePath("spindle.pfpart");
        pf::writePartFile(path, {p, step});
        p = pf::readPartFile(path).parameters;
        QCOMPARE(pf::profileOf(p).json(), profile.json());
        for (const auto& controller : {"sinumerik840dsl", "axioma"})
        {
            p.set("controller", controller);
            const auto result = pf::generate(p);
            QVERIFY2(result.ok(), result.errors.isEmpty() ? "No project" : qPrintable(result.errors.first().message));
            const auto& job = *result.project;
            const auto cards = pf::cardDocument(job);
            QCOMPARE(job.programs.size(), 2);
            for (const auto& program : job.programs)
            {
                QVERIFY(program.verification.ok);
                QVERIFY(program.text.contains("S357"));
                bool found = false;
                for (const auto& t : program.transitions)
                {
                    if (t.surface == "back")
                        continue;
                    if (t.kind == "drill")
                    {
                        QCOMPARE(t.rpm, profile.drilling.rpm);
                        continue;
                    }
                    QCOMPARE(t.rpm, 357.);
                    found = true;
                    const auto row = std::ranges::find(cards.rows, t.id, &pf::CardRow::transition);
                    QVERIFY(row != cards.rows.end());
                    const auto rpm = std::ranges::find(cards.bindings, row->bindingPrefix + "rpm", &pf::CardBinding::key);
                    QVERIFY(rpm != cards.bindings.end());
                    QCOMPARE(rpm->value, QString("357"));
                }
                QVERIFY(found);
            }
        }
        p.set("rpmMax", 300.);
        const auto limited = pf::generate(p);
        QVERIFY(!limited.ok());
        QVERIFY(std::ranges::any_of(limited.errors, [](const auto& e) { return e.message.contains("357 об/мин"); }));
        for (auto& cut : profile.cuts)
            cut.fixedRpm = 0;
        profile.drilling.rpm = 300;
        p.set("turning", profile.json());
        const auto automatic = pf::generate(p);
        QVERIFY(automatic.ok());
        for (const auto& program : automatic.project->programs)
            for (const auto& t : program.transitions)
                QVERIFY(t.rpm <= 300.);
    }

    void drillSpindleModes()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        QByteArray step;
        auto p = pf::importStep(root.filePath("Модели/Втулка с расточкой 28 мм.step"), &step);
        auto profile = pf::profileOf(p);
        const auto legacy = profile.json();
        QVERIFY(!legacy["drilling"].toObject().contains("speed"));
        QCOMPARE(pf::TurningProfile::fromJson(legacy).drilling.rpm, 340);
        profile.setDrillRpm(0);
        QCOMPARE(profile.drilling.speed, 48.067);
        QCOMPARE(profile.drilling.asCut().spindleRpm(45, 1200), 340.);
        profile.drilling.speed = 60;
        profile.setDrillRpm(350);
        QCOMPARE(profile.drilling.asCut().spindleRpm(45, 1200), 350.);
        profile.setDrillRpm(0);
        QCOMPARE(profile.drilling.speed, 60.);
        p.set("turning", profile.json());
        QTemporaryDir folder;
        const auto path = folder.filePath("automatic-drilling.pfpart");
        pf::writePartFile(path, {p, step});
        p = pf::readPartFile(path).parameters;
        QCOMPARE(pf::profileOf(p).json(), profile.json());
        const auto check = [&](int expected)
        {
            const auto result = pf::generate(p);
            QVERIFY2(result.ok(), result.errors.isEmpty() ? "No project" : qPrintable(result.errors.first().message));
            const auto& job = *result.project;
            const auto& first = job.programs.first();
            const auto t = std::ranges::find(first.transitions, QString("drill"), &pf::Transition::kind);
            QVERIFY(t != first.transitions.end());
            QCOMPARE(t->rpm, double(expected));
            QVERIFY(first.verification.ok);
            QVERIFY(first.text.contains("S" + QString::number(expected) + " M3"));
            const auto cards = pf::cardDocument(job);
            const auto row = std::ranges::find(cards.rows, t->id, &pf::CardRow::transition);
            QVERIFY(row != cards.rows.end());
            const auto rpm = std::ranges::find(cards.bindings, row->bindingPrefix + "rpm", &pf::CardBinding::key);
            QVERIFY(rpm != cards.bindings.end());
            QCOMPARE(rpm->value, QString::number(expected));
        };
        for (const auto& controller : {"sinumerik840dsl", "axioma"})
        {
            p.set("controller", controller);
            p.set("rpmMax", 1200.);
            profile.tools.last().drill->diameter = 45;
            p.set("turning", profile.json());
            check(424);
            profile.tools.last().drill->diameter = 46;
            p.set("turning", profile.json());
            check(415);
            p.set("rpmMax", 300.);
            check(300);
        }
    }

    void profileFeedFollowsActiveStage()
    {
        auto p = pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"));
        auto profile = pf::profileOf(p);
        for (auto& cut : profile.cuts)
        {
            cut.finishPass = false;
            cut.finishFeed = 0;
        }
        for (const auto& controller : {"sinumerik840dsl", "axioma"})
        {
            p.set("controller", controller);
            p.set("turning", profile.json());
            const auto result = pf::generate(p);
            QVERIFY2(result.ok(), result.errors.isEmpty() ? "No project" : qPrintable(result.errors.first().message));
            const auto& job = *result.project;
            QCOMPARE(job.programs.size(), 2);
            for (const auto& program : job.programs)
            {
                QVERIFY(pf::verify(program.text, job.parameters, program.setup).ok);
                for (const auto& t : program.transitions)
                {
                    QVERIFY(!t.finishing);
                    QVERIFY(t.feed > 0);
                }
            }

            auto dormant = profile;
            for (auto& cut : dormant.cuts)
            {
                cut.finishFeed = .163;
                cut.finishTool = "unused-tool";
            }
            auto stored = p;
            stored.set("finishAllowance", 0.);
            stored.set("turning", dormant.json());
            const auto other = pf::generate(stored);
            QVERIFY(other.ok());
            QCOMPARE(pf::profileOf(other.project->parameters).cuts.first().finishFeed, .163);
            QCOMPARE(pf::profileOf(other.project->parameters).cuts.first().finishTool, QString("unused-tool"));
            QCOMPARE(other.project->id, job.id);
            QCOMPARE(other.project->ncRevision, job.ncRevision);
            QCOMPARE(other.project->programs, job.programs);

            auto mixed = profile;
            auto& first = mixed.cuts.front();
            first.finishPass = true;
            p.set("turning", mixed.json());
            const auto invalid = pf::generate(p);
            QVERIFY(!invalid.project);
            QCOMPARE(invalid.errors.size(), 1);
            QCOMPARE(invalid.errors.first().field, first.surface);
            QVERIFY(invalid.errors.first().message.contains("чистовую подачу"));
            first.finishFeed = .117;
            p.set("turning", mixed.json());
            const auto valid = pf::generate(p);
            QVERIFY(valid.ok());
            int finishing = 0;
            for (const auto& program : valid.project->programs)
                for (const auto& t : program.transitions)
                    if (t.finishing)
                    {
                        QCOMPARE(t.surface, first.surface);
                        QCOMPARE(t.feed, .117);
                        ++finishing;
                    }
            QCOMPARE(finishing, 1);
            QVERIFY(valid.project->ncRevision != job.ncRevision);
            first.finishFeed = .118;
            p.set("turning", mixed.json());
            const auto changed = pf::generate(p);
            QVERIFY(changed.ok());
            QVERIFY(valid.project->ncRevision != changed.project->ncRevision);

            first.fixedRpm = 320;
            p.set("turning", mixed.json());
            const auto fixed = pf::generate(p);
            QVERIFY(fixed.ok());
            first.speed = 0;
            mixed.drilling.speed = 35;
            p.set("turning", mixed.json());
            const auto ignored = pf::generate(p);
            QVERIFY(ignored.ok());
            QCOMPARE(fixed.project->ncRevision, ignored.project->ncRevision);
            QCOMPARE(fixed.project->programs, ignored.project->programs);
            first.fixedRpm = 0;
            p.set("turning", mixed.json());
            QVERIFY(!pf::generate(p).ok());
        }
    }

    void independentFinishingTools()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        QByteArray step;
        auto p = pf::importStep(root.filePath("Модели/Втулка с расточкой 28 мм.step"), &step);
        auto profile = pf::profileOf(p);
        const auto shared = pf::generate(p);
        QVERIFY(shared.ok());
        for (const auto& cut : profile.cuts)
            QCOMPARE(cut.toolFor(true), cut.tool);

        profile.tools.append({"finish", "Чистовой наружный", false, 5, 2, 0, 0, .2});
        profile.tools.append({"bar", "Чистовая оправка", true, 6, 3, 36., 130., .3});
        for (auto& cut : profile.cuts)
            cut.finishTool = profile.tool(cut.tool)->internal ? "bar" : "finish";
        p.set("turning", profile.json());
        QTemporaryDir dir;
        const auto path = dir.filePath("finishing.pfpart");
        pf::writePartFile(path, {p, step});
        p = pf::readPartFile(path).parameters;
        QCOMPARE(pf::profileOf(p).json(), profile.json());
        for (const auto& controller : {"sinumerik840dsl", "axioma"})
        {
            p.set("controller", controller);
            const auto result = pf::generate(p);
            QVERIFY2(result.ok(), result.errors.isEmpty() ? "No project" : qPrintable(result.errors.first().message));
            const auto& job = *result.project;
            const auto cards = pf::cardDocument(job);
            const auto ok = QString::fromUtf8(wordXml(pf::technologyCard(job)));
            QVERIFY(ok.contains("T5/D2 Чистовой наружный, R0,2 мм"));
            QVERIFY(ok.contains("T6/D3 Чистовая оправка, R0,3 мм"));
            QCOMPARE(job.programs.size(), 2);
            for (const auto& program : job.programs)
            {
                QVERIFY(program.text.contains("T1 D1") && program.text.contains("T5 D2"));
                QVERIFY(program.text.contains("T2 D1") && program.text.contains("T6 D3"));
                QVERIFY(pf::verify(program.text, job.parameters, program.setup).ok);
                auto wrong = program.text;
                wrong.replace("T5 D2", "T1 D1");
                QVERIFY(!pf::verify(wrong, job.parameters, program.setup).ok);
                for (const auto& t : program.transitions)
                {
                    if (t.kind == "drill")
                    {
                        QCOMPARE(t.tool, QString("T3"));
                        continue;
                    }
                    const bool bore = t.kind == "inner";
                    const auto* tool = profile.tool(t.finishing ? (bore ? "bar" : "finish") : (bore ? "boring" : "outside"));
                    QCOMPARE(t.tool, "T" + QString::number(tool->number));
                    QCOMPARE(t.corrector, tool->corrector);
                    QCOMPARE(t.toolName, tool->name);
                    const auto row = std::ranges::find(cards.rows, t.id, &pf::CardRow::transition);
                    QVERIFY(row != cards.rows.end());
                    const auto radius = std::ranges::find(cards.bindings, row->bindingPrefix + "noseRadius", &pf::CardBinding::key);
                    QVERIFY(radius != cards.bindings.end());
                    QCOMPARE(radius->value, pf::localized(tool->noseRadius));
                }
            }
        }
        auto invalid = profile;
        invalid.tools.last().reach = 5;
        p.set("turning", invalid.json());
        QVERIFY(!pf::generate(p).ok());
        invalid = profile;
        invalid.tools.last().minBore = 48;
        p.set("turning", invalid.json());
        const auto errors = pf::validateProfile(p);
        QVERIFY(std::ranges::any_of(errors, [](const auto& e) { return e.toolId == "bar"; }));
        pf::TurningProfile repaired;
        QVERIFY(pf::boringReplacementProblem(p, "bar", *profile.tool("boring"), &repaired).isEmpty());
        QVERIFY(repaired.boresUsing("bar").isEmpty());
        for (const auto& cut : repaired.cuts)
            QCOMPARE(cut.tool, profile.tool(cut.tool)->internal ? "boring" : "outside");
        for (const auto& id : {"missing", "boring"})
        {
            invalid = profile;
            invalid.cuts.first().finishTool = id;
            p.set("turning", invalid.json());
            QVERIFY(!pf::generate(p).ok());
        }
        for (auto& cut : profile.cuts)
            cut.finishPass = false;
        p.set("turning", profile.json());
        const auto single = pf::generate(p);
        QVERIFY(single.ok());
        for (const auto& program : single.project->programs)
            QVERIFY(!program.text.contains("T5 D2") && !program.text.contains("T6 D3"));
    }
    void drillSolidStock()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        QByteArray step;
        auto p = pf::importStep(root.filePath("Модели/Втулка с расточкой 28 мм.step"), &step);
        auto profile = pf::profileOf(p);
        QVERIFY(!p.b("autoStockBore") && !p.b("simulationBlank"));
        QCOMPARE(p.n("stockBore"), 0.);
        QVERIFY(profile.needsDrilling(p));
        QVERIFY(profile.tools.last().drill);
        QCOMPARE(profile.tools.last().drill->diameter, 45.);
        QCOMPARE(profile.tools.last().id, profile.drilling.tool);
        QVERIFY(pf::generate(p).ok());
        p.set("simulationBlank", true);
        auto unassigned = profile;
        unassigned.drilling = {};
        p.set("turning", unassigned.json());
        QVERIFY(!pf::generate(p).ok());
        profile.tools.last().number = 5;
        const auto valid = profile.json();
        p.set("turning", valid);
        QTemporaryDir temp;
        const auto file = temp.filePath("drilled.pfpart");
        pf::writePartFile(file, {p, step});
        const auto saved = pf::readPartFile(file);
        QCOMPARE(saved.sourceStep, step);
        QCOMPARE(pf::profileOf(saved.parameters).json(), valid);
        for (const auto& controller : {"sinumerik840dsl", "axioma"})
        {
            p.set("controller", controller);
            const auto g = pf::generate(p);
            QVERIFY2(g.ok(), g.errors.isEmpty() ? "No project" : qPrintable(g.errors.first().message));
            const auto& job = *g.project;
            QCOMPARE(job.parameters.n("stockBore"), 0.);
            const auto& c = job.calculations;
            QCOMPARE(c.boreEntryDiameter, 45.);
            QCOMPARE(c.json().value("boreEntryDiameter").toDouble(), c.boreEntryDiameter);
            QCOMPARE(c.json().value("drillDepth").toDouble(), c.drillDepth);
            QCOMPARE(c.clearIn, 41.);
            const auto tip = 22.5 / std::tan(59 * std::acos(-1.) / 180.);
            QVERIFY(c.drillDepth - c.cutLength >= tip && c.drillDepth - c.cutLength < tip + .001);
            QVERIFY(c.drillDepth + p.n("clearanceZ") <= -c.jawsFrontZ + 1.e-8);
            const auto hole = pf::drilledStock(job.parameters, c);
            QCOMPARE(hole.points.size(), 6);
            QCOMPARE(hole.surfaces.size(), hole.points.size());
            QCOMPARE(hole.surfaces.at(3), QString("drill/tip"));
            QCOMPARE(hole.surfaces.at(4), QString("drill"));
            QCOMPARE(hole.points.at(3), QPointF(-c.drillDepth, 0));
            QCOMPARE(hole.points.at(4), QPointF(-c.cutLength, 22.5));
            QCOMPARE(hole.points.at(5), QPointF(0, 22.5));
            const auto& first = job.programs.first();
            QVector<pf::Transition> outside;
            for (const auto& t : first.transitions)
                if (t.kind == "outer" && !t.endChamfer)
                    outside.append(t);
            QCOMPARE(outside.size(), 4);
            QVERIFY(!outside[0].finishing && !outside[1].finishing && outside[2].finishing && outside[3].finishing);
            QCOMPARE(outside[1].startDiameter, outside[0].diameter);
            QCOMPARE(outside[1].startDiameter, 120. + 2 * p.n("finishAllowance"));
            QCOMPARE(outside[2].diameter, 100.);
            QCOMPARE(outside[3].diameter, 120.);
            QCOMPARE(outside[3].zStart, -104.);
            QCOMPARE(outside[3].zEnd, -c.targetLength - profile.tool("outside")->noseRadius);
            const auto& path = first.verification.moves;
            const auto joint = std::find_if(path.cbegin(), path.cend(), [&](const auto& m)
            { return outside[2].blocks.contains(m.line) && m.mode == "G1" && m.x == 120. && m.z == -104.; });
            QVERIFY(joint != path.cend() && joint + 1 != path.cend());
            QVERIFY(outside[3].blocks.contains((joint + 1)->line));
            QCOMPARE((joint + 1)->mode, QString("G1"));
            QCOMPARE((joint + 1)->x, 120.);
            QCOMPARE((joint + 1)->z, outside[3].zEnd);
            QCOMPARE(first.text.contains("\"CYLINDER\""), p.s("controller") == "sinumerik840dsl");
            QVERIFY(!first.text.contains("\"PIPE\""));
            int drills = 0, bores = 0;
            for (const auto& program : job.programs)
            {
                verifyStrokeRanges(program);
                for (const auto& t : program.transitions)
                {
                    if (t.kind == "drill")
                    {
                        QVERIFY(!program.setup.flipped);
                        QCOMPARE(t.zEnd, -c.drillDepth);
                        QCOMPARE(t.tool, QString("T5"));
                        QCOMPARE(t.rpm, 340.);
                        QCOMPARE(t.feed, .12);
                        QCOMPARE(t.blocks.size(), 4);
                        ++drills;
                    }
                    else if (t.kind == "inner")
                    {
                        QCOMPARE(drills, 1);
                        if (!bores++)
                            QCOMPARE(t.startDiameter, 45.);
                    }
                    else if (t.kind == "outer" && !program.setup.flipped)
                        QCOMPARE(drills, 0);
                }
            }
            QCOMPARE(drills, 1);
            QVERIFY(bores > 0);
            const auto plunge = "G1 X0 Z" + pf::number(-c.drillDepth) + " F0.12";
            QVERIFY(first.text.contains(plunge));
            for (const auto& wrong : {"G1 X1 Z-10 F0.12", "G1 X0 Z-10 F0.12", "G0 X0 Z-10", "G1 X0 Z-999 F0.12"})
                QVERIFY(!pf::verify(QString(first.text).replace(plunge, wrong), job.parameters, first.setup).ok);
            const auto mk = QString::fromUtf8(wordXml(pf::routeCard(job)));
            const auto ok = QString::fromUtf8(wordXml(pf::technologyCard(job)));
            QVERIFY(mk.contains("Круглый пруток") && mk.contains("Просверлить") && !mk.contains("Ø124/Ø45"));
            QVERIFY(ok.contains("Сверлить осевое отверстие") && ok.indexOf("Расточить") > ok.indexOf("Сверлить"));
            QVERIFY(ok.contains(pf::localized(-c.drillDepth)) && ok.contains("T5/D1 Сверло") && !ok.contains("Сверло, R"));
            QVERIFY(ok.contains("T5/D1 Сверло Ø45 мм, угол при вершине 118°"));
            auto renamed = profile;
            renamed.tools.last().name = "Сверло по стали";
            auto custom = p;
            custom.set("turning", renamed.json());
            const auto withName = pf::generate(custom);
            QVERIFY(withName.ok());
            QVERIFY(wordXml(pf::technologyCard(*withName.project)).contains("T5/D1 Сверло по стали, Ø45 мм"));
        }
        const auto fails = [&](const QString& field)
        {
            p.set("turning", profile.json());
            const auto errors = pf::validateProfile(p);
            return std::any_of(errors.begin(), errors.end(), [&](const auto& e) { return e.field == field; });
        };
        auto& bit = profile.tools.last();
        bit.drill->diameter = 43;
        p.set("turning", profile.json());
        const auto errors = pf::validateProfile(p);
        QVERIFY(std::any_of(errors.cbegin(), errors.cend(), [](const auto& e)
        {
            return e.toolId == "boring" && e.message.contains("Ø39") && e.message.contains("после сверления Ø43") &&
                   e.message.contains("нужно Ø44") && e.message.contains("Не хватает 1 мм по диаметру");
        }));
        bit.drill->diameter = profile.smallestBoreTarget();
        QVERIFY(fails("drillDiameter"));
        bit.drill->diameter = 45;
        bit.drill->angle = 180.;
        QVERIFY(fails("pointAngle"));
        bit.drill->angle = 118.;
        bit.reach = 120;
        QVERIFY(fails("reach"));
        bit.reach = 150;
        profile.drilling.rpm = 0;
        QVERIFY(fails("drillSpeed"));
        profile.drilling.speed = 3001;
        QVERIFY(fails("drillSpeed"));
        profile.drilling.speed = 0;
        profile.drilling.rpm = int(p.n("rpmMax")) + 1;
        QVERIFY(fails("drillRpm"));
        profile.drilling.rpm = 340;
        profile.drilling.feed = 0;
        QVERIFY(fails("drillFeed"));
        profile.drilling.feed = .12;
        p.set("autoBlankOverhang", false);
        p.set("blankOverhang", 133);
        QVERIFY(fails("blankOverhang"));
        p.set("autoBlankOverhang", true);
        p.set("stockBore", 45.);
        const auto pipe = pf::generate(p);
        QVERIFY(pipe.ok());
        QCOMPARE(pipe.project->calculations.drillDepth, 0.);
        QCOMPARE(pipe.project->calculations.clearIn, 41.);
        QVERIFY(!pipe.project->programs.first().text.contains(" DRILL"));
        QVERIFY(!QString::fromUtf8(wordXml(pf::technologyCard(*pipe.project))).contains("Сверлить"));
    }

    void endChamfersReachProfile_data()
    {
        QTest::addColumn<QString>("controller");
        QTest::addColumn<bool>("reverse");
        for (const auto& controller : {QString("axioma"), QString("sinumerik840dsl")})
            for (const bool reverse : {false, true})
                QTest::newRow(qPrintable(controller + (reverse ? "-left" : "-right"))) << controller << reverse;
    }

    void endChamfersReachProfile()
    {
        QFETCH(QString, controller);
        QFETCH(bool, reverse);
        pf::Parameters p;
        p.set("controller", controller);
        p.set("autoStock", true);
        pf::TurningProfile profile;
        profile.outer = {{"outside", {84.}, {90.}}};
        profile.inner = {{"bore", {52.}, {90.}}};
        profile.outer[0].frontChamfer = {3., 1.};
        profile.outer[0].backChamfer = {1., 2.};
        profile.inner[0].frontChamfer = {2., 3.};
        profile.inner[0].backChamfer = {1.5, 1.};
        pf::proposeRoute(profile, p);
        if (reverse)
            profile.changeFirstEnd(p);
        p.set("turning", profile.json());
        const auto generated = pf::generate(p);
        QVERIFY2(generated.ok(), generated.errors.isEmpty() ? "No project" : qPrintable(generated.errors.first().message));
        const auto& job = *generated.project;
        QCOMPARE(job.calculations.secondClampStart, profile.outer.first().frontChamfer.axial);
        const auto cards = pf::cardDocument(job);
        for (const auto& program : job.programs)
        {
            verifyStrokeRanges(program);
            const bool back = program.setup.flipped;
            const auto route = std::find_if(cards.rows.cbegin(), cards.rows.cend(),
                                             [&](const auto& row) { return row.key == "mk/" + program.setupId; });
            QVERIFY(route != cards.rows.cend());
            QVERIFY(route->text.contains("Снять наружную фаску и фаску входа в отверстие"));
            int finished = 0;
            for (const auto& t : program.transitions)
            {
                if (!t.endChamfer)
                    continue;
                const auto cylinder = std::find_if(program.transitions.cbegin(), program.transitions.cend(),
                    [&](const auto& step) { return !step.endChamfer && step.finishing && step.surface == t.surface; });
                int contourCuts = 0;
                for (qsizetype i = 1; i + 1 < program.moves.size(); ++i)
                {
                    const auto& from = program.moves[i - 1];
                    const auto& cut = program.moves[i];
                    if (cut.transition != t.id || cut.mode != "G1" || from.x == cut.x || from.z == cut.z)
                        continue;
                    QCOMPARE(from.z, 0.);
                    QVERIFY(cut.z < 0);
                    const auto& leave = program.moves[i + 1];
                    QCOMPARE(leave.mode, "G1");
                    QCOMPARE(leave.x, cut.x);
                    if (t.finishing && cylinder != program.transitions.cend())
                    {
                        QCOMPARE(leave.transition, cylinder->id);
                        QCOMPARE(cylinder->zStart, cut.z);
                        QVERIFY(leave.z < cut.z);
                    }
                    else
                    {
                        // On the opposite end the cylinder can already be finished in the first setup.
                        QCOMPARE(leave.transition, t.id);
                        QCOMPARE(leave.z, 0.);
                        QVERIFY(i + 2 < program.moves.size());
                        QCOMPARE(program.moves.at(i + 2).mode, "G0");
                        QVERIFY(program.moves.at(i + 2).z > 0.);
                    }
                    ++contourCuts;
                }
                QCOMPARE(contourCuts, t.passes.size());
                if (!t.finishing)
                    continue;
                ++finished;
                const auto& land = *profile.land(t.surface);
                const auto& edge = back ? land.backChamfer : land.frontChamfer;
                const auto tool = std::find_if(profile.tools.cbegin(), profile.tools.cend(),
                    [&](const auto& candidate) { return candidate.number == t.tool.mid(1).toInt(); });
                QVERIFY(tool != profile.tools.cend());
                const double sign = tool->internal ? -1. : 1.;
                const double faceRadius = sign * land.diameter.aim() / 2. - edge.radial;
                const double normal = std::hypot(edge.axial, edge.radial);
                const auto diagonal = std::find_if(program.moves.cbegin() + 1, program.moves.cend(), [&](const auto& m)
                    { return m.transition == t.id && m.mode == "G1" && m.z < 0 && m.x == land.diameter.aim(); });
                QVERIFY(diagonal != program.moves.cend());
                const auto from = std::prev(diagonal);
                QCOMPARE(from->z, 0.);
                QVERIFY(sign * (diagonal->x - from->x) > 0);
                // At each sampled position, the nose circle must be tangent to the independently
                // reconstructed nominal cone. Connecting its theoretical sharp corners would fail.
                for (const double u : {.25, .5, .75})
                {
                    const double centreQ = sign * std::lerp(from->x, diagonal->x, u) / 2. + tool->noseRadius;
                    const double centreZ = std::lerp(from->z, diagonal->z, u) + tool->noseRadius;
                    const double distance = (edge.axial * (centreQ - faceRadius) + edge.radial * centreZ) / normal;
                    QVERIFY(std::abs(distance - tool->noseRadius) < .001);
                }
                const auto row = std::find_if(cards.rows.cbegin(), cards.rows.cend(),
                                             [&](const auto& value) { return value.transition == t.id; });
                QVERIFY(row != cards.rows.cend());
                QVERIFY2(row->text.contains("Осевой катет " + pf::localized(edge.axial)) &&
                         row->text.contains("радиальный катет " + pf::localized(edge.radial)), qPrintable(row->text));
                QVERIFY(row->text.contains("База — " + profile.datumCaption(back)));
                for (const auto* suffix : {"chamferAxial", "chamferRadial"})
                {
                    const auto binding = std::find_if(cards.bindings.cbegin(), cards.bindings.cend(),
                        [&](const auto& entry) { return entry.key == row->bindingPrefix + suffix; });
                    QVERIFY(binding != cards.bindings.cend());
                    QCOMPARE(binding->sizeId, land.id + (back ? "/backChamfer" : "/frontChamfer"));
                }
                auto lines = program.text.split('\n');
                bool modified = false;
                for (auto& line : lines)
                    if (line.startsWith(QString("N%1 ").arg(diagonal->line)))
                    {
                        line.replace("G1 ", "G0 ");
                        line = line.section(" F", 0, 0);
                        modified = true;
                        break;
                    }
                QVERIFY(modified);
                QVERIFY(!pf::verify(lines.join('\n'), job.parameters, program.setup).ok);
            }
            QCOMPARE(finished, 2);
        }
    }

    void shaftChamfersLeadIntoFinishContour()
    {
        const auto folder = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        auto p = pf::importStep(folder.filePath("Модели/Наружное точение/Приводной вал 148 с двумя фасками.step"));
        for (const auto controller : {"sinumerik840dsl", "axioma"})
        {
            p.set("controller", controller);
            const auto result = pf::generate(p);
            QVERIFY2(result.ok(), result.errors.isEmpty() ? "No project" : qPrintable(result.errors.first().message));
            const auto cards = pf::cardDocument(*result.project);
            QCOMPARE(result.project->programs.size(), 2);
            for (const auto& program : result.project->programs)
            {
                verifyStrokeRanges(program);
                const auto& steps = program.transitions;
                const auto face = std::find_if(steps.cbegin(), steps.cend(), [](const auto& t) { return t.finishing; });
                QVERIFY(steps.cend() - face >= 3);
                QCOMPARE(face->kind, "face");
                const auto& chamfer = face[1];
                const auto& cylinder = face[2];
                QVERIFY(chamfer.endChamfer && chamfer.finishing);
                QCOMPARE(chamfer.title.section(", ", 0, 0), "Наружная фаска — чистовая");
                QVERIFY(!cylinder.endChamfer && cylinder.finishing);
                QCOMPARE(chamfer.surface, cylinder.surface);
                QCOMPARE(chamfer.tool, cylinder.tool);
                QCOMPARE(chamfer.corrector, cylinder.corrector);
                QCOMPARE(chamfer.zEnd, program.setup.flipped ? -1.234 : -2.234);
                QCOMPARE(cylinder.zStart, chamfer.zEnd);
                const auto& moves = program.verification.moves;
                const auto edge = std::find_if(moves.cbegin(), moves.cend(),
                    [&](const auto& m) { return m.line == chamfer.blocks.last(); });
                QVERIFY(edge != moves.cbegin() && moves.cend() - edge >= 2);
                QCOMPARE(edge[-1].z, 0.);
                QCOMPARE(edge->mode, "G1");
                QCOMPARE(edge->z, chamfer.zEnd);
                QCOMPARE(edge->x, cylinder.diameter);
                QCOMPARE(edge[1].line, cylinder.blocks.first());
                QCOMPARE(edge[1].mode, "G1");
                QCOMPARE(edge[1].x, edge->x);
                QVERIFY(edge[1].z < edge->z);
                const auto row = std::find_if(cards.rows.cbegin(), cards.rows.cend(),
                    [&](const auto& entry) { return entry.transition == chamfer.id; });
                QVERIFY(cards.rows.cend() - row >= 2);
                QVERIFY(row->text.contains("фаску"));
                QCOMPARE(row[1].transition, cylinder.id);
                QVERIFY(!row[1].text.contains("От торца до начала участка 0 мм"));
            }
        }
    }

    void endChamferLimits()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        pf::TurningProfile profile;
        profile.outer = {{"cylinder", {64.}, {30.}}};
        pf::proposeRoute(profile, p);
        QCOMPARE(pf::profileCalculations(p, profile).availableSecondGrip, 25.);
        profile.outer.first().frontChamfer = {1., 1.};
        p.set("turning", profile.json());
        const auto clamp = pf::profileCalculations(p, profile);
        QCOMPARE(clamp.availableSecondGrip, 24.);
        QCOMPARE(clamp.secondClampEnd, 0.);
        QVERIFY(!pf::generate(p).ok());

        profile.outer.first().length.nominal = 90.;
        profile.outer.first().frontChamfer = {};
        profile.outer.first().backChamfer = {64., 1.};
        p.set("turning", profile.json());
        const auto blocked = pf::generate(p);
        QVERIFY(!blocked.ok());
        QVERIFY(std::any_of(blocked.errors.cbegin(), blocked.errors.cend(),
            [](const auto& error) { return error.message.contains("кулачков при выходе с фаски"); }));

        profile.outer.first().backChamfer = {1., 1.};
        profile.outer.append({"shoulder", {48.}, {30.}});
        pf::proposeRoute(profile, p);
        p.set("turning", profile.json());
        const auto shoulder = pf::generate(p);
        QVERIFY(!shoulder.ok());
        QVERIFY(std::any_of(shoulder.errors.cbegin(), shoulder.errors.cend(),
            [](const auto& error) { return error.field == "cylinder" && error.message.contains("левая кромка") &&
                                           error.message.contains("фаска промежуточного уступа"); }));
        profile.outer.first().length.nominal = .5;
        const auto incompatible = pf::profileChamferProblems(profile);
        QVERIFY(std::any_of(incompatible.cbegin(), incompatible.cend(), [](const auto& error) {
            return error.field == "cylinder" && error.message.contains("левая кромка") &&
                   error.message.contains("0,5 мм");
        }));
    }

    void endChamferWallAtToleranceLimits_data()
    {
        QTest::addColumn<double>("diameter");
        QTest::addColumn<bool>("valid");
        QTest::newRow("positive-wall") << 55.75 << true;
        QTest::newRow("contact") << 55.8 << false;
        QTest::newRow("overlap") << 55.9 << false;
    }
    void endChamferWallAtToleranceLimits()
    {
        QFETCH(double, diameter);
        QFETCH(bool, valid);
        pf::Parameters p;
        p.set("autoStockDiameter", true);
        p.set("autoStockBore", true);
        pf::TurningProfile profile;
        profile.outer = {{"od", {60., -.1, .1}, {65.}, {}, {1., 1.}}};
        profile.inner = {{"id", {diameter, -.1, .1}, {65.}, {}, {1., 1.}}};
        pf::proposeRoute(profile, p);
        for (const bool flip : {false, true})
        {
            if (flip)
                profile.changeFirstEnd(p);
            p.set("turning", profile.json());
            const auto result = pf::generate(p);
            QCOMPARE(result.ok(), valid);
            if (!valid)
                QVERIFY(std::any_of(result.errors.cbegin(), result.errors.cend(), [](const auto& error) {
                    return error.message.contains("фаск") && error.message.contains("допуск");
                }));
        }
    }

    void endChamferAxialTolerance()
    {
        for (const double c : {.899, .900, .901})
        {
            pf::TurningProfile bore, closingBore, shoulder;
            bore.outer = closingBore.outer = {{"od", {80.}, {65.}}};
            bore.inner = {{"id1", {60.}, {1.3, -.4, .4}, {}, {c, c}}, {"id2", {50.}, {63.7}}};
            closingBore.inner = {{"id1", {50.}, {63.7, -.4, .4}}, {"id2", {60.}, {1.3}, {}, {}, {c, c}}};
            shoulder.outer = {{"od1", {70.}, {1.3, -.4, .4}, {}, {c, c}}, {"od2", {80.}, {63.7}}};
            for (auto profile : {bore, closingBore, shoulder})
            {
                pf::Parameters p;
                p.set("autoStockDiameter", true);
                p.set("autoStockBore", true);
                pf::proposeRoute(profile, p);
                for (const bool flip : {false, true})
                {
                    if (flip)
                        profile.changeFirstEnd(p);
                    p.set("turning", profile.json());
                    const auto result = pf::generate(p);
                    QCOMPARE(result.ok(), c < .9);
                    if (c >= .9)
                        QVERIFY(std::any_of(result.errors.cbegin(), result.errors.cend(), [](const auto& error) {
                            return error.message.contains("фасок") && error.message.contains("допуск");
                        }));
                }
            }
        }
    }

    void spacerRingCannotRegrip()
    {
        const auto cmake = QFINDTESTDATA("../CMakeLists.txt");
        QVERIFY(!cmake.isEmpty());
        auto parameters = pf::importStep(QFileInfo(cmake).dir().filePath(QStringLiteral("tests/fixtures/turning/Проставочное кольцо 110×82×16.step")));
        auto profile = pf::profileOf(parameters);
        QCOMPARE(profile.total(), 16.);
        QCOMPARE(profile.outer.size(), 1);
        for (const bool flip : {false, true})
        {
            if (flip)
                profile.changeFirstEnd(parameters);
            parameters.set("turning", profile.json());
            const auto c = pf::profileCalculations(parameters, profile);
            QCOMPARE(c.gripLength, 25.); // Raw stock held during setup 010.
            QCOMPARE(c.availableSecondGrip, 9.5);
            QCOMPARE(c.secondClampEnd, 0.);
            const auto generation = pf::generate(parameters);
            QVERIFY(!generation.project);
            QCOMPARE(generation.errors.size(), 1);
            QCOMPARE(generation.errors.first().field, QString("firstSetupDatum"));
            QCOMPARE(generation.errors.first().message,
                     QString("Для зажима детали после переворота (020) нужно 25 мм одного диаметра. "
                             "Доступно 9,5 мм, не хватает 15,5 мм. Пояс на детали — «Шейка 1», Ø110, длина 13 мм. "
                             "У торца в 020 остаются свободными 5 мм. Если начать с другого торца, доступно 9,5 мм. "
                             "Для этой детали нужна другая схема закрепления."));
        }
    }

    void chamferedPartExport_data()
    {
        QTest::addColumn<QString>("partName");
        QTest::addColumn<bool>("hasBore");
        QTest::newRow("drive-shaft") << QString("Приводной вал 148 с двумя фасками.step") << false;
        QTest::newRow("pulley") << QString("Шкив 90 с двумя канавками.step") << true;
    }

    void chamferedPartExport()
    {
        QFETCH(QString, partName);
        QFETCH(bool, hasBore);
        const auto cmake = QFINDTESTDATA("../CMakeLists.txt");
        QVERIFY(!cmake.isEmpty());
        auto p = pf::importStep(turningSamples(QFileInfo(cmake).dir()).value(partName));
        auto profile = pf::profileOf(p);
        QCOMPARE(profile.total(), hasBore ? 76. : 148.);
        if (hasBore)
        {
            QVERIFY(!pf::generate(p).ok());
            const auto problems = pf::validateProfile(p);
            QCOMPARE(problems.size(), 1);
            QCOMPARE(problems.first().toolId, QString("boring"));
            QCOMPARE(problems.first().affectedBores.size(), 2);
            for (const auto& fragment : {"Ø28", "Ø44", "Ø24", "Отверстие 1", "Отверстие 2", "Не хватает 16 мм", "010 · "})
                QVERIFY2(problems.first().message.contains(fragment), qPrintable(problems.first().message));
            const pf::ProfileTool smaller{"small", "Малая оправка", true, 5, 1, 24., 125., .4};
            auto tooShort = smaller;
            tooShort.reach = 5.;
            QVERIFY(!pf::boringReplacementProblem(p, "boring", tooShort).isEmpty());
            const auto reason = pf::boringReplacementProblem(p, "boring", smaller, &profile);
            QVERIFY2(reason.isEmpty(), qPrintable(reason));
            QCOMPARE(profile.boresUsing("small").size(), 2);
            QCOMPARE(profile.tool("boring")->minBore, 40.);
            p.set("turning", profile.json());
        }
        QVERIFY(profile.outer.first().frontChamfer.present() && profile.outer.last().backChamfer.present());
        const auto generation = pf::generate(p);
        QVERIFY2(generation.ok(), generation.errors.isEmpty() ? "No project" : qPrintable(generation.errors.first().message));
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto files = pf::exportProject(*generation.project, directory.path());
        QCOMPARE(files.size(), 4);
        int boreEntries = 0;
        for (const auto& program : generation.project->programs)
        {
            QFile nc(QFileInfo(files.first()).dir().filePath(program.fileName));
            QVERIFY(nc.open(QIODevice::ReadOnly));
            const auto code = nc.readAll();
            QVERIFY(code.contains("OD CHAMFER"));
            boreEntries += code.contains("BORE CHAMFER");
        }
        QCOMPARE(boreEntries, hasBore ? 1 : 0);
        QFile operationCard(files.at(1));
        QVERIFY(operationCard.open(QIODevice::ReadOnly));
        QVERIFY(wordXml(operationCard.readAll()).contains("Осевой катет"));
    }

    void exportNominalStepModel()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("Изменённая деталь.step");
        pf::Parameters p;
        auto profile = doubleCounterbore(p);
        profile.outer[0].diameter = {83., -.3, -.1, {}};
        p.set("turning", profile.json());
        p.set("stockDiameter", 1.); // A machining error must not prevent nominal geometry export.
        pf::exportStep(p, path);
        const auto model = pf::profileOf(pf::importStep(path));
        QCOMPARE(model.outer.size(), 4);
        QCOMPARE(model.outer.first().diameter.nominal, 83.);
        QCOMPARE(model.inner.size(), 3);
        QCOMPARE(model.inner.first().diameter.nominal, 66.);
        QCOMPARE(model.inner.first().length.nominal, 16.);
        const auto stepData = [&]
        {
            QFile file(path);
            if (!file.open(QFile::ReadOnly))
                return QByteArray();
            const auto bytes = file.readAll();
            return bytes.mid(bytes.indexOf("\nDATA;"));
        };
        const auto before = stepData();
        QVERIFY(before.startsWith("\nDATA;"));
        profile.changeFirstEnd(p);
        p.set("turning", profile.json());
        pf::exportStep(p, path);
        QCOMPARE(stepData(), before);
        profile.inner.last().diameter.nominal = 100.;
        p.set("turning", profile.json());
        QVERIFY_THROWS_EXCEPTION(pf::StepDimensionError, pf::exportStep(p, path));
        QCOMPARE(stepData(), before);

        pf::Parameters sleeve;
        pf::exportStep(sleeve, path);
        const auto legacy = pf::profileOf(pf::importStep(path));
        QCOMPARE(legacy.total(), sleeve.n("length"));
        QCOMPARE(legacy.inner.size(), 2);
        const auto groove = pf::importStep(QFINDTESTDATA("data/step/grooved-roller.step"));
        pf::exportStep(groove, path);
        const auto solid = pf::profileOf(pf::importStep(path));
        QCOMPARE(solid.outer.size(), pf::profileOf(groove).outer.size());
        QVERIFY(solid.inner.isEmpty());
    }

    void chamferGeometrySurvivesStepAndPart()
    {
        pf::Parameters p;
        pf::TurningProfile profile;
        profile.outer = {{"front-od", {84.}, {28.}, {}, {2., 1.5}, {2.5, .75}},
                         {"rear-od", {60.}, {42.}, {}, {}, {3., 1.}}};
        profile.inner = {{"front-id", {46.}, {26.}, {}, {4., 1.25}, {}},
                         {"rear-id", {32.}, {44.}, {}, {1., .75}, {2., 1.25}}};
        pf::proposeRoute(profile, p);
        QVERIFY(pf::profileChamferProblems(profile).isEmpty());
        const auto boundary = pf::profileOutline(profile);
        QCOMPARE(boundary.selectableSurface(0), QString("front-od/frontChamfer"));
        QCOMPARE(boundary.points[0], QPointF(0, 40.5));
        QCOMPARE(boundary.points[1], QPointF(-2, 42));
        const auto rings = pf::sectionProjectionEdges(profile);
        QVERIFY(rings.contains(QLineF(0, 24.25, 0, -24.25)));
        QVERIFY(rings.contains(QLineF(-4, 23, -4, -23)));
        QVERIFY(rings.contains(QLineF(-70, 17.25, -70, -17.25)));
        const auto verify = [&](const pf::TurningProfile& data) {
            auto pr = data;
            if (pr.outer.first().diameter.nominal != 84.)
                pr.reverseGeometry();
            for (const bool inside : {false, true})
            {
                const auto& wanted = inside ? profile.inner : profile.outer;
                const auto& actual = inside ? pr.inner : pr.outer;
                QCOMPARE(actual.size(), wanted.size());
                for (qsizetype i = 0; i < actual.size(); ++i)
                {
                    QCOMPARE(actual[i].diameter.nominal, wanted[i].diameter.nominal);
                    QCOMPARE(actual[i].length.nominal, wanted[i].length.nominal);
                    QCOMPARE(actual[i].frontChamfer.axial, wanted[i].frontChamfer.axial);
                    QCOMPARE(actual[i].frontChamfer.radial, wanted[i].frontChamfer.radial);
                    QCOMPARE(actual[i].backChamfer.axial, wanted[i].backChamfer.axial);
                    QCOMPARE(actual[i].backChamfer.radial, wanted[i].backChamfer.radial);
                }
            }
        };
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("chamfers.step"), saved = directory.filePath("chamfers.pfpart");
        p.set("turning", profile.json());
        pf::exportStep(p, path);
        QByteArray source;
        auto imported = pf::importStep(path, &source);
        auto roundTrip = pf::profileOf(imported);
        verify(roundTrip);
        roundTrip.changeFirstEnd(imported);
        verify(roundTrip);
        imported.set("turning", roundTrip.json());
        pf::writePartFile(saved, {imported, source});
        const auto reopened = pf::readPartFile(saved);
        verify(pf::profileOf(reopened.parameters));
        pf::exportStep(reopened.parameters, path);
        verify(pf::profileOf(pf::importStep(path)));

        auto invalid = profile;
        invalid.outer.first().backChamfer.axial = 26;
        QVERIFY(!pf::profileChamferProblems(invalid).isEmpty());
        invalid = profile;
        invalid.inner.last().frontChamfer.radial = 7; // Ø32 -> Ø46 consumes the full shoulder.
        QVERIFY(!pf::profileChamferProblems(invalid).isEmpty());
        invalid = profile;
        invalid.outer.first().frontChamfer.radial = 17.75; // Touches Ø46 + 2 * 1.25 at the face.
        QVERIFY(!pf::profileChamferProblems(invalid).isEmpty());
        p.set("turning", invalid.json());
        QVERIFY_THROWS_EXCEPTION(pf::StepDimensionError, pf::exportStep(p, path));
    }

    void rejectsUnsupportedTaperWithFacePreview()
    {
        try
        {
            pf::importStep(QFINDTESTDATA("data/step/taper-between-cylinders.step"));
            QFAIL("A continuous taper between cylinders is not a chamfer");
        }
        catch (const pf::StepGeometryError& error)
        {
            QVERIFY(QString::fromUtf8(error.what()).contains("Конический участок"));
            QVERIFY(std::any_of(error.preview.cbegin(), error.preview.cend(), [](const auto& edge) {
                return edge.toObject()["highlight"].toBool();
            }));
        }
    }

    void chamferedSampleTopology()
    {
        const auto files = turningSamples(QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir());
        struct Sample { QString name; double length; int outside, inside, chamfers; };
        for (const auto& sample : QList<Sample>{
                 {"Проставочное кольцо 110×82×16.step", 16., 1, 1, 4},
                 {"Приводной вал 148 с двумя фасками.step", 148., 4, 0, 2},
                 {"Шкив 90 с двумя канавками.step", 76., 6, 2, 3}})
        {
            const auto part = pf::importStep(files.value(sample.name));
            const auto pr = pf::profileOf(part);
            QCOMPARE(pr.total(), sample.length);
            QCOMPARE(pr.outer.size(), sample.outside);
            QCOMPARE(pr.inner.size(), sample.inside);
            int count = 0;
            for (const auto* chain : {&pr.outer, &pr.inner})
                for (const auto& land : *chain)
                    for (const auto& bevel : {land.frontChamfer, land.backChamfer})
                        if (bevel.present())
                        {
                            QCOMPARE(bevel.axial, bevel.radial);
                            ++count;
                        }
            QCOMPARE(count, sample.chamfers);
            QVERIFY(pf::profileChamferProblems(pr).isEmpty());
        }
    }

    void counterboreToleranceAcrossClosingLand()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        pf::TurningProfile base;
        base.outer = {{"front-neck", {80.}, {20.}}, {"waist", {54.}, {60.}}, {"rear-neck", {80.}, {20.}}};
        base.inner = {{"front-pocket", {60.}, {10.}}, {"through", {32.}, {75.}}, {"rear-pocket", {62.}, {15.}}};
        base.derivedBoreId = "through";
        pf::proposeRoute(base, p);
        for (const double extraDepth : {4.999, 5., 5.001})
            for (const bool flip : {false, true})
            {
                auto profile = base;
                profile.inner.last().length.upper = extraDepth;
                if (flip)
                    profile.changeFirstEnd(p);
                p.set("turning", profile.json());
                const auto errors = pf::validateProfile(p);
                const auto cutsThroughWaist = std::any_of(errors.cbegin(), errors.cend(), [](const auto& error)
                {
                    return error.field == "rear-pocket" && error.message.contains("пересекает наружную поверхность");
                });
                QCOMPARE(cutsThroughWaist, extraDepth > 5.);
                const auto disconnectedJoint = std::any_of(errors.cbegin(), errors.cend(), [](const auto& error)
                {
                    return error.field == "rear-pocket" && error.message.contains("На общем уступе");
                });
                QCOMPARE(disconnectedJoint, extraDepth == 5.);
            }
    }

    void steppedProfileWallRequiresMaterialJoint_data()
    {
        QTest::addColumn<bool>("alignedSteps");
        QTest::addColumn<double>("bore");
        QTest::addColumn<bool>("valid");
        QTest::newRow("step-positive-wall") << true << 59.999 << true;
        QTest::newRow("step-edge-only") << true << 60. << false;
        QTest::newRow("step-disconnected-rings") << true << 62. << false;
        QTest::newRow("range-positive-wall") << false << 59.979 << true;
        QTest::newRow("range-exact-contact") << false << 59.980 << false;
        QTest::newRow("range-overlap") << false << 59.981 << false;
    }

    void steppedProfileWallRequiresMaterialJoint()
    {
        QFETCH(bool, alignedSteps);
        QFETCH(double, bore);
        QFETCH(bool, valid);
        for (const bool flip : {false, true})
        {
            pf::Parameters p;
            p.set("autoStockDiameter", true);
            p.set("autoStockBore", true);
            p.set("partName", "Wall validation audit");
            pf::TurningProfile profile;
            if (alignedSteps)
            {
                profile.outer = {{"outer1", {60.}, {40.}}, {"outer2", {80.}, {60.}}};
                profile.inner = {{"bore1", {50.}, {40.}}, {"bore2", {bore}, {60.}}};
            }
            else
            {
                profile.outer = {{"outer1", {60., -.019, .019}, {65.}}};
                profile.inner = {{"bore1", {bore, -.001, .001}, {65.}}};
            }
            profile.derivedBoreId = "bore1";
            pf::proposeRoute(profile, p);
            if (flip)
                profile.changeFirstEnd(p);
            p.set("turning", profile.json());

            const QString expectedField = alignedSteps ? "bore2" : "bore1";
            const QString diagnosis = alignedSteps ? "На общем уступе" : "пересекает наружную поверхность";
            const auto diagnosed = [&](const QVector<pf::Error>& errors)
            {
                return std::any_of(errors.cbegin(), errors.cend(), [&](const auto& issue)
                { return issue.field == expectedField && issue.message.contains(diagnosis); });
            };
            QCOMPARE(diagnosed(pf::validateProfile(p)), !valid);
            const auto generated = pf::generate(p);
            QCOMPARE(generated.ok(), valid);
            QCOMPARE(diagnosed(generated.errors), !valid);
        }
    }

    void derivedBoreAtToleranceLimits()
    {
        auto p = pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"));
        auto original = pf::profileOf(p);
        original.outer[0].length = {32., -2., 2., {}};
        original.outer[1].length = {28., 0., 0., {}};
        for (const double depth : {59., 56., 55.999})
        {
            auto pr = original;
            pr.inner[0].length = {depth, -2., 2., {}};
            const auto residual = pr.inner.last().id;
            for (int end = 0; end < 2; ++end)
            {
                p.set("turning", pr.json());
                const auto errors = pf::validateProfile(p);
                const auto conflict = std::find_if(errors.cbegin(), errors.cend(), [&](const auto& e)
                { return e.field == residual && e.message.contains("Остаточная длина"); });
                QCOMPARE(conflict != errors.cend(), depth >= 56.);
                if (depth == 59.)
                    QVERIFY(conflict->message.contains("58 − 61 = -3"));
                pr.changeFirstEnd(p);
            }
        }
        // Both independent depths contribute to the extremum, even when each fits individually.
        auto extra = original.inner.first();
        extra.id = "middle";
        extra.length = {29., -1., 1., {}};
        original.inner[0].length = {28., -1., 1., {}};
        original.inner.insert(1, extra);
        p.set("turning", original.json());
        const auto errors = pf::validateProfile(p);
        QVERIFY(std::any_of(errors.cbegin(), errors.cend(), [](const auto& e)
                            { return e.message.contains("58 − 59 = -1"); }));
    }

    void lastLandNoseRunout()
    {
        auto p = pf::importStep(QFINDTESTDATA("data/step/three-land-shaft.step"));
        auto pr = pf::profileOf(p);
        for (auto& tool : pr.tools)
            tool.noseRadius = .8;
        p.set("turning", pr.json());
        for (const auto* controller : {"sinumerik840dsl", "axioma"})
            for (const double stock : {.1, .799, .8, .801})
            {
                p.set("controller", controller);
                p.set("trimAllowance", stock);
                const auto result = pf::generate(p);
                const auto& last = pr.outer.last().id;
                if (stock < .8)
                {
                    QVERIFY2(result.ok(), result.errors.isEmpty() ? "" : qPrintable(result.errors.first().message));
                    const auto& operations = result.project->programs;
                    QVERIFY(std::none_of(operations.first().transitions.cbegin(), operations.first().transitions.cend(),
                                         [&](const auto& t) { return t.surface == last; }));
                    QVERIFY(std::any_of(operations.last().transitions.cbegin(), operations.last().transitions.cend(),
                                        [&](const auto& t) { return t.surface == last && t.zEnd < 0; }));
                    continue;
                }
                QVERIFY2(result.ok(), result.errors.isEmpty() ? "" : qPrintable(result.errors.first().message));
                const auto& program = result.project->programs.first();
                int stages = 0;
                for (const auto& t : program.transitions)
                    if (t.surface == last)
                    {
                        QCOMPARE(t.zEnd, t.finishing ? pf::roundTo(-pr.total(true) - .8)
                                                   : result.project->calculations.partingFrontZ);
                        QVERIFY(t.zEnd + .8 <= -pr.total(true) + 1.e-8);
                        ++stages;
                    }
                QCOMPARE(stages, 2);
                for (const auto& op : result.project->programs)
                    QVERIFY(op.verification.ok);
            }
    }

    void profilePassLimit()
    {
        pf::Parameters p;
        pf::TurningProfile profile;
        profile.outer.append({"od1", {60., 0., 0., {}}, {50., 0., 0., {}}});
        pf::proposeRoute(profile, p);
        for (auto& cut : profile.cuts)
        {
            cut.finishPass = false;
            cut.depth = cut.surface == "front" ? .001 : 2.;
        }
        p.set("autoStock", true);
        p.set("trimAllowance", 1.);
        p.set("turning", profile.json());
        for (int count : {399, 400, 401})
        {
            p.set("frontFacingAllowance", (count - 2) / 1000.);
            const auto result = pf::generate(p);
            QCOMPARE(result.ok(), count <= 400);
            if (!result.ok())
            {
                QVERIFY(std::any_of(result.errors.cbegin(), result.errors.cend(), [](const auto& e)
                                    { return e.field == "route" && e.message.contains("400"); }));
                continue;
            }
            qsizetype actual = 0;
            for (const auto& program : result.project->programs)
                for (const auto& t : program.transitions)
                    actual += t.passes.size();
            QCOMPARE(actual, count);
        }
        // An allowance entirely inside the finishing stock produces no roughing stage.
        for (auto& cut : profile.cuts)
            if (cut.surface == "back")
                cut.finishPass = true;
        p.set("turning", profile.json());
        p.set("frontFacingAllowance", .398);
        p.set("trimAllowance", .4);
        p.set("finishAllowance", .4);
        const auto finishingOnly = pf::generate(p);
        QVERIFY(finishingOnly.ok());
        QCOMPARE(finishingOnly.project->programs.last().transitions.size(), 1);
        QCOMPARE(finishingOnly.project->programs.last().transitions.first().passes.size(), 1);

        auto roller = pf::importStep(QFINDTESTDATA("data/step/grooved-roller.step"));
        auto grooved = pf::profileOf(roller);
        for (auto& cut : grooved.cuts)
        {
            cut.finishPass = false;
            cut.depth = cut.surface == "front" ? .001 : 2.;
        }
        roller.set("turning", grooved.json());
        // Two OD passes, one rear facing pass and three radial passes from Ø72 to Ø60 at three groove positions.
        roller.set("frontFacingAllowance", .388);
        const auto limit = pf::generate(roller);
        QVERIFY2(limit.ok(), limit.errors.isEmpty() ? "" : qPrintable(limit.errors.first().message));
        roller.set("frontFacingAllowance", .389);
        const auto over = pf::generate(roller);
        QVERIFY(!over.ok());
        QVERIFY(std::any_of(over.errors.cbegin(), over.errors.cend(), [](const auto& e)
                            { return e.field == "route" && e.message.contains("400"); }));
    }

    void assignBoreUsingJawClearance()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        pf::TurningProfile profile;
        profile.outer = {{"seat", {76.}, {35.}}, {"flange", {98.}, {12.}}, {"rear", {80.}, {28.}}};
        profile.inner = {{"entry", {63.}, {18.}}, {"bore", {52.}, {37.}}, {"backBore", {58.}, {20.}}};
        pf::proposeRoute(profile, p);
        const auto findCut = [](auto& model) -> auto& {
            return *std::find_if(model.cuts.begin(), model.cuts.end(), [](const auto& cut) { return cut.surface == "bore"; });
        };
        auto& saved = findCut(profile);
        saved.setup = "020";
        saved.feed = .175;
        saved.finishPass = false;
        p.set("turning", profile.json());
        const auto actual = pf::resolveProfile(p);
        auto resolved = pf::profileOf(actual);
        QCOMPARE(findCut(resolved).setup, "010");
        QCOMPARE(findCut(resolved).tool, saved.tool);
        QCOMPARE(findCut(resolved).feed, .175);
        QVERIFY(!findCut(resolved).finishPass);
        QCOMPARE(pf::resolveProfile(actual).json(), actual.json());
        const auto job = pf::generate(actual);
        QVERIFY2(job.ok(), job.errors.isEmpty() ? "" : qPrintable(job.errors.first().message));
        for (const auto& plan : job.project->programs)
            for (const auto& t : plan.transitions)
                if (t.surface == "bore")
                    QVERIFY(t.id.startsWith("010."));
        for (auto& tool : profile.tools)
            if (tool.internal) tool.reach = 30;
        p.set("turning", profile.json());
        const auto errors = pf::validateProfile(p);
        QVERIFY(std::any_of(errors.cbegin(), errors.cend(), [](const auto& e) {
            return e.field == "bore" && e.message.contains("зазор до кулачков") &&
                   e.message.contains("2 мм") && e.message.contains("010") && e.message.contains("020");
        }));
    }

    void longThroughBore_data()
    {
        QTest::addColumn<QString>("controller");
        QTest::addColumn<QString>("fixture");
        for (const QString cnc : {"sinumerik840dsl", "axioma"})
            for (const QString shape : {"balanced", "jaw-limited", "short", "too-long", "small-entry", "one-mm-short"})
                QTest::newRow(qPrintable(cnc + "-" + shape)) << cnc << shape;
    }

    void longThroughBore()
    {
        QFETCH(QString, controller);
        QFETCH(QString, fixture);
        pf::Parameters p;
        p.set("controller", controller);
        p.set("autoStock", true);
        pf::TurningProfile pr;
        pr.outer = {{"od1", {32.}, {13.}}, {"groove", {28.}, {4.}}, {"od3", {32.}, {26.}},
                    {"od4", {44.}, {fixture == "short" ? 12. : 95.}}};
        if (fixture == "jaw-limited")
            pr.outer = {{"a", {32.}, {18.}}, {"b", {36.}, {21.}}, {"c", {40.}, {23.}}, {"d", {44.}, {76.}}};
        pr.inner = {{"id1", {20.}, {pr.total()}}};
        pf::proposeRoute(pr, p);
        for (auto& t : pr.tools)
            if (t.internal)
            {
                t.minBore = fixture == "small-entry" ? 40. : 14.;
                t.reach = fixture == "too-long" ? 70. : fixture == "one-mm-short" ? 139. : 125.;
            }
        p.set("turning", pr.json());
        const auto job = pf::generate(p);
        if (fixture == "too-long" || fixture == "small-entry")
        {
            QVERIFY(!job.ok());
            QVERIFY(std::any_of(job.errors.begin(), job.errors.end(), [&](const auto& e) {
                return e.field == "id1" && e.message.contains(fixture == "small-entry" ? "вход" : "перекрытием");
            }));
            return;
        }
        QVERIFY2(job.ok(), job.errors.isEmpty() ? "No project" : qPrintable(job.errors.first().message));
        const auto& project = *job.project;
        const auto doc = pf::cardDocument(project);
        QSet<QString> rowKeys;
        double finished[2]{};
        for (const auto& program : project.programs)
        {
            QVERIFY(program.verification.ok);
            for (const auto& t : program.transitions)
                if (t.surface == "id1")
                {
                    const bool split = fixture != "short";
                    QCOMPARE(t.splitBore, split);
                    QVERIFY(split || !program.setup.flipped);
                    const auto row = std::find_if(doc.rows.cbegin(), doc.rows.cend(), [&](const auto& r) {
                        return r.card == "ОК" && r.transition == t.id;
                    });
                    QVERIFY(row != doc.rows.cend());
                    QVERIFY(!rowKeys.contains(row->key));
                    rowKeys.insert(row->key);
                    QVERIFY2(row->error.isEmpty(), qPrintable(row->error));
                    QVERIFY(row->text.contains(pf::localized(-t.zEnd) + " мм"));
                    if (!t.finishing)
                        continue;
                    // Measure the swept cylinder in the independently parsed NC, not the planner's claimed depth.
                    double& depth = finished[program.setup.flipped ? 1 : 0];
                    const auto& moves = program.verification.moves;
                    for (qsizetype i = 1; i < moves.size(); ++i)
                        if (t.blocks.contains(moves[i].line) && moves[i].mode == "G1" &&
                            moves[i].x == 20. && moves[i - 1].x == 20. && moves[i].z < moves[i - 1].z)
                            depth = std::max(depth, -moves[i].z);
                    QCOMPARE(depth, -t.zEnd);
                    QVERIFY(-program.setup.jawsFrontZ - depth >= 2. - 1.e-8);
                }
        }
        if (fixture == "short")
        {
            QCOMPARE(finished[0], 55.4); // Only the R0.4 tangency passes the end of the finished bore.
            QCOMPARE(finished[1], 0.);
            return;
        }
        QCOMPARE(rowKeys.size(), 4);
        QCOMPARE(pf::roundTo(finished[0] + finished[1] - 2 * .4 - pr.total()), .8);
        if (fixture == "jaw-limited")
        {
            QCOMPARE(finished[1], 49.);
            QVERIFY(finished[0] > finished[1]);
        }
        else
        {
            QCOMPARE(finished[0], 69.8);
            QCOMPARE(finished[1], 69.8);
        }
    }

    void remainingStockAcrossSetups_data()
    {
        QTest::addColumn<QString>("part");
        QTest::addColumn<QString>("controller");
        for (const QString type : {"drum", "hub", "stepped-shaft", "new-adapter"})
            for (const QString cnc : {"sinumerik840dsl", "axioma"})
                QTest::newRow(qPrintable(type + "-" + cnc)) << type << cnc;
    }

    void remainingStockAcrossSetups()
    {
        QFETCH(QString, part);
        QFETCH(QString, controller);
        pf::Parameters p;
        p.set("controller", controller);
        p.set("autoStock", true);
        pf::TurningProfile profile;
        if (part == "drum")
            profile.outer = {{"od1", {54.}, {27.}}, {"od2", {70.}, {16.}}, {"groove", {60.}, {6.}},
                             {"od4", {70.}, {17.}}, {"od5", {60.}, {29.}}};
        else if (part == "hub")
        {
            profile.outer = {{"od1", {88.}, {31.}}, {"od2", {96.}, {14.}}, {"od3", {84.}, {28.}}};
            profile.inner = {{"id1", {64.}, {14.}}, {"id2", {54.}, {43.}}, {"id3", {60.}, {16.}}};
        }
        else if (part == "new-adapter")
        {
            profile.outer = {{"seat", {76.}, {35.}}, {"flange", {98.}, {12.}}, {"rear", {80.}, {28.}}};
            profile.inner = {{"entry", {63.}, {18.}}, {"bore", {52.}, {37.}}, {"counterbore", {58.}, {20.}}};
        }
        else
        {
            profile.outer = {{"od1", {68.}, {32.}}, {"od2", {79.}, {18.}}, {"od3", {94.}, {18.}},
                             {"od4", {83.}, {33.}}};
            profile.inner = {{"id1", {56.}, {25.}}, {"id2", {50.}, {48.}}, {"id3", {62.}, {28.}}};
        }
        pf::proposeRoute(profile, p);
        p.set("turning", profile.json());
        const auto generated = pf::generate(p);
        QVERIFY2(generated.ok(),
                 generated.errors.isEmpty() ? "No project" : qPrintable(generated.errors.first().message));
        const auto& job = *generated.project;
        QCOMPARE(job.programs.size(), 2);

        const auto cards = pf::cardDocument(job);
        QStringList order, cardOrder;
        double minutes = 0.;
        for (const auto& program : job.programs)
        {
            QStringList pathOrder;
            for (const auto& move : program.moves)
                if (move.mode == "G1" && !move.transition.isEmpty() &&
                    (pathOrder.isEmpty() || pathOrder.last() != move.transition))
                    pathOrder << move.transition;
            QStringList expected;
            for (const auto& transition : program.transitions)
            {
                expected << transition.id;
                minutes += transition.cutMinutes;
                QVERIFY(!transition.blocks.isEmpty());
                for (const int line : transition.blocks)
                    QVERIFY(program.text.contains("N" + QString::number(line) + " "));
            }
            QCOMPARE(pathOrder, expected);
            order += expected;
        }
        for (const auto& row : cards.rows)
            if (row.card == "ОК" && !row.transition.isEmpty())
                cardOrder << row.transition;
        QCOMPARE(cardOrder, order);
        QVERIFY(qAbs(minutes - job.calculations.totalCutMinutes) < 1.e-8);
        qInfo().noquote() << part << controller << "G1, min" << QString::number(minutes, 'f', 3);
        // Replay the posted code at an interior section of each cylinder. Keep the same physical station and
        // remaining diameter through the flip. The probes lie away from obligatory lead-ins and withdrawals.
        for (const auto* chain : {&profile.outer, &profile.inner})
            for (const auto& land : *chain)
            {
                const bool inside = chain == &profile.inner;
                const auto [start, end] = profile.span(land.id);
                const double station = start + (end - start) * .45;
                double diameter = job.parameters.n(inside ? "stockBore" : "stockDiameter");
                for (const auto& program : job.programs)
                {
                    QVERIFY(program.verification.ok);
                    const double z = program.setup.flipped ? station - profile.total() : -station;
                    const auto& moves = program.verification.moves;
                    for (int i = 1; i < moves.size(); ++i)
                    {
                        const auto& a = moves[i - 1];
                        const auto& b = moves[i];
                        if (a.tool != b.tool)
                            continue;
                        const auto tool = std::find_if(profile.tools.cbegin(), profile.tools.cend(),
                                                       [&](const auto& t) { return t.number == b.tool; });
                        if (tool == profile.tools.cend() || tool->internal != inside)
                            continue;
                        if (tool->grooveWidth > 0)
                        {
                            if (b.mode == "G1" && b.x < a.x && z < b.z && z > b.z - tool->grooveWidth)
                                diameter = std::min(diameter, b.x);
                            continue;
                        }
                        if (a.x != b.x || z <= std::min(a.z, b.z) || z >= std::max(a.z, b.z))
                            continue;
                        const auto context = QString("%1 N%2 %3, station %4, stock %5, X%6")
                                                 .arg(program.setupId)
                                                 .arg(b.line)
                                                 .arg(b.mode)
                                                 .arg(station)
                                                 .arg(diameter)
                                                 .arg(b.x);
                        if (b.mode == "G0")
                            QVERIFY2(inside ? b.x < diameter : b.x > diameter, qPrintable(context));
                        else if (b.z < a.z)
                        {
                            QVERIFY2(inside ? b.x > diameter : b.x < diameter, qPrintable(context));
                            const auto owner = std::find_if(program.transitions.cbegin(), program.transitions.cend(),
                                                            [&](const auto& t) { return t.blocks.contains(b.line); });
                            QVERIFY(owner != program.transitions.cend());
                            QVERIFY2(std::abs(b.x - diameter) <= 2 * owner->depth + .001, qPrintable(context));
                            diameter = b.x;
                        }
                    }
                }
                QCOMPARE(diameter, land.diameter.aim());
            }

        if (part == "hub")
            for (const auto& program : job.programs)
            {
                const auto& surface = program.setup.flipped ? profile.inner.last().id : profile.inner.first().id;
                const auto rough = std::find_if(program.transitions.cbegin(), program.transitions.cend(),
                    [&](const auto& t) { return t.surface == surface && !t.finishing; });
                QVERIFY(rough != program.transitions.cend());
                QVERIFY(rough->passes.size() > 1);
                const auto safeZ = program.setup.stockFrontZ + job.parameters.n("clearanceZ");
                const auto releaseZ = pf::roundTo(rough->zEnd + .2);
                QList<QPair<double, double>> feeds, expectedFeeds;
                QList<QPair<double, double>> rapids, expectedRapids;
                for (const double x : rough->passes)
                {
                    expectedFeeds << qMakePair(x, rough->zEnd) << qMakePair(x, releaseZ);
                    expectedRapids << qMakePair(x, safeZ) << qMakePair(x, job.parameters.n("clearanceZ"))
                                   << qMakePair(job.calculations.clearIn, releaseZ)
                                   << qMakePair(job.calculations.clearIn, safeZ);
                }
                expectedRapids << qMakePair(job.calculations.clearOut, safeZ);
                for (const auto& move : program.verification.moves)
                    if (rough->blocks.contains(move.line))
                    {
                        if (move.mode == "G0")
                            rapids << qMakePair(move.x, move.z);
                        else
                        {
                            QCOMPARE(move.mode, QString("G1"));
                            QCOMPARE(move.feed.value_or(0.), rough->feed);
                            feeds << qMakePair(move.x, move.z);
                        }
                    }
                QCOMPARE(feeds, expectedFeeds);
                QCOMPARE(rapids, expectedRapids);
            }

        if (part == "drum")
        {
            const auto& front = job.programs.first();
            bool roughedToParting = false, clearedLastLand = false;
            int plungeCount = 0;
            const auto& moves = front.verification.moves;
            for (int i = 1; i + 1 < moves.size(); ++i)
            {
                const auto& a = moves[i - 1];
                const auto& b = moves[i];
                if (b.mode != "G1")
                    continue;
                if (a.x == b.x && a.z > b.z)
                {
                    if (b.x == 70. + 2 * p.n("finishAllowance") && b.z == job.calculations.partingFrontZ)
                        roughedToParting = true;
                    if (b.x == 70.)
                    {
                        const auto end = profile.span("od4").second;
                        const auto limit = pf::roundTo(-end - profile.tool("outside")->noseRadius);
                        QVERIFY(b.z >= limit);
                        clearedLastLand |= b.z == limit;
                    }
                }
                if (b.tool == profile.tool("grooving")->number && b.x < a.x && moves[i + 1].x > b.x)
                {
                    QVERIFY(b.x < 70.); // A plunge ending above the finished Ø70 never touched stock.
                    ++plungeCount;
                }
            }
            QVERIFY(roughedToParting && clearedLastLand);
            int reportedPlunges = 0;
            for (const auto& transition : front.transitions)
                if (transition.kind == "groove")
                    reportedPlunges += transition.passCount();
            QVERIFY(plungeCount > 0);
            QCOMPARE(reportedPlunges, plungeCount);
        }
    }

    void shaftReturnClearance()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        for (const bool chamfered : {false, true})
        {
            auto p = pf::importStep(root.filePath(chamfered ? "Модели/Наружное точение/Приводной вал 148 с двумя фасками.step"
                                                           : "Модели/Трёхступенчатый вал.step"));
            if (!chamfered)
            {
                p.set("autoStockDiameter", false);
                p.set("stockDiameter", 86.);
            }
            for (const auto controller : {"sinumerik840dsl", "axioma"})
            {
                p.set("controller", controller);
                const auto g = pf::generate(p);
                QVERIFY2(g.ok(), g.errors.isEmpty() ? "No project" : qPrintable(g.errors.first().message));
                const auto& job = *g.project;
                QCOMPARE(job.programs.size(), 2);
                for (const auto& program : job.programs)
                {
                    verifyStrokeRanges(program);
                    const auto& moves = program.verification.moves;
                    const auto front = program.setup.stockFrontZ + p.n("clearanceZ");
                    int returns = 0;
                    for (int i = 1; i < moves.size(); ++i)
                    {
                        const auto& a = moves[i - 1];
                        const auto& m = moves[i];
                        if (a.tool == m.tool && m.mode == "G0")
                            QVERIFY((a.x == m.x) != (a.z == m.z));
                        const auto step = std::find_if(program.transitions.cbegin(), program.transitions.cend(),
                            [&](const auto& t) { return t.blocks.contains(m.line); });
                        if (step == program.transitions.cend() || step->kind != "outer" || step->finishing ||
                            step->endChamfer || m.mode != "G1" || m.z >= a.z || m.x != a.x)
                            continue;
                        // The whole outgoing segment was just swept by this cut from the face.
                        QVERIFY(a.z > 0 && m.z < 0);
                        QVERIFY(i + 3 < moves.size());
                        const auto& lift = moves[i + 1];
                        const auto& radial = moves[i + 2];
                        const auto& back = moves[i + 3];
                        QCOMPARE(lift.mode, "G1");
                        QCOMPARE(pf::roundTo(lift.z - m.z), .4);
                        QCOMPARE(pf::roundTo(lift.x - m.x), .8);
                        QCOMPARE(radial.mode, "G0");
                        QCOMPARE(radial.z, lift.z);
                        QCOMPARE(back.mode, "G0");
                        QCOMPARE(radial.x, back.x);
                        QCOMPARE(back.z, front);
                        QCOMPARE(pf::roundTo((back.x - m.x) / 2.), p.n("clearanceX"));
                        QVERIFY(step->blocks.contains(back.line));
                        if (m.x == 41.9)
                            QCOMPARE(back.x, 45.9);
                        if (returns++ == 0)
                        {
                            auto lines = program.text.split('\n');
                            auto& row = lines[back.physicalLine - 1];
                            const auto old = row;
                            row.replace("X" + pf::number(back.x), "X" + pf::number(m.x));
                            QVERIFY(row != old);
                            QVERIFY(!pf::verify(lines.join('\n'), job.parameters, program.setup).ok);
                        }
                    }
                    QCOMPARE(returns, program.setup.flipped ? (chamfered ? 6 : 0) : (chamfered ? 8 : 13));
                    QCOMPARE(moves.last().x, job.calculations.clearOut);
                    QCOMPARE(moves.last().z, front);
                }
            }
        }
    }

    void steppedContourBeforeFinishing()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        pf::TurningProfile profile;
        profile.outer = {{"small", {38.}, {32.}}, {"mid", {52.}, {35.}}, {"large", {64.}, {40.}}};
        pf::proposeRoute(profile, p);
        QCOMPARE(profile.tools.size(), 1);
        QVERIFY(!profile.tool("finish"));
        profile.tools.append({"finish", "Наружный чистовой резец", false, 3, 1, 0, 0, .4});
        for (auto& cut : profile.cuts)
            if (cut.surface == "mid")
            {
                cut.tool = "finish";
                cut.finishFeed = .15;
                cut.depth = 1.25;
            }
        p.set("turning", profile.json());
        for (const auto controller : {"sinumerik840dsl", "axioma"})
        {
            p.set("controller", controller);
            const auto result = pf::generate(p);
            QVERIFY2(result.ok(), result.errors.isEmpty() ? "No project" : qPrintable(result.errors.first().message));
            const auto& job = *result.project;
            const auto& program = job.programs.front();
            verifyStrokeRanges(program);
            QVector<pf::Transition> od;
            for (const auto& t : program.transitions)
                if (t.kind == "outer")
                    od.append(t);
            QCOMPARE(od.size(), 6);
            const auto& moves = program.verification.moves;
            double stock = job.parameters.n("stockDiameter");
            for (int i = 0; i < 3; ++i)
            {
                const auto& rough = od[i];
                const auto& finish = od[5 - i];
                const auto& land = profile.outer[2 - i];
                QCOMPARE(rough.surface, land.id);
                QCOMPARE(finish.surface, land.id);
                QVERIFY(!rough.finishing && finish.finishing);
                QCOMPARE(rough.startDiameter, stock);
                QCOMPARE(rough.diameter, land.diameter.aim() + 2 * p.n("finishAllowance"));
                QCOMPARE(finish.startDiameter, rough.diameter);
                QCOMPARE(finish.diameter, land.diameter.aim());
                QCOMPARE(finish.tool, rough.tool);
                QVERIFY(rough.actualMaximumDepth() <= rough.depth + .001);
                stock = rough.diameter;
                const auto [start, end] = profile.span(land.id);
                if (i > 0)
                {
                    QCOMPARE(rough.zEnd, -end + p.n("finishAllowance"));
                    QCOMPARE(finish.zEnd, -end);
                    QVERIFY(finish.finishesShoulder);
                }
                if (start == 0.)
                    continue;
                const auto entry = -start + p.n("clearanceZ");
                bool reached = false;
                for (qsizetype j = 1; j < moves.size(); ++j)
                {
                    const auto& m = moves[j];
                    if (!finish.blocks.contains(m.line) || m.mode != "G1")
                        continue;
                    const auto& previous = moves[j - 1];
                    // A finishing feed must not traverse the smaller neck in front.
                    QVERIFY(previous.z <= entry + .001);
                    if (m.z == finish.zEnd && previous.z > m.z)
                    {
                        QCOMPARE(previous.mode, QString("G0"));
                        QCOMPARE(previous.z, entry);
                        QCOMPARE(previous.x, finish.diameter);
                        reached = true;
                    }
                }
                QVERIFY(reached);
            }
            QCOMPARE(od[1].depth, 1.25);
            QCOMPARE(od[4].feed, .15);
            QCOMPARE(od[4].tool, QString("T3"));
        }
    }

    void continuousOuterAndBoreFinishing()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        pf::TurningProfile profile;
        profile.outer = {{"d1", {80.}, {32.}}, {"d2", {92.}, {32.}}, {"d3", {105.}, {32.}}};
        profile.inner = {{"i1", {70.}, {27.}}, {"i2", {58.}, {29.}}, {"i3", {50.}, {40.}}};
        pf::proposeRoute(profile, p);
        p.set("turning", profile.json());
        for (const auto controller : {"sinumerik840dsl", "axioma"})
        {
            p.set("controller", controller);
            const auto result = pf::generate(p);
            QVERIFY2(result.ok(), result.errors.isEmpty() ? "No project" : qPrintable(result.errors.first().message));
            const auto& program = result.project->programs.front();
            verifyStrokeRanges(program);
            const auto& steps = program.transitions;
            QCOMPARE(steps.size(), 14);
            QCOMPARE(steps[0].kind, QString("face"));
            QVERIFY(!steps[0].finishing);
            QCOMPARE(steps[4].kind, QString("face"));
            QVERIFY(steps[4].finishing);
            for (const bool inside : {false, true})
            {
                const auto& lands = inside ? profile.inner : profile.outer;
                const auto& moves = program.verification.moves;
                for (int i = 0; i < 3; ++i)
                {
                    const auto& rough = steps[(inside ? 10 : 3) - i];
                    const auto& finish = steps[(inside ? 11 : 5) + i];
                    const auto& land = lands[i];
                    QCOMPARE(rough.surface, land.id);
                    QCOMPARE(finish.surface, land.id);
                    QVERIFY(!rough.finishing && finish.finishing);
                    QCOMPARE(finish.startDiameter, rough.diameter);
                    QCOMPARE(finish.diameter, land.diameter.aim());
                    QCOMPARE(finish.passCount(), 1);
                    const auto [start, end] = profile.span(land.id);
                    QCOMPARE(finish.zStart, -start);
                    QCOMPARE(finish.zEnd, -end - (i == 2 ? .4 : 0.));
                    const auto cut = std::find_if(moves.cbegin(), moves.cend(), [&](const auto& m) {
                        return finish.blocks.contains(m.line) && m.mode == "G1";
                    });
                    QVERIFY(cut != moves.cend() && cut != moves.cbegin());
                    QCOMPARE(cut->x, finish.diameter);
                    QCOMPARE(cut->z, finish.zEnd);
                    QCOMPARE(cut->tool, inside ? 2 : 1);
                    QCOMPARE((cut - 1)->x, cut->x);
                    QCOMPARE((cut - 1)->z, i == 0 ? p.n("clearanceZ") : -start);
                    if (i > 0)
                    {
                        QVERIFY(cut - moves.cbegin() >= 2);
                        QCOMPARE((cut - 1)->mode, QString("G1"));
                        QCOMPARE((cut - 2)->mode, QString("G1"));
                        QCOMPARE((cut - 2)->z, -start);
                        QCOMPARE((cut - 2)->x, lands[i - 1].diameter.aim());
                    }
                }
            }
        }
    }

    void equalDiametersRespectAssignedFinishingFeed()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        pf::TurningProfile profile;
        profile.outer = {{"od1", {54.}, {27.}},
                         {"od2", {70.}, {16.}},
                         {"groove", {60.}, {6.}},
                         {"od4", {70.}, {17.}},
                         {"od5", {60.}, {29.}}};
        pf::proposeRoute(profile, p);
        const auto find = [&](const QString& name)
        {
            return std::find_if(profile.cuts.begin(), profile.cuts.end(),
                                [&](const auto& cut) { return cut.surface == name; });
        };
        auto nearCut = find("od2"), farCut = find("od4");
        QVERIFY(nearCut < farCut && farCut != profile.cuts.end());
        nearCut->finishFeed = .15;
        p.set("turning", profile.json());
        QVERIFY(pf::generate(p).ok());
        std::iter_swap(nearCut, farCut);
        p.set("turning", profile.json());
        auto canonical = pf::generate(p);
        QVERIFY(canonical.ok());
        const auto routed = pf::profileOf(canonical.project->parameters);
        const auto near =
            std::find_if(routed.cuts.begin(), routed.cuts.end(), [](const auto& c) { return c.surface == "od2"; });
        const auto far =
            std::find_if(routed.cuts.begin(), routed.cuts.end(), [](const auto& c) { return c.surface == "od4"; });
        QVERIFY(near < far && far != routed.cuts.end());
        QCOMPARE(near->finishFeed, .15);
        const auto& program = canonical.project->programs.first();
        const auto& moves = program.verification.moves;
        const auto entry = std::find_if(moves.cbegin(), moves.cend(), [](const auto& m)
                                       { return m.tool == 1 && m.mode == "G1" && m.z == -46. && m.x == 70.; });
        QVERIFY(entry != moves.cend() && entry != moves.cbegin());
        QCOMPARE((entry - 1)->mode, "G0");
        QCOMPARE((entry - 1)->z, entry->z);
        QCOMPARE((entry - 1)->x, 70. + 2. * p.n("clearanceX"));
        find("od2")->finishFeed = find("od4")->finishFeed;
        p.set("turning", profile.json());
        QVERIFY(pf::generate(p).ok());
    }

    void workingDepthMatchesPostedCutAfterFlip()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        pf::TurningProfile profile;
        profile.outer = {{"od1", {50.}, {32.}}, {"od2", {70.}, {16.}}, {"g3", {56.}, {8.}},
                         {"od4", {70.}, {20.}}, {"g5", {56.}, {8.}}, {"od6", {70.}, {28.}}};
        pf::proposeRoute(profile, p);
        for (const QString name : {"od2", "od6"})
        {
            auto cut = std::find_if(profile.cuts.begin(), profile.cuts.end(), [&](const auto& c) { return c.surface == name; });
            QVERIFY(cut != profile.cuts.end());
            cut->setup = "020";
            std::rotate(cut, cut + 1, profile.cuts.end());
        }
        p.set("turning", profile.json());
        const auto result = pf::generate(p);
        QVERIFY2(result.ok(), result.errors.isEmpty() ? "No project" : qPrintable(result.errors.first().message));
        const auto& back = result.project->programs.last();
        int checked = 0;
        for (const auto& transition : back.transitions)
            if (transition.surface == "od2")
            {
                double deepest = 0;
                for (qsizetype i = 1; i < back.moves.size(); ++i)
                {
                    const auto& before = back.moves[i - 1];
                    const auto& move = back.moves[i];
                    if (move.transition == transition.id && move.mode == "G1" && before.x == move.x && before.z > move.z)
                        deepest = std::min(deepest, move.z);
                }
                QCOMPARE(transition.zEnd, deepest);
                if (transition.finishing)
                {
                    // This land was deliberately assigned to 020. Finishing the nearer
                    // equal diameter in 010 may not consume its finishing stock.
                    QCOMPARE(transition.zStart, -64.);
                    QCOMPARE(deepest, -80.4);
                }
                else
                    QVERIFY(deepest < -28 && deepest > -40);
                ++checked;
            }
        QCOMPARE(checked, 2);
    }

    void grooveApproachFromRemainingStock()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        for (const bool shaft : {false, true})
        {
            auto p = pf::importStep(root.filePath(shaft ? "Модели/Наружное точение/Вал 124 с двумя канавками.step"
                                                       : "Модели/Расточка/Втулка с двумя внутренними уступами и канавкой.step"));
            p.set("finishAllowance", shaft ? 1. : .2);
            p.set("clearanceX", 2.);
            p.set("clearanceZ", 3.);
            for (const auto controller : {"sinumerik840dsl", "axioma"})
            {
                p.set("controller", controller);
                const auto g = pf::generate(p);
                QVERIFY2(g.ok(), g.errors.isEmpty() ? "No project" : qPrintable(g.errors.first().message));
                const auto& job = *g.project;
                for (const auto& setup : job.programs)
                    verifyStrokeRanges(setup);
                const auto& program = job.programs.first();
                const auto& moves = program.verification.moves;
                int plunges = 0, necks = 0;
                bool checkedRapid = false;
                for (const auto& t : program.transitions)
                {
                    if (t.kind == "groove" && t.surface == (shaft ? "od3" : "od2"))
                    {
                        // The insert is 3 mm wide. At the two walls keep the full lip height.
                        // In between, approach the surface left by the preceding layer.
                        const double lipX = shaft ? 95.5 : 98.4;
                        const int columns = shaft ? 9 : 3;
                        QCOMPARE(t.passCount(), columns * (t.finishing ? 1 : 3));
                        if (t.finishing)
                            QCOMPARE(t.startDiameter, shaft ? 80.5 : 82.4);
                        int index = 0;
                        for (qsizetype i = 1; i < moves.size(); ++i)
                        {
                            const auto& a = moves[i - 1];
                            const auto& m = moves[i];
                            if (!t.blocks.contains(m.line))
                                continue;
                            if (m.mode == "G0")
                            {
                                QVERIFY((m.x == a.x) != (m.z == a.z));
                                if (m.z != a.z)
                                    QVERIFY(m.x >= lipX);
                                if (m.z > 0)
                                {
                                    QCOMPARE(m.line, t.blocks.last());
                                    QCOMPARE(m.x, job.calculations.clearOut);
                                }
                                continue;
                            }
                            QCOMPARE(m.z, a.z);
                            QCOMPARE(a.mode, "G0");
                            const auto layer = index / columns;
                            QVERIFY(layer < t.passes.size());
                            QCOMPARE(m.x, t.passes[layer]);
                            const bool wall = m.z == t.zStart || m.z - 3. == t.zEnd;
                            const auto before = layer ? t.passes[layer - 1] : t.startDiameter;
                            QCOMPARE(a.x, wall ? lipX : pf::roundTo(before + 4.));
                            if (t.finishing && !wall && !checkedRapid)
                            {
                                auto lines = program.text.split('\n');
                                auto& row = lines[a.physicalLine - 1];
                                row.replace("X" + pf::number(a.x), "X" + pf::number(m.x));
                                QVERIFY(!pf::verify(lines.join('\n'), job.parameters, program.setup).ok);
                                checkedRapid = true;
                            }
                            ++index;
                        }
                        QCOMPARE(index, t.passCount());
                        plunges += index;
                    }
                    if (t.kind != "outer" || !t.finishing || t.endChamfer ||
                        !(shaft ? t.surface == "od4" || t.surface == "od6" : t.surface == "od3"))
                        continue;
                    // A cleared groove no longer creates a fictitious full-height obstruction.
                    const auto feed = std::find_if(moves.cbegin(), moves.cend(), [&](const auto& m)
                                                   { return t.blocks.contains(m.line) && m.mode == "G1"; });
                    QVERIFY(feed != moves.cend() && feed != moves.cbegin());
                    QCOMPARE((feed - 1)->mode, "G0");
                    QCOMPARE((feed - 1)->x, t.diameter);
                    QCOMPARE((feed - 1)->z, shaft ? (t.surface == "od4" ? -64. : -102.) : -41.);
                    QCOMPARE(feed->x, t.diameter);
                    QVERIFY(feed->z < t.zStart);
                    ++necks;
                }
                QVERIFY(checkedRapid);
                QCOMPARE(plunges, shaft ? 36 : 12);
                QCOMPARE(necks, shaft ? 2 : 1);
            }
        }
    }

    void grooveFlatBottomBetweenPlunges()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        pf::TurningProfile profile;
        profile.outer = {{"front-land", {70.}, {32.}}, {"slot", {60.}, {8.}}, {"rear-land", {70.}, {32.}}};
        pf::proposeRoute(profile, p);
        const auto grooving = std::find_if(profile.tools.begin(), profile.tools.end(),
                                           [](const auto& t) { return t.grooveWidth > 0; });
        QVERIFY(grooving != profile.tools.end());
        auto& tool = *grooving;
        tool.noseRadius = .8;
        const auto generate = [&]
        {
            p.set("turning", profile.json());
            return pf::generate(p);
        };
        const auto result = generate();
        QVERIFY2(result.ok(), result.errors.isEmpty() ? "No project" : qPrintable(result.errors.first().message));
        const auto& program = result.project->programs.first();
        const auto finish = std::find_if(program.transitions.cbegin(), program.transitions.cend(),
                                         [](const auto& t) { return t.surface == "slot" && t.finishing; });
        QVERIFY(finish != program.transitions.cend());
        const auto [nearWall, farWall] = profile.span("slot");
        double flatEnd = nearWall + tool.noseRadius;
        int plunges = 0;
        int firstPlunge = 0, lastPlunge = 0;
        for (const auto& move : program.verification.moves)
            if (move.mode == "G1" && move.x == 60. && finish->blocks.contains(move.line))
            {
                const double flatBegin = -move.z + tool.noseRadius;
                QVERIFY2(flatBegin <= flatEnd + 1.e-8, "Gap between the flat parts of consecutive plunges");
                flatEnd = -move.z + tool.grooveWidth - tool.noseRadius;
                if (!plunges)
                    firstPlunge = move.line;
                lastPlunge = move.line;
                ++plunges;
            }
        QCOMPARE(plunges, 5);
        for (const auto& move : program.verification.moves)
            if (move.line > firstPlunge && move.line < lastPlunge)
                QVERIFY2(move.z <= -nearWall, "Return to the front between adjacent plunges at one depth");
        QCOMPARE(finish->passCount(), plunges);
        QCOMPARE(flatEnd, farWall - tool.noseRadius);

        tool.noseRadius = .80025; // Two theoretical pitches of 1.3995 cannot both be posted on the 0.001-mm grid.
        QCOMPARE(tool.plungeColumns(5.799), 4);
        tool.noseRadius = 1.49975;
        QCOMPARE(tool.plungeColumns(3.), 1);
        QCOMPARE(tool.plungeColumns(3.001), 0);
        for (double width : {3., 8.})
        {
            profile.outer[1].length.nominal = width;
            for (double r : {1.5, 1.6})
            {
                tool.noseRadius = r;
                const auto rejected = generate();
                QVERIFY(!rejected.ok());
                QVERIFY(std::any_of(rejected.errors.cbegin(), rejected.errors.cend(),
                                    [](const auto& e) { return e.field == "slot" && e.message.contains("плоского дна"); }));
            }
        }
    }

    void automaticRouteAcrossDatums()
    {
        auto p = pf::importStep(QFINDTESTDATA("data/step/grooved-roller.step"));
        auto pr = pf::profileOf(p);
        const auto surface = pr.outer.first().id;
        for (auto& cut : pr.cuts)
            if (cut.surface == surface)
                cut.feed = .123;
        const auto ordered = pr.json().value("cuts");
        std::reverse(pr.cuts.begin(), pr.cuts.end());
        auto legacy = pr.json();
        legacy["otherEndRoute"] = legacy.value("cuts");
        p.set("turning", legacy);
        QTemporaryDir folder;
        auto path = folder.filePath("legacy.pfpart");
        pf::writePartFile(path, {p, {}});
        p = pf::readPartFile(path).parameters;
        pr = pf::profileOf(p);
        QCOMPARE(pr.json().value("cuts"), ordered);
        QVERIFY(!pr.json().contains("otherEndRoute"));
        for (int i = 0; i < 2; ++i)
        {
            pr.changeFirstEnd(p);
            for (const auto& cut : pr.cuts)
                if (cut.surface == surface)
                    QCOMPARE(cut.feed, .123);
        }
        QCOMPARE(pr.json().value("cuts"), ordered);
    }

    void collarDiameterRunsPastTheSetupBoundary()
    {
        auto p = pf::importStep(QFINDTESTDATA("data/step/flanged-shaft.step"));
        auto profile = pf::profileOf(p);
        for (int end = 0; end < 2; ++end)
        {
            const double collarEnd = profile.span(profile.outer[1].id).second;
            const double nearShoulder = profile.span(profile.outer.first().id).second;
            p.set("turning", profile.json());
            for (const auto& controller : {"sinumerik840dsl", "axioma"})
            {
                p.set("controller", controller);
                const auto g = pf::generate(p);
                QVERIFY2(g.ok(), g.errors.isEmpty() ? "No project" : qPrintable(g.errors.first().message));
                const auto& c = g.project->calculations;
                const auto& op = g.project->programs.first();
                int collarStages = 0;
                for (const auto& t : op.transitions)
                {
                    if (t.surface != profile.outer[1].id)
                        continue;
                    QCOMPARE(t.zEnd, t.finishing ? pf::roundTo(-collarEnd - profile.tool("outside")->noseRadius)
                                               : c.partingFrontZ);
                    for (double diameter : t.passes)
                        QVERIFY(std::any_of(op.verification.moves.begin(), op.verification.moves.end(), [&](const auto& m)
                                            { return m.mode == "G1" && m.x == diameter && m.z == t.zEnd; }));
                    ++collarStages;
                }
                QCOMPARE(collarStages, 2);
                // With a real R0.8 tip, the OD tangency point trails the programmed Z by 0.8 mm.
                QVERIFY(c.partingFrontZ + .8 < -collarEnd);
                for (const auto& m : op.verification.moves)
                {
                    QVERIFY(m.z >= c.partingFrontZ);
                    if (m.x < 48.)
                        QVERIFY(m.z >= -nearShoulder);
                }
            }
            // The other neck needs a 25 mm grip when it becomes the first side.
            profile.outer.last().length.nominal = 30;
            profile.changeFirstEnd(p);
        }
    }

    void collarRunoutNeedsRoomForTheNose()
    {
        auto p = pf::importStep(QFINDTESTDATA("data/step/flanged-shaft.step"));
        auto profile = pf::profileOf(p);
        profile.outer.last().length.nominal = .2;
        p.set("trimAllowance", .1);
        p.set("turning", profile.json());
        const auto result = pf::generate(p);
        QVERIFY2(result.ok(), result.errors.isEmpty() ? "" : qPrintable(result.errors.first().message));
        const auto& second = result.project->programs.last();
        QVERIFY(std::any_of(second.transitions.cbegin(), second.transitions.cend(),
                            [&](const auto& t) { return t.surface == profile.outer[1].id; }));
    }

    void collarShouldersAreFaced_data()
    {
        QTest::addColumn<double>("radialGap");
        QTest::addColumn<double>("radius");
        QTest::newRow("normal") << 2. << .4;
        QTest::newRow("custom") << 1.25 << .4;
        QTest::newRow("gap-reached-on-feed") << .5 << .8;
    }

    void collarShouldersAreFaced()
    {
        QFETCH(double, radialGap);
        QFETCH(double, radius);
        auto p = pf::importStep(QFINDTESTDATA("data/step/flanged-shaft.step"));
        auto profile = pf::profileOf(p);
        for (auto& tool : profile.tools)
            if (tool.id == "outside")
                tool.noseRadius = radius;
        for (const bool finish : {true, false})
        {
            p.set("clearanceX", finish ? radialGap : 2.25);
            p.set("clearanceZ", finish ? 2.5 : 1.75);
            for (auto& cut : profile.cuts)
                cut.finishPass = finish;
            p.set("turning", profile.json());
            for (const auto& controller : {"sinumerik840dsl", "axioma"})
            {
                p.set("controller", controller);
                const auto g = pf::generate(p);
                QVERIFY2(g.ok(), g.errors.isEmpty() ? "No project" : qPrintable(g.errors.first().message));
                for (const auto& program : g.project->programs)
                {
                    const double plane = program.setup.flipped ? -20. : -33.;
                    const double neck = program.setup.flipped ? 24. : 32.;
                    const auto& moves = program.verification.moves;
                    int facePasses = 0;
                    int linked = 0;
                    int withdrawals = 0;
                    int shortReturns = 0;
                    for (int i = 1; i < moves.size(); ++i)
                    {
                        const auto& a = moves[i - 1];
                        const auto& b = moves[i];
                        QVERIFY2(b.mode != "G0" || b.x != a.x || b.z != a.z || a.tool != b.tool,
                                 "Repeated rapid to the current position");
                        if (a.z == plane && b.z == plane && a.x >= 48. && b.x == neck)
                        {
                            QCOMPARE(b.mode, QString("G1"));
                            QVERIFY(b.feed.has_value());
                            QCOMPARE(*b.feed, p.n(finish ? "feedFinish" : "feedRough"));
                            ++facePasses;
                        }
                        if (finish && b.mode == "G1" && b.x > neck && b.x < 48. && a.x == b.x && b.z < a.z)
                            QVERIFY(b.z > plane); // Roughing leaves stock on the face for the continuous pass.
                        const bool atShoulder = b.z == plane || b.z == pf::roundTo(plane + p.n("finishAllowance"));
                        const bool axialCut = a.x == b.x && a.z > b.z;
                        const bool faceCut = a.z == b.z && a.x > b.x && b.x == neck;
                        if (b.mode == "G1" && atShoulder && (axialCut || faceCut))
                        {
                            QVERIFY(i + 1 < moves.size());
                            const auto& lift = moves[i + 1];
                            if (finish && axialCut && b.z == plane && lift.z == plane)
                            {
                                // Same tool continues along the annulus and then the adjacent cylinder.
                                QCOMPARE(b.x, neck);
                                QCOMPARE(lift.mode, QString("G1"));
                                QCOMPARE(lift.x, 48.);
                                QCOMPARE(lift.feed.value_or(0.), p.n("feedFinish"));
                                QVERIFY(i + 2 < moves.size());
                                const auto& cylinder = moves[i + 2];
                                QCOMPARE(cylinder.mode, QString("G1"));
                                QCOMPARE(cylinder.x, 48.);
                                QVERIFY(cylinder.z < plane);
                                ++linked;
                                continue;
                            }
                            QVERIFY(i + 3 < moves.size());
                            const double gap = std::min(p.n("clearanceX"), p.n("clearanceZ"));
                            QCOMPARE(lift.mode, QString("G1"));
                            QVERIFY(lift.z > b.z && lift.x > b.x);
                            QCOMPARE(pf::roundTo(lift.x - b.x), pf::roundTo(2 * (lift.z - b.z)));
                            QVERIFY(lift.z - b.z <= profile.tool("outside")->noseRadius + 1e-8);
                            QVERIFY(lift.z - b.z <= gap + 1e-8);
                            auto afterLift = i + 2;
                            if (moves[afterLift].mode == "G1")
                            {
                                // With a small gap the diagonal ends before the cylindrical tangent.
                                QCOMPARE(moves[afterLift].x, lift.x);
                                QCOMPARE(pf::roundTo(moves[afterLift].z - b.z), radius);
                                ++afterLift;
                            }
                            QVERIFY(afterLift < moves.size());
                            const auto& next = moves[afterLift];
                            QCOMPARE(next.mode, QString("G0"));
                            const bool radialMove = next.x != lift.x;
                            if (radialMove)
                            {
                                QCOMPARE(next.z, moves[afterLift - 1].z);
                                QVERIFY(next.x > lift.x);
                            }
                            QVERIFY(afterLift + int(radialMove) < moves.size());
                            const auto& back = moves[afterLift + int(radialMove)];
                            QCOMPARE(back.mode, QString("G0"));
                            QCOMPARE(back.x, next.x);
                            if (back.x != g.project->calculations.clearOut)
                            {
                                QVERIFY(axialCut && (!finish || b.z > plane) && a.z > 0);
                                QCOMPARE(pf::roundTo((back.x - b.x) / 2.), p.n("clearanceX"));
                                QCOMPARE(radialMove, p.n("clearanceX") > radius);
                                ++shortReturns;
                            }
                            QVERIFY(back.z >= program.setup.stockFrontZ + p.n("clearanceZ") - .0001);
                            ++withdrawals;
                        }
                    }
                    QCOMPARE(linked, int(finish && !program.setup.flipped));
                    QCOMPARE(facePasses + linked, 1);
                    const auto& neckId = (program.setup.flipped ? profile.outer.last() : profile.outer.first()).id;
                    int expectedWithdrawals = facePasses - linked;
                    for (const auto& transition : program.transitions)
                        if (transition.surface == neckId)
                            expectedWithdrawals += int(transition.passes.size());
                    QCOMPARE(withdrawals, expectedWithdrawals);
                    QCOMPARE(shortReturns, withdrawals - facePasses + linked - 1);
                }
            }
        }
    }

    void counterboresFaceTheirInternalShoulders()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        auto profile = doubleCounterbore(p);
        const auto& middle = profile.inner[1];
        for (bool finish : {true, false})
        {
            for (auto& cut : profile.cuts)
                cut.finishPass = finish;
            p.set("turning", profile.json());
            for (const auto controller : {"sinumerik840dsl", "axioma"})
            {
                p.set("controller", controller);
                const auto g = pf::generate(pf::resolveProfile(p));
                QVERIFY2(g.ok(), g.errors.isEmpty() ? "No project" : qPrintable(g.errors.first().message));
                QCOMPARE(g.project->programs.size(), 2);
                for (bool atBack : {false, true})
                {
                    const auto& bore = atBack ? profile.inner.last() : profile.inner.first();
                    const double ringMin = middle.diameter.aim(), ringMax = bore.diameter.aim();
                    QVector<std::pair<double, double>> cutsOnFace;
                    bool leftShoulder = false;
                    for (const auto& program : g.project->programs)
                    {
                        const bool fromBore = atBack == program.setup.flipped;
                        const double z = fromBore ? -bore.length.aim() : bore.length.aim() - profile.total(true);
                        const auto& moves = program.verification.moves;
                        for (qsizetype i = 1; i < moves.size(); ++i)
                        {
                            const auto& a = moves[i - 1];
                            const auto& b = moves[i];
                            if (a.z != z || b.z != z || a.x == b.x)
                                continue;
                            const auto owner = std::find_if(program.transitions.cbegin(), program.transitions.cend(),
                                                            [&](const auto& t) { return t.blocks.contains(b.line); });
                            // From the opposite side the middle bore opens into a wider bore: there is no face to cut.
                            if (!fromBore && owner != program.transitions.cend() && owner->surface == middle.id)
                                QVERIFY(b.mode != "G1");
                            const double low = std::max(ringMin, std::min(a.x, b.x));
                            const double high = std::min(ringMax, std::max(a.x, b.x));
                            if (high <= low)
                                continue;
                            // A radial frame within the material must belong to the accessible counterbore.
                            QVERIFY2(fromBore, qPrintable(bore.id + " / " + program.setupId));
                            QCOMPARE(b.mode, QString("G1"));
                            QVERIFY(b.feed.has_value());
                            QVERIFY(owner != program.transitions.cend());
                            QCOMPARE(owner->surface, bore.id);
                            QCOMPARE(owner->kind, QString("inner"));
                            if (*b.feed == p.n(finish ? "feedFinish" : "feedRough"))
                                cutsOnFace.append({low, high});
                            if (b.x <= ringMin)
                            {
                                // Several feed blocks may complete the withdrawal into the starting hole.
                                auto next = i + 1;
                                while (next < moves.size() && moves[next].mode == "G1" && moves[next].z == z &&
                                       moves[next].x <= moves[next - 1].x)
                                    ++next;
                                QVERIFY(next < moves.size());
                                if (moves[next - 1].x == ringMin)
                                {
                                    QVERIFY(finish);
                                    QCOMPARE(moves[next].tool, b.tool);
                                    QCOMPARE(moves[next].mode, QString("G1"));
                                    QCOMPARE(moves[next].x, ringMin);
                                    QVERIFY(moves[next].z < z);
                                }
                                else
                                {
                                    QVERIFY(moves[next - 1].x < g.project->parameters.n("stockBore"));
                                    QVERIFY(moves[next].x <= moves[next - 1].x);
                                    QVERIFY(moves[next].z > z);
                                }
                                leftShoulder = true;
                            }
                        }
                    }
                    // Adjacent feed frames may share a radius; their union must cover the full annular face.
                    std::sort(cutsOnFace.begin(), cutsOnFace.end());
                    double covered = ringMin;
                    for (const auto& [low, high] : cutsOnFace)
                    {
                        QVERIFY2(low <= covered + .0001, qPrintable(bore.id));
                        covered = std::max(covered, high);
                    }
                    QCOMPARE(covered, ringMax);
                    QVERIFY(leftShoulder);
                }
            }
        }
        // A single-diameter through bore exits into free space after parting.
        profile.inner = {{"straight-bore", {52.}, {profile.total()}}};
        pf::proposeRoute(profile, p);
        p.set("turning", profile.json());
        const auto through = pf::generate(pf::resolveProfile(p));
        QVERIFY2(through.ok(), through.errors.isEmpty() ? "No project" : qPrintable(through.errors.first().message));
        bool boredThrough = false;
        for (const auto& program : through.project->programs)
            for (const auto& t : program.transitions)
                if (t.surface == profile.inner.first().id)
                {
                    const auto& moves = program.verification.moves;
                    for (qsizetype i = 1; i < moves.size(); ++i)
                    {
                        const auto& a = moves[i - 1];
                        const auto& b = moves[i];
                        if (!t.blocks.contains(b.line) || b.mode != "G1" || b.z >= 0)
                            continue;
                        QVERIFY(a.z != b.z || a.x == b.x);
                        boredThrough |= a.z > b.z && b.z <= -profile.total(true);
                    }
                }
        QVERIFY(boredThrough);
    }

    void boreRunoutAtWiderLand()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        for (bool flipped : {false, true})
        {
            p.set("controller", flipped ? "axioma" : "sinumerik840dsl");
            auto profile = doubleCounterbore(p);
            auto& middle = profile.inner[1];
            const auto& beyond = flipped ? profile.inner.first() : profile.inner.last();
            if (flipped)
            {
                // Keep the wider land beyond the exit away from the soft jaws of 020.
                profile.inner.first().length.nominal = 32;
                middle.length.nominal = profile.total() - profile.inner.first().length.nominal -
                                        profile.inner.last().length.nominal;
                const auto found = std::find_if(profile.cuts.begin(), profile.cuts.end(),
                                                [&](const auto& cut) { return cut.surface == middle.id; });
                QVERIFY(found != profile.cuts.end());
                auto cut = *found;
                profile.cuts.erase(found);
                cut.setup = "020";
                const auto face = std::find_if(profile.cuts.begin(), profile.cuts.end(),
                                               [](const auto& c) { return c.surface == "back"; });
                QVERIFY(face != profile.cuts.end());
                profile.cuts.insert(face + 1, cut);
            }
            // The opposite counterbore and the through bore can use different inserts and offsets.
            auto middleTool = *profile.tool("boring");
            middleTool.id = "through-bar";
            middleTool.number = 8;
            profile.tools.append(middleTool);
            for (auto& cut : profile.cuts)
                if (cut.surface == middle.id)
                    cut.tool = middleTool.id;
            auto* tool = &profile.tools.last();
            const double planeDepth = profile.total(true) - beyond.length.aim();
            for (double radius : {.4, .8})
            {
                tool->noseRadius = radius;
                for (auto& other : profile.tools)
                    if (other.id == "boring")
                        other.noseRadius = radius == .4 ? .8 : .4;
                const double requiredDepth = pf::roundTo(planeDepth + radius);
                for (double reach : {requiredDepth - .001, requiredDepth})
                {
                    tool->reach = reach;
                    p.set("turning", profile.json());
                    const auto generated = pf::generate(pf::resolveProfile(p));
                    if (reach < requiredDepth)
                    {
                        QVERIFY2(generated.ok(), generated.errors.isEmpty() ? "No project" : qPrintable(generated.errors.first().message));
                        double depths[2]{};
                        for (const auto& side : generated.project->programs)
                            for (const auto& t : side.transitions)
                                if (t.surface == middle.id && t.finishing)
                                {
                                    QVERIFY(t.splitBore);
                                    QVERIFY(-t.zEnd <= reach - 2. + 1.e-8);
                                    depths[side.setup.flipped ? 1 : 0] = -t.zEnd;
                                }
                        QVERIFY(depths[0] > 0 && depths[1] > 0);
                        QVERIFY(depths[0] + depths[1] >= profile.total(true) + 2 * radius);
                        continue;
                    }
                    QVERIFY2(generated.ok(), generated.errors.isEmpty() ? "No project" : qPrintable(generated.errors.first().message));
                    const auto& program = generated.project->programs[flipped ? 1 : 0];
                    const auto& opposite = generated.project->programs[flipped ? 0 : 1];
                    double oppositeDepth = 0;
                    for (const auto& b : opposite.verification.moves)
                        if (b.tool == profile.tool("boring")->number && b.mode == "G1")
                            oppositeDepth = std::max(oppositeDepth, -b.z);
                    // The opposite bar stops at the shoulder; it does not machine beyond that plane into the through bore.
                    QCOMPARE(oppositeDepth, beyond.length.aim());
                    double deepestCut = 0;
                    const auto& moves = program.verification.moves;
                    for (const auto& transition : program.transitions)
                        if (transition.surface == middle.id)
                            for (qsizetype i = 1; i < moves.size(); ++i)
                            {
                                const auto& a = moves[i - 1];
                                const auto& b = moves[i];
                                if (!transition.blocks.contains(b.line))
                                    continue;
                                QVERIFY(-b.z <= reach + .0001);
                                if (flipped)
                                    QVERIFY(b.z >= program.setup.jawsFrontZ + 2 - .0001);
                                if (b.mode == "G1" && a.x == middle.diameter.aim() && b.x == a.x && b.z < a.z)
                                    deepestCut = std::max(deepestCut, -b.z);
                            }
                    // The cylindrical tangency of a positive-radius nose trails the programmed tip by R.
                    QVERIFY2(deepestCut - radius >= planeDepth - .0001,
                             qPrintable(QString("Setup %1, through-bar R%2 reaches %3; tangent depth must reach %4")
                                            .arg(program.setupId).arg(radius).arg(deepestCut).arg(planeDepth)));
                }
            }
            // Separate the available exit length (010) and the mandated jaw clearance (020) from bar reach.
            tool->reach = 125;
            const double limit = flipped ? pf::profileCalculations(p, profile).secondClampEnd + 2 + tool->noseRadius
                                         : tool->noseRadius;
            auto& exitLand = flipped ? profile.inner.first() : profile.inner.last();
            for (double margin : {.001, -.001})
            {
                exitLand.length.nominal = pf::roundTo(limit + margin);
                middle.length.nominal = pf::roundTo(profile.total() - profile.inner.first().length.nominal -
                                                    profile.inner.last().length.nominal);
                p.set("turning", profile.json());
                const auto result = pf::generate(pf::resolveProfile(p));
                if (!flipped && margin < 0)
                {
                    // A full pass cannot run out here. The two shorter strokes meet inside the middle land.
                    QVERIFY2(result.ok(), result.errors.isEmpty() ? "No project" : qPrintable(result.errors.first().message));
                    for (const auto& side : result.project->programs)
                        QVERIFY(std::any_of(side.transitions.cbegin(), side.transitions.cend(), [&](const auto& t) {
                            return t.surface == middle.id && t.splitBore && t.finishing &&
                                   t.zEnd - side.setup.jawsFrontZ >= 2.;
                        }));
                }
                else
                {
                    QVERIFY2(result.ok(), result.errors.isEmpty() ? "No project" : qPrintable(result.errors.first().message));
                    const bool useReverse = flipped && margin > 0;
                    const auto& expected = result.project->programs[useReverse ? 1 : 0].transitions;
                    QVERIFY(std::any_of(expected.cbegin(), expected.cend(),
                                        [&](const auto& t) { return t.surface == middle.id; }));
                }
            }
        }
    }

    void boreRunoutMayCrossTwoWiderLands()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        auto profile = doubleCounterbore(p);
        constexpr double nose = .8;
        const double shortWidth = nose - .001;
        profile.inner.last().length.nominal = shortWidth;
        profile.inner.append({"exit-bore", {62.}, {2.}});
        auto& middle = profile.inner[1];
        middle.length.nominal = profile.total() - profile.inner.first().length.nominal - shortWidth -
                                profile.inner.last().length.nominal;
        pf::proposeRoute(profile, p);
        for (auto& tool : profile.tools)
            if (tool.internal)
                tool.noseRadius = nose;
        p.set("turning", profile.json());
        const auto generated = pf::generate(pf::resolveProfile(p));
        QVERIFY2(generated.ok(), generated.errors.isEmpty() ? "No project" : qPrintable(generated.errors.first().message));
        const double firstBoundary = profile.inner.first().length.aim() + middle.length.aim();
        const double secondBoundary = firstBoundary + shortWidth;
        const auto& program = generated.project->programs.first();
        bool cleared = false;
        for (const auto& t : program.transitions)
            if (t.surface == middle.id)
                for (const auto& move : program.verification.moves)
                    if (t.blocks.contains(move.line) && move.mode == "G1" && move.x == middle.diameter.aim() &&
                        -move.z > secondBoundary)
                    {
                        QVERIFY(-move.z <= profile.total(true));
                        cleared |= -move.z >= firstBoundary + nose - .0001;
                    }
        QVERIFY(cleared);
    }

    void continuousGripAfterDiameterEdit()
    {
        auto p = pf::importStep(QFINDTESTDATA("data/step/flanged-shaft.step"));
        auto pr = pf::profileOf(p);
        auto rest = pr.outer.first();
        rest.id = "split-seat";
        rest.length.nominal -= 16;
        pr.outer.first().length.nominal = 16;
        pr.outer.insert(1, rest);
        pf::proposeRoute(pr, p);
        p.set("turning", pr.json());
        const auto c = pf::profileCalculations(p, pr);
        QCOMPARE(c.secondClampStart, 0.);
        QCOMPARE(c.secondClampEnd, pf::ProfileGripLength);
        QVERIFY(pf::generate(p).ok());
        auto tolerance = pr;
        tolerance.outer[1].diameter.lower = -.01;
        tolerance.outer[1].diameter.upper = .01;
        QCOMPARE(pf::profileCalculations(p, tolerance).secondClampEnd, 0.);
        pr.outer[1].diameter.nominal += .01;
        QCOMPARE(pf::profileCalculations(p, pr).secondClampEnd, 0.);
    }
    void firstEndAndBoreDepth()
    {
        auto stock = pf::importStep(QFINDTESTDATA("data/step/flanged-shaft.step"));
        auto collar = pf::profileOf(stock);
        // Give both ends a continuous seat for the 25 mm jaws.
        collar.outer.last().length.nominal = 30;
        for (int i = 0; i < 2; ++i)
        {
            stock.set("turning", collar.json());
            const auto part = pf::generate(stock);
            QVERIFY2(part.ok(), part.errors.isEmpty() ? "No project" : qPrintable(part.errors.first().message));
            QCOMPARE(part.project->programs.size(), 2);
            QCOMPARE(part.project->programs[1].setup.gripDiameter, collar.outer.first().diameter.nominal);
            for (const auto& program : part.project->programs)
                QVERIFY(program.verification.ok);
            collar.changeFirstEnd(stock);
        }
        auto p = pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"));
        auto sleeve = pf::profileOf(p);
        QVERIFY(!sleeve.firstEndLeft);
        sleeve.inner[0].length.lower = -.1;
        sleeve.inner[0].length.upper = .3;
        sleeve.inner[0].diameter.grade = "H7";
        sleeve.resolveSizes();
        const auto initial = sleeve.json();
        const auto id = sleeve.inner[0].id;
        const auto remainder = sleeve.inner[1].id;
        const auto originalSpan = sleeve.span(id);
        sleeve.changeFirstEnd(p);
        QVERIFY(sleeve.derivedBoreLength(remainder));
        QVERIFY(!sleeve.derivedBoreLength(id));
        QCOMPARE(sleeve.span(id).first, pf::roundTo(sleeve.total(true) - originalSpan.second));
        QCOMPARE(sleeve.span(id).second, sleeve.total(true));
        QCOMPARE(sleeve.land(id)->length.upper, .3);
        QCOMPARE(sleeve.land(id)->diameter.grade, QString("H7"));
        sleeve.changeFirstEnd(p);
        QCOMPARE(sleeve.json(), initial);
    }
    void secondGripLengthBoundary()
    {
        const auto p = pf::importStep(QFINDTESTDATA("data/step/flanged-shaft.step"));
        for (const double length : {24., 25., 26.})
        {
            auto profile = pf::profileOf(p);
            profile.outer.last().length.nominal = length;
            QCOMPARE(pf::profileCalculations(p, profile).softJawPocketDiameter, 32.);
            profile.changeFirstEnd(p);
            const auto c = pf::profileCalculations(p, profile);
            QCOMPARE(c.availableSecondGrip, length);
            QCOMPARE(c.secondClampEnd - c.secondClampStart, length < 25 ? 0. : 25.);
            QCOMPARE(c.softJawPocketDiameter, length < 25 ? 0. : 24.);
            auto reversed = p;
            reversed.set("turning", profile.json());
            const auto errors = pf::validateProfile(reversed);
            const bool missingGrip = std::any_of(errors.begin(), errors.end(),
                [](const pf::Error& e) { return e.field == "firstSetupDatum"; });
            QCOMPARE(missingGrip, length < 25);
        }
    }
    void secondGripDiagnosticForShortBushing()
    {
        pf::Parameters p;
        pf::TurningProfile profile;
        profile.outer = {{"od1", {32.}, {13.}}, {"groove", {28.}, {4.}}, {"od3", {32.}, {24.}}, {"od4", {44.}, {4.}}};
        profile.inner = {{"bore", {20.}, {45.}}};
        pf::proposeRoute(profile, p);
        for (auto& tool : profile.tools)
            if (tool.internal)
                tool.minBore = 14.;
        p.set("turning", profile.json());
        p.set("autoStock", true);
        QString originalProblem;
        for (const double length : {87., 151.})
        {
            p.set("autoBlankLength", length == 87.);
            p.set("blankLength", length);
            const auto resolved = pf::resolveProfile(p);
            const auto c = pf::calculate(resolved);
            QCOMPARE(c.rawStockLength, length);
            QCOMPARE(c.stockOverhang, 62.);
            QCOMPARE(c.gripLength, length - 62.);
            QCOMPARE(c.availableSecondGrip, 23.);
            const auto errors = pf::validateProfile(resolved);
            QCOMPARE(errors.size(), 1);
            QCOMPARE(errors.front().field, QString("firstSetupDatum"));
            const auto& message = errors.front().message;
            QVERIFY2(message.contains("«Шейка 3», Ø32, длина 24 мм"), qPrintable(message));
            QVERIFY(message.contains("свободными 5 мм") && message.contains("Доступно 23 мм, не хватает 2 мм"));
            QVERIFY(message.contains("с другого торца, доступно 4 мм") && message.contains("другая схема закрепления"));
            if (!originalProblem.isEmpty())
                QCOMPARE(message, originalProblem);
            originalProblem = message;
        }
        p.set("blankLength", 85.);
        const auto shortStock = pf::validateProfile(p);
        QVERIFY(std::any_of(shortStock.cbegin(), shortStock.cend(), [](const pf::Error& e)
                            { return e.field == "blankLength" && e.message.contains("не менее 87 мм"); }));
        p.set("blankLength", 151.);
        p.set("autoBlankOverhang", false);
        p.set("blankOverhang", 59.);
        const auto shortOverhang = pf::validateProfile(p);
        QVERIFY(std::any_of(shortOverhang.cbegin(), shortOverhang.cend(), [](const pf::Error& e)
                            { return e.field == "blankOverhang" && e.message.contains("кулачков 7 мм"); }));
    }
    void importedTurningParts()
    {
        const auto shaft = QFINDTESTDATA("data/step/three-land-shaft.step");
        const auto sleeve = QFINDTESTDATA("data/step/stepped-sleeve.step");
        const auto unsupported = QFINDTESTDATA("data/step/cross-drilled-shaft.step");
        QVERIFY(!shaft.isEmpty() && !sleeve.isEmpty() && !unsupported.isEmpty());
        QVERIFY_THROWS_EXCEPTION(std::exception, pf::importStep(unsupported));
        const auto grooved = QFINDTESTDATA("data/step/grooved-roller.step");
        for (const auto& path : {shaft, sleeve, grooved})
        {
            const bool solid = path != sleeve;
            const bool groove = path == grooved;
            auto p = pf::importStep(path);
            QCOMPARE(p.s("controller"), QString("sinumerik840dsl"));
            auto pr = pf::profileOf(p);
            QCOMPARE(p.n("stockBore"), 0.);
            QVERIFY(!p.b("simulationBlank"));
            QCOMPARE(pr.needsDrilling(p), !solid);
            QCOMPARE(pr.drilling.tool.isEmpty(), solid);
            QCOMPARE(pr.outer.size(), solid ? 3 : 2);
            QCOMPARE(pr.inner.size(), solid ? 0 : 2);
            const auto edges = pf::sectionProjectionEdges(pr);
            QCOMPARE(edges.size(), solid ? 0 : 3);
            if (!solid)
                QCOMPARE(edges[1], QLineF(-20, 24, -20, -24));
            QCOMPARE(pr.total(), groove ? 70. : solid ? 107. : 87.);
            QCOMPARE(pr.outer.front().diameter.nominal, groove ? 72. : solid ? 38. : 96.);
            if (groove)
            {
                QVERIFY(pr.externalGroove(pr.outer[1].id));
                QCOMPARE(pr.outer[1].length.nominal, 6.);
                for (bool tooWide : {false, true})
                {
                    auto edit = pr;
                    for (auto& t : edit.tools)
                        if (t.grooveWidth > 0)
                        {
                            if (tooWide)
                                t.grooveWidth = 7;
                            else
                                t.reach = 1;
                        }
                    auto invalid = p;
                    invalid.set("turning", edit.json());
                    const auto result = pf::generate(invalid);
                    QVERIFY(!result.ok());
                    const auto depth = (p.n("stockDiameter") - pr.outer[1].diameter.aim()) / 2;
                    const auto expected = tooWide ? QStringLiteral("ширина канавки 6 мм. Пластина шире на 1 мм.")
                        : QString("рабочая глубина резца 1 мм. Не хватает %1 мм.").arg(pf::localized(depth - 1));
                    QVERIFY2(std::any_of(result.errors.cbegin(), result.errors.cend(),
                                         [&](const auto& e)
                                         { return e.field == pr.outer[1].id && e.message.contains(expected); }),
                             qPrintable(result.errors.first().message + " / " + expected));
                }
            }
            QVector<pf::Program> previous;
            for (const auto& controller : {"axioma", "sinumerik840dsl"})
            {
                p.set("controller", controller);
                const auto g = pf::generate(p);
                QVERIFY2(g.ok(), g.errors.isEmpty() ? "No project" : qPrintable(g.errors.first().message));
                QCOMPARE(g.project->programs.size(), 2);
                int bores = 0;
                for (int i = 0; i < 2; ++i)
                {
                    const auto& prog = g.project->programs[i];
                    for (const auto& t : prog.transitions)
                        if (t.kind == "inner")
                            ++bores;
                    QVERIFY(prog.verification.ok);
                    verifyStrokeRanges(prog);
                    if (!previous.isEmpty())
                    {
                        QCOMPARE(prog.moves.size(), previous[i].moves.size());
                        for (qsizetype j = 0; j < prog.moves.size(); ++j)
                        {
                            QCOMPARE(prog.moves[j].x, previous[i].moves[j].x);
                            QCOMPARE(prog.moves[j].z, previous[i].moves[j].z);
                        }
                    }
                }
                QCOMPARE(bores == 0, solid);
                // Split at every posted axial endpoint. The envelope is constant inside each resulting interval.
                const auto& c = g.project->calculations;
                QVector<double> stations{0, c.targetLength};
                for (const auto* chain : {&pr.outer, &pr.inner})
                    for (const auto& land : *chain)
                    {
                        const auto [start, end] = pr.span(land.id);
                        stations.append({start, end});
                    }
                for (const auto& prog : g.project->programs)
                    for (const auto& m : prog.verification.moves)
                    {
                        const auto z = prog.setup.flipped ? c.targetLength + m.z : -m.z;
                        if (z > 0 && z < c.targetLength)
                            stations.append(z);
                        for (const auto& tool : pr.tools)
                            if (tool.number == m.tool && tool.grooveWidth > 0 && m.mode == "G1")
                            {
                                const double rear = z + (prog.setup.flipped ? -tool.grooveWidth : tool.grooveWidth);
                                if (rear > 0 && rear < c.targetLength)
                                    stations.append(rear);
                            }
                    }
                std::sort(stations.begin(), stations.end());
                for (int k = 1; k < stations.size(); ++k)
                {
                    if (stations[k] - stations[k - 1] < .0001)
                        continue;
                    const double sample = (stations[k] + stations[k - 1]) / 2;
                    double outside = p.n("stockDiameter"), inside = p.n("stockBore");
                    for (const auto& prog : g.project->programs)
                    {
                        const auto& moves = prog.verification.moves;
                        const double z = prog.setup.flipped ? sample - c.targetLength : -sample;
                        for (int i = 1; i < moves.size(); ++i)
                        {
                            const auto& a = moves[i - 1];
                            const auto& b = moves[i];
                            if (b.mode != "G1" || a.tool != b.tool)
                                continue;
                            const auto tool = std::find_if(pr.tools.begin(), pr.tools.end(),
                                                           [&](const auto& t) { return t.number == b.tool; });
                            QVERIFY(tool != pr.tools.end());
                            if (tool->grooveWidth > 0)
                            {
                                const auto [first, last] = pr.span(pr.outer[1].id);
                                QVERIFY(a.z == b.z);
                                QVERIFY(-b.z >= first - .00001 && -b.z + tool->grooveWidth <= last + .00001);
                                if (z < b.z && z > b.z - tool->grooveWidth)
                                    outside = std::min(outside, b.x);
                                continue;
                            }
                            if (a.x != b.x || z <= std::min(a.z, b.z) || z >= std::max(a.z, b.z))
                                continue;
                            if (tool->drill)
                            {
                                QCOMPARE(b.x, 0.);
                                inside = std::max(inside, tool->drill->diameter);
                            }
                            else if (tool->internal)
                                inside = std::max(inside, b.x);
                            else
                                outside = std::min(outside, b.x);
                        }
                    }
                    for (const auto* chain : {&pr.outer, &pr.inner})
                        for (const auto& land : *chain)
                        {
                            const auto [a, b] = pr.span(land.id);
                            if (sample > a && sample < b)
                                QCOMPARE(chain == &pr.outer ? outside : inside, land.diameter.aim());
                        }
                    if (solid)
                        QCOMPARE(inside, 0.);
                }
                QTemporaryDir dir;
                const auto json = dir.filePath("project.json");
                pf::saveParameters(*g.project, json);
                QCOMPARE(pf::importParameters(json).json(), g.project->parameters.json());
                QCOMPARE(pf::exportProject(*g.project, dir.path()).size(), 4);
                previous = g.project->programs;
            }
        }
    }
    void defaults()
    {
        const auto g = pf::generate(pf::Parameters());
        QVERIFY2(g.ok(), g.errors.isEmpty() ? "No project" : qPrintable(g.errors.first().message));
        QCOMPARE(g.project->programs.size(), 2);
        QCOMPARE(g.project->calculations.targetLength, 115.5);
        QCOMPARE(g.project->calculations.targetFlangeDiameter, 119.565);
        QCOMPARE(g.project->programs[0].moves.size(), 149);
        QCOMPARE(g.project->programs[0].transitions.size(), 8);
        QVERIFY(std::abs(g.project->programs[0].verification.cutMinutes - 34.6571084335796) < 1e-9);
        for (const auto& program : g.project->programs)
            QVERIFY(program.verification.ok);
    }
    void toolSelectionAndReach()
    {
        for (const auto& controller : {"axioma", "sinumerik840dsl"})
        {
            pf::Parameters p;
            p.set("controller", controller);
            p.set("length", 200);
            QVERIFY(!pf::generate(p).ok());
            p.set("boringTool", "custom");
            p.set("customBoringName", "Длинная оправка");
            p.set("boringOverhang", 210);
            const auto g = pf::generate(p);
            QVERIFY2(g.ok(), g.errors.isEmpty() ? "No project" : qPrintable(g.errors.first().message));
            QVERIFY(
                g.project->programs[0].text.contains("CUSTOM BORING BAR BD32.000 DMIN40.000 OH210.000 CLAMP128.000"));
            QVERIFY(g.project->operations[1].description.contains("Длинная оправка"));
            QTemporaryDir saved;
            const auto path = saved.filePath("custom.json");
            pf::saveParameters(*g.project, path);
            QCOMPARE(pf::importParameters(path).json(), g.project->parameters.json());
            for (const auto& program : g.project->programs)
                QVERIFY(pf::verify(program.text, g.project->parameters, program.setup).ok);
            auto invalid = p;
            invalid.set("boringClamp", 20);
            QVERIFY(!pf::generate(invalid).ok());
            QVERIFY(!pf::verify(g.project->programs[0].text, invalid, g.project->programs[0].setup).ok);
            invalid = p;
            invalid.set("customBoringOffset", 10);
            QVERIFY(!pf::generate(invalid).ok());
            invalid = p;
            invalid.set("customBoringName", "bad\nname");
            QVERIFY(!pf::generate(invalid).ok());
            p.set("boringTool", "a40t");
            p.set("boringOverhang", 140);
            p.set("boringClamp", 160);
            p.set("length", 130);
            QVERIFY(!pf::generate(p).ok()); // This bar does not fit the original hole.
            p.set("boreDiameter", 60);
            p.set("autoStock", true);
            const auto larger = pf::generate(p);
            QVERIFY2(larger.ok(), larger.errors.isEmpty() ? "No project" : qPrintable(larger.errors.first().message));
            QCOMPARE(pf::boreLimits(p).first, 54.);
            QVERIFY(larger.project->programs[0].text.contains("A40T-SCLCR 12"));
            for (const auto& program : larger.project->programs)
                QVERIFY(pf::verify(program.text, larger.project->parameters, program.setup).ok);
            auto tooNarrow = larger.project->parameters;
            tooNarrow.set("stockBore", 53);
            QVERIFY(!pf::verify(larger.project->programs[0].text, tooNarrow, larger.project->programs[0].setup).ok);
        }
    }
    void adjustableCutoff()
    {
        for (const auto& controller : {"axioma", "sinumerik840dsl"})
        {
            pf::Parameters p;
            p.set("controller", controller);
            const auto original = pf::generate(p);
            QVERIFY(original.ok());
            p.set("cutoffWidth", 4.5);
            const auto changed = pf::generate(p);
            QVERIFY(changed.ok());
            const auto& c = changed.project->calculations;
            QCOMPARE(c.cutoffWidth, 4.5);
            QVERIFY(!changed.project->operations[2].description.contains("QD-NG-0300"));
            QVERIFY(changed.project->operations[2].description.contains("4,5"));
            QCOMPARE(c.cutLength, original.project->calculations.cutLength);
            QCOMPARE(c.partingFrontZ - c.partingBackZ, 4.5);
            QCOMPARE(c.stockLength - original.project->calculations.stockLength, 1.5);
            QCOMPARE(c.partingBackZ - c.jawsFrontZ, p.n("chuckClearance"));
            for (const auto& program : changed.project->programs)
                QVERIFY(pf::verify(program.text, changed.project->parameters, program.setup).ok);
            QTemporaryDir saved;
            pf::saveParameters(*changed.project, saved.filePath("cutoff.json"));
            QCOMPARE(pf::importParameters(saved.filePath("cutoff.json")).n("cutoffWidth"), 4.5);
            if (qEnvironmentVariableIsSet("PARAMFORGE_QA_DIR") && QString(controller) == "axioma")
                pf::exportProject(*changed.project,
                                  QDir(qEnvironmentVariable("PARAMFORGE_QA_DIR")).filePath("word-cutoff"));
            p.set("cutoffWidth", 0.1);
            QVERIFY(!pf::generate(p).ok());
        }
    }
    void stockLengthAndOverhang()
    {
        for (const auto& controller : {"axioma", "sinumerik840dsl"})
        {
            pf::Parameters p;
            p.set("controller", controller);
            auto g = pf::generate(p);
            QVERIFY(g.ok());
            QCOMPARE(g.project->calculations.rawStockLength, 157.5);
            QCOMPARE(g.project->calculations.stockOverhang, 132.5);
            p.set("frontFacingAllowance", 4);
            g = pf::generate(p);
            QVERIFY(g.ok());
            QCOMPARE(g.project->calculations.rawStockLength, 159.5);
            QCOMPARE(g.project->calculations.stockLength, 155.5);
            QCOMPARE(g.project->calculations.jawsFrontZ, -130.5);
            p.set("autoBlankLength", false);
            p.set("blankLength", 180);
            p.set("autoBlankOverhang", false);
            p.set("blankOverhang", 140);
            g = pf::generate(p);
            QVERIFY(g.ok());
            const auto& c = g.project->calculations;
            QCOMPARE(c.rawStockLength, 180.);
            QCOMPARE(c.stockLength, 176.);
            QCOMPARE(c.stockOverhang, 140.);
            QCOMPARE(c.gripLength, 40.);
            QCOMPARE(c.chuckClearance, 15.5);
            QCOMPARE(g.project->programs[0].setup.rearZ, -176.);
            QCOMPARE(g.project->programs[0].setup.jawsFrontZ, -136.);
            QCOMPARE(g.project->programs[0].setup.gripLength, 40.);
            QVERIFY(g.project->operations[1].description.contains("40 мм"));
            QVERIFY(g.project->operations[1].description.contains("Вылет после подрезки 136 мм"));
            QTemporaryDir folder;
            pf::saveParameters(*g.project, folder.filePath("stock.json"));
            const auto saved = pf::importParameters(folder.filePath("stock.json"));
            QCOMPARE(saved, g.project->parameters);
            p = saved;
            p.set("length", 117);
            g = pf::generate(p);
            QVERIFY(g.ok());
            QCOMPARE(g.project->calculations.rawStockLength, 180.);
            QCOMPARE(g.project->calculations.stockOverhang, 140.);
            QCOMPARE(g.project->calculations.chuckClearance, 14.5);
            p.set("blankLength", 160);
            const auto shortGrip = pf::generate(p);
            QVERIFY(!shortGrip.ok());
            QVERIFY(std::any_of(shortGrip.errors.begin(), shortGrip.errors.end(),
                                [](const auto& e) { return e.field == "blankLength"; }));
            p.set("blankLength", 180);
            p.set("blankOverhang", 125);
            const auto shortOverhang = pf::generate(p);
            QVERIFY(!shortOverhang.ok());
            QVERIFY(std::any_of(shortOverhang.errors.begin(), shortOverhang.errors.end(),
                                [](const auto& e) { return e.field == "blankOverhang"; }));
        }
        auto legacy = pf::Parameters().json();
        for (const auto& key : {"autoBlankLength", "autoBlankOverhang", "blankLength", "blankOverhang"})
            legacy.remove(key);
        legacy["gripLength"] = 30;
        const auto migrated = pf::generate(pf::Parameters(legacy));
        QVERIFY(migrated.ok());
        QCOMPARE(migrated.project->calculations.rawStockLength, 162.5);
        QCOMPARE(migrated.project->calculations.gripLength, 30.);
    }
    void sinumerikWorkpiece()
    {
        pf::Parameters p;
        p.set("controller", "sinumerik840dsl");
        p.set("simulationBlank", true);
        p.set("autoBlankLength", false);
        p.set("blankLength", 180);
        p.set("autoBlankOverhang", false);
        p.set("blankOverhang", 140);
        const auto g = pf::generate(p);
        QVERIFY(g.ok());
        const auto& first = g.project->programs[0];
        for (const auto& program : g.project->programs)
        {
            QVERIFY(!program.text.contains("%_N_"));
            QVERIFY(!program.text.contains(";$PATH"));
            QVERIFY(program.text.contains("N10 G710 G18 G90 G97 G40 G54\r\n"));
            QVERIFY(program.text.contains("N30 G94\r\n"));
            auto badGroup = program.text;
            badGroup.replace("N10 G710 G18 G90 G97", "N10 G710 G18 G90 G94 G97");
            QVERIFY(!pf::verify(badGroup, g.project->parameters, program.setup).ok);
            badGroup = program.text;
            badGroup.replace("N30 G94", "N30 G94 G95");
            QVERIFY(!pf::verify(badGroup, g.project->parameters, program.setup).ok);
            auto noFeedMode = program.text;
            noFeedMode.remove("N30 G94\r\n");
            QVERIFY(!pf::verify(noFeedMode, g.project->parameters, program.setup).ok);
        }
        const QString blank = "WORKPIECE(,,,\"PIPE\",448,0,-178,-138,124,45)";
        QVERIFY(first.text.contains(blank));
        QVERIFY(first.text.indexOf("G54") < first.text.indexOf(blank));
        QVERIFY(first.text.indexOf(blank) < first.text.indexOf("T1 D1"));
        QVERIFY(!g.project->programs[1].text.contains("WORKPIECE"));
        for (const auto& replacement :
             {QString(), QString("WORKPIECE(,,,\"PIPE\",448,0,-180,-140,124,45)"),
              QString("WORKPIECE(,,,\"PIPE\",192,0,-178,-138,124,45)"),
              QString("WORKPIECE(,,,\"PIPE\",448,0,-178,-138,124,44)"), blank + "\r\n" + blank})
        {
            auto changed = first.text;
            changed.replace(blank, replacement);
            QVERIFY(!pf::verify(changed, g.project->parameters, first.setup).ok);
        }
        auto early = first.text;
        early.replace(blank + "\r\n", "");
        early.replace("N10 G710", blank + "\r\nN10 G710");
        QVERIFY(!pf::verify(early, g.project->parameters, first.setup).ok);
        p.set("controller", "axioma");
        const auto a = pf::generate(p);
        QVERIFY(a.ok());
        QVERIFY(!a.project->programs[0].text.contains("WORKPIECE"));
        QCOMPARE(a.project->calculations.json(), g.project->calculations.json());
        for (int setup = 0; setup < 2; ++setup)
        {
            const auto& am = a.project->programs[setup].verification.moves;
            const auto& sm = g.project->programs[setup].verification.moves;
            QCOMPARE(am.size(), sm.size());
            for (int index = 0; index < am.size(); ++index)
            {
                QCOMPARE(am[index].x, sm[index].x);
                QCOMPARE(am[index].z, sm[index].z);
                QCOMPARE(am[index].mode, sm[index].mode);
            }
        }
    }
    void optionalSimulationBlank()
    {
        pf::Parameters p;
        p.set("controller", "sinumerik840dsl");
        QVERIFY(!p.b("simulationBlank"));
        p.set("simulationBlank", true);
        const auto enabled = pf::generate(p);
        QVERIFY(enabled.ok());
        QVERIFY(enabled.project->programs[0].text.contains("WORKPIECE"));
        p.set("simulationBlank", false);
        const auto disabled = pf::generate(p);
        QVERIFY(disabled.ok());
        QCOMPARE(enabled.project->calculations.json(), disabled.project->calculations.json());
        for (int i = 0; i < 2; ++i)
        {
            const auto& program = disabled.project->programs[i];
            QVERIFY(!program.text.contains("WORKPIECE"));
            QVERIFY(pf::verify(program.text, p, program.setup).ok);
            QCOMPARE(program.moves.size(), enabled.project->programs[i].moves.size());
            for (int n = 0; n < program.moves.size(); ++n)
            {
                QCOMPARE(program.moves[n].x, enabled.project->programs[i].moves[n].x);
                QCOMPARE(program.moves[n].z, enabled.project->programs[i].moves[n].z);
            }
        }
        const auto& first = disabled.project->programs[0];
        QVERIFY(!pf::verify(enabled.project->programs[0].text, p, first.setup).ok);
        auto required = p;
        required.set("simulationBlank", true);
        QVERIFY(!pf::verify(first.text, required, first.setup).ok);
        QTemporaryDir saved;
        pf::saveParameters(*disabled.project, saved.filePath("optional.json"));
        QCOMPARE(pf::importParameters(saved.filePath("optional.json")).json(), disabled.project->parameters.json());
        QVERIFY(!pf::exportProject(*disabled.project, saved.filePath("kit")).isEmpty());
        auto legacy = pf::Parameters().json();
        for (const auto key : {"simulationBlank", "outerTool", "customOuterName", "outerToolNumber", "outerCorrector",
                               "boringToolNumber", "boringCorrector"})
            legacy.remove(key);
        QFile file(saved.filePath("legacy.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(legacy).toJson());
        file.close();
        const auto restored = pf::importParameters(file.fileName());
        QVERIFY(restored.b("simulationBlank"));
        QCOMPARE(restored.n("outerToolNumber"), 1.);
        QCOMPARE(restored.n("boringToolNumber"), 2.);
        QVERIFY(pf::generate(restored).ok());
    }
    void configuredTools()
    {
        for (const auto controller : {"axioma", "sinumerik840dsl"})
        {
            pf::Parameters p;
            p.set("controller", controller);
            const auto baseline = pf::generate(p);
            p.set("outerTool", "custom");
            p.set("customOuterName", "Мой наружный резец");
            p.set("outerToolNumber", 7);
            p.set("outerCorrector", 2);
            p.set("bodyTool", "custom");
            p.set("customBodyName", "Мой обратный резец");
            p.set("bodyToolNumber", 12);
            p.set("bodyCorrector", 4);
            p.set("boringToolNumber", 9);
            p.set("boringCorrector", 3);
            const auto g = pf::generate(p);
            QVERIFY2(g.ok(), g.errors.isEmpty() ? "No project" : qPrintable(g.errors.first().message));
            QCOMPARE(g.project->calculations.json(), baseline.project->calculations.json());
            QVERIFY(g.project->programs[0].text.contains("T7 D2"));
            QVERIFY(g.project->programs[0].text.contains("T9 D3"));
            QVERIFY(g.project->programs[0].text.contains("T12 D4"));
            QVERIFY(g.project->programs[1].text.contains("T7 D2"));
            QVERIFY(!g.project->programs[1].text.contains("T9 D3"));
            QVERIFY(!g.project->programs[1].text.contains("T12 D4"));
            QVERIFY(g.project->operations[1].description.contains("Мой наружный резец"));
            for (const auto& program : g.project->programs)
            {
                for (const auto& transition : program.transitions)
                    QCOMPARE(transition.tool, transition.kind == "inner"  ? QString("T9")
                                              : transition.kind == "body" ? QString("T12")
                                                                          : QString("T7"));
                for (const auto& move : program.verification.moves)
                    QVERIFY(move.tool == 7 || move.tool == 9 || move.tool == 12);
                auto bad = program.text;
                bad.replace("T7 D2", "T7 D1");
                QVERIFY(!pf::verify(bad, p, program.setup).ok);
            }
            auto wrongBoringTool = g.project->programs[0].text;
            wrongBoringTool.replace("T9 D3", "T12 D4");
            QVERIFY(!pf::verify(wrongBoringTool, p, g.project->programs[0].setup).ok);
            auto missingDimension = p;
            missingDimension.set("length", QJsonValue(QJsonValue::Null));
            QVERIFY(!pf::verify(g.project->programs[0].text, missingDimension, g.project->programs[0].setup).ok);
            QTemporaryDir saved;
            pf::saveParameters(*g.project, saved.filePath("tools.json"));
            QCOMPARE(pf::importParameters(saved.filePath("tools.json")).json(), g.project->parameters.json());
            for (const auto& [key, value] : QVector<std::pair<QString, double>>{{"outerToolNumber", 0},
                                                                                {"boringCorrector", 1.5},
                                                                                {"boringToolNumber", 7},
                                                                                {"bodyToolNumber", 9},
                                                                                {"bodyCorrector", 1.5}})
            {
                auto invalid = p;
                invalid.set(key, value);
                QVERIFY(!pf::generate(invalid).ok());
            }
            for (const auto key : {"outerCorrector", "bodyCorrector", "boringCorrector"})
            {
                auto edge = p;
                edge.set(key, 4);
                QVERIFY(pf::generate(edge).ok());
                edge.set(key, 5);
                QCOMPARE(pf::generate(edge).ok(), QString(controller) != "axioma");
            }
            p.set("boringTool", "custom");
            p.set("customBoringDiameter", 10);
            p.set("customBoringMinBore", 20);
            p.set("customBoringOffset", 20);
            auto invalid = pf::generate(p);
            QVERIFY(!invalid.ok());
            QVERIFY(invalid.errors.first().message.contains("5…15"));
            p.set("customBoringOffset", 10);
            QVERIFY(pf::generate(p).ok());
        }
    }
    void standards()
    {
        QCOMPARE(pf::toleranceWidth(130, 7), .040);
        QCOMPARE(pf::toleranceWidth(200, 7), .046);
        for (const auto bound : {3., 6., 10., 18., 30., 50., 80., 120., 180.})
            for (int grade = 6; grade <= 16; ++grade)
                QVERIFY(pf::toleranceWidth(bound, grade) <= pf::toleranceWidth(bound + .001, grade));
        auto p = pf::setTolerance(pf::Parameters(), "flangeDiameter", "h7");
        p.set("flangeDiameter", 130);
        p = pf::resolveTolerances(p);
        QCOMPARE(p.n("flangeLowerDeviation"), -.040);
        p.set("flangeDiameter", 200);
        p = pf::resolveTolerances(p);
        QCOMPARE(p.n("flangeLowerDeviation"), -.046);
        p = pf::setTolerance(p, "flangeDiameter", "");
        p.set("flangeDiameter", 150);
        p = pf::resolveTolerances(p);
        QCOMPARE(p.n("flangeLowerDeviation"), -.046);
        const auto js = pf::setTolerance(pf::Parameters(), "boreDiameter", "JS7");
        QCOMPARE(js.n("boreLowerDeviation"), -.0125);
        QCOMPARE(js.n("boreUpperDeviation"), .0125);
        QCOMPARE(pf::target(100, -.001, 0), 100.);
        QVERIFY_THROWS_EXCEPTION(std::exception, pf::toleranceWidth(251, 7));
    }
    void legacyGeneralTolerancesBecomeNumeric()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        auto legacy = pf::Parameters().json();
        legacy["bodyDiameter"] = 130;
        legacy["flangeDiameter"] = 150;
        legacy["stockDiameter"] = 154;
        legacy["bodyTolerance"] = "m";
        legacy["bodyLowerDeviation"] = -.1;
        legacy["flangeWidthTolerance"] = "m";
        QFile file(folder.filePath("legacy.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(legacy).toJson());
        file.close();
        auto p = pf::importParameters(file.fileName());
        QVERIFY(p.s("bodyTolerance").isEmpty());
        QVERIFY(p.s("flangeWidthTolerance").isEmpty());
        QCOMPARE(p.n("bodyLowerDeviation"), -.5);
        QCOMPARE(p.n("bodyUpperDeviation"), .5);
        QCOMPARE(p.n("flangeWidthLowerDeviation"), -.2);
        p.set("bodyDiameter", 100);
        p.set("flangeWidth", 6);
        p = pf::resolveTolerances(p);
        QCOMPARE(p.n("bodyLowerDeviation"), -.5);
        QCOMPARE(p.n("flangeWidthLowerDeviation"), -.2);
        for (const auto& controller : {"axioma", "sinumerik840dsl"})
        {
            p.set("controller", controller);
            const auto g = pf::generate(p);
            QVERIFY(g.ok());
            const auto saved = folder.filePath(QString(controller) + ".json");
            pf::saveParameters(*g.project, saved);
            QCOMPARE(pf::importParameters(saved), g.project->parameters);
        }
    }
    void invalidParameters()
    {
        for (const auto& f : pf::fields())
        {
            auto p = pf::Parameters();
            for (const auto& d : pf::dimensions())
                if (d.lower == f.key || d.upper == f.key)
                    p.set(d.designation, "");
            p.set(f.key, QJsonValue(QJsonValue::Null));
            QVERIFY2(!pf::generate(p).ok(), qPrintable(f.key));
        }
        auto p = pf::Parameters();
        p.set("rpmMax", 1200.5);
        QVERIFY(!pf::generate(p).ok());
        p = pf::Parameters();
        p.set("partName", QString(1, QChar(1)));
        QVERIFY(!pf::generate(p).ok());
    }
    void independentValidationErrors()
    {
        pf::Parameters p;
        p.set("length", 240);
        p.set("outerToolNumber", 2);
        p.set("checker", "\n");
        p.set("feedFinish", .3);
        const auto errors = pf::validate(p);
        for (const auto key : {"length", "boringToolNumber", "checker", "feedFinish"})
            QVERIFY2(std::any_of(errors.begin(), errors.end(), [key](const auto& error) { return error.field == key; }),
                     key);
        QVERIFY(!pf::generate(p).ok());
        p.set("boringTool", "unknown");
        QVERIFY(!pf::generate(p).ok());
    }
    void nonpositiveLowerLimit()
    {
        pf::Parameters p;
        p.set("counterboreDepth", 2);
        p.set("counterboreDepthLowerDeviation", -2);
        const auto errors = pf::validate(p);
        QCOMPARE(errors.size(), 1);
        QCOMPARE(errors.first().field, QString("counterboreDepthLowerDeviation"));
    }
    void independentParser()
    {
        for (const auto& controller : {"axioma", "sinumerik840dsl"})
        {
            auto p = pf::Parameters();
            p.set("controller", controller);
            const auto g = pf::generate(p);
            QVERIFY(g.ok());
            for (const auto& program : g.project->programs)
            {
                for (const auto& mutation : {QString("M8"), QString("M30"), QString("G95"), QString("M3")})
                {
                    auto text = program.text;
                    text.replace(mutation, " ");
                    QVERIFY2(!pf::verify(text, g.project->parameters, program.setup).ok, qPrintable(mutation));
                }
                auto text = program.text;
                text.replace("G1 ", "G2 ");
                QVERIFY(!pf::verify(text, g.project->parameters, program.setup).ok);
                text = program.text + "N999999 G0 X0 Z0\n";
                QVERIFY(!pf::verify(text, g.project->parameters, program.setup).ok);
            }
        }
    }
    void approachAfterToolChange()
    {
        for (const auto& controller : {"axioma", "sinumerik840dsl"})
        {
            pf::Parameters parameters;
            parameters.set("controller", controller);
            parameters.set("clearanceZ", 7.5);
            const auto generated = pf::generate(parameters);
            QVERIFY(generated.ok());
            for (const auto& program : generated.project->programs)
            {
                const auto safeZ = parameters.n("clearanceZ") + program.setup.stockFrontZ;
                const QRegularExpression approach("N[0-9]+ G0 Z" + QRegularExpression::escape(pf::number(safeZ)) +
                                                  "\\r\\n");
                auto matches = approach.globalMatch(program.text);
                int count = 0;
                while (matches.hasNext())
                {
                    const auto match = matches.next();
                    ++count;
                    auto missing = program.text;
                    missing.remove(match.capturedStart(), match.capturedLength());
                    QVERIFY(!pf::verify(missing, parameters, program.setup).ok);
                    auto simultaneous = program.text;
                    simultaneous.insert(match.capturedStart() + match.captured().indexOf(" Z"), " X128");
                    QVERIFY(!pf::verify(simultaneous, parameters, program.setup).ok);
                    auto wrongPlane = program.text;
                    const auto position = match.capturedStart() + match.captured().indexOf(" Z") + 2;
                    wrongPlane.replace(position, pf::number(safeZ).size(), pf::number(-10));
                    QVERIFY(!pf::verify(wrongPlane, parameters, program.setup).ok);
                }
                QCOMPARE(count, program.setup.flipped ? 1 : 4);
                QCOMPARE(program.moves.size(), program.verification.moves.size());
            }
        }
    }
    void bodyCutsTowardsShoulder()
    {
        for (const auto controller : {"axioma", "sinumerik840dsl"})
        {
            pf::Parameters p;
            p.set("controller", controller);
            p.set("outerToolNumber", 3);
            p.set("bodyToolNumber", 12);
            p.set("boringToolNumber", 7);
            const auto generated = pf::generate(p);
            QVERIFY(generated.ok());
            const auto& program = generated.project->programs[0];
            const auto& c = generated.project->calculations;
            int cuts = 0;
            for (const auto& transition : program.transitions)
                if (transition.kind == "body")
                {
                    QCOMPARE(transition.tool, QString("T12"));
                    const auto start = transition.finishing ? -c.targetLength - .4 : -c.cutLength;
                    const auto stop = -c.targetFlangeWidth - (transition.finishing ? 0. : p.n("finishAllowance"));
                    QCOMPARE(transition.zStart, start);
                    QCOMPARE(transition.zEnd, stop);
                    QCOMPARE(transition.finishesShoulder, transition.finishing);
                    for (qsizetype i = 1; i < program.verification.moves.size(); ++i)
                    {
                        const auto& previous = program.verification.moves[i - 1];
                        const auto& move = program.verification.moves[i];
                        if (!transition.blocks.contains(move.line))
                            continue;
                        QCOMPARE(move.tool, 12);
                        if (move.mode == "G1" && move.x == previous.x && move.z > previous.z)
                        {
                            QCOMPARE(previous.z, start);
                            QCOMPARE(move.z, stop);
                            const auto& release = program.verification.moves.at(i + 1);
                            QCOMPARE(release.mode, QString("G1"));
                            if (transition.finishing)
                            {
                                QCOMPARE(release.z, stop);
                                QVERIFY(release.x > c.targetFlangeDiameter);
                            }
                            else
                                QVERIFY(release.z < stop);
                            ++cuts;
                        }
                    }
                }
            QCOMPARE(cuts, 7);
            auto legacy = p.json();
            for (const auto key : {"bodyTool", "customBodyName", "bodyToolNumber", "bodyCorrector"})
                legacy.remove(key);
            const pf::Parameters restored(legacy);
            QCOMPARE(restored.n("outerToolNumber"), 3.);
            QCOMPARE(restored.n("boringToolNumber"), 7.);
            QCOMPARE(restored.n("bodyToolNumber"), 4.);
            QVERIFY(pf::generate(restored).ok());
        }
    }
    void flangeContinuity()
    {
        auto p = pf::Parameters();
        p.set("flangeWidthTolerance", "");
        p.set("flangeWidthLowerDeviation", 0);
        p.set("flangeWidthUpperDeviation", 0);
        p.set("counterboreDepthLowerDeviation", 0);
        p.set("counterboreDepthUpperDeviation", 0);
        p.set("bodyTolerance", "");
        p.set("bodyLowerDeviation", 0);
        p.set("bodyUpperDeviation", 0);
        p.set("counterboreLowerDeviation", 0);
        p.set("counterboreUpperDeviation", 0);
        p.set("counterboreDepth", 12);
        for (const auto diameter : {110., 100., 99., 94.001})
        {
            p.set("counterboreDiameter", diameter);
            QVERIFY2(!pf::generate(p).ok(), qPrintable(QString::number(diameter)));
        }
        p.set("counterboreDiameter", 94);
        QVERIFY(pf::generate(p).ok());
        p.set("counterboreDiameter", 99);
        p.set("counterboreDepth", 11.999);
        QVERIFY(pf::generate(p).ok());
        p.set("counterboreDepth", 12.001);
        QVERIFY(!pf::generate(p).ok());
    }
    void decimalBoundaries()
    {
        auto p = pf::Parameters();
        p.set("flangeWidth", 2.002);
        p.set("flangeWidthTolerance", "");
        p.set("flangeWidthLowerDeviation", 0);
        p.set("flangeWidthUpperDeviation", .0005);
        auto g = pf::generate(p);
        QVERIFY(g.ok());
        QCOMPARE(g.project->calculations.secondClampStart, 4.003);
        QCOMPARE(g.project->calculations.secondClampEnd, 29.003);
        QCOMPARE(g.project->calculations.softJawPocketDepth, 3.003);
        p = pf::Parameters();
        p.set("autoStock", true);
        p.set("boreDiameter", 65);
        p.set("boreLowerDeviation", -.998);
        p.set("boreUpperDeviation", -.998);
        p.set("finishAllowance", .451);
        g = pf::generate(p);
        QVERIFY(g.ok());
        QCOMPARE(g.project->parameters.n("stockBore"), 63.);
        p = pf::Parameters();
        p.set("trimAllowance", 2.3);
        p.set("depthOutside", .7);
        g = pf::generate(p);
        QVERIFY(g.ok());
        const auto passZ = g.project->programs[1].transitions[0].passes;
        QCOMPARE(passZ, QVector<double>({1.6, .9, .2}));
    }
    void postedPassDepthLimits()
    {
        // Standard three-decimal inputs must keep their existing posted levels.
        QCOMPARE(pf::passes(2.3, .2, .7, pf::PassAxis::Z), QVector<double>({1.6, .9, .2}));
        QCOMPARE(pf::passes(60., 59.4, .1, pf::PassAxis::Diameter), QVector<double>({59.8, 59.6, 59.4}));

        // 0.001-mm coordinate grid: an axial maximum of 0.0015 permits
        // only one grid step on a pass, not an occasionally thicker layer.
        QCOMPARE(pf::passCount(0., .399, .0015, pf::PassAxis::Z), qint64(399));
        QCOMPARE(pf::passes(0., .4, .0015, pf::PassAxis::Z).size(), qsizetype(400));
        QCOMPARE(pf::passCount(0., .401, .0015, pf::PassAxis::Z), qint64(401));
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument, pf::passes(0., .401, .0015, pf::PassAxis::Z));

        for (const bool increasing : {false, true})
        {
            const double initial = increasing ? 100.0004 : 100.4014;
            const double target = increasing ? 100.401 : 100.;
            constexpr double maximumRadial = .1003;
            const auto passes = pf::passes(initial, target, maximumRadial, pf::PassAxis::Diameter);
            QCOMPARE(passes.size(), qsizetype(3));
            QCOMPARE(passes.last(), target);
            double previous = initial;
            for (double diameter : passes)
            {
                QVERIFY(std::abs(diameter - previous) / 2 <= maximumRadial + 1.e-9);
                previous = diameter;
            }
        }

        // The UI uses three decimal places, but archived parameters can store this
        // higher-precision value. Verify the parsed controller motions, not a display.
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        for (const auto& controller : {"axioma", "sinumerik840dsl"})
        {
            QByteArray step;
            auto p = pf::importStep(root.filePath("Модели/Втулка с расточкой 28 мм.step"), &step);
            p.set("controller", controller);
            p.set("frontFacingAllowance", .403);
            p.set("finishAllowance", .2);
            auto profile = pf::profileOf(p);
            auto cut = std::find_if(profile.cuts.begin(), profile.cuts.end(), [](const auto& row) { return row.surface == "front"; });
            QVERIFY(cut != profile.cuts.end());
            cut->depth = .1015;
            p.set("turning", profile.json());
            QTemporaryDir dir;
            QVERIFY(dir.isValid());
            const auto path = dir.filePath("depth.pfpart");
            pf::writePartFile(path, {p, step});
            const auto read = pf::readPartFile(path);
            QCOMPARE(read.sourceStep, step);
            const auto g = pf::generate(read.parameters);
            QVERIFY2(g.ok(), g.errors.isEmpty() ? "No project" : qPrintable(g.errors.first().message));
            const auto& first = g.project->programs.first();
            const auto rough = std::find_if(first.transitions.cbegin(), first.transitions.cend(), [](const auto& t) {
                return t.kind == "face" && t.surface == "front" && !t.finishing;
            });
            QVERIFY(rough != first.transitions.cend());
            QCOMPARE(rough->depth, .1015);
            QCOMPARE(rough->passes, QVector<double>({.335, .268, .2}));
            QVector<double> recovered;
            for (const auto& move : first.verification.moves)
                if (move.mode == "G1" && rough->blocks.contains(move.line))
                    recovered.append(move.z);
            QCOMPARE(recovered, rough->passes);
            QVERIFY(rough->actualMaximumDepth() <= .1015 + 1.e-9);
        }
    }
    void secondSetup()
    {
        const auto g = pf::generate(pf::Parameters());
        QVERIFY(g.ok());
        const auto& p = g.project->programs[1];
        QCOMPARE(p.setup.stockFrontZ, 2.);
        QCOMPARE(p.setup.gripLength, 25.);
        QVERIFY(p.setup.jawsFrontZ < -5);
        const auto& finish = p.transitions.last();
        QCOMPARE(finish.zEnd, 0.);
        QCOMPARE(p.transitions.first().actualMaximumDepth(), 1.8);
        QCOMPARE(finish.actualMaximumDepth(), .2);
        bool finished = false;
        for (const auto& move : p.verification.moves)
        {
            QVERIFY(move.z >= -.000001);
            if (move.mode == "G1" && move.z == 0)
                finished = true;
        }
        QVERIFY(finished);
    }
    void files()
    {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const auto g = pf::generate(pf::Parameters());
        QVERIFY(g.ok());
        const auto path = temporary.filePath("параметры.json");
        pf::saveParameters(*g.project, path);
        QCOMPARE(pf::importParameters(path), g.project->parameters);
        for (const auto& invalid : {QByteArray("{\"length\":100,\"length\":101}"), QByteArray("{\"unknown\":1}"),
                                    QByteArray("{\"autoStock\":1}"), QByteArray("{\"params\":null}"),
                                    QByteArray("{\"material\":\"\\u0001\"}")})
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(invalid);
            file.close();
            QVERIFY_THROWS_EXCEPTION(std::exception, pf::importParameters(path));
        }
        const auto files = pf::exportProject(*g.project, temporary.filePath("cards"));
        QCOMPARE(files.size(), 4);
        QCOMPARE(QFileInfo(files.first()).absolutePath(), temporary.filePath("cards/Комплект 1"));
        QVERIFY(!QFileInfo::exists(temporary.filePath("cards/Маршрутная карта.docx")));
        for (const auto& name : files)
            QVERIFY(QFileInfo(name).size() > 100);
        QFile unrelated(temporary.filePath("cards/заметки.txt"));
        QVERIFY(unrelated.open(QIODevice::WriteOnly));
        unrelated.write("keep");
        unrelated.close();
        const auto repeated = pf::exportProject(*g.project, temporary.filePath("cards"));
        QCOMPARE(repeated.size(), 4);
        QCOMPARE(QFileInfo(repeated.first()).absolutePath(), temporary.filePath("cards/Комплект 2"));
        QVERIFY(QFileInfo(repeated.first()).absolutePath() != QFileInfo(files.first()).absolutePath());
        for (int i = 0; i < files.size(); ++i)
        {
            QFile first(files[i]), second(repeated[i]);
            QVERIFY(first.open(QIODevice::ReadOnly));
            QVERIFY(second.open(QIODevice::ReadOnly));
            QCOMPARE(first.readAll(), second.readAll());
        }
        QVERIFY(unrelated.open(QIODevice::ReadOnly));
        QCOMPARE(unrelated.readAll(), QByteArray("keep"));
        auto changed = *g.project;
        changed.programs[0].text.replace("M8", "M9");
        QVERIFY_THROWS_EXCEPTION(std::exception, pf::exportProject(changed, temporary.filePath("changed")));
        const auto qa = qEnvironmentVariable("PARAMFORGE_QA_DIR");
        if (!qa.isEmpty())
        {
            const auto exportFolder = QDir(qa).filePath("cards");
            if (!QDir(exportFolder).exists())
                pf::exportProject(*g.project, exportFolder);
        }
    }
    void inactiveRouteDoesNotChangeRelease()
    {
        auto p = pf::importStep(QFINDTESTDATA("data/step/flanged-shaft.step"));
        const auto before = pf::generate(p);
        QVERIFY(before.ok());
        auto profile = pf::profileOf(p);
        std::reverse(profile.cuts.begin(), profile.cuts.end());
        auto legacy = profile.json();
        legacy["otherEndRoute"] = legacy.value("cuts");
        p.set("turning", legacy);
        const auto after = pf::generate(p);
        QVERIFY(after.ok());
        QCOMPARE(after.project->id, before.project->id);
        QCOMPARE(after.project->ncRevision, before.project->ncRevision);
        for (qsizetype i = 0; i < before.project->programs.size(); ++i)
            QCOMPARE(after.project->programs[i].text, before.project->programs[i].text);
    }
    void sleevePassLimitIncludesSecondSetup()
    {
        pf::Parameters p;
        p.set("stockDiameter", 133.);
        p.set("finishAllowance", .1);
        p.set("depthOutside", .1);
        p.set("depthInside", .1);
        for (int count : {399, 400, 401})
        {
            // Counterbore roughing starts at the rough through-bore, adding one radial pass here.
            p.set("trimAllowance", 1.4 + (count - 400) * .1);
            const auto result = pf::generate(p);
            QVERIFY2(result.ok() == (count <= 400),
                     result.errors.isEmpty() ? "Expected rejection" : qPrintable(result.errors.first().message));
            if (result.ok())
            {
                qsizetype actual = 0;
                for (const auto& program : result.project->programs)
                    for (const auto& transition : program.transitions)
                        actual += transition.passes.size();
                QCOMPARE(actual, count);
            }
            else
                QVERIFY(std::any_of(result.errors.cbegin(), result.errors.cend(),
                                    [](const auto& e) { return e.message.contains("400"); }));
        }
    }
    void invalidPostprocessorInput()
    {
        for (const auto* controller : {"axioma", "sinumerik840dsl"})
        {
            pf::Parameters p;
            p.set("controller", controller);
            const auto g = pf::generate(p);
            QVERIFY(g.ok());
            const auto& job = *g.project;
            const QVector<pf::Plan> plans{pf::firstSetup(job.parameters, job.calculations),
                                          pf::secondSetup(job.parameters, job.calculations)};
            const auto& tail = plans.last();
            QVERIFY(tail.transitions.size() >= 2);
            const auto it = std::find_if(tail.instructions.cbegin(), tail.instructions.cend(), [](const auto& i) {
                return i.kind == pf::InstructionKind::Motion && i.motion.mode == "G1";
            });
            QVERIFY(it != tail.instructions.cend());
            const auto index = it - tail.instructions.cbegin();
            const auto rejected = [&](const QVector<pf::Plan>& input, pf::Project output)
            {
                QVERIFY_THROWS_EXCEPTION(std::invalid_argument, pf::postprocess(input, output));
                // No partial result when a problem is found in the second setup.
                QCOMPARE(output.ncRevision, job.ncRevision);
                QCOMPARE(output.programs.size(), job.programs.size());
                for (qsizetype i = 0; i < job.programs.size(); ++i)
                {
                    QCOMPARE(output.programs[i].text, job.programs[i].text);
                    QVERIFY(output.programs[i].verification.ok);
                }
            };
            auto unsupported = job;
            unsupported.parameters.set("controller", "unknown");
            rejected(plans, unsupported);
            rejected({}, job);
            auto changed = plans;
            changed.last().setup.id = plans.first().setup.id;
            rejected(changed, job);
            changed = plans;
            changed.last().instructions[index].motion.mode = "BAD";
            rejected(changed, job);
            changed = plans;
            changed.last().instructions[index].motion.transition = "unmapped";
            rejected(changed, job);
            changed = plans;
            changed.last().transitions.last().id = tail.transitions.first().id;
            rejected(changed, job);
        }
    }
    void cardFieldsLeaveNcUnchanged()
    {
        const auto imported = pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"));
        const auto fields = pf::schema()["cardFields"].toArray();
        QVERIFY(!fields.isEmpty());
        for (auto input : {pf::Parameters(), imported})
            for (const auto* controller : {"sinumerik840dsl", "axioma"})
            {
                input.set("controller", controller);
                const auto before = pf::generate(input);
                QVERIFY(before.ok());
                QCOMPARE(before.project->programs.size(), 2);
                for (const auto& entry : fields)
                {
                    const auto field = entry.toObject();
                    const auto key = field["key"].toString();
                    auto edited = input;
                    const QString value = QStringLiteral("Тест 357");
                    QVERIFY(input.s(key) != value);
                    edited.set(key, value);
                    const auto after = pf::generate(edited);
                    QVERIFY2(after.ok(), qPrintable(key));
                    const auto& job = *after.project;
                    QCOMPARE(job.parameters.s(key), value);
                    QVERIFY2(job.id == before.project->id, qPrintable(key));
                    QCOMPARE(job.ncRevision, before.project->ncRevision);
                    QCOMPARE(job.programs, before.project->programs);
                    for (const auto& card : {pf::routeCard(job), pf::technologyCard(job)})
                    {
                        const auto xml = wordXml(card);
                        QVERIFY2(xml.contains(value.toUtf8()), qPrintable(key));
                        QVERIFY(xml.contains(job.ncRevision.toUtf8()));
                    }

                    edited.set(key, QString(field["maximum"].toInt() + 1, 'X'));
                    const auto invalid = pf::generate(edited);
                    QVERIFY(!invalid.project);
                    QVERIFY(std::ranges::any_of(invalid.errors, [&](const auto& e) { return e.field == key; }));
                }
            }
    }
    void profileLabelsAndSpareToolsLeaveNcUnchanged()
    {
        auto p = pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"));
        const auto initial = pf::profileOf(p);
        QVERIFY(!initial.tools.isEmpty() && !initial.outer.isEmpty() && !initial.inner.isEmpty());
        for (const auto* controller : {"sinumerik840dsl", "axioma"})
        {
            p.set("controller", controller);
            const auto generate = [&](const pf::TurningProfile& profile)
            {
                auto edited = p;
                edited.set("turning", profile.json());
                return pf::generate(edited);
            };
            const auto before = generate(initial);
            QVERIFY(before.ok());
            const auto& job = *before.project;
            auto renamed = initial;
            renamed.outer.first().name = "Наружный пояс";
            renamed.inner.first().name = "Проходное отверстие";
            renamed.tools.first().name = "Резец проекта";
            const auto after = generate(renamed);
            QVERIFY(after.ok());
            const auto& updated = *after.project;
            QCOMPARE(updated.id, job.id);
            QCOMPARE(updated.ncRevision, job.ncRevision);
            QCOMPARE(updated.programs.size(), job.programs.size());
            for (qsizetype i = 0; i < job.programs.size(); ++i)
            {
                QCOMPARE(updated.programs[i].fileName, job.programs[i].fileName);
                QCOMPARE(updated.programs[i].text, job.programs[i].text);
                QCOMPARE(updated.programs[i].moves, job.programs[i].moves);
                QCOMPARE(updated.programs[i].verification, job.programs[i].verification);
            }
            const auto saved = pf::profileOf(updated.parameters);
            QCOMPARE(saved.outer.first().name, renamed.outer.first().name);
            QCOMPARE(saved.inner.first().name, renamed.inner.first().name);
            QVERIFY(wordXml(pf::technologyCard(updated)).contains("Резец проекта"));

            auto withSpare = initial;
            auto spare = initial.tools.first();
            spare.id = "spare";
            spare.number = 11;
            withSpare.tools.append(spare);
            const auto extra = generate(withSpare);
            QVERIFY(extra.ok());
            QCOMPARE(pf::profileOf(extra.project->parameters).tools.last(), spare);
            QCOMPARE(extra.project->id, job.id);
            QCOMPARE(extra.project->programs, job.programs);

            auto different = initial;
            different.tools.first().corrector = 2;
            const auto changed = generate(different);
            QVERIFY(changed.ok());
            QVERIFY(changed.project->id != job.id);
            QVERIFY(changed.project->ncRevision != job.ncRevision);
        }
    }
    void ncRevisionIncludesBothProgramBodies()
    {
        for (const auto& controller : {"axioma", "sinumerik840dsl"})
        {
            pf::Parameters parameters;
            parameters.set("controller", controller);
            const auto g = pf::generate(parameters);
            QVERIFY(g.ok());
            auto project = *g.project;
            const QVector<pf::Plan> plans{pf::firstSetup(project.parameters, project.calculations),
                                          pf::secondSetup(project.parameters, project.calculations)};
            const auto original = project.ncRevision;
            QCOMPARE(original.size(), 16);
            for (int setup = 0; setup < plans.size(); ++setup)
            {
                auto changed = plans;
                auto& instructions = changed[setup].instructions;
                auto speed = std::find_if(instructions.begin(), instructions.end(),
                                          [](const auto& i) { return i.kind == pf::InstructionKind::Speed; });
                QVERIFY(speed != instructions.end());
                speed->value += 1;
                pf::postprocess(changed, project);
                QCOMPARE(project.id, g.project->id);
                QVERIFY(project.ncRevision != original);
                for (const auto& program : project.programs)
                {
                    QVERIFY(program.text.contains("NC REV " + project.ncRevision));
                    if (parameters.s("controller") == "sinumerik840dsl")
                        QCOMPARE(program.fileName, "PF_" + project.ncRevision + "_" + program.setupId + ".MPF");
                }
                pf::postprocess(plans, project);
                QCOMPARE(project.ncRevision, original);
            }
        }
    }
    void legacyOracle()
    {
        const auto requested = qEnvironmentVariable("PARAMFORGE_REFERENCE_FILE");
        const auto path = requested.isEmpty() ? QFINDTESTDATA("data/default-reference.json") : requested;
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto cases = QJsonDocument::fromJson(file.readAll()).array();
        QVERIFY(!cases.isEmpty());
        int valid = 0;
        for (const auto& item : cases)
        {
            const auto data = item.toObject();
            const auto name = data["name"].toString();
            const auto g = pf::generate(pf::Parameters(data["input"].toObject()));
            QStringList errors;
            for (const auto& e : g.errors)
                errors.append(e.field + ": " + e.message);
            QVERIFY2(g.ok() == data["ok"].toBool(), qPrintable(name + "\n" + errors.join('\n')));
            if (!g.ok())
            {
                QStringList actualFields, expectedFields;
                for (const auto& e : g.errors)
                    actualFields.append(e.field);
                actualFields.removeDuplicates();
                actualFields.sort();
                for (const auto& e : data["errors"].toArray())
                    expectedFields.append(e.toString());
                QCOMPARE(actualFields, expectedFields);
                continue;
            }
            ++valid;
            const auto expected = data["result"].toObject();
            QVERIFY2(g.project->parameters.json() ==
                         pf::resolveStock(pf::Parameters(expected["params"].toObject())).json(),
                     qPrintable(name + " parameters"));
            const auto calculations = g.project->calculations.json(),
                       oldCalculations = expected["calculations"].toObject();
            for (auto i = oldCalculations.begin(); i != oldCalculations.end(); ++i)
                if (i.key() != "totalCutMinutes")
                    QVERIFY2(std::abs(i->toDouble() - calculations[i.key()].toDouble()) < 1e-9,
                             qPrintable(name + " calculation " + i.key()));
            const auto& first = g.project->programs[0];
            QVector<pf::Move> migrated;
            for (const auto& savedMove : expected["moves"].toArray())
            {
                const auto m = savedMove.toObject();
                migrated.append({m["x"].toDouble(), m["z"].toDouble(), m["mode"].toString(),
                                 m["transition"].toString(), 0, std::nullopt});
            }
            // Compare by the original surface, not by its renumbered program block.
            const auto belongingTo = [](const QVector<pf::Move>& moves, const QString& id)
            {
                QVector<pf::Move> result;
                for (const auto& move : moves)
                    if (move.transition == id)
                        result.append(move);
                return result;
            };
            const auto& c = g.project->calculations;
            const auto& p = g.project->parameters;
            const QStringList keys{"010.01", "010.03", "010.04", "010.02", "010.05", "010.07", "010.08", "010.06"};
            QCOMPARE(first.transitions.size(), keys.size());
            for (qsizetype row = 0; row < keys.size(); ++row)
            {
                const auto& t = first.transitions[row];
                QCOMPARE(t.templateRow, keys[row]);
                const auto saved = belongingTo(migrated, keys[row]);
                const auto actual = belongingTo(first.moves, t.id);
                QVERIFY(!actual.isEmpty() && saved.size() >= 3);
                if (t.kind != "inner")
                {
                    // Same diameters as the old program. The left-hand tool now enters
                    // from the rear and each finish stroke stops at the actual edge + R.
                    QVector<double> reference, posted;
                    const bool body = t.kind == "body";
                    for (qsizetype i = 1; i < saved.size(); ++i)
                        if (saved[i].mode == "G1" && saved[i].z < saved[i - 1].z)
                            reference.append(saved[i].x);
                    for (qsizetype i = 1; i < actual.size(); ++i)
                        if (actual[i].mode == "G1" &&
                            (body ? actual[i].z > actual[i - 1].z : actual[i].z < actual[i - 1].z))
                            posted.append(actual[i].x);
                    QVERIFY(!reference.isEmpty());
                    QCOMPARE(posted, reference);
                    QCOMPARE(t.diameter, reference.last());
                    if (!body)
                        QCOMPARE(t.zEnd, std::max(-c.cutLength, pf::roundTo(saved[2].z - .4)));
                    continue;
                }
                // The four bore diameters stay the same. The pocket now starts at the rough
                // bore, leaves axial stock and connects both finished lands via the shoulder.
                QCOMPARE(t.diameter, saved[saved.size() - 3].x);
                if (!t.finishing)
                {
                    const bool pocket = t.templateRow == "010.07";
                    const auto a = p.n("finishAllowance");
                    QCOMPARE(t.startDiameter, pocket ? pf::roundTo(c.targetBoreDiameter - 2 * a) : p.n("stockBore"));
                    QCOMPARE(t.zEnd, pf::roundTo(saved[2].z + (pocket ? std::min(a, -saved[2].z / 2) : 0.)));
                    double last = t.startDiameter;
                    for (const auto& move : actual)
                        if (move.mode == "G1" && move.z == t.zEnd)
                        {
                            QVERIFY(move.x > last && move.x - last <= 2 * p.n("depthInside") + 1e-6);
                            last = move.x;
                        }
                    QCOMPARE(last, t.diameter);
                }
                else if (t.templateRow == "010.08")
                {
                    QCOMPARE(actual.size(), 3);
                    QCOMPARE(actual[1].z, saved[2].z);
                    QCOMPARE(actual[1].x, t.diameter);
                    QCOMPARE(actual.last().mode, QString("G1"));
                    QCOMPARE(actual.last().x, c.targetBoreDiameter);
                    QCOMPARE(actual.last().z, saved[2].z);
                }
                else
                {
                    QCOMPARE(t.zStart, -c.targetCounterboreDepth);
                    QCOMPARE(actual.first().mode, QString("G1"));
                    QCOMPARE(actual.first().x, t.diameter);
                    QCOMPARE(actual.first().z, std::max(saved[2].z, -pf::roundTo(c.targetLength + .4)));
                }
            }
            if (requested.isEmpty())
                QVERIFY(first.verification.cutMinutes < oldCalculations["totalCutMinutes"].toDouble());
        }
        qInfo() << "Migration comparison:" << cases.size() << "cases," << valid << "valid projects";
    }
    void linearNcGolden()
    {
        // Semantics of the pre-migration programs. Ignore revision headers, N numbers and comments.
        struct Sample
        {
            qsizetype count;
            double minutes;
            const char* sha256;
        };
        constexpr Sample reference[2][2] = {
            {{149, 34.657108433580, "c8358841117cd172ea22f3bde72363aa97c1ef0d32ed08127d092dfe07a87a6c"},
             {10, 1.777559055118, "3a0bbe817659a81f896a4808f589a4458d119d7b42a577b5599a3ee976de376d"}},
            {{101, 10.183008773728, "10dc5b021d74835f884065b7f8091e896ef50750ee69cae37f754e80ac597e53"},
             {97, 8.962130570911, "1f3f34fbe889ce33445f3549000e0cb1a00c6aa418cbaca371565a96282356a4"}}};
        for (const auto* controller : {"axioma", "sinumerik840dsl"})
            for (int profile = 0; profile < 2; ++profile)
            {
                pf::Parameters p;
                p.set("controller", controller);
                if (profile)
                {
                    p.set("autoStock", true);
                    p.set("turning", doubleCounterbore(p).json());
                }
                const auto g = pf::generate(p);
                QVERIFY2(g.ok(), g.errors.isEmpty() ? "No result" : qPrintable(g.errors.first().message));
                QCOMPARE(g.project->programs.size(), 2);
                for (int setup = 0; setup < 2; ++setup)
                {
                    const auto& expected = reference[profile][setup];
                    const auto& program = g.project->programs[setup];
                    QCOMPARE(program.setupId, setup == 0 ? QString("010") : QString("020"));
                    const auto& v = program.verification;
                    QVERIFY(v.ok);
                    QCOMPARE(v.moves.size(), expected.count);
                    QVERIFY(std::abs(v.cutMinutes - expected.minutes) < 1.e-9);
                    QByteArray log;
                    for (const auto& m : v.moves)
                    {
                        log += m.mode.toLatin1() + ' ' + QByteArray::number(m.tool) + ' ' +
                               QByteArray::number(m.x, 'f', 3) + ' ' + QByteArray::number(m.z, 'f', 3);
                        if (m.mode == "G1")
                        {
                            QVERIFY(m.feed && m.rpm);
                            log += ' ' + QByteArray::number(*m.feed, 'f', 4) + ' ' + QByteArray::number(*m.rpm, 'f', 0);
                        }
                        log += '\n';
                    }
                    QCOMPARE(QCryptographicHash::hash(log, QCryptographicHash::Sha256).toHex(),
                             QByteArray(expected.sha256));
                }
            }
    }
    void sweepBothControllers()
    {
        std::mt19937 random(6120);
        for (int i = 0; i < 400; ++i)
        {
            pf::Parameters p;
            p.set("autoStock", true);
            p.set("length", 70 + int(random() % 45));
            p.set("flangeDiameter", 119 + int(random() % 41));
            p.set("bodyDiameter", 95 + int(random() % 16));
            p.set("boreDiameter", 46 + int(random() % 9));
            p.set("counterboreDiameter", 65 + int(random() % 20));
            p.set("flangeWidth", 8 + int(random() % 9));
            p.set("counterboreDepth", 18 + int(random() % 18));
            p.set("controller", "axioma");
            const auto a = pf::generate(p);
            QVERIFY2(a.ok(), a.errors.isEmpty() ? "No result" : qPrintable(a.errors.first().message));
            p.set("controller", "sinumerik840dsl");
            const auto b = pf::generate(p);
            QVERIFY2(b.ok(), b.errors.isEmpty() ? "No result" : qPrintable(b.errors.first().message));
            QCOMPARE(a.project->parameters.s("controller"), QString("axioma"));
            QCOMPARE(b.project->parameters.s("controller"), QString("sinumerik840dsl"));
            QCOMPARE(a.project->programs.size(), 2);
            QCOMPARE(b.project->programs.size(), 2);
            QVERIFY(a.project->ncRevision != b.project->ncRevision);
            QCOMPARE(a.project->calculations.json(), b.project->calculations.json());
            QCOMPARE(a.project->operations.size(), b.project->operations.size());
            for (qsizetype operation = 0; operation < a.project->operations.size(); ++operation)
            {
                QCOMPARE(a.project->operations[operation].code, b.project->operations[operation].code);
                QCOMPARE(a.project->operations[operation].description, b.project->operations[operation].description);
            }
            for (int setup = 0; setup < 2; ++setup)
            {
                const auto& ax = a.project->programs[setup];
                const auto& si = b.project->programs[setup];
                QCOMPARE(ax.setupId, si.setupId);
                QVERIFY(ax.fileName.endsWith(".nc") && ax.text.startsWith("% " + ax.name + "\r\n"));
                QVERIFY(si.fileName.endsWith(".MPF") && si.text.startsWith("; PARAMFORGE "));
                QVERIFY(ax.text.contains(" G21 G18 ") && ax.text.contains(" G10 X1\r\n") &&
                        ax.text.contains(" M66\r\n") && ax.text.contains(" G43\r\n") && !ax.text.contains("DIAMON"));
                QVERIFY(si.text.contains(" G710 G18 ") && si.text.contains(" DIAMON\r\n") &&
                        !si.text.contains(" M66\r\n") && !si.text.contains(" G43\r\n"));
                QVERIFY(ax.verification.ok && si.verification.ok);
                QCOMPARE(ax.verification.cutMinutes, si.verification.cutMinutes);
                const auto& am = ax.verification.moves;
                const auto& bm = si.verification.moves;
                QVERIFY(!am.isEmpty());
                QCOMPARE(am.size(), bm.size());
                for (qsizetype m = 0; m < am.size(); ++m)
                {
                    QCOMPARE(am[m].x, bm[m].x);
                    QCOMPARE(am[m].z, bm[m].z);
                    QCOMPARE(am[m].mode, bm[m].mode);
                    QCOMPARE(am[m].tool, bm[m].tool);
                    QVERIFY(am[m].feed == bm[m].feed);
                    QVERIFY(am[m].rpm == bm[m].rpm);
                }
            }
        }
    }
    void cardIncomingStockAndGrooveWalls()
    {
        const auto solid = pf::importStep(QFINDTESTDATA("data/step/grooved-roller.step"));
        const auto drilled = pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"));
        auto hollow = drilled;
        hollow.set("autoStockBore", true);
        hollow = pf::resolveProfile(hollow);
        QVERIFY(hollow.n("stockBore") > 0);
        for (const auto& p : {solid, drilled, hollow, pf::Parameters()})
        {
            const auto generated = pf::generate(p);
            QVERIFY(generated.ok());
            auto project = *generated.project;
            const auto& c = project.calculations;
            const bool profiled = pf::hasProfile(p);
            const bool bored = !profiled || !pf::profileOf(p).inner.isEmpty();
            QString section = "Ø" + pf::localized(p.n("stockDiameter"));
            if (p.n("stockBore") > 0)
                section += "/Ø" + pf::localized(p.n("stockBore"));
            const auto raw = section + " × " + pf::localized(c.rawStockLength);
            const auto input010 = section + " × " + pf::localized(profiled ? c.rawStockLength : c.stockLength);
            const auto route = wordXml(pf::routeCard(project)), operations = wordXml(pf::technologyCard(project));
            QVERIFY(route.contains(raw.toUtf8()));
            QVERIFY(operations.contains(input010.toUtf8()));
            QVERIFY(operations.contains(("Полуфабрикат после 010, L=" + pf::localized(c.cutLength)).toUtf8()));
            if (!profiled)
                continue;
            QCOMPARE(route.contains("поверхностей, отверстий и общей длины"), bored);
            if (!bored)
            {
                QVERIFY(route.contains("наружных поверхностей и общей длины"));
                pf::setCardOverride(project.parameters, "mk/030", "Проверить соосность шеек.");
                QVERIFY(wordXml(pf::routeCard(project)).contains("Проверить соосность шеек."));
            }
        }
        auto p = solid;
        auto profile = pf::profileOf(p);
        profile.outer.first().length.nominal = 31.;
        profile.outer.last().length.nominal = 40.;
        for (bool reverse : {false, true})
        {
            if (reverse)
                profile.changeFirstEnd(p);
            p.set("turning", profile.json());
            const auto generated = pf::generate(pf::resolveProfile(p));
            QVERIFY(generated.ok());
            const auto card = wordXml(pf::technologyCard(*generated.project));
            QCOMPARE(card.count("Привязка Z по кромке со стороны +Z."), 2);
            QCOMPARE(card.count(reverse ? "Стенки на расстоянии 40 и 46 мм от торца."
                                        : "Стенки на расстоянии 31 и 37 мм от торца."), 2);
        }
    }
    void editedSplitBoreFollowsFirstSetup()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        pf::TurningProfile profile;
        profile.outer = {{"od", {70.}, {72.}}};
        profile.inner = {{"hole", {50.}, {72.}}};
        pf::proposeRoute(profile, p);
        for (auto& tool : profile.tools)
            if (tool.internal)
                tool.reach = 55.;
        p.set("turning", profile.json());
        const auto initial = pf::generate(p);
        QVERIFY(initial.ok());
        const auto original = pf::cardDocument(*initial.project);
        const auto target = std::find_if(original.rows.cbegin(), original.rows.cend(), [](const auto& row) {
            return row.text.contains("стыка с участком 010");
        });
        QVERIFY(target != original.rows.cend());
        const QString note = " Проверить журнал 010.";
        pf::setCardOverride(p, target->key, target->source + note);
        const pf::CardAddition manual{"clean", "mk", {}, "Очистка", "Стол 1", {"Очистить поверхность."}};
        p.set("cardAdditions", pf::encodeCardAdditions({manual}));
        QTemporaryDir tmp;
        const auto path = tmp.filePath("split.pfpart");
        for (const auto& operation : {QStringLiteral("015"), QStringLiteral("010")})
        {
            pf::writePartFile(path, {p, {}});
            p = pf::readPartFile(path).parameters;
            const auto changed = pf::generate(p);
            QVERIFY(changed.ok());
            QCOMPARE(changed.project->programs.first().setupId, operation);
            bool found = false;
            for (const auto& row : pf::cardDocument(*changed.project).rows)
                if (row.key == target->key)
                {
                    found = true;
                    QVERIFY2(row.error.isEmpty(), qPrintable(row.error));
                    QVERIFY(row.text.contains("стыка с участком " + operation));
                    QVERIFY(row.text.endsWith(note));
                }
            QVERIFY(found);
            QCOMPARE(pf::exportProject(*changed.project, tmp.path()).size(), 4);
            p.set("cardAdditions", QJsonArray{});
        }
        // Never silently rewrite numbers in a legacy free-text edit.
        auto oldText = target->source + note;
        oldText.replace("{{setup.010.operation}}", "010");
        pf::setCardOverride(p, target->key, oldText);
        p.set("cardAdditions", pf::encodeCardAdditions({manual}));
        const auto legacy = pf::generate(p);
        QVERIFY(legacy.ok());
        const auto doc = pf::cardDocument(*legacy.project);
        QVERIFY(std::any_of(doc.rows.cbegin(), doc.rows.cend(), [&](const auto& row) {
            return row.key == target->key && row.needsReview && row.source == oldText;
        }));
        QVERIFY_THROWS_EXCEPTION(std::exception, pf::exportProject(*legacy.project, tmp.path()));
    }
    void editedRouteRequiresReviewWhenChamferMoves()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        pf::TurningProfile profile;
        profile.outer = {{"od", {70.}, {72.}, {}, {1., 1.}}};
        pf::proposeRoute(profile, p);
        p.set("turning", profile.json());
        const auto initial = pf::generate(p);
        QVERIFY(initial.ok());
        const auto original = pf::cardDocument(*initial.project);
        const auto route = std::find_if(original.rows.cbegin(), original.rows.cend(),
                                        [](const auto& row) { return row.key == "mk/010"; });
        QVERIFY(route != original.rows.cend());
        QVERIFY(route->text.contains("Снять наружную фаску"));
        const QString edit = route->source + " Проверить.";
        pf::setCardOverride(p, route->key, edit);
        const auto check = [&](bool flipped, bool legacy) {
            profile.changeFirstEnd(p);
            p.set("turning", profile.json());
            QTemporaryDir tmp;
            const auto path = tmp.filePath("chamfer.pfpart");
            pf::writePartFile(path, {p, {}});
            const auto current = pf::generate(pf::readPartFile(path).parameters);
            QVERIFY(current.ok());
            const auto doc = pf::cardDocument(*current.project);
            const auto row = std::find_if(doc.rows.cbegin(), doc.rows.cend(),
                                          [&](const auto& item) { return item.key == route->key; });
            QVERIFY(row != doc.rows.cend());
            QCOMPARE(row->needsReview, flipped);
            QVERIFY(row->text.endsWith(" Проверить."));
            if (flipped)
                QVERIFY_THROWS_EXCEPTION(std::exception, pf::exportProject(*current.project, tmp.path()));
            else if (!legacy)
                QCOMPARE(pf::exportProject(*current.project, tmp.path()).size(), 4);
        };
        check(true, false);
        check(false, false);
        auto legacy = edit;
        legacy.replace("{{chamfer.outer}}", "наружную фаску");
        pf::setCardOverride(p, route->key, legacy);
        check(true, true);
    }
    void staleManualOperationIsNotExported()
    {
        pf::Parameters p;
        const pf::CardAddition manual{"clean", "mk", {}, "Очистка", "Стол 1", {"Очистить поверхность."}};
        p.set("cardAdditions", pf::encodeCardAdditions({manual}));
        auto job = pf::generate(p);
        QVERIFY(job.ok());
        QCOMPARE(job.project->operations.first().workplace, QString("Стол 1"));
        job.project->operations.first().workplace = "Стол 2";
        QTemporaryDir tmp;
        QVERIFY_THROWS_EXCEPTION(std::exception, pf::exportProject(*job.project, tmp.path()));
        QVERIFY(QDir(tmp.path()).isEmpty());
    }
    void staleWorkingTransitionIsNotExported()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto input = pf::importStep(root.filePath("Модели/Втулка с расточкой 28 мм.step"));
        for (const auto* controller : {"axioma", "sinumerik840dsl"})
        {
            auto p = input;
            p.set("controller", controller);
            const auto checked = pf::generate(p);
            QVERIFY2(checked.ok(), checked.errors.isEmpty() ? "No result" : qPrintable(checked.errors.first().message));
            auto stale = *checked.project;
            auto& transitions = stale.programs.first().transitions;
            auto transition = std::find_if(transitions.begin(), transitions.end(), [](const auto& t) {
                return t.kind == "outer" && t.axialAllowance > 0;
            });
            QVERIFY(transition != transitions.end());
            transition->axialAllowance += .125;
            QCOMPARE(stale.ncRevision, checked.project->ncRevision);
            QCOMPARE(stale.programs.first().text, checked.project->programs.first().text);
            QVERIFY(pf::technologyCard(stale) != pf::technologyCard(*checked.project));
            QTemporaryDir output;
            QVERIFY(output.isValid());
            QString error;
            try
            {
                (void)pf::exportProject(stale, output.path());
            }
            catch (const std::runtime_error& failure)
            {
                error = QString::fromUtf8(failure.what());
            }
            QVERIFY2(error.contains("Результаты устарели"), qPrintable(error));
            QVERIFY(QDir(output.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty());
        }
    }

    void manualRouteAndInstructions()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        QByteArray sourceStep;
        const auto sleeve = pf::importStep(root.filePath("Модели/Втулка с расточкой 28 мм.step"), &sourceStep);
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        for (auto p : {sleeve, pf::Parameters{}})
        {
            const auto base = pf::generate(p);
            QVERIFY(base.ok());
            QCOMPARE(base.project->operations.size(), 5);
            for (int i = 0; i < base.project->operations.size(); ++i)
            {
                const auto& op = base.project->operations[i];
                QCOMPARE(op.code, QString::number(5 * (i + 1)).rightJustified(3, '0'));
                QCOMPARE(pf::operationNumber(p, op.baseCode), op.code);
            }
            QCOMPARE(base.project->operations.last().baseCode, "030");
            const auto before = pf::cardDocument(*base.project);
            QVERIFY(QString::fromUtf8(wordXml(pf::technologyCard(*base.project))).contains("по операции 025"));
            const auto stored = pf::hasProfile(p) ? pf::profileDocument(p)["params"].toObject()
                                                  : pf::storedParameters(p);
            QVERIFY(!stored.contains("cardAdditions"));
            auto first = std::find_if(before.rows.cbegin(), before.rows.cend(), [](const auto& r) {
                return r.transition == "010.01";
            });
            QVERIFY(first != before.rows.cend());
            const pf::CardAddition control{"check", "mk/010", {}, "Промежуточный контроль", "Пост контроля",
                {"Измерить диаметр отверстия.", "Записать результат в журнал."}};
            const pf::CardAddition other{"clean", "mk/010", {}, "Очистка", {}, {"Удалить загрязнения."}};
            const pf::CardAddition note{"note", first->key, "010", "Контроль поверхности", {}, {"Проверить кромку."}};
            pf::CardAdditions additions{control, other, note};
            p.set("cardAdditions", pf::encodeCardAdditions(additions));
            pf::setCardOverride(p, first->key, first->source + " Сверить с чертежом.");
            const auto result = pf::generate(p);
            QVERIFY(result.ok());
            const auto& job = *result.project;
            QCOMPARE(job.operations.size(), base.project->operations.size() + 2);
            QCOMPARE(job.operations[2].code, "015");
            QCOMPARE(job.operations[3].code, "020");
            QCOMPARE(job.operations[2].title, control.title);
            QCOMPARE(job.operations[3].title, other.title);
            QCOMPARE(job.id, base.project->id);
            QVERIFY(job.ncRevision != base.project->ncRevision);
            QCOMPARE(job.programs.first().setupId, "010");
            QCOMPARE(job.programs.last().setupId, "030");
            const auto checkPrograms = [&](const pf::Project& changed)
            {
                for (int i = 0; i < changed.programs.size(); ++i)
                {
                    const auto& program = changed.programs[i];
                    const auto& original = base.project->programs[i];
                    QVERIFY(program.fileName.contains("_" + program.setupId + "."));
                    QVERIFY(program.text.contains("OPERATION " + program.setupId));
                    QVERIFY(pf::verify(program.text, changed.parameters, program.setup).ok);
                    QCOMPARE(program.moves.size(), original.moves.size());
                    for (int n = 0; n < program.moves.size(); ++n)
                    {
                        const auto& motion = program.moves[n];
                        QCOMPARE(motion.line, original.moves[n].line);
                        QCOMPARE(motion.x, original.moves[n].x);
                        QCOMPARE(motion.z, original.moves[n].z);
                        QCOMPARE(motion.mode, original.moves[n].mode);
                        QVERIFY(motion.transition.isEmpty() || motion.transition.startsWith(program.setupId + "."));
                    }
                    for (const auto& step : program.transitions)
                    {
                        QVERIFY(step.id.startsWith(program.setupId + "."));
                        QVERIFY(!step.blocks.isEmpty() && program.text.contains("TR " + step.id + " "));
                    }
                }
            };
            checkPrograms(job);
            const auto route = QString::fromUtf8(wordXml(pf::routeCard(job)));
            const auto ok = QString::fromUtf8(wordXml(pf::technologyCard(job)));
            QVERIFY(route.contains("Пост контроля") && route.contains("1. Измерить диаметр отверстия."));
            QVERIFY(route.indexOf("2. Записать результат") > route.indexOf(control.title));
            QVERIFY(route.indexOf(control.title) > route.indexOf(job.operations[1].title));
            QVERIFY(route.indexOf(other.title) > route.indexOf(control.title));
            QVERIFY(route.indexOf(job.operations[4].title) > route.indexOf(other.title));
            QVERIFY(!route.contains(note.title));
            QVERIFY(ok.contains("Сверить с чертежом.") && ok.contains("Проверить кромку."));
            QVERIFY(ok.indexOf(note.title) > ok.indexOf("Сверить с чертежом."));
            QVERIFY(ok.indexOf(note.title) < ok.indexOf("010.02"));
            QVERIFY(!ok.contains(control.title));
            QVERIFY(ok.contains("по операции 035") && ok.contains("30.01"));
            QVERIFY(route.contains("ОК 030") && route.contains(job.programs.last().fileName));
            auto front = p;
            auto prepend = control;
            prepend.after = "mk";
            front.set("cardAdditions", pf::encodeCardAdditions({prepend, note}));
            pf::setCardOverride(front, "mk/005", before.rows.first().source + " Проверить маркировку.");
            const auto shifted = pf::generate(front);
            QVERIFY(shifted.ok());
            const auto& firstRoute = *shifted.project;
            QCOMPARE(firstRoute.operations[0].code, "005");
            QCOMPARE(firstRoute.operations[0].title, control.title);
            QCOMPARE(firstRoute.operations[1].code, "010");
            QCOMPARE(firstRoute.programs[0].setupId, "015");
            QCOMPARE(firstRoute.programs[1].setupId, "025");
            checkPrograms(firstRoute);
            const auto shiftedMk = QString::fromUtf8(wordXml(pf::routeCard(firstRoute)));
            const auto shiftedOk = QString::fromUtf8(wordXml(pf::technologyCard(firstRoute)));
            QVERIFY(shiftedMk.contains("Проверить маркировку.") && shiftedMk.contains("ОК 015") &&
                    shiftedMk.contains("ОК 025") && !shiftedMk.contains("ОК 010"));
            QVERIFY(shiftedOk.contains("Полуфабрикат после 015") && shiftedOk.contains("по операции 030"));
            QVERIFY(shiftedOk.contains("Сверить с чертежом.") && shiftedOk.contains("Проверить кромку."));
            for (const auto& row : pf::cardDocument(firstRoute).rows)
                if (row.key == note.key() || row.key == first->key)
                {
                    QCOMPARE(row.operation, "015");
                    QVERIFY(row.error.isEmpty());
                }

            additions[0].after = "mk/020";
            p.set("cardAdditions", pf::encodeCardAdditions(additions));
            const auto path = tmp.filePath("Ручная операция.pfpart");
            pf::writePartFile(path, {p, pf::hasProfile(p) ? sourceStep : QByteArray{}});
            const auto reopened = pf::readPartFile(path).parameters;
            QVERIFY(pf::cardAdditions(reopened) == additions);
            const auto moved = pf::generate(reopened);
            QVERIFY(moved.ok());
            const auto& operations = moved.project->operations;
            QCOMPARE(operations[2].code, "015");
            QCOMPARE(operations[2].title, other.title);
            QCOMPARE(operations[operations.size() - 2].code, "030");
            QCOMPARE(operations[operations.size() - 2].title, control.title);
            QCOMPARE(operations.last().code, "035");
            const auto qa = qEnvironmentVariable("PARAMFORGE_QA_DIR");
            if (!qa.isEmpty() && pf::hasProfile(p))
                pf::exportProject(job, QDir(qa).filePath("manual-cards"));

            additions.last().after = "ok/absent";
            p.set("cardAdditions", pf::encodeCardAdditions(additions));
            const auto missing = pf::generate(p);
            QVERIFY(missing.ok());
            QVERIFY_THROWS_EXCEPTION(std::exception, pf::technologyCard(*missing.project));
            QVERIFY(!pf::routeCard(*missing.project).isEmpty());
            additions.append(other);
            p.set("cardAdditions", pf::encodeCardAdditions(additions));
            QVERIFY(!pf::generate(p).ok());
            QVERIFY_THROWS_EXCEPTION(std::exception, pf::decodeParameters(QJsonDocument(p.json()).toJson()));
        }
        pf::CardAdditions several;
        for (int i = 0; i < 7; ++i)
            several.append({QString::number(i), "mk/010", {}, "Замер", {}, {"Проверить биение."}});
        auto p = sleeve;
        p.set("cardAdditions", pf::encodeCardAdditions(several));
        const auto many = pf::generate(p);
        QVERIFY(many.ok());
        QCOMPARE(many.project->operations[6].code, "035");
        QCOMPARE(many.project->operations[9].code, "050");
        QCOMPARE(wordXml(pf::routeCard(*many.project)).count("Проверить биение."), 7);

        pf::CardAddition longRow{"long", "mk/010", {},
            "Промежуточный контроль наружных поверхностей детали после черновой и чистовой обработки",
            "Пост измерения деталей после токарной обработки в отделе технического контроля механического цеха",
            {"Измерить диаметры шеек.", "Внести результат в журнал."}};
        p.set("cardAdditions", pf::encodeCardAdditions({longRow}));
        const auto longJob = pf::generate(p);
        QVERIFY(longJob.ok());
        const auto bytes = pf::routeCard(*longJob.project);
        const auto xml = QString::fromUtf8(wordXml(bytes));
        QVERIFY(!xml.contains(longRow.title) && !xml.contains(longRow.workplace));
        QVERIFY(xml.contains("Промежуточный") && xml.contains("чистовой") && xml.contains("механического"));
        QVERIFY(xml.contains("1. Измерить диаметры шеек.") && xml.contains("2. Внести результат в журнал."));
        const auto qa = qEnvironmentVariable("PARAMFORGE_QA_DIR");
        if (!qa.isEmpty())
        {
            QDir out(qa);
            QVERIFY(out.mkpath("manual-long"));
            QFile file(out.filePath("manual-long/Маршрутная карта.docx"));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(bytes), bytes.size());
        }
    }
    void cardContent()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        auto profile = doubleCounterbore(p);
        p.set("turning", profile.json());
        const auto generated = pf::generate(pf::resolveProfile(p));
        QVERIFY(generated.ok());
        auto project = *generated.project;
        auto model = pf::cardDocument(project);
        auto find = [](const pf::CardDocument& doc, const QString& key)
        {
            for (const auto& row : doc.rows)
                if (row.key == key)
                    return row;
            return pf::CardRow{};
        };
        for (const auto& row : model.rows)
            QVERIFY2(row.error.isEmpty(), qPrintable(row.label + ": " + row.error));
        const QString bore = "ok/surface.front-bore.rough", middle = "ok/surface.through-bore.finish";
        const auto rough = find(model, bore);
        QVERIFY2(rough.text.contains("Ø65,6 мм"), qPrintable(rough.text));
        QVERIFY(rough.text.contains("15,8 мм"));
        QVERIFY(rough.text.contains("0,2 мм на сторону"));
        QVERIFY(!rough.text.contains("Ø66"));
        QVERIFY(find(model, "ok/surface.od1.rough").text.contains("Ø82,4 мм"));
        const auto finish = find(model, middle);
        QVERIFY2(finish.text.contains("Перебег вершины резца за уступ 0,4 мм"), qPrintable(finish.text));
        QVERIFY(finish.text.contains("46 мм"));
        QVERIFY(finish.text.contains("62,4 мм"));
        const QString edited = rough.defaultText + " Проверить в 2 сечениях.";
        const auto stockRow = find(model, "mk/005");
        const auto stockEdit = stockRow.defaultText + " Проверить маркировку.";
        const auto frontRough = find(model, "ok/face.right.rough");
        const auto frontFinish = find(model, "ok/face.right.finish");
        QVERIFY(frontRough.source.contains("{{face.right.name}}"));
        QVERIFY(frontFinish.source.contains("{{face.right.name}}"));
        auto namedProfile = profile;
        namedProfile.rightFaceName = "Базовый торец";
        auto namedParameters = project.parameters;
        namedParameters.set("turning", namedProfile.json());
        const auto named = pf::generate(namedParameters);
        QVERIFY(named.ok());
        const auto namedCards = pf::cardDocument(*named.project);
        QVERIFY(find(namedCards, frontRough.key).text.contains("Базовый торец"));
        QVERIFY(find(namedCards, frontFinish.key).text.contains("Базовый торец"));
        QVERIFY(find(namedCards, "mk/010").text.contains("Базовый торец"));
        QVERIFY(wordXml(pf::routeCard(*named.project)).contains("Базовый торец"));
        QVERIFY(wordXml(pf::technologyCard(*named.project)).contains("Базовый торец"));
        namedProfile.changeFirstEnd(namedParameters);
        QCOMPARE(namedProfile.label("back"), QString("Базовый торец"));
        QVERIFY(namedProfile.label("front") != namedProfile.label("back"));
        auto oldFaceText = frontRough.defaultText;
        oldFaceText.replace("{{face.right.name}}", "{{step.face.right.rough.name}}");
        pf::setCardOverride(project.parameters, frontRough.key, oldFaceText);
        QVERIFY(!find(pf::cardDocument(project), frontRough.key).needsReview);
        pf::setCardOverride(project.parameters, frontRough.key, "{{geometry.length}}" + oldFaceText);
        QVERIFY(find(pf::cardDocument(project), frontRough.key).needsReview);
        QVERIFY_THROWS_EXCEPTION(std::exception, pf::technologyCard(project));
        pf::resetCardOverride(project.parameters, frontRough.key);
        pf::setCardOverride(project.parameters, bore, edited);
        pf::setCardOverride(project.parameters, "mk/005", stockEdit);
        QCOMPARE(find(pf::cardDocument(project), bore).text, rough.text + " Проверить в 2 сечениях.");
        const auto repeated = pf::generate(project.parameters);
        QVERIFY(repeated.ok());
        QCOMPARE(repeated.project->id, project.id);
        QCOMPARE(repeated.project->ncRevision, project.ncRevision);
        for (int i = 0; i < project.programs.size(); ++i)
            QCOMPARE(repeated.project->programs[i].text, project.programs[i].text);
        QTemporaryDir temporary;
        const auto files = pf::exportProject(project, temporary.filePath("release"));
        QVERIFY(files.at(1).endsWith("Операционная карта.docx"));
        // Word stores a wrapped continuation on another numbered line of the form.
        QXmlStreamReader operationXml(wordXml(pf::technologyCard(project)));
        QStringList content;
        while (!operationXml.atEnd())
            if (operationXml.readNext() == QXmlStreamReader::StartElement && operationXml.name() == u"t")
            {
                const auto text = operationXml.readElementText().trimmed();
                bool lineNumber = false;
                text.toInt(&lineNumber);
                if (!lineNumber)
                    content.append(text);
            }
        QVERIFY(!operationXml.hasError());
        QVERIFY(content.join(' ').simplified().contains("Проверить в 2 сечениях."));
        QVERIFY(wordXml(pf::routeCard(project)).contains("Проверить маркировку."));
        const QString longText =
            QString("Первая строка.\n") + QString("Проверить длину по двум сечениям. ").repeated(160) + "Конец записи.";
        pf::setCardOverride(project.parameters, bore, rough.defaultText + "\n" + longText);
        pf::setCardOverride(project.parameters, "mk/005", stockRow.defaultText + "\n" + longText);
        for (const auto& bytes : {pf::routeCard(project), pf::technologyCard(project)})
        {
            const auto xml = wordXml(bytes);
            QVERIFY(xml.contains("Конец записи."));
            QVERIFY(xml.count("Проверить длину") > 100);
            QVERIFY(xml.count("<w:pageBreakBefore") > 1);
        }
        const auto qa = qEnvironmentVariable("PARAMFORGE_QA_DIR");
        if (!qa.isEmpty())
            pf::exportProject(project, QDir(qa).filePath("word-edited"));
        pf::setCardOverride(project.parameters, bore, "Проверить {{surface.missing.length}}.");
        QVERIFY(pf::generate(project.parameters).ok());
        QVERIFY(!find(pf::cardDocument(project), bore).error.isEmpty());
        QVERIFY(!pf::routeCard(project).isEmpty());
        QVERIFY_THROWS_EXCEPTION(std::exception, pf::exportProject(project, temporary.filePath("missing")));
        QVERIFY(!QFileInfo::exists(temporary.filePath("missing")));
        pf::resetCardOverride(project.parameters, bore);
        QVERIFY(find(pf::cardDocument(project), bore).error.isEmpty());
        pf::setCardOverride(project.parameters, bore, edited);
        // Omitting the finishing stage temporarily removes the corresponding rough row.
        for (auto& cut : profile.cuts)
            if (cut.surface == "front-bore")
                cut.finishPass = false;
        p = project.parameters;
        p.set("turning", profile.json());
        const auto changed = pf::generate(p);
        QVERIFY(changed.ok());
        const auto orphan = find(pf::cardDocument(*changed.project), bore);
        QCOMPARE(orphan.source, edited);
        QVERIFY(!orphan.error.isEmpty());
        const auto filename = temporary.filePath("проект.pfpart");
        pf::writePartFile(filename, {changed.project->parameters, {}});
        p = pf::readPartFile(filename).parameters;
        for (auto& cut : profile.cuts)
            if (cut.surface == "front-bore")
                cut.finishPass = true;
        profile.inner.first().diameter.nominal = 67;
        p.set("turning", profile.json());
        const auto restored = pf::generate(p);
        QVERIFY(restored.ok());
        const auto restoredRow = find(pf::cardDocument(*restored.project), bore);
        QVERIFY(restoredRow.text.contains("Ø66,6 мм"));
        QVERIFY(restoredRow.text.endsWith("Проверить в 2 сечениях."));
        QVERIFY(restoredRow.error.isEmpty());
        pf::Parameters legacy;
        pf::setCardOverride(legacy, "mk/005", "Размер {{part.length}}.");
        pf::setCardOverride(legacy, "ok/010.02", "Буртик {{step.010.02.number}}.");
        pf::setCardOverride(legacy, "ok/010.06", "Отверстие {{step.010.06.number}}.");
        pf::writePartFile(filename, {legacy, {}});
        QCOMPARE(pf::cardOverrides(pf::readPartFile(filename).parameters), pf::cardOverrides(legacy));
        auto old = pf::generate(legacy);
        QVERIFY(old.ok());
        const auto cards = pf::cardDocument(*old.project);
        QCOMPARE(find(cards, "ok/010.02").text, QString("Буртик 010.04."));
        QCOMPARE(find(cards, "ok/010.06").text, QString("Отверстие 010.08."));
        const auto json = temporary.filePath("legacy.json");
        pf::saveParameters(*old.project, json);
        QCOMPARE(pf::cardOverrides(pf::importParameters(json)), pf::cardOverrides(legacy));
        QVERIFY_THROWS_EXCEPTION(std::exception, pf::decodeParameters(R"({"cardOverrides":{"mk/005":5}})"));
    }
    void documentForms()
    {
        QVector<std::pair<QString, pf::Parameters>> variants;
        auto p = pf::Parameters();
        QCOMPARE(p.s("controller"), QString("sinumerik840dsl"));
        variants.append({"default", p});
        p.set("controller", "axioma");
        variants.append({"axioma", p});
        p.set("controller", "sinumerik840dsl");
        p.set("autoBlankLength", false);
        p.set("autoBlankOverhang", false);
        p.set("blankLength", 180);
        p.set("blankOverhang", 140);
        variants.append({"manual-stock", p});
        p = pf::Parameters();
        p.set("length", 60);
        p.set("counterboreDepth", 20);
        p.set("flangeWidth", 8);
        variants.append({"short", p});
        p = pf::setTolerance(pf::Parameters(), "boreDiameter", "H7");
        p = pf::setTolerance(p, "flangeDiameter", "js8");
        variants.append({"standards", p});
        p = pf::Parameters();
        p.set("partName", QString(45, QChar(0x0428)));
        p.set("material", QString(35, QChar(0x0429)));
        for (const auto& entry : pf::schema()["cardFields"].toArray())
        {
            const auto f = entry.toObject();
            p.set(f["key"].toString(), QString(f["maximum"].toInt(), QChar(0x0428)));
        }
        variants.append({"wide-metadata", p});
        p = pf::Parameters();
        p.set("material", QString(35, 'i'));
        for (const auto& entry : pf::schema()["cardFields"].toArray())
        {
            const auto f = entry.toObject();
            p.set(f["key"].toString(), QString(f["maximum"].toInt(), 'i'));
        }
        variants.append({"narrow-metadata", p});
        p = pf::Parameters();
        p.set("autoStock", true);
        p.set("flangeDiameter", 200);
        p.set("bodyDiameter", 180);
        p.set("boreDiameter", 135);
        p.set("counterboreDiameter", 160);
        variants.append({"wide-part", p});
        p = pf::Parameters();
        p.set("length", 200);
        p.set("counterboreDepth", 150);
        p.set("material", "Сталь 40Х");
        p.set("boringTool", "custom");
        p.set("boringOverhang", 210);
        p.set("customBoringName", QString(35, QChar(0x0428)));
        variants.append({"custom-tool", p});
        for (const auto& variant : variants)
        {
            const auto g = pf::generate(variant.second);
            QVERIFY2(g.ok(), qPrintable(variant.first));
            const auto route = pf::routeCard(*g.project), technology = pf::technologyCard(*g.project);
            QCOMPARE(route, pf::routeCard(*g.project));
            QCOMPARE(technology, pf::technologyCard(*g.project));
            for (const auto& bytes : {route, technology})
            {
                mz_zip_archive zip{};
                QVERIFY(mz_zip_reader_init_mem(&zip, bytes.constData(), static_cast<size_t>(bytes.size()), 0));
                QCOMPARE(mz_zip_reader_get_num_files(&zip), 7u);
                size_t length = 0;
                auto memory = mz_zip_reader_extract_file_to_heap(&zip, "word/document.xml", &length, 0);
                QVERIFY(memory);
                const QByteArray xml(static_cast<const char*>(memory), static_cast<qsizetype>(length));
                mz_free(memory);
                mz_zip_reader_end(&zip);
                QXmlStreamReader reader(xml);
                int columns = 0;
                bool landscape = false;
                bool fittedRun = false;
                int fullMaterialRuns = 0;
                while (!reader.atEnd())
                {
                    reader.readNext();
                    if (!reader.isStartElement())
                        continue;
                    if (reader.name() == u"r")
                        fittedRun = false;
                    QVERIFY(reader.name() != u"fitText");
                    if (reader.name() == u"w")
                    {
                        const int scale = reader.attributes().value("w:val").toInt();
                        QVERIFY(scale > 0 && scale < 100);
                        QVERIFY(variant.first != "default" && variant.first != "narrow-metadata");
                        fittedRun = true;
                    }
                    if (reader.name() == u"t" && variant.first == "wide-metadata" && bytes == technology)
                    {
                        if (reader.readElementText() == variant.second.s("material"))
                        {
                            QVERIFY(fittedRun);
                            ++fullMaterialRuns;
                        }
                        continue;
                    }
                    if (reader.name() == u"tblGrid")
                        columns = 0;
                    if (reader.name() == u"gridCol")
                    {
                        ++columns;
                        QVERIFY(columns <= 63);
                    }
                    if (reader.name() == u"pgSz")
                        landscape = reader.attributes().value("w:orient") == u"landscape";
                }
                QVERIFY(!reader.hasError());
                QVERIFY(landscape);
                QVERIFY(xml.contains(g.project->id.toUtf8()));
                QVERIFY(xml.contains(("Ревизия УП " + g.project->ncRevision).toUtf8()));
                QVERIFY(xml.contains("020"));
                if (variant.first == "default" || variant.first == "manual-stock")
                    QVERIFY(xml.contains(variant.first == "default" ? "Вылет после подрезки 130,5 мм"
                                                                    : "Вылет после подрезки 138 мм"));
                if (variant.first == "custom-tool")
                {
                    QVERIFY(xml.contains("Сталь 40Х"));
                    QVERIFY(!xml.contains("≤197"));
                    if (bytes == route)
                        QVERIFY(xml.contains("глубиномер 0–200"));
                }
                if (variant.first == "default")
                    QVERIFY(xml.contains(bytes == route ? "HB≤197" : "≤197 HB"));
                if (variant.first == "wide-metadata" && bytes == technology)
                    QCOMPARE(fullMaterialRuns, 2);
            }
            const auto qa = qEnvironmentVariable("PARAMFORGE_QA_DIR");
            if (!qa.isEmpty())
            {
                const auto folder = QDir(qa).filePath("word-" + variant.first);
                if (!QDir(folder).exists())
                    pf::exportProject(*g.project, folder);
            }
        }
    }
};
#include "step_analytic_ingress_tests.inc"
#include "step_analytic_profile_ingress_tests.inc"
#include "step_analytic_copy_tests.inc"
#include "step_analytic_draft_tests.inc"
#include "analytic_machining_geometry_tests.inc"
#include "analytic_machining_release_tests.inc"
#ifdef PARAMFORGE_OFFLINE_QUALIFICATION_TESTS
#include "offline_arc_qualification_tests.inc"
#endif
QTEST_GUILESS_MAIN(CoreTests)
#include "core_tests.moc"
