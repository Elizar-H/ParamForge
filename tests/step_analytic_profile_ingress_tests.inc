#include "files/step_preview_protocol.h"
#include <numbers>

void CoreTests::fullAnalyticStepCannotRelease()
{
    using pf::step_detail::classifyStepReply;
    using pf::compute::MeridianProfileCapability;
    const auto quarterTurn = std::numbers::pi / 2.;
    const auto edge = [](const char* id, const char* surface, QJsonArray from, QJsonArray to) -> QJsonObject
    {
        return {{"id", QString::fromLatin1(id)}, {"surface", QString::fromLatin1(surface)}, {"from", from}, {"to", to}};
    };
    auto fillet = edge("outer/02", "outer-fillet", {-23., 20.}, {-25., 22.});
    fillet.insert("center", QJsonArray{-23., 22.});
    fillet.insert("sweepRadians", -quarterTurn);
    const QJsonArray outline{
        edge("front", "front-end", {0., 0.}, {0., 20.}),
        edge("outer/01", "outer-cylinder", {0., 20.}, {-23., 20.}),
        fillet,
        edge("outer/03", "outer-shoulder", {-25., 22.}, {-25., 30.}),
        edge("outer/04", "outer-cylinder", {-25., 30.}, {-60., 30.}),
        edge("back", "back-end", {-60., 30.}, {-60., 0.}),
        edge("axis", "solid-axis", {-60., 0.}, {0., 0.})};
    const QJsonObject full{
        {"version", 1}, {"units", "mm"}, {"scope", "full-meridian"}, {"datum", "cad-end"},
        {"motionAllowed", false}, {"lengthMm", 60.}, {"volumeMm3", 130486.3752569507}, {"outline", outline}};
    const QJsonObject detail{
        {"version", 1}, {"units", "mm"}, {"scope", "fillet-detail"}, {"motionAllowed", false},
        {"curves", QJsonArray{QJsonObject{
            {"type", "arc"}, {"from", QJsonArray{0., 22.}}, {"to", QJsonArray{-2., 20.}},
            {"center", QJsonArray{-2., 22.}}, {"sweepRadians", -quarterTurn}}}}};
    const QJsonArray diagnostic{QJsonArray{1., 2., 3.}};
    const QJsonObject linear{
        {"outer", QJsonArray{QJsonObject{{"diameter", 40.}, {"length", 50.}}}}, {"inner", QJsonArray{}}};

    // Both analytic representations can coexist, but the older local detail
    // and the rejected result must be unchanged regardless of the new payload.
    QJsonObject oldReply{{"error", "Curved STEP"}, {"preview", diagnostic}, {"analyticPreview", detail}};
    const auto previous = classifyStepReply(oldReply);
    oldReply.insert("analyticProfile", full);
    const auto combined = classifyStepReply(oldReply);
    QVERIFY(combined.linear.isEmpty());
    QCOMPARE(combined.rejection, previous.rejection);
    QCOMPARE(combined.diagnostic, previous.diagnostic);
    QVERIFY(previous.analytic && combined.analytic);
    QVERIFY(combined.analytic->curves == previous.analytic->curves);
    QVERIFY(combined.analyticProfile);
    QVERIFY(combined.analyticProfile->capability() == MeridianProfileCapability::CertifiedMonotoneSection);

    const auto with = [](QJsonObject object, const char* field, const QJsonValue& value)
    {
        object.insert(QString::fromLatin1(field), value);
        return object;
    };
    const auto mixed = with(linear, "analyticProfile", full);
    const auto validWithoutError = classifyStepReply(mixed);
    QVERIFY(validWithoutError.linear.isEmpty());
    QVERIFY(!validWithoutError.rejection.trimmed().isEmpty());
    QVERIFY(!validWithoutError.analytic);
    QVERIFY(validWithoutError.analyticProfile);

    const auto reject = [&](const char* label, const QJsonValue& value)
    {
        const auto result = classifyStepReply(with(linear, "analyticProfile", value));
        QVERIFY2(result.linear.isEmpty(), label);
        QVERIFY2(!result.rejection.trimmed().isEmpty(), label);
        QVERIFY2(!result.analyticProfile, label);
    };
    const auto withOutline = [&](qsizetype i, const char* field, const QJsonValue& value)
    {
        auto items = outline;
        items.replace(i, with(outline.at(i).toObject(), field, value));
        return with(full, "outline", items);
    };

    reject("unrecognized profile marker", QJsonValue{});
    reject("unsupported version", with(full, "version", 2));
    reject("wrong scope", with(full, "scope", "fillet-detail"));
    reject("wrong units", with(full, "units", "inch"));
    reject("machining datum asserted for CAD section", with(full, "datum", "machine-zero"));
    reject("asserted motion authorization", with(full, "motionAllowed", true));
    auto noMotionFlag = full;
    noMotionFlag.remove("motionAllowed");
    reject("missing motion refusal", noMotionFlag);
    reject("incorrect section length", with(full, "lengthMm", 59.));
    reject("volume not positive", with(full, "volumeMm3", 0.));
    reject("no closed outline", with(full, "outline", QJsonArray{}));
    reject("broken closure", withOutline(6, "to", QJsonArray{0., .001}));
    reject("near endpoints may not be snapped to close wire", withOutline(3, "from", QJsonArray{-25., 22.0000001}));
    reject("no final axis role", withOutline(6, "surface", "outer-cylinder"));
    reject("outer role not supported", withOutline(3, "surface", "inner-shoulder"));
    reject("duplicate physical edge ID", withOutline(3, "id", "outer/01"));
    reject("invalid physical edge ID", withOutline(2, "id", "outer/ 02"));
    reject("arc hand reversed with same endpoints", withOutline(2, "sweepRadians", quarterTurn));
    reject("line may not silently discard circular fields", withOutline(1, "sweepRadians", quarterTurn));

    // Real worker subprocess and exact source fixture, not just direct decoder data.
    const auto fixture = QFINDTESTDATA("fixtures/analytic/shaft-r2.step");
    QVERIFY(!fixture.isEmpty());
    const QByteArray previousSource("unrelated active source");
    auto source = previousSource;
    try
    {
        (void)pf::importStep(fixture, &source);
        QFAIL("An analytic preview must not materialize Parameters.");
    }
    catch (const pf::StepGeometryError& error)
    {
        QVERIFY(!QString::fromUtf8(error.what()).trimmed().isEmpty());
        QVERIFY(error.analyticProfile);
        QVERIFY(error.analyticProfile->capability() == MeridianProfileCapability::CertifiedMonotoneSection);
        QVERIFY(error.analyticPreview);
        QCOMPARE(source, previousSource);
    }
    catch (const std::exception& error)
    {
        QFAIL(error.what());
    }
}
