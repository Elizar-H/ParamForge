#include "files/step_preview_protocol.h"
#include "compute/meridian_fillet_edit.h"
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
    const QJsonObject bore{{"diameter", 56.}, {"length", 30.},
                           {"boreArc", QJsonObject{{"axial", 22.}, {"radius", 25.}}}};
    const auto bored = with(with(linear, "outer", QJsonArray{QJsonObject{{"diameter", 80.}, {"length", 50.}}}),
                            "inner", QJsonArray{bore, QJsonObject{{"diameter", 48.}, {"length", 20.}}});
    const QJsonObject envelope{{"boredPart", bored}};
    QCOMPARE(classifyStepReply(envelope).linear, bored);
    for (const auto& conflict : {with(envelope, "error", "rejected"), with(envelope, "outer", linear["outer"]),
                                 with(envelope, "analyticPreview", detail), with(envelope, "partMeridian", full),
                                 with(envelope, "boredPart", linear), with(envelope, "boredPart", with(bored, "blind", true))})
    {
        const auto invalid = classifyStepReply(conflict);
        QVERIFY(!invalid.rejection.isEmpty() && invalid.linear.isEmpty() && !invalid.rounded);
    }
    const QJsonObject measured{{"partMeridian", full}};
    const auto accepted = classifyStepReply(measured);
    QVERIFY(accepted.rounded && accepted.linear.isEmpty() && accepted.rejection.isEmpty());
    QCOMPARE(accepted.rounded->outer.size(), 2u);
    QCOMPARE(accepted.rounded->outer.front().shoulderRadius, 2.);
    for (const auto& contradicts : {"outer", "inner", "error", "analyticPreview", "analyticProfile"})
    {
        const auto conflict = classifyStepReply(with(measured, contradicts, full));
        QVERIFY(!conflict.rounded && conflict.linear.isEmpty() && !conflict.rejection.isEmpty());
    }
    const auto mixed = with(linear, "analyticProfile", full);
    const auto validWithoutError = classifyStepReply(mixed);
    QVERIFY(validWithoutError.linear.isEmpty());
    QVERIFY(!validWithoutError.rejection.trimmed().isEmpty());
    QVERIFY(!validWithoutError.analytic);
    QVERIFY(validWithoutError.analyticProfile);

    const auto reject = [&](const char* label, const QJsonValue& value)
    {
        const auto rejectedPart = classifyStepReply(QJsonObject{{"partMeridian", value}});
        QVERIFY2(!rejectedPart.rounded && rejectedPart.linear.isEmpty() && !rejectedPart.rejection.isEmpty(), label);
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
    QFile file(fixture);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto source = file.readAll();
    const auto preview = pf::inspectAnalyticStepSource(source);
    QVERIFY(!QString::fromUtf8(preview.what()).trimmed().isEmpty());
    QVERIFY(preview.analyticProfile && preview.analyticPreview);
    QVERIFY(preview.analyticProfile->capability() == MeridianProfileCapability::CertifiedMonotoneSection);
    QCOMPARE(preview.analyticSourceStep, source);
    QByteArray imported;
    const auto parameters = pf::importStep(fixture, &imported);
    QCOMPARE(imported, source);
    QCOMPARE(pf::profileOf(parameters).outer.front().shoulderRadius, 2.);
}

