#include <QCryptographicHash>
#include <QSaveFile>
#include <array>

void UiTests::finalBaselineTabsCapture()
{
    const auto requested = qEnvironmentVariable("PARAMFORGE_FINAL_CAPTURE");
    const auto rootFile = QFINDTESTDATA("../CMakeLists.txt");
    QVERIFY(!rootFile.isEmpty());
    const QDir root = QFileInfo(rootFile).dir();
    const auto location = requested.isEmpty() ? QString{} : QFileInfo(requested).canonicalFilePath();
    if (!requested.isEmpty())
    {
        QVERIFY(!location.isEmpty() && QFileInfo(location).isDir());
        QVERIFY(location.startsWith(root.canonicalPath() + '/', Qt::CaseInsensitive));
    }
    const QDir capture(location);
    const std::array<QString, 4> fileNames{"01-part.png", "02-process.png", "03-code-trajectory.png", "04-docs.png"};
    if (!requested.isEmpty())
        for (const auto& name : fileNames)
            QVERIFY2(!capture.exists(name), "Refuse to replace an existing capture; select a new empty scratch folder.");

    // Isolate the ordinary recent-file and preference writes from other test
    // runs as well as from the installed application. No real desktop action.
    const auto previousPreferenceFile = QSettings().fileName();
    const auto previousSettingsPath = QFileInfo(QFileInfo(previousPreferenceFile).absolutePath()).absolutePath();
    std::optional<QTemporaryDir> sandbox;
    const auto restoreSettings = qScopeGuard([&] {
        if (sandbox)
            QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, previousSettingsPath);
    });
    if (!requested.isEmpty())
    {
        sandbox.emplace(capture.filePath(".final-tab-settings-XXXXXX"));
        QVERIFY(sandbox->isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, sandbox->path());
        QSettings().setValue("appearance/theme", "light");
    }
    pf::ui::applyTheme("light");

    // Genuine supported Part UI: no arc demo, constructed project, cached
    // program assignment, redraw overlays or altered app widgets/palette.
    const auto fixture = root.filePath(QStringLiteral("Модели/Втулка с расточкой 28 мм.step"));
    QFile source(fixture);
    QVERIFY(source.open(QIODevice::ReadOnly));
    const auto digest = QCryptographicHash::hash(source.readAll(), QCryptographicHash::Sha256).toHex();
    QCOMPARE(digest, QByteArray("62fce92ed89c2b9ea7cf1c697ecb39d0a436d0fdb910c10a1bbcce81bca55fb4"));
    source.close();
    pf::ui::Window w;
    w.setAttribute(Qt::WA_DontShowOnScreen);
    w.setAttribute(Qt::WA_ShowWithoutActivating);
    w.resize(1600, 1000);
    w.show();
    QVERIFY(w.openProject(fixture));
    w.setController(QStringLiteral("sinumerik840dsl"));
    QTRY_VERIFY_WITH_TIMEOUT(w.isReady(), 10000);
    QVERIFY(w.testAttribute(Qt::WA_DontShowOnScreen));
    QVERIFY(pf::hasProfile(w.parameters()));
    QCOMPARE(pf::profileOf(w.parameters()).total(), 116.);
    QCOMPARE(w.pageButtons.size(), 4);
    const std::array<QString, 4> headings{QStringLiteral("Деталь"), QStringLiteral("Технология"),
                                         QStringLiteral("Код и траектория"), QStringLiteral("Документация")};
    for (int i = 0; i < 4; ++i)
    {
        QVERIFY(w.pageButtons[i]->isVisible());
        QCOMPARE(w.pageButtons[i]->text(), headings[static_cast<std::size_t>(i)]);
    }
    const auto snapshot = *w.currentProject();
    QVERIFY(!snapshot.id.isEmpty() && !snapshot.ncRevision.isEmpty());
    QCOMPARE(snapshot.parameters.s("controller"), QStringLiteral("sinumerik840dsl"));
    QCOMPARE(snapshot.programs.size(), 2);
    QCOMPARE(snapshot.programs[0].setupId, QStringLiteral("010"));
    QCOMPARE(snapshot.programs[1].setupId, QStringLiteral("020"));
    for (const auto& program : snapshot.programs)
    {
        QVERIFY(!program.text.isEmpty() && program.verification.ok);
        const auto verified = pf::verify(program.text, snapshot.parameters, program.setup);
        QVERIFY2(verified.ok, qPrintable(verified.errors.join('\n')));
    }
    const auto stable = [&] {
        return w.isReady() && w.currentProject() && *w.currentProject() == snapshot &&
               w.parameters().s("controller") == QStringLiteral("sinumerik840dsl");
    };

    std::array<QPixmap, 4> pictures;
    const auto grab = [&](std::size_t index) {
        QApplication::processEvents();
        pictures[index] = w.grab();
    };
    auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
    QVERIFY(part);
    QTRY_VERIFY(part->isVisible() && atNavigationSection(w, 0, 0));
    auto* drawing = part->findChild<pf::ui::ProfileSection*>();
    QVERIFY(drawing && drawing->isVisible() && stable());
    grab(0);

    auto* machining = w.findChild<QToolButton*>("section_1_2");
    auto* process = w.findChild<pf::ui::ProfileView*>("profileTechnology");
    QVERIFY(machining && process && machining->isVisible());
    machining->click();
    QTRY_VERIFY(process->isVisible() && atNavigationSection(w, 1, 2));
    auto* surfaces = process->findChild<QListWidget*>("profileSurfaces");
    QVERIFY(surfaces && surfaces->isVisible() && surfaces->count() > 0 && stable());
    grab(1);

    w.pageButtons[2]->click();
    auto* inspection = w.inspection;
    QTRY_VERIFY(inspection->isVisible() && atNavigationSection(w, 2, 0));
    auto* fit = inspection->findChild<QToolButton*>("fitTrajectory");
    QVERIFY(inspection->code->isVisible() && inspection->trajectory->isVisible() && fit && fit->isVisible());
    const auto& front = snapshot.programs.first();
    const auto step = std::find_if(front.transitions.begin(), front.transitions.end(), [](const pf::Transition& item) {
        return item.kind == "outer" && item.finishing && !item.blocks.isEmpty();
    });
    QVERIFY(step != front.transitions.end());
    const auto& moves = front.verification.moves;
    const auto frame = std::find_if(moves.begin(), moves.end(), [&](const pf::ParsedMove& item) {
        return item.mode == "G1" && step->blocks.contains(item.line);
    });
    QVERIFY(frame != moves.end());
    inspection->selectSurface(front.setupId, step->surface, frame->line);
    fit->click();
    QTRY_COMPARE(inspection->code->textCursor().blockNumber() + 1, frame->physicalLine);
    QCOMPARE(inspection->selectedTransitions(), QSet<QString>{step->id});
    QCOMPARE(inspection->code->toPlainText(), QString(front.text).replace("\r\n", "\n"));
    QVERIFY(atNavigationSection(w, 2, 0) && stable());
    grab(2);

    auto* route = w.findChild<QToolButton*>("section_3_0");
    auto* table = w.findChild<QTableWidget*>("cardRows");
    QVERIFY(route && table && route->isVisible());
    route->click();
    QTRY_VERIFY(table->isVisible() && atNavigationSection(w, 3, 0));
    const auto docs = pf::cardDocument(snapshot);
    int rows = 0;
    for (const auto& row : docs.rows)
    {
        if (row.card != QStringLiteral("МК"))
            continue;
        QVERIFY(rows < table->rowCount() && table->item(rows, 0) && table->item(rows, 1));
        QCOMPARE(table->item(rows, 0)->data(Qt::UserRole).toString(), row.key);
        QCOMPARE(table->item(rows, 1)->text(), row.text);
        ++rows;
    }
    QVERIFY(rows > 0 && stable());
    QCOMPARE(table->rowCount(), rows);
    grab(3);

    // Do not produce a partially validated set. Save only unmodified native
    // widget renders after every actual page confirms the same ready snapshot.
    for (std::size_t i = 0; i < pictures.size(); ++i)
    {
        QVERIFY(!pictures[i].isNull() && pictures[i].deviceIndependentSize().toSize() == w.size());
        if (i > 0)
            QVERIFY(pictures[i].toImage() != pictures[i - 1].toImage());
    }
    if (!requested.isEmpty())
        for (std::size_t i = 0; i < pictures.size(); ++i)
        {
            QSaveFile file(capture.filePath(fileNames[i]));
            file.setDirectWriteFallback(false);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(pictures[i].save(&file, "PNG"));
            QVERIFY(file.commit());
        }
    qInfo().noquote() << "Final tabs: supported linear STEP" << digest << "controller" << snapshot.parameters.s("controller")
                      << "NC revision" << snapshot.ncRevision;
}
