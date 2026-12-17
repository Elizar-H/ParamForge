#include "files/step_preview_protocol.h"
#include <numbers>

void CoreTests::analyticStepPreviewCannotRelease()
{
    using pf::step_detail::classifyStepReply;
    const auto quarterTurn = std::numbers::pi / 2.;
    const QJsonObject arc{
        {"type", "arc"}, {"from", QJsonArray{-2., 18.}}, {"to", QJsonArray{0., 20.}},
        {"center", QJsonArray{-2., 20.}}, {"sweepRadians", quarterTurn}};
    const QJsonObject detail{
        {"version", 1}, {"units", "mm"}, {"scope", "fillet-detail"},
        {"motionAllowed", false}, {"curves", QJsonArray{arc}}};
    const QJsonArray diagnostic{QJsonArray{1., 2., 3.}};
    const QJsonObject linear{
        {"outer", QJsonArray{QJsonObject{{"diameter", 40.}, {"length", 50.}}}}, {"inner", QJsonArray{}}};

    const auto linearReply = classifyStepReply(linear);
    QCOMPARE(linearReply.linear, linear);
    QVERIFY(linearReply.rejection.isEmpty());
    QVERIFY(linearReply.diagnostic.isEmpty());
    QVERIFY(!linearReply.analytic);

    const QJsonObject expectedRejection{{"error", "Unsupported curved face"}, {"preview", diagnostic}};
    const auto oldError = classifyStepReply(expectedRejection);
    QVERIFY(oldError.linear.isEmpty());
    QCOMPARE(oldError.rejection, QStringLiteral("Unsupported curved face"));
    QCOMPARE(oldError.diagnostic, diagnostic);
    QVERIFY(!oldError.analytic);

    // A valid detail is retained exactly, but remains in the rejected arm.
    auto response = expectedRejection;
    response.insert("analyticPreview", detail);
    const auto recognized = classifyStepReply(response);
    QVERIFY(recognized.linear.isEmpty());
    QCOMPARE(recognized.rejection, oldError.rejection);
    QCOMPARE(recognized.diagnostic, diagnostic);
    QVERIFY(recognized.analytic);
    QCOMPARE(recognized.analytic->curves.size(), std::size_t{1});
    const auto& decoded = recognized.analytic->curves.front();
    const pf::compute::MeridianArc expected{{-2., 18.}, {0., 20.}, {-2., 20.}, quarterTurn};
    QVERIFY(decoded == expected);

    // The marker is sufficient to disallow legacy admission even in a mixed
    // response with no error, irrespective of whether the detail can be decoded.
    response = linear;
    response.insert("analyticPreview", detail);
    const auto contradictory = classifyStepReply(response);
    QVERIFY(contradictory.linear.isEmpty());
    QVERIFY(!contradictory.rejection.trimmed().isEmpty());
    QVERIFY(contradictory.analytic);
    for (const auto& invalidError : {QJsonValue{}, QJsonValue(5), QJsonValue(QStringLiteral(" \n\t"))})
    {
        response = linear;
        response.insert("error", invalidError);
        const auto malformedError = classifyStepReply(response);
        QVERIFY(malformedError.linear.isEmpty());
        QVERIFY(!malformedError.rejection.trimmed().isEmpty());
        QVERIFY(!malformedError.analytic);
    }
    // A leading NUL must not make the rejection disappear at the desktop's
    // null-terminated std::exception::what() boundary.
    const QString nul(1, QChar(u'\0'));
    for (const auto& malformedMessage : {nul, nul + QStringLiteral("Malformed STEP response")})
    {
        for (const bool tagged : {false, true})
        {
            response = linear;
            response.insert("error", malformedMessage);
            if (tagged)
                response.insert("analyticPreview", detail);
            const auto malformedError = classifyStepReply(response);
            QVERIFY(malformedError.linear.isEmpty());
            QVERIFY(!malformedError.rejection.contains(QChar(u'\0')));
            const pf::StepGeometryError exception(malformedError.rejection, malformedError.diagnostic);
            QVERIFY(!QString::fromUtf8(exception.what()).trimmed().isEmpty());
            QCOMPARE(malformedError.analytic.has_value(), tagged);
        }
    }

    const auto verifyMalformed = [&](const char* label, const QJsonValue& payload)
    {
        auto mixed = linear;
        mixed.insert("preview", diagnostic);
        mixed.insert("analyticPreview", payload);
        const auto result = classifyStepReply(mixed);
        QVERIFY2(result.linear.isEmpty(), label);
        QVERIFY2(!result.rejection.trimmed().isEmpty(), label);
        QVERIFY2(!result.analytic, label);
        QCOMPARE(result.diagnostic, diagnostic);
    };
    const auto with = [](QJsonObject object, const char* field, const QJsonValue& value)
    {
        object.insert(QString::fromLatin1(field), value);
        return object;
    };
    const auto withArc = [&](const char* field, const QJsonValue& value)
    {
        return with(detail, "curves", QJsonArray{with(arc, field, value)});
    };

    verifyMalformed("null marker", QJsonValue{});
    verifyMalformed("unexpected version", with(detail, "version", 2));
    verifyMalformed("fractional version", with(detail, "version", 1.5));
    verifyMalformed("unexpected units", with(detail, "units", "inch"));
    verifyMalformed("unexpected scope", with(detail, "scope", "whole-part"));
    verifyMalformed("motion authorization", with(detail, "motionAllowed", true));
    verifyMalformed("motion flag of wrong type", with(detail, "motionAllowed", "false"));
    auto missingFlag = detail;
    missingFlag.remove("motionAllowed");
    verifyMalformed("missing motion flag", missingFlag);
    verifyMalformed("no curves", with(detail, "curves", QJsonArray{}));
    QJsonArray tooMany;
    for (int i = 0; i < 17; ++i)
        tooMany.append(arc);
    verifyMalformed("too many curves", with(detail, "curves", tooMany));
    verifyMalformed("wrong coordinate arity", withArc("from", QJsonArray{-2.}));
    verifyMalformed("string coordinate", withArc("from", QJsonArray{"-2", 18.}));
    verifyMalformed("unsupported curve type", withArc("type", "line"));
    verifyMalformed("zero radius", withArc("center", QJsonArray{-2., 18.}));
    verifyMalformed("radius mismatch", withArc("to", QJsonArray{1., 20.}));
    verifyMalformed("inconsistent endpoint/sweep", withArc("sweepRadians", -quarterTurn));

    // Endpoints are above the axis; only the interior analytic extent crosses it.
    const QJsonObject crossingArc{
        {"type", "arc"}, {"from", QJsonArray{-2., 1.}}, {"to", QJsonArray{2., 1.}},
        {"center", QJsonArray{0., 1.}}, {"sweepRadians", std::numbers::pi}};
    verifyMalformed("interior crosses axis", with(detail, "curves", QJsonArray{crossingArc}));
}