void CoreTests::blindShaftBoreArc()
{
    const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
    const auto path = root.filePath("Модели/Расточка/Вал 118 с глухой расточкой 64 и дугой R25.step");
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    QByteArray source;
    auto p = pf::importStep(path, &source);
    const auto original = pf::profileOf(p);
    QVERIFY(original.blind);
    QCOMPARE(original.blind->diameter, 45.);
    QCOMPARE(original.blind->angle, 118.);
    QCOMPARE(original.derivedBoreIndex(), -1);
    QCOMPARE(original.total(), 118.);
    QCOMPARE(original.inner.size(), 2);
    QCOMPARE(original.inner.first().boreArc.radius, 25.);
    QCOMPARE(original.inner.last().length.nominal, 34.);
    QCOMPARE(original.span("id2").first, 30.);
    QCOMPARE(original.boreDepth(true), 64.);
    QVERIFY(!pf::canApproach(original, "id2", "020"));
    const auto outline = pf::profileOutline(original);
    const auto tip = outline.surfaces.indexOf("drill");
    QVERIFY(tip >= 1);
    QCOMPARE(outline.points[tip - 1], QPointF(-118, 0));
    QCOMPARE(outline.points[tip].y(), 0.);
    QCOMPARE(outline.points[tip].x(), -64 - 22.5 / std::tan(59 * std::numbers::pi / 180.));
    QCOMPARE(outline.points[tip + 1], QPointF(-64, 22.5));
    QCOMPARE(outline.points[tip + 2], QPointF(-64, 24.));
    for (const auto controller : {"sinumerik840dsl", "axioma"})
    {
        p.set("controller", controller);
        const auto generated = pf::generate(p);
        QVERIFY2(generated.ok(), generated.errors.isEmpty() ? "No project" : qUtf8Printable(generated.errors.first().message));
        const auto& job = *generated.project;
        QCOMPARE(job.calculations.drillDepth, 77.52);
        QCOMPARE(job.calculations.targetLength - job.calculations.drillDepth, 40.48);
        const auto stock = pf::drilledStock(p, job.calculations);
        QVERIFY(stock.points.contains(QPointF(-64, 22.5)));
        bool drill = false, floor = false, arc = false, rearFace = false;
        for (const auto& program : job.programs)
        {
            QVERIFY(program.verification.ok);
            verifyStrokeRanges(program);
            const auto check = pf::verify(program.text, p, program.setup);
            QVERIFY2(check.ok, qUtf8Printable(check.errors.join(" / ")));
            if (!program.setup.flipped)
                for (const auto& z : {QStringLiteral("Z-77.52 "), QStringLiteral("Z-64 ")})
                {
                    auto deeperProgram = program.text;
                    QVERIFY(deeperProgram.contains(z));
                    deeperProgram.replace(z, z.startsWith("Z-77") ? "Z-78 " : "Z-65 ");
                    QVERIFY(!pf::verify(deeperProgram, p, program.setup).ok);
                }
            for (const auto& move : check.moves)
            {
                if (move.tool == 3)
                {
                    QVERIFY(!program.setup.flipped);
                    QVERIFY(move.z >= -77.52);
                    drill |= move.z == -77.52 && move.x == 0 && move.mode == "G1";
                }
                if (move.tool == 2)
                {
                    QVERIFY(!program.setup.flipped);
                    QVERIFY(move.z >= -64.);
                    floor |= move.z == -64. && move.x < 45 && move.mode == "G1";
                    arc |= move.circle && move.mode == "G3" && move.z == -30.16;
                }
                rearFace |= program.setup.flipped && move.x == 0 && move.mode == "G1" && move.z == 0;
            }
        }
        QVERIFY(drill && floor && arc && rearFace);
        const auto cards = pf::cardDocument(job);
        bool hasDepth = false;
        for (const auto& field : cards.bindings)
            if (field.key.endsWith(".fullDepth"))
            {
                hasDepth = true;
                QCOMPARE(field.value, QString("64"));
            }
        QVERIFY(hasDepth);
        auto operations = QString::fromUtf8(wordXml(pf::technologyCard(job)));
        operations.replace(QRegularExpression("<[^>]+>"), " ");
        operations = operations.simplified();
        QVERIFY2(operations.contains("Подрезать дно до конуса сверла."), qUtf8Printable(operations.mid(
            std::max<qsizetype>(0, operations.indexOf("Подрезать дно") - 280), 420)));
        if (qEnvironmentVariableIsSet("PARAMFORGE_QA_DIR"))
            pf::exportProject(job, QDir(qEnvironmentVariable("PARAMFORGE_QA_DIR")).filePath(
                                   QStringLiteral("word-blind-") + controller));
    }
    const auto save = tmp.filePath("Глухое отверстие.pfpart");
    auto saved = pf::profileDocument(p);
    QCOMPARE(saved.value("schema").toString(), QString("paramforge-turning-v4"));
    saved["schema"] = "paramforge-turning-v3";
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::decodeParameters(QJsonDocument(saved).toJson()));
    pf::writePartFile(save, {p, source});
    const auto opened = pf::readPartFile(save);
    QCOMPARE(opened.sourceStep, source);
    QCOMPARE(pf::profileOf(opened.parameters).json(), original.json());
    const auto copy = tmp.filePath("Расточка.step");
    pf::exportStep(opened.parameters, copy);
    auto imported = pf::profileOf(pf::importStep(copy));
    QVERIFY(imported.blind == original.blind);
    QCOMPARE(imported.boreDepth(), 64.);
    QCOMPARE(imported.inner.first().boreArc.radius, 25.);
    imported.outer.last().length.nominal += 5.;
    imported.resolveSizes();
    QCOMPARE(imported.total(), 123.);
    QCOMPARE(imported.boreDepth(), 64.);
    imported.inner.last().length.nominal += 1.;
    imported.resolveSizes();
    p.set("turning", imported.json());
    const auto deeper = pf::generate(p);
    QVERIFY(deeper.ok());
    QCOMPARE(deeper.project->calculations.drillDepth, 78.52);
    imported.inner.last().length.nominal = 80.;
    p.set("turning", imported.json());
    QVERIFY(!pf::generate(p).ok());
    QVERIFY_THROWS_EXCEPTION(std::exception, pf::exportStep(p, copy));
    auto mismatch = original;
    for (auto& tool : mismatch.tools)
        if (tool.id == mismatch.drilling.tool)
            tool.drill->angle = 120.;
    p.set("turning", mismatch.json());
    QVERIFY(!pf::generate(p).ok());
    auto reversed = original;
    reversed.changeFirstEnd(p);
    QCOMPARE(reversed.span("id2").first, 54.);
    QCOMPARE(reversed.span("id1").second, 118.);
    p.set("turning", reversed.json());
    QVERIFY(!pf::generate(p).ok());
    p.set("turning", original.json());
    p.set("stockBore", 30.);
    QVERIFY(!pf::generate(p).ok());
}

