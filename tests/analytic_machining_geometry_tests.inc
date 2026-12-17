#include "files/analytic_draft_session.h"
#include <QFile>
#include <QTemporaryDir>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <utility>

namespace
{
// Independent dimensions, concrete exact B-rep via the CAD worker, no static
// STEP hash to admit. The test reopens these bytes through normal STEP import.
QByteArray makeL84R3()
{
    namespace c = pf::compute;
    using Boundary = c::MeridianBoundaryRole;
    c::MeridianProfileInput input;
    input.length = 84.;
    input.vertices = {
        {"f0", {0., 0.}}, {"f1", {0., 19.}}, {"a0", {-34., 19.}}, {"a1", {-37., 22.}},
        {"s1", {-37., 31.}}, {"b1", {-84., 31.}}, {"b0", {-84., 0.}},
    };
    const auto line = [&](const char* id, std::size_t from, std::size_t to, Boundary role) -> c::MeridianEdge
    {
        return {id, id, input.vertices[from].id, input.vertices[to].id,
                c::MeridianLine{input.vertices[from].point, input.vertices[to].point}, role};
    };
    input.outer = {
        line("cad.od.1", 1, 2, Boundary::Outer),
        {"cad.fillet.1", "cad.fillet.1", "a0", "a1",
         c::MeridianArc{{-34., 19.}, {-37., 22.}, {-34., 22.}, -std::numbers::pi / 2.}, Boundary::Outer},
        line("cad.shoulder.1", 3, 4, Boundary::Outer),
        line("cad.od.2", 4, 5, Boundary::Outer),
    };
    input.frontFace = line("cad.end.front", 0, 1, Boundary::FrontFace);
    input.backFace = line("cad.end.back", 5, 6, Boundary::BackFace);
    input.axis = line("cad.axis", 0, 6, Boundary::Axis);
    auto built = c::makeMeridianProfile(std::move(input));
    if (!built.profile)
        throw std::runtime_error("Invalid L84/R3 test geometry.");
    return pf::buildAnalyticStepCopy(*built.profile);
}
} // namespace

void CoreTests::analyticMachiningGeometryReplaysSources()
{
    namespace c = pf::compute;
    using Geometry = pf::AnalyticMachiningGeometry;
    const auto read = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    };
    const auto write = [](const QString& path, const QByteArray& bytes) {
        QFile file(path);
        return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size() && file.flush();
    };
    struct Sample
    {
        QByteArray source;
        double length, shoulderZ, smallRadius, largeRadius, radius, editedRadius;
    };
    const std::array samples{
        Sample{read(QFINDTESTDATA("fixtures/analytic/shaft-r2.step")), 60., -25., 20., 30., 2., 3.5},
        Sample{read(QFINDTESTDATA("fixtures/analytic/shaft-r15-qualification.step")), 70., -34., 18., 27., 1.5, 2.25},
        Sample{makeL84R3(), 84., -37., 19., 31., 3., 4.25},
    };
    const auto linear = read(QFINDTESTDATA("data/step/flanged-shaft.step"));
    QVERIFY(!linear.isEmpty());
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    pf::StepGeometryError partial(QStringLiteral("Только локальный эскиз."), {}, pf::step_detail::StepAnalyticPreview{});
    partial.analyticSourceStep = samples.front().source;
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, Geometry::fromFullStep(partial));
    for (const auto& row : samples)
    {
        QVERIFY(row.source.startsWith("ISO-10303-21;"));
        QVERIFY(row.source.contains("TOROIDAL_SURFACE("));
        const auto path = directory.filePath(QStringLiteral("Точный вал %1.step").arg(row.length));
        QVERIFY(write(path, row.source));
        std::optional<Geometry> opened;
        QByteArray linearDestination("previous source");
        try
        {
            (void)pf::importStep(path, &linearDestination);
            QFAIL("An exact arc must not enter the ordinary linear Parameters pipeline.");
        }
        catch (const pf::StepGeometryError& source)
        {
            opened = Geometry::fromFullStep(source);
        }
        QVERIFY(opened);
        QCOMPARE(linearDestination, QByteArray("previous source"));
        QCOMPARE(opened->sourceStep(), row.source);
        QVERIFY(!opened->filletEdit());
        QCOMPARE(opened->nominal().length(), row.length);
        QCOMPARE(opened->nominal().outer().size(), std::size_t{4});
        const auto expectedArc = [&](double radius) -> c::MeridianArc
        {
            const auto z = row.shoulderZ + radius, r = row.smallRadius + radius;
            return {{z, row.smallRadius}, {row.shoulderZ, r}, {z, r}, -std::numbers::pi / 2.};
        };
        const auto arcOf = [](const c::MeridianProfile& profile) {
            return std::get<c::MeridianArc>(profile.outer()[1].curve);
        };
        QVERIFY(arcOf(opened->nominal()) == expectedArc(row.radius));
        constexpr auto pi = std::numbers::pi;
        const auto a = row.radius, centerR = row.smallRadius + a;
        const auto expectedVolume = pi * ((-row.shoulderZ - a) * row.smallRadius * row.smallRadius +
            (row.length + row.shoulderZ) * row.largeRadius * row.largeRadius +
            a * (centerR * centerR - pi / 2. * centerR * a + 2. * a * a / 3.));
        QVERIFY(std::abs(c::meridianVolume(opened->nominal()) - expectedVolume) < 1.e-7);

        const auto edited = opened->withFilletEdit("cad.fillet.1", row.editedRadius);
        QVERIFY(edited.filletEdit() && edited.filletEdit()->filletId == "cad.fillet.1");
        QCOMPARE(edited.filletEdit()->radiusMm, row.editedRadius);
        QVERIFY(arcOf(edited.nominal()) == expectedArc(row.editedRadius));
        QVERIFY(arcOf(edited.withFilletEdit("cad.fillet.1", row.radius).nominal()) == expectedArc(row.radius));
        QVERIFY(arcOf(opened->nominal()) == expectedArc(row.radius));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, edited.withFilletEdit("cad.axis", row.editedRadius));
        QVERIFY_THROWS_EXCEPTION(std::runtime_error,
            edited.withFilletEdit("cad.fillet.1", std::numeric_limits<double>::quiet_NaN()));

        // The filename can now point at an ordinary part. Both states replay
        // from the original in-memory STEP and the draft retains that source.
        QVERIFY(write(path, linear));
        QVERIFY(arcOf(opened->replayNominal()) == expectedArc(row.radius));
        QVERIFY(arcOf(edited.replayNominal()) == expectedArc(row.editedRadius));
        QCOMPARE(read(path), linear);
        const auto archive = directory.filePath(QStringLiteral("Скругление %1.pfarc").arg(row.length));
        pf::saveVerifiedAnalyticDraftCopy(archive, {edited.sourceStep(), "cad.fillet.1", row.editedRadius});
        auto draft = pf::readVerifiedAnalyticDraft(archive);
        const auto restored = Geometry::fromVerifiedDraft(draft);
        QCOMPARE(restored.sourceStep(), row.source);
        QVERIFY(arcOf(restored.replayNominal()) == expectedArc(row.editedRadius));

        auto differentDraftSource = draft;
        differentDraftSource.file.sourceStep = linear;
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Geometry::fromVerifiedDraft(differentDraftSource));
        draft.edited = opened->nominal();
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, Geometry::fromVerifiedDraft(draft));
        draft.source.analyticProfile = edited.nominal();
        const auto mismatched = Geometry::fromFullStep(draft.source);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, mismatched.replayNominal());
        std::stop_source stop;
        stop.request_stop();
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, restored.replayNominal(stop.get_token()));
    }
}
