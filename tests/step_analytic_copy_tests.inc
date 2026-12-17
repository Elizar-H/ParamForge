#include "compute/meridian_fillet_edit.h"
#include <numbers>

void CoreTests::analyticStepCopyPreservesExactCurve()
{
    namespace c = pf::compute;
    const auto fixture = QFINDTESTDATA("fixtures/analytic/shaft-r2.step");
    QVERIFY(!fixture.isEmpty());
    QFile input(fixture);
    QVERIFY(input.open(QIODevice::ReadOnly));
    const auto original = input.readAll();
    input.close();
    QCOMPARE(QCryptographicHash::hash(original, QCryptographicHash::Sha256).toHex(),
             QByteArray("0b97b2d51fed0a10a7b0c0ec6487d67c9ff2fb6349c462c3964815e238742146"));
    const auto fixtureDirectory = QFileInfo(fixture).dir();
    const auto fileNames = fixtureDirectory.entryList(QDir::Files | QDir::Hidden);
    const auto inspected = pf::inspectAnalyticStepSource(original);
    QVERIFY(inspected.analyticProfile);
    const auto& originalProfile = *inspected.analyticProfile;
    QVERIFY(originalProfile.capability() == c::MeridianProfileCapability::CertifiedMonotoneSection);
    const auto findFillet = [](const c::MeridianProfile& profile) -> const c::MeridianArc*
    {
        for (const auto& edge : profile.outer())
            if (edge.id == "cad.fillet.1")
                return std::get_if<c::MeridianArc>(&edge.curve);
        return nullptr;
    };
    const auto* originalArc = findFillet(originalProfile);
    QVERIFY(originalArc);
    QVERIFY((originalArc->from == c::Point{-23., 20.}));
    QVERIFY((originalArc->to == c::Point{-25., 22.}));
    QVERIFY((originalArc->center == c::Point{-23., 22.}));

    const auto edited = c::trialMeridianFilletRadius(originalProfile, "cad.fillet.1", 3.);
    QVERIFY(edited.profile && !edited.issue);
    const auto copy = pf::buildAnalyticStepCopy(*edited.profile);
    QVERIFY(copy.startsWith("ISO-10303-21;"));
    QVERIFY(copy.contains("TOROIDAL_SURFACE"));
    QVERIFY(copy != original);

    const auto readback = pf::inspectAnalyticStepSource(copy);
    QVERIFY(!QString::fromUtf8(readback.what()).trimmed().isEmpty());
    QVERIFY(readback.analyticProfile);
    const auto& roundTrip = *readback.analyticProfile;
    QVERIFY(roundTrip.capability() == c::MeridianProfileCapability::CertifiedMonotoneSection);
    QCOMPARE(roundTrip.length(), 60.);
    QCOMPARE(roundTrip.outer().size(), originalProfile.outer().size());
    for (std::size_t n = 0; n < roundTrip.outer().size(); ++n)
        QVERIFY(roundTrip.outer()[n].id == originalProfile.outer()[n].id);
    QVERIFY(roundTrip.frontFace() && roundTrip.backFace() && roundTrip.axis());
    QVERIFY(roundTrip.frontFace()->id == originalProfile.frontFace()->id &&
            roundTrip.backFace()->id == originalProfile.backFace()->id && roundTrip.axis()->id == originalProfile.axis()->id);
    const auto* arc = findFillet(roundTrip);
    QVERIFY(arc);
    QVERIFY((arc->from == c::Point{-22., 20.}));
    QVERIFY((arc->to == c::Point{-25., 23.}));
    QVERIFY((arc->center == c::Point{-22., 23.}));
    QCOMPARE(arc->signedSweepRadians, -std::numbers::pi / 2.);
    QCOMPARE(std::hypot(arc->from.z - arc->center.z, arc->from.r - arc->center.r), 3.);
    // Independent closed-form volume for the 22 mm R20, R3 fillet and 35 mm
    // R30 segments: pi times integral of r(z)^2, not the writer's readback.
    const double expected = std::numbers::pi * (41905. - 103.5 * std::numbers::pi);
    QVERIFY(std::abs(c::meridianVolume(roundTrip) - expected) < 1.e-7);

    const auto mirrored = c::mirrorMeridianProfile(*edited.profile);
    QVERIFY(mirrored.profile && mirrored.profile->capability() == c::MeridianProfileCapability::CertifiedMonotoneSection);
    QByteArray withheld;
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, withheld = pf::buildAnalyticStepCopy(*mirrored.profile));
    QVERIFY(withheld.isEmpty());
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::inspectAnalyticStepSource(QByteArray{}));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::inspectAnalyticStepSource(QByteArray("not a STEP document")));

    // This workflow operates on in-memory values only; original analytic
    // parameters and the untouched input fixture still represent R2.
    QVERIFY((originalArc->center == c::Point{-23., 22.}));
    QVERIFY(input.open(QIODevice::ReadOnly));
    QCOMPARE(input.readAll(), original);
    QCOMPARE(fixtureDirectory.entryList(QDir::Files | QDir::Hidden), fileNames);
}