void CoreTests::hollowShaftBoreArc()
{
    const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
    const auto path = root.filePath("Модели/Расточка/Полый вал 118 с внутренней дугой R25.step");
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    QByteArray source;
    auto p = pf::importStep(path, &source);
    const auto profile = pf::profileOf(p);
    QCOMPARE(profile.total(), 118.);
    QCOMPARE(profile.outer.size(), 7);
    QCOMPARE(profile.inner.size(), 2);
    QCOMPARE(profile.outer.front().shoulderRadius, 2.);
    QCOMPARE(profile.inner.front().boreArc.axial, 22.);
    QCOMPARE(profile.inner.front().boreArc.radius, 25.);
    const auto arc = pf::compute::boreArcGeometry(pf::geometry_detail::axialProfile(profile), false);
    QVERIFY(arc);
    QCOMPARE(arc->start, 8.);
    QCOMPARE(arc->centerDepth, 15.);
    QCOMPARE(arc->peak(), 29.);
    QCOMPARE(arc->end, 30.);
    for (const auto controller : {"sinumerik840dsl", "axioma"})
    {
        p.set("controller", controller);
        const auto generated = pf::generate(p);
        QVERIFY2(generated.ok(), generated.errors.isEmpty() ? "No project" : qUtf8Printable(generated.errors.first().message));
        bool inside = false, outside = false;
        int grooves = 0;
        for (const auto& program : generated.project->programs)
        {
            QVERIFY(program.verification.ok);
            verifyStrokeRanges(program);
            const auto checked = pf::verify(program.text, p, program.setup);
            QVERIFY2(checked.ok, qUtf8Printable(checked.errors.join(" / ")));
            QCOMPARE(checked.moves, program.verification.moves);
            for (const auto& t : program.transitions)
                grooves += t.kind == "groove" && t.finishing;
            for (qsizetype i = 1; i < checked.moves.size(); ++i)
            {
                const auto& m = checked.moves[i];
                if (!m.circle)
                    continue;
                if (m.mode == "G2")
                {
                    outside |= m.z == -42.;
                    continue;
                }
                QCOMPARE(m.mode, "G3");
                QVERIFY(m.circle->signedSweepRadians > 0);
                const auto& start = checked.moves[i - 1];
                QCOMPARE(std::hypot(start.z - m.circle->z, start.x / 2 - m.circle->r), 24.6);
                QVERIFY(m.z == -30.16 || (m.z == -22.288 && start.x == m.x));
                QVERIFY(i + 1 < checked.moves.size());
                const auto& next = checked.moves[i + 1];
                QCOMPARE(next.z, m.z);
                QVERIFY(next.x < m.x);
                if (m.x == 48.16)
                {
                    QCOMPARE(start.z, -8.512);
                    QCOMPARE(start.x, 56.032);
                    QCOMPARE(m.circle->z, -15.4);
                    QCOMPARE(m.circle->r, 4.4);
                    inside = true;
                    auto wrong = program.text;
                    wrong.replace("K-6.888", "K-6.889");
                    QVERIFY(wrong != program.text);
                    QVERIFY(!pf::verify(wrong, p, program.setup).ok);
                }
            }
        }
        QCOMPARE(grooves, 2);
        QVERIFY(outside && inside);
        if (qEnvironmentVariableIsSet("PARAMFORGE_QA_DIR"))
            pf::exportProject(*generated.project, QDir(qEnvironmentVariable("PARAMFORGE_QA_DIR")).filePath(
                                   QStringLiteral("word-hollow-") + controller));
    }
    const auto save = tmp.filePath("Полый вал.pfpart");
    auto saved = pf::profileDocument(p);
    QCOMPARE(saved.value("schema").toString(), QString("paramforge-turning-v3"));
    saved["schema"] = "paramforge-turning-v2";
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::decodeParameters(QJsonDocument(saved).toJson()));
    pf::writePartFile(save, {p, source});
    const auto reopened = pf::readPartFile(save);
    QCOMPARE(reopened.sourceStep, source);
    QCOMPARE(pf::profileOf(reopened.parameters).json(), profile.json());
    const auto copy = tmp.filePath("Повтор.step");
    pf::exportStep(reopened.parameters, copy);
    auto imported = pf::profileOf(pf::importStep(copy));
    QCOMPARE(imported.outer.first().shoulderRadius, 2.);
    QCOMPARE(imported.inner.first().boreArc.radius, 25.);
    QCOMPARE(imported.inner.first().boreArc.axial, 22.);

    // Recompute the compensated arc after a tool edit. The material
    // profile is unchanged, only the commanded tip and center move.
    auto changed = profile;
    for (auto& tool : changed.tools)
        if (tool.internal)
            tool.noseRadius = .3;
    p.set("turning", changed.json());
    const auto recut = pf::generate(p);
    QVERIFY2(recut.ok(), recut.errors.isEmpty() ? "No project" : qUtf8Printable(recut.errors.first().message));
    bool newTip = false;
    for (const auto& program : recut.project->programs)
        for (const auto& move : program.verification.moves)
            if (move.mode == "G3" && move.x == 48.12)
            {
                QVERIFY(move.circle);
                QCOMPARE(move.z, -30.12);
                QCOMPARE(move.circle->z, -15.3);
                QCOMPARE(move.circle->r, 4.3);
                newTip = true;
            }
    QVERIFY(newTip);

    // Both endpoints fit an OD of 57.8, but the Ø58 crown breaks through.
    auto thin = profile;
    thin.outer.first().frontChamfer = {};
    thin.inner.first().frontChamfer = {};
    thin.outer.first().diameter.nominal = 57.8;
    p.set("turning", thin.json());
    const auto brokenWall = pf::generate(p);
    QVERIFY(!brokenWall.project);
    QVERIFY(std::ranges::any_of(brokenWall.errors, [](const auto& e) { return e.field == "id1/boreArc/nominal"; }));
    QVERIFY_THROWS_EXCEPTION(std::exception, pf::exportStep(p, copy));

    // The peak is less than one Z tick from the lip. Never flatten this
    // recess or round the start to the wrong side of the peak.
    auto offGrid = profile;
    offGrid.inner.last().diameter.nominal = 46.;
    offGrid.inner.first().boreArc = {22.005, 50.922};
    QVERIFY(pf::compute::boreArcGeometry(pf::geometry_detail::axialProfile(offGrid), true));
    p.set("turning", offGrid.json());
    const auto noApproximation = pf::generate(p);
    QVERIFY(!noApproximation.project);
    QVERIFY(std::ranges::any_of(noApproximation.errors, [](const auto& e) { return e.message.contains("сетку координат"); }));
}

void CoreTests::editedBoreArcs()
{
    const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    for (const auto file : {"Полый вал 118 с внутренней дугой R25.step", "Вал 118 с глухой расточкой 64 и дугой R25.step"})
    {
        QByteArray source;
        auto p = pf::importStep(root.filePath(QStringLiteral("Модели/Расточка/") + file), &source);
        const auto initial = pf::profileOf(p);
        for (const double radius : {25., 25.001, 34., 32.5})
        {
            auto shape = initial;
            auto& mouth = shape.inner.first();
            auto& bore = shape.inner.last();
            shape.outer.first().diameter.nominal = radius == 25. ? 76. : 73.;
            bore.diameter.nominal = radius == 25.001 ? 48. : 46.;
            mouth.boreArc.radius = radius;
            if (radius == 32.5)
            {
                // A circular generator centered exactly on the spindle axis.
                mouth.diameter.nominal = 60.;
                bore.diameter.nominal = 52.;
                mouth.boreArc.axial = 32.;
                mouth.length.nominal += 6.;
                bore.length.nominal -= 6.;
            }
            const auto arc = pf::compute::boreArcGeometry(pf::geometry_detail::axialProfile(shape), true);
            QVERIFY(arc);
            if (radius == 34.)
                QVERIFY(arc->centerR < 0);
            QVERIFY(pf::profileOutline(shape).surfaces.contains("id1/boreArc"));
            p.set("turning", shape.json());
            const auto save = tmp.filePath("Вал.pfpart");
            pf::writePartFile(save, {p, source});
            const auto reopened = pf::readPartFile(save);
            QCOMPARE(pf::profileOf(reopened.parameters).json(), shape.json());
            const auto copy = tmp.filePath("Обновлённый вал.step");
            pf::exportStep(reopened.parameters, copy);
            const auto imported = pf::profileOf(pf::importStep(copy));
            QCOMPARE(imported.inner.first().boreArc.radius, radius);
            QCOMPARE(imported.inner.first().boreArc.axial, mouth.boreArc.axial);
            QCOMPARE(imported.inner.last().diameter.nominal, bore.diameter.nominal);
            QCOMPARE(imported.outer.first().shoulderRadius, 2.);
            QCOMPARE(imported.blind.has_value(), initial.blind.has_value());
            for (const auto controller : {"sinumerik840dsl", "axioma"})
                for (const double nose : {.2, .4, .8})
                {
                    p.set("controller", controller);
                    for (auto& tool : shape.tools)
                        if (tool.internal)
                            tool.noseRadius = nose;
                    p.set("turning", shape.json());
                    const auto gen = pf::generate(p);
                    QVERIFY2(gen.ok(), gen.errors.isEmpty() ? "No project" : qUtf8Printable(gen.errors.front().message));
                    int finalArcs = 0;
                    for (const auto& program : gen.project->programs)
                    {
                        verifyStrokeRanges(program);
                        const auto checked = pf::verify(program.text, p, program.setup);
                        QVERIFY2(checked.ok, qUtf8Printable(checked.errors.join(" / ")));
                        QCOMPARE(checked.moves, program.verification.moves);
                        bool hasArc = false;
                        for (qsizetype i = 1; i < checked.moves.size(); ++i)
                        {
                            const auto& m = checked.moves[i];
                            if (m.tool == 2 && m.z < 0)
                                QVERIFY(m.x >= gen.project->calculations.clearIn - 1.e-8);
                            if (m.mode != "G3")
                                continue;
                            hasArc = true;
                            QVERIFY(m.circle && m.circle->signedSweepRadians > 0);
                            const auto& start = checked.moves[i - 1];
                            const double from = std::hypot(start.z - m.circle->z, start.x / 2 - m.circle->r);
                            QCOMPARE(from, std::hypot(m.z - m.circle->z, m.x / 2 - m.circle->r));
                            QVERIFY(std::abs(from + nose - radius) < .0002);
                            auto last = i;
                            if (last + 1 < checked.moves.size() && checked.moves[last + 1].z < m.z)
                            {
                                ++last;
                                QCOMPARE(checked.moves[last].mode, "G1");
                                QVERIFY(checked.moves[last].x <= m.x);
                            }
                            QVERIFY(last + 1 < checked.moves.size());
                            const auto& end = checked.moves[last];
                            const auto& retract = checked.moves[last + 1];
                            QCOMPARE(retract.z, end.z);
                            QVERIFY(retract.x < end.x);
                            if (std::abs(m.circle->r - (arc->centerR + nose)) < .0001)
                            {
                                ++finalArcs;
                                QVERIFY(std::abs(m.circle->z + arc->centerDepth + nose) < .0001);
                            }
                        }
                        if (hasArc)
                        {
                            auto wrong = program.text;
                            const auto block = wrong.indexOf(QRegularExpression(" G0?3 "));
                            QVERIFY(block > 0);
                            const auto k = wrong.indexOf(" K-", block);
                            QVERIFY(k > 0);
                            wrong.remove(k + 2, 1);
                            QVERIFY(!pf::verify(wrong, p, program.setup).ok);
                        }
                    }
                    QCOMPARE(finalArcs, 1);
                }
        }
        auto invalid = initial;
        invalid.inner.last().diameter.nominal = 46.;
        invalid.inner.first().boreArc.radius = 51.;
        p.set("turning", invalid.json());
        const auto refused = pf::generate(p);
        QVERIFY(!refused.project);
        QCOMPARE(refused.errors.size(), 1);
        QCOMPARE(refused.errors.first().field, QString("id1/boreArc/nominal"));
    }
}

void CoreTests::automaticFilletedShaft()
{
    const auto path = QFINDTESTDATA("fixtures/analytic/shaft-r15-qualification.step");
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    QByteArray source;
    auto p = pf::importStep(path, &source);
    const auto profile = pf::profileOf(p);
    QCOMPARE(profile.outer.size(), 2);
    QCOMPARE(profile.outer.first().diameter.nominal, 36.);
    QCOMPARE(profile.outer.first().length.nominal, 34.);
    QCOMPARE(profile.outer.first().shoulderRadius, 1.5);
    QCOMPARE(profile.outer.last().diameter.nominal, 54.);
    QCOMPARE(profile.total(), 70.);
    QVERIFY(p.n("stockDiameter") >= 54.);
    for (const auto controller : {"sinumerik840dsl", "axioma"})
    {
        p.set("controller", controller);
        const auto generated = pf::generate(p);
        QVERIFY2(generated.ok(), generated.errors.isEmpty() ? "No project" : qPrintable(generated.errors.first().message));
        const auto& job = *generated.project;
        QVERIFY(!job.analyticMachining);
        QCOMPARE(job.programs.size(), 2);
        int arcs = 0;
        for (const auto& program : job.programs)
        {
            QVERIFY(program.verification.ok);
            verifyStrokeRanges(program);
            const auto checked = pf::verify(program.text, p, program.setup);
            QVERIFY2(checked.ok, qPrintable(checked.errors.join(" / ")));
            QCOMPARE(checked.moves, program.verification.moves);
            for (qsizetype i = 0; i < checked.moves.size(); ++i)
            {
                const auto& m = checked.moves[i];
                if (!m.circle)
                    continue;
                QVERIFY(i > 0 && i + 1 < checked.moves.size());
                ++arcs;
                QCOMPARE(m.mode, "G2");
                QCOMPARE(m.circle->signedSweepRadians, -std::numbers::pi / 2);
                QCOMPARE(m.circle->z, -32.9);
                QCOMPARE(m.circle->r, 19.1);
                const auto& before = checked.moves[i - 1];
                const auto& after = checked.moves[i + 1];
                QCOMPARE(before.z, m.circle->z);
                QCOMPARE(before.mode, "G1");
                QCOMPARE(m.x, 38.2);
                QCOMPARE(after.z, m.z);
                QVERIFY(after.x > m.x && after.mode == "G1");
                QCOMPARE(before.x, arcs == 1 ? 36.4 : 36.);
                QCOMPARE(m.z, arcs == 1 ? -33.8 : -34.);
            }
            if (program.verification.moves.end() != std::ranges::find_if(program.verification.moves,
                    [](const auto& m) { return m.circle.has_value(); }))
            {
                const QString opcode = QString(controller) == "axioma" ? "G191 G02" : "G2";
                QVERIFY(program.text.contains(opcode + " X38.2 Z-34 I1.1 K0 F0.1"));
                for (const auto& corrupt : {" I1.2 K0 ", " I1.1 K1 ", " I-1.1 K0 ", " "})
                {
                    auto text = program.text;
                    text.replace(" I1.1 K0 ", corrupt);
                    QVERIFY(!pf::verify(text, p, program.setup).ok);
                }
                auto chord = program.text;
                chord.replace(opcode + " X38.2 Z-34 I1.1 K0", "G1 X38.2 Z-34");
                QVERIFY(!pf::verify(chord, p, program.setup).ok);
            }
        }
        QCOMPARE(arcs, 2);
        const auto cards = pf::cardDocument(job);
        int radiusLinks = 0;
        for (const auto& field : cards.bindings)
            if (field.key.endsWith(".shoulderRadius"))
            {
                QCOMPARE(field.sizeId, profile.outer.first().id + "/shoulderRadius");
                QCOMPARE(field.value, QString("1,5"));
                ++radiusLinks;
            }
        QCOMPARE(radiusLinks, 2);
        const auto operations = wordXml(pf::technologyCard(job));
        QVERIFY(operations.contains("R1,5"));
        // The entire finishing stroke (Z3 to Z-34) includes the quarter circle.
        QVERIFY(operations.contains(">37</w:t>"));
        QVERIFY(!operations.contains(">35,9</w:t>"));
        if (qEnvironmentVariableIsSet("PARAMFORGE_QA_DIR"))
            pf::exportProject(job, QDir(qEnvironmentVariable("PARAMFORGE_QA_DIR")).filePath(
                                   QStringLiteral("word-fillet-") + controller));
    }

    auto edited = profile;
    edited.outer.front().shoulderRadius = 2.25;
    p.set("turning", edited.json());
    const auto save = tmp.filePath("Вал.pfpart");
    auto saved = pf::profileDocument(p);
    QCOMPARE(saved.value("schema").toString(), QString("paramforge-turning-v2"));
    saved["schema"] = "paramforge-turning-v1";
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::decodeParameters(QJsonDocument(saved).toJson()));
    pf::writePartFile(save, {p, source});
    const auto reopened = pf::readPartFile(save);
    QCOMPARE(reopened.sourceStep, source);
    QCOMPARE(pf::profileOf(reopened.parameters).outer.first().shoulderRadius, 2.25);
    QVERIFY(pf::generate(reopened.parameters).ok());
    const auto copy = tmp.filePath("Изменённый вал.step");
    pf::exportStep(reopened.parameters, copy);
    QByteArray rebuilt;
    const auto reimport = pf::profileOf(pf::importStep(copy, &rebuilt));
    QVERIFY(rebuilt.contains("TOROIDAL_SURFACE("));
    QCOMPARE(reimport.outer.front().shoulderRadius, 2.25);
    QCOMPARE(reimport.outer.front().length.nominal, 34.);
    for (double unsupported : {.3, 9., 10.1})
    {
        edited.outer.first().shoulderRadius = unsupported;
        p.set("turning", edited.json());
        const auto rejected = pf::generate(p);
        QVERIFY(!rejected.ok() && !rejected.project && !rejected.errors.isEmpty());
    }
}

void CoreTests::translatedFilletedShaft()
{
    QByteArray bytes;
    const auto p = pf::importStep(QFINDTESTDATA("fixtures/analytic/shaft-r201-shifted.step"), &bytes);
    const auto profile = pf::profileOf(p);
    QCOMPARE(profile.outer.size(), 2);
    QCOMPARE(profile.outer.first().shoulderRadius, 2.01);
    QCOMPARE(profile.outer.first().length.nominal, 34.);
    QCOMPARE(profile.total(), 70.);
    const auto job = pf::generate(p);
    QVERIFY(job.ok());
    QVERIFY(job.project->programs.first().text.contains("X39.22 Z-34 I1.61 K0"));

    // Keep an actual sub-micron discrepancy distinct from projection noise.
    const auto input = pf::inspectAnalyticStepSource(bytes);
    QVERIFY(input.analyticProfile);
    const auto& original = *input.analyticProfile;
    auto modified = pf::compute::trialMeridianFilletRadius(original, original.outer()[1].id, 2.0101);
    QVERIFY(modified.profile);
    const auto precise = pf::buildAnalyticStepCopy(*modified.profile);
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    QFile part(tmp.filePath("R2.0101.step"));
    QVERIFY(part.open(QIODevice::WriteOnly));
    QCOMPARE(part.write(precise), precise.size());
    part.close();
    QVERIFY_THROWS_EXCEPTION(pf::StepGeometryError, pf::importStep(part.fileName(), &bytes));
}

void CoreTests::filletPassesAndSetups()
{
    const auto source = pf::importStep(QFINDTESTDATA("fixtures/analytic/shaft-r15-qualification.step"));
    for (const auto controller : {"sinumerik840dsl", "axioma"})
        for (const bool flip : {false, true})
            for (const auto radius : {.5, 1.5, 2.01, 8.75, 8.995})
                for (const bool finish : {false, true})
                {
                    auto p = source;
                    p.set("controller", controller);
                    auto profile = pf::profileOf(p);
                    const auto small = profile.outer.first().id;
                    profile.outer.first().shoulderRadius = radius;
                    if (flip)
                        profile.changeFirstEnd(p);
                    for (auto& cut : profile.cuts)
                        if (cut.surface == small)
                        {
                            cut.finishPass = finish;
                            if (finish)
                            {
                                auto edge = *profile.tool(cut.tool);
                                edge.id = cut.finishTool = "radius-tool";
                                edge.number = 7;
                                edge.noseRadius = .3;
                                profile.tools.append(edge);
                            }
                        }
                    p.set("turning", profile.json());
                    const auto job = pf::generate(p);
                    const auto context = QString("%1, R%2, flip %3, finish %4").arg(controller).arg(radius).arg(flip).arg(finish);
                    QVERIFY2(job.ok(), qPrintable(context + (job.errors.isEmpty() ? QString() : " " + job.errors.first().message)));
                    int finalArcs = 0;
                    for (const auto& program : job.project->programs)
                    {
                        QVERIFY(program.verification.ok);
                        verifyStrokeRanges(program);
                        const auto& moves = program.verification.moves;
                        for (qsizetype i = 1; i < moves.size(); ++i)
                        {
                            const auto& m = moves[i];
                            if (!m.circle || m.z != -34.)
                                continue;
                            ++finalArcs;
                            const double nose = finish ? .3 : .4;
                            QCOMPARE(m.tool, finish ? 7 : 1);
                            QCOMPARE(moves[i - 1].x, 36.);
                            QCOMPARE(moves[i - 1].z, -34. + radius - nose);
                            QCOMPARE(m.x, 36. + 2 * (radius - nose));
                            QVERIFY(i + 1 < moves.size());
                            const auto& wall = moves[i + 1];
                            QCOMPARE(wall.mode, "G1");
                            QCOMPARE(wall.z, -34.);
                            QCOMPARE(wall.x, 54.);
                        }
                    }
                    QCOMPARE(finalArcs, 1);
                }
}

void CoreTests::sphereWithBlendsIsNotAShoulder()
{
    const auto path = QFINDTESTDATA("fixtures/analytic/ball-blended.step");
    QVERIFY(!path.isEmpty());
    QByteArray previous("active source");
    try
    {
        (void)pf::importStep(path, &previous);
        QFAIL("The presence of a torus does not make a spherical shaft a supported shoulder.");
    }
    catch (const pf::StepGeometryError& error)
    {
        QVERIFY(QString::fromUtf8(error.what()).contains("Сферическая"));
        QVERIFY(!error.analyticProfile && !error.analyticPreview && !error.preview.isEmpty());
        QCOMPARE(previous, QByteArray("active source"));
    }
    catch (const std::exception& error)
    {
        QFAIL(error.what());
    }
}
