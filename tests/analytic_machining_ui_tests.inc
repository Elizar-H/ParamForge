// Real STEP via the desktop drop handler; the technology input is typed into
// the same form a technologist sees. Geometry/NC assertions are literals or
// calculations from the documented STEP section in the fixture README, never
// from the production planner or its decoded result.
#include <QCryptographicHash>
#include <QTabBar>
#include <QTabWidget>
#include <numbers>

namespace
{
QByteArray arcUiBytes(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QTextBlock arcUiBlock(QPlainTextEdit* code, const QString& body)
{
    const QRegularExpression expected("^N[0-9]+ " + QRegularExpression::escape(body) + "$");
    for (auto block = code->document()->begin(); block.isValid(); block = block.next())
        if (expected.match(block.text()).hasMatch())
            return block;
    return {};
}

int arcUiCircularCount(const QString& code)
{
    static const QRegularExpression circular(R"((?:^|\n)N[0-9]+ (?:G191 )?G0?[23](?: |$))");
    auto it = circular.globalMatch(code);
    int count = 0;
    while (it.hasNext())
    {
        it.next();
        ++count;
    }
    return count;
}

bool arcUiField(QDialog* form, const QString& key, const QString& value)
{
    auto* entry = form->findChild<QLineEdit*>(key);
    if (!entry || !entry->isVisible() || !entry->isEnabled())
    {
        qWarning() << "Missing visible arc setup input" << key;
        return false;
    }
    for (auto* parent = entry->parentWidget(); parent && parent != form; parent = parent->parentWidget())
        if (auto* scroll = qobject_cast<QScrollArea*>(parent))
            scroll->ensureWidgetVisible(entry);
    QTest::mouseClick(entry, Qt::LeftButton);
    QTest::keyClick(entry, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClicks(entry, value);
    if (entry->text() != value)
    {
        qWarning() << "Arc setup input did not accept" << key << value << entry->text();
        return false;
    }
    return true;
}

void arcUiController(QComboBox* choice, const QString& key)
{
    QVERIFY(choice && choice->isVisible() && choice->isEnabled());
    const int row = choice->findData(key);
    QVERIFY(row >= 0);
    if (choice->currentIndex() == row)
        return;
    // Both controllers are reachable by ordinary keyboard selection. A
    // synthetic click delivered to the Qt popup viewport can leave its
    // separate native press/release grab active on the nonforeground screen.
    QVERIFY(row == 0 || row == choice->count() - 1);
    choice->setFocus(Qt::TabFocusReason);
    QTRY_VERIFY(choice->hasFocus());
    QTest::keyClick(choice, row == 0 ? Qt::Key_Home : Qt::Key_End);
    QTRY_COMPARE(choice->currentData().toString(), key);
}

bool arcUiDrop(pf::ui::Window& w, const QString& path)
{
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    const auto dropPoint = w.rect().center();
    QDragEnterEvent enter(QPointF(dropPoint), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(w.windowHandle(), &enter);
    if (!enter.isAccepted())
        return false;
    QDropEvent drop(QPointF(dropPoint), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(w.windowHandle(), &drop);
    return drop.isAccepted() && drop.dropAction() == Qt::CopyAction;
}

void arcUiTab(QTabWidget* tabs, int page)
{
    QVERIFY(tabs && tabs->tabBar()->isVisible());
    QTest::mouseClick(tabs->tabBar(), Qt::LeftButton, Qt::NoModifier, tabs->tabBar()->tabRect(page).center());
    QCOMPARE(tabs->currentIndex(), page);
}
} // namespace

void UiTests::editedBoreRadiusInWindow()
{
    const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
    QByteArray source;
    auto p = pf::importStep(root.filePath("Модели/Расточка/Полый вал 118 с внутренней дугой R25.step"), &source);
    auto shape = pf::profileOf(p);
    shape.outer.first().diameter.nominal = 73.;
    shape.inner.last().diameter.nominal = 46.;
    p.set("turning", shape.json());
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto file = tmp.filePath("Радиус.pfpart");
    pf::writePartFile(file, {p, source});

    pf::ui::Window w;
    QVERIFY(showActive(w, false, TestLayout::Wide));
    QVERIFY(w.openProject(file));
    QTRY_VERIFY(w.isReady() && w.currentProject());
    auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
    QVERIFY(part);
    auto* panel = part->dimensionPanel();
    auto* sheet = part->findChild<pf::ui::ProfileSection*>();
    const auto key = shape.inner.first().id + "/boreArc";
    QVERIFY(sheet && sheet->isVisible() && panel && panel->row(key));
    const auto before = w.currentProject()->programs.first().text;
    sheet->grab();
    const auto label = sheet->dimensionBounds(key, false);
    QVERIFY(!label.isEmpty());
    QTest::mouseClick(sheet, Qt::LeftButton, Qt::NoModifier, label.center().toPoint());
    QTRY_VERIFY(panel->editingRow() == panel->row(key) && panel->editor());
    auto* input = panel->editor()->nominal;
    input->selectAll();
    QTest::keyClicks(input, "34");
    QTest::keyClick(input, Qt::Key_Return);
    const auto displays = [&](double r)
    {
        if (!w.isReady() || !w.currentProject() || !w.exportButton->isEnabled() ||
            pf::profileOf(w.parameters()).inner.first().boreArc.radius != r ||
            panel->row(key)->dimensionValue->text() != QString::number(r))
            return false;
        sheet->grab();
        const auto bounds = sheet->dimensionBounds(key, false);
        return !bounds.isEmpty() && QRectF(sheet->rect()).contains(bounds);
    };
    QTRY_VERIFY(displays(34.));
    const auto after = w.currentProject()->programs.first().text;
    QVERIFY(after != before);
    screenshot(w, "shaft-edited-r34");
    QTest::keyClick(w.windowHandle(), Qt::Key_Z, Qt::ControlModifier);
    QTRY_VERIFY(displays(25.));
    QCOMPARE(w.currentProject()->programs.first().text, before);
    QTest::keyClick(w.windowHandle(), Qt::Key_Y, Qt::ControlModifier);
    QTRY_VERIFY(displays(34.));
    QCOMPARE(w.currentProject()->programs.first().text, after);

    w.selectMachiningSection(2);
    auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
    QVERIFY(tech);
    auto* tools = tech->findChild<QTableWidget*>("profileToolLibrary");
    auto* drawing = tech->findChild<pf::ui::ProfileSection*>("profileSection");
    auto* model = tech->findChild<pf::ui::Part3D*>("profile3D");
    QVERIFY(tools && drawing && model);
    clickProjectTool(tools, "boring");
    QTRY_VERIFY(drawing->isVisible());
    const auto arc = pf::compute::boreArcGeometry(pf::geometry_detail::axialProfile(pf::profileOf(w.parameters())), false);
    QVERIFY(arc && arc->centerR < 0);
    const auto image = drawing->grab().toImage();
    for (int side : {-1, 1})
    {
        const auto at = drawing->projectPoint(-arc->centerDepth, side * arc->peak()) * image.devicePixelRatio();
        QVERIFY(hasAccent(image.copy(QRect(at.toPoint() - QPoint(2, 2), QSize(5, 5)))));
    }
    tech->findChild<QToolButton*>("processProfileview3D")->click();
    QTRY_VERIFY(model->isVisible() && model->isValid());
    tech->findChild<QAction*>("processProfilemodelSection")->setChecked(true);
    model->resetView();
    QVERIFY(highlightedSurfacePixels(model) > 0);
    const auto point = model->setupProjection().map(QPointF(-arc->centerDepth, 14.));
    QTRY_COMPARE(model->surfaceAt(point), shape.inner.first().id);
    screenshot(w, "shaft-edited-r34-boring-3d");
}

void UiTests::toolStageSummary_data()
{
    QTest::addColumn<bool>("split");
    QTest::newRow("shared") << false;
    QTest::newRow("separate") << true;
}

void UiTests::toolStageSummary()
{
    QFETCH(bool, split);
    const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
    QByteArray source;
    auto p = pf::importStep(root.filePath("Модели/Расточка/Вал 118 с глухой расточкой 64 и дугой R25.step"), &source);
    auto shape = pf::profileOf(p);
    if (split)
    {
        auto extra = *shape.tool("outside");
        extra.id = "finish-test";
        extra.number = 5;
        shape.tools.append(extra);
        for (auto& cut : shape.cuts)
        {
            if (cut.surface == "od1" || cut.surface == "od2")
                cut.finishTool = extra.id;
            if (cut.surface == "od2")
                cut.finishPass = false;
        }
        p.set("turning", shape.json());
    }
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const auto file = tmp.filePath("Назначения.pfpart");
    pf::writePartFile(file, {p, source});

    pf::ui::Window w;
    QVERIFY(showActive(w, false, TestLayout::Wide));
    QVERIFY(w.openProject(file));
    QTRY_VERIFY(w.isReady() && w.currentProject());
    w.selectMachiningSection(2);
    auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
    QVERIFY(tech);
    auto* tools = tech->findChild<QTableWidget*>("profileToolLibrary");
    auto* uses = tech->findChild<QTableWidget*>("toolSurfaces");
    auto* sheet = tech->findChild<pf::ui::ProfileSection*>("profileSection");
    QVERIFY(tools && uses && sheet);
    clickProjectTool(tools, "outside");
    QTRY_VERIFY(uses->isVisible() && sheet->isVisible());
    QTRY_COMPARE(uses->rowCount(), 7);
    QTRY_COMPARE(uses->horizontalScrollBar()->maximum(), 0);
    auto links = [&](const QString& id)
    {
        auto* cell = uses->cellWidget(toolRow(uses, id), 4);
        return cell ? cell->findChildren<QToolButton*>("toolProgramFrame") : QList<QToolButton*>{};
    };
    QTRY_COMPARE(links("od1").size(), split ? 1 : 2);
    const auto wellPlaced = [&](QToolButton* button, bool finishing)
    {
        const auto bounds = button->geometry();
        const auto cell = button->parentWidget()->rect();
        return cell.contains(bounds) && (bounds.center().x() > cell.center().x()) == finishing &&
               button->width() >= button->sizeHint().width();
    };
    for (int i = 0; i < uses->rowCount(); ++i)
    {
        const auto id = uses->item(i, 0)->data(Qt::UserRole).toString();
        const bool both = !split || (id != "od1" && id != "od2");
        QTRY_COMPARE(links(id).size(), both ? 2 : 1);
        // Resizing or completing the calculation can replace a cell widget.
        const auto aligned = [&]
        {
            const auto group = links(id);
            return group.size() == (both ? 2 : 1) && wellPlaced(group.first(), false) &&
                   (!both || (wellPlaced(group.last(), true) &&
                              group.first()->geometry().center().y() == group.last()->geometry().center().y()));
        };
        QTRY_VERIFY2(aligned(), qPrintable(id));
        const auto stages = links(id);
        QCOMPARE(stages.first()->text(), QString("Черновой"));
        if (both)
            QCOMPARE(stages.last()->text(), QString("Чистовой"));
        for (auto* button : stages)
            QCOMPARE(bool(button->menu()), id == "od1" || id == "od7");
    }

    // One envelope across the grooves is cut once in 020. All three rows
    // must lead to that very block even when one has a chamfer as well.
    int shared = 0;
    QString frame, transition;
    for (const auto& program : w.currentProject()->programs)
        for (const auto& t : program.transitions)
            if (t.covers("od5") && !t.finishing && !t.endChamfer)
            {
                ++shared;
                QVERIFY(t.covers("od3") && t.covers("od7") && !t.covers("od4"));
                QCOMPARE(t.sharedSurfaces.size(), 2);
                frame = "N" + QString::number(t.blocks.first());
                transition = t.id;
            }
    QCOMPARE(shared, 1);
    for (const auto id : {"od3", "od5", "od7"})
        QVERIFY(links(id).first()->toolTip().contains(transition) && links(id).first()->toolTip().contains(frame));

    const auto marked = [&](const QImage& image, double z, double r)
    {
        const auto at = (sheet->projectPoint(z, r) * image.devicePixelRatio()).toPoint();
        return hasAccent(image.copy(QRect(at - QPoint(1, 1), QSize(3, 3))));
    };
    // A groove wall can be just four pixels tall at 100%. Sample the
    // middle scanline so the adjacent cylinder cannot color the result.
    const auto wallMarked = [&](const QImage& image, double z, int side)
    {
        const auto middle = sheet->projectPoint(z, side * 32.) * image.devicePixelRatio();
        return hasAccent(image.copy(QRect(qRound(middle.x()) - 2, qFloor(middle.y()), 5, 1)));
    };
    const auto checkOutside = [&](bool frontOnly)
    {
        const auto image = sheet->grab().toImage();
        for (int side : {-1, 1})
        {
            QVERIFY(marked(image, -.75, side * 35.25));
            QVERIFY(marked(image, -21, side * 36));
            QVERIFY(marked(image, -42, side * 39.5));
            QCOMPARE(marked(image, -117.25, side * 32.25), !frontOnly);
            QCOMPARE(marked(image, -58, side * 37), !frontOnly);
            for (double z : {-65., -69., -107., -111.})
                QVERIFY(!wallMarked(image, z, side));
        }
    };
    checkOutside(false);
    if (!split)
    {
        screenshot(w, "blind-stage-summary");
        auto* rough = links("od5").first();
        QTest::mouseClick(rough, Qt::LeftButton);
        QTRY_VERIFY(w.inspection->code->isVisible());
        QTRY_VERIFY(w.inspection->code->textCursor().block().text().startsWith(frame + " "));
        QCOMPARE(w.inspection->selectedTransitions(), QSet<QString>{transition});
        w.selectMachiningSection(2);
        QTRY_COMPARE(uses->currentRow(), toolRow(uses, "od5"));
        clickProjectTool(tools, "grooving");
        QTRY_COMPARE(uses->rowCount(), 2);
        const auto grooves = sheet->grab().toImage();
        for (int side : {-1, 1})
        {
            for (double z : {-65., -69., -107., -111.})
                QVERIFY(wallMarked(grooves, z, side));
            QVERIFY(marked(grooves, -67, side * 31));
            QVERIFY(!marked(grooves, -88, side * 33));
        }
        screenshot(w, "blind-stage-grooves");

        w.selectMachiningSection(3);
        auto* list = tech->findChild<QListWidget*>("profileSurfaces");
        auto* passes = tech->findChild<QTableWidget*>("cutPreviewPass");
        QVERIFY(list && passes);
        for (const auto* id : {"od7", "od5", "od3"})
        {
            tech->selectCut(id);
            QTRY_VERIFY(list->currentItem() && list->currentItem()->data(Qt::UserRole).toString() == id);
            QVERIFY(list->currentItem()->toolTip().contains(transition));
            int expected = 0;
            for (const auto& t : w.currentProject()->programs.last().transitions)
                if (t.covers(id))
                    expected += t.passCount();
            QTRY_COMPARE(passes->rowCount(), expected + 1);
            int matching = 0;
            for (int i = 1; i < passes->rowCount(); ++i)
            {
                QCOMPARE(passes->item(i, 0)->data(Qt::UserRole + 2).toString(), QString::fromLatin1(id));
                matching += passes->item(i, 4)->text().startsWith(frame + "–");
            }
            QCOMPARE(matching, 1);
        }
        return;
    }
    screenshot(w, "blind-stage-rough");
    clickProjectTool(tools, "finish-test");
    QTRY_COMPARE(uses->rowCount(), 1);
    QCOMPARE(toolRow(uses, "od2"), -1);
    QTRY_COMPARE(links("od1").size(), 1);
    QCOMPARE(links("od1").first()->text(), QString("Чистовой"));
    QVERIFY(links("od1").first()->menu());
    QTRY_VERIFY(links("od1").size() == 1 && wellPlaced(links("od1").first(), true));
    checkOutside(true);
    screenshot(w, "blind-stage-finish");

    // A calculation failure invalidates the block numbers, not the assignments.
    auto* number = tech->findChild<QDoubleSpinBox*>("profileToolNo");
    QVERIFY(number);
    number->setValue(2);
    QTRY_VERIFY(!w.isReady() && !w.currentProject());
    QTRY_VERIFY(links("od1").isEmpty());
    auto* cell = uses->cellWidget(toolRow(uses, "od1"), 4);
    QVERIFY(cell);
    const auto pending = cell->findChildren<QLabel*>("toolAssignedStage");
    QCOMPARE(pending.size(), 1);
    QCOMPARE(pending.first()->text(), QString("Чистовой"));
    QVERIFY(!pending.first()->isEnabled());
    checkOutside(true);
    number->setValue(5);
    QTRY_VERIFY(w.isReady() && w.currentProject());
    QTRY_COMPARE(links("od1").size(), 1);
    QCOMPARE(links("od1").first()->text(), QString("Чистовой"));
}

void UiTests::hollowShaftFromStep_data()
{
    QTest::addColumn<QString>("file");
    QTest::addColumn<bool>("blind");
    QTest::newRow("hollow") << QStringLiteral("Полый вал 118 с внутренней дугой R25.step") << false;
    QTest::newRow("blind") << QStringLiteral("Вал 118 с глухой расточкой 64 и дугой R25.step") << true;
}

void UiTests::hollowShaftFromStep()
{
    QFETCH(QString, file);
    QFETCH(bool, blind);
    const auto sample = QString::fromLatin1(QTest::currentDataTag());
    const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
    const auto source = root.filePath("Модели/Расточка/" + file);
    pf::ui::Window w;
    QVERIFY(showActive(w, false, TestLayout::Wide));
    QVERIFY(arcUiDrop(w, source));
    QTRY_VERIFY_WITH_TIMEOUT(w.isReady() && w.windowTitle().contains(QFileInfo(file).completeBaseName()), 10000);
    QVERIFY(!QApplication::activeModalWidget());
    QVERIFY(w.exportButton->isEnabled() && !w.currentProject()->analyticMachining);
    auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
    QVERIFY(part && part->isVisible());
    auto* panel = part->dimensionPanel();
    auto* sheet = part->findChild<pf::ui::ProfileSection*>();
    const auto profile = pf::profileOf(w.parameters());
    QVERIFY(sheet && sheet->isVisible() && panel && !profile.inner.isEmpty());
    const auto prefix = profile.inner.first().id;
    const auto key = prefix + "/boreArc";
    const auto axial = prefix + "/boreArcAxial";
    QVERIFY(panel->row(key) && panel->row(axial));
    QCOMPARE(panel->row(key)->dimensionValue->text(), "25");
    QCOMPARE(panel->row(axial)->dimensionValue->text(), "22");
    QCOMPARE(profile.blind.has_value(), blind);
    QCOMPARE(profile.boreDepth(), blind ? 64. : 118.);
    screenshot(w, sample + "-dimensions");
    for (const auto& k : {key, axial})
    {
        const auto bounds = sheet->dimensionBounds(k, false);
        QVERIFY2(!bounds.isEmpty() && QRectF(sheet->rect()).contains(bounds), qPrintable(k));
        QTest::mouseClick(sheet, Qt::LeftButton, Qt::NoModifier, bounds.center().toPoint());
        QTRY_VERIFY(panel->editingRow() == panel->row(k) && panel->editor());
        auto* input = panel->editor()->nominal;
        input->selectAll();
        QTest::keyClicks(input, k == key ? "5" : "36");
        QTRY_VERIFY(!w.isReady() && !w.currentProject());
        QTemporaryDir invalid;
        QVERIFY(invalid.isValid() && !w.exportTo(invalid.path()));
        QVERIFY(QDir(invalid.path()).isEmpty());
        QTest::keyClick(input, Qt::Key_Escape);
        QTRY_VERIFY(w.isReady() && w.currentProject() && w.exportButton->isEnabled());
        QCOMPARE(pf::profileOf(w.parameters()).inner.first().boreArc.radius, 25.);
        QCOMPARE(pf::profileOf(w.parameters()).inner.first().boreArc.axial, 22.);
    }
    auto* solid = part->findChild<QToolButton*>("profileview3D");
    auto* model = part->findChild<pf::ui::Part3D*>("profile3D");
    QVERIFY(solid && model);
    QTest::mouseClick(solid, Qt::LeftButton);
    QTRY_VERIFY(model->isVisible() && model->isValid());
    auto* section = part->findChild<QAction*>("profilemodelSection");
    QVERIFY(section);
    section->setChecked(true);
    model->resetView();
    QVERIFY(!model->grabFramebuffer().isNull());
    screenshot(w, sample + "-solid");
    const auto point = model->setupProjection().map(QPointF(-15., 14.));
    QTRY_COMPARE(model->surfaceAt(point), key);
    QTest::mouseClick(model, Qt::LeftButton, Qt::NoModifier, point.toPoint());
    QTRY_VERIFY(panel->editingRow() == panel->row(key));
    w.selectMachiningSection(1);
    auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
    QVERIFY(tech);
    auto* stock = tech->findChild<QComboBox*>("profileStockType");
    auto* firstLeft = tech->findChild<QToolButton*>("firstEndLeft");
    auto* fixture = tech->findChild<pf::ui::ProfileSection*>();
    auto* preview = tech->findChild<pf::ui::SetupSelector*>("fixturePreview");
    QVERIFY(stock && firstLeft && fixture && preview);
    QCOMPARE(stock->isEnabled(), !blind);
    QCOMPARE(firstLeft->isEnabled(), !blind);
    if (blind)
    {
        firstLeft->click();
        Q_EMIT fixture->firstEndPicked(true);
        QVERIFY(w.isReady() && !pf::profileOf(w.parameters()).firstEndLeft);
    }
    preview->button(1)->click();
    QTRY_VERIFY(fixture->isVisible());
    screenshot(w, sample + "-back");
    const auto& job = *w.currentProject();
    const auto& backSetup = job.programs.last().setup;
    QVERIFY(backSetup.flipped);
    QImage rear(1400, 960, QImage::Format_RGB32);
    rear.fill(pf::ui::paper());
    QPainter rearPainter(&rear);
    const auto view = pf::ui::drawSetup(rearPainter, rear.rect(), job.parameters, backSetup);
    rearPainter.end();
    // The rear facing allowance closes the whole section only on the blind example.
    const auto band = view.map(job.parameters.n("trimAllowance") / 2., 12.).toPoint();
    QCOMPARE(rear.pixelColor(band), blind ? pf::ui::selection() : pf::ui::paper());
    w.selectMachiningSection(0);
    auto* code = w.inspection->code;
    auto* path = w.inspection->trajectory;
    QTRY_VERIFY(code->isVisible() && path->isVisible());
    arcUiController(w.controller, QStringLiteral("sinumerik840dsl"));
    QTRY_VERIFY(w.isReady() && w.parameters().s("controller") == "sinumerik840dsl");
    QTRY_VERIFY(code->toPlainText().contains("G3 X48.16 Z-30.16"));
    QVERIFY(code->toPlainText().contains(blind ? "G1 X0 Z-77.52 " : "G1 X0 Z-133.52 "));
    QCOMPARE(code->toPlainText().contains("G1 X48 Z-64 "), blind);
    const auto arc = arcUiBlock(code, "G3 X48.16 Z-30.16 I-23.616 K-6.888 F0.1");
    QVERIFY(arc.isValid());
    code->verticalScrollBar()->setValue(arc.blockNumber());
    const auto row = code->cursorRect(QTextCursor(arc)).intersected(code->viewport()->rect());
    QVERIFY(!row.isEmpty());
    QTest::mouseClick(code->viewport(), Qt::LeftButton, Qt::NoModifier, row.center() + QPoint(4, 0));
    QTRY_VERIFY(code->accessibleDescription().contains("G3   Дуга"));
    QVERIFY(path->hasContactPath());
    const auto frame = arc.text().section(' ', 0, 0).mid(1).toInt();
    for (const bool tip : {false, true})
    {
        path->showProgrammedTip(tip);
        path->fitSelection();
        QApplication::processEvents();
        QVERIFY(path->toolMarkerHint(frame).contains("зазор до державки"));
        const auto crown = path->projectPoint(tip ? -15.4 : -15., 29.);
        screenshot(w, sample + (tip ? "-tip" : "-contact"));
        QSignalSpy hit(path, &pf::ui::TrajectoryCanvas::blockClicked);
        QTest::mouseClick(path, Qt::LeftButton, Qt::NoModifier, crown.toPoint());
        QTRY_VERIFY(!hit.isEmpty());
        QCOMPARE(hit.last().first().toInt(), frame);
    }
}

void UiTests::automaticFilletFromStep()
{
    const auto source = QFINDTESTDATA("fixtures/analytic/shaft-r15-qualification.step");
    const auto original = arcUiBytes(source);
    QVERIFY(!original.isEmpty());
    pf::ui::Window w;
    QVERIFY(showActive(w, false, TestLayout::Wide));
    QVERIFY(arcUiDrop(w, source));
    QTRY_VERIFY_WITH_TIMEOUT(w.isReady() && w.windowTitle().contains("shaft-r15-qualification"), 10000);
    QVERIFY(!w.currentProject()->analyticMachining && w.exportButton->isEnabled());
    QVERIFY(!QApplication::activeModalWidget());
    QVERIFY(!w.findChild<QAbstractButton*>("arcMachiningSetup"));
    QVERIFY(!w.findChild<QToolButton*>("section_0_1"));
    auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
    QVERIFY(part && part->isVisible());
    auto* sheet = part->findChild<pf::ui::ProfileSection*>();
    auto* panel = part->dimensionPanel();
    QVERIFY(sheet && sheet->isVisible() && panel);
    const auto key = pf::profileOf(w.parameters()).outer.first().id + "/shoulderRadius";
    auto* radius = panel->row(key);
    QVERIFY(radius && panel->rows().size() == 6);
    QCOMPARE(panel->rows().at(3), radius);
    QCOMPARE(radius->dimensionValue->text(), QString("1,5"));
    QTRY_VERIFY(!sheet->dimensionBounds(key, false).isEmpty());
    QTest::mouseClick(sheet, Qt::LeftButton, Qt::NoModifier, sheet->dimensionBounds(key, false).center().toPoint());
    QTRY_VERIFY(panel->editingRow() == radius && panel->editor());
    QVERIFY(panel->isVisible() && !panel->editor()->toleranceToggle->isVisible());
    screenshot(w, "automatic-fillet-dimensions");
    auto* input = panel->editor()->nominal;
    input->selectAll();
    QTest::keyClicks(input, "99");
    QTemporaryDir invalid;
    QVERIFY(invalid.isValid());
    QTRY_VERIFY(!w.isReady() && !w.currentProject());
    QVERIFY(!w.exportTo(invalid.path()));
    QVERIFY(QDir(invalid.path()).isEmpty());
    QCOMPARE(radius->dimensionValue->text(), QString("99"));
    QTest::keyClick(input, Qt::Key_Escape);
    QTRY_VERIFY(w.isReady() && w.exportButton->isEnabled());
    QCOMPARE(pf::profileOf(w.parameters()).outer.first().shoulderRadius, 1.5);
    part->focusSize(key, false);
    QVERIFY(panel->editor());
    input = panel->editor()->nominal;
    input->selectAll();
    QTest::keyClicks(input, "2,25");
    QTest::keyClick(input, Qt::Key_Return);
    const auto readRadius = [&] { return pf::profileOf(w.parameters()).outer.first().shoulderRadius; };
    QTRY_COMPARE(readRadius(), 2.25);
    QTRY_VERIFY(w.isReady());
    QVERIFY(w.currentProject()->programs.first().text.contains(" I1.85 K0 "));
    QTest::keyClick(&w, Qt::Key_Z, Qt::ControlModifier);
    QTRY_COMPARE(readRadius(), 1.5);
    QTRY_VERIFY(w.isReady());
    auto* solid = part->findChild<QToolButton*>("profileview3D");
    auto* model = part->findChild<pf::ui::Part3D*>("profile3D");
    QVERIFY(solid && model);
    QTest::mouseClick(solid, Qt::LeftButton);
    QTRY_VERIFY(model->isVisible());
    QTRY_VERIFY(model->surfaceAt(model->setupProjection().map(QPointF(-33.25, 0.))) == key);
    QTest::mouseClick(model, Qt::LeftButton, Qt::NoModifier, model->setupProjection().map(QPointF(-33.25, 0.)).toPoint());
    QTRY_VERIFY(panel->editingRow() == radius && panel->editor());
    screenshot(w, "automatic-fillet-solid");
    w.selectMachiningSection(0);
    auto* code = w.inspection->code;
    auto* path = w.inspection->trajectory;
    QTRY_VERIFY(code->isVisible() && path->isVisible());
    for (const auto& controller : {QStringLiteral("axioma"), QStringLiteral("sinumerik840dsl")})
    {
        arcUiController(w.controller, controller);
        QTRY_VERIFY(w.isReady() && w.parameters().s("controller") == controller);
        QCOMPARE(w.currentProject()->programs.size(), 2);
        for (const auto& program : w.currentProject()->programs)
            QVERIFY(program.verification.ok);
        QCOMPARE(arcUiCircularCount(code->toPlainText()), 2);
        const auto opcode = controller == "axioma" ? QStringLiteral("G191 G02") : QStringLiteral("G2");
        const auto arc = arcUiBlock(code, opcode + " X38.2 Z-34 I1.1 K0 F0.1");
        QVERIFY(arc.isValid() && path->hasContactPath());
        code->verticalScrollBar()->setValue(arc.blockNumber());
        const auto row = code->cursorRect(QTextCursor(arc)).intersected(code->viewport()->rect());
        QVERIFY(!row.isEmpty());
        QTest::mouseClick(code->viewport(), Qt::LeftButton, Qt::NoModifier, row.center() + QPoint(4, 0));
        QTRY_VERIFY(code->accessibleDescription().contains("G2   Дуга"));
        const auto frame = arc.text().section(' ', 0, 0).mid(1).toInt();
        for (const bool tip : {true, false})
        {
            path->showProgrammedTip(tip);
            path->fitSelection();
            QApplication::processEvents();
            const auto hint = path->toolMarkerHint(frame);
            QVERIFY(hint.contains(tip ? "условной вершины" : "точке касания"));
            const double offset = (tip ? 1.1 : 1.5) * std::sqrt(.5);
            const auto mid = path->projectPoint((tip ? -32.9 : -32.5) - offset, (tip ? 19.1 : 19.5) - offset);
            QVERIFY(path->rect().contains(mid.toPoint()));
            QSignalSpy hit(path, &pf::ui::TrajectoryCanvas::blockClicked);
            QTest::mouseClick(path, Qt::LeftButton, Qt::NoModifier, mid.toPoint());
            QTRY_VERIFY(!hit.isEmpty());
            QCOMPARE(hit.last().first().toInt(), frame);
            screenshot(w, "automatic-fillet-" + controller + (tip ? "-tip" : "-contact"));
        }
    }

    QTemporaryDir release;
    QVERIFY(release.isValid() && w.exportTo(release.path()));
    const QDir kit(release.filePath("Комплект 1"));
    QCOMPARE(kit.entryList({"*.MPF"}, QDir::Files).size(), 2);
    QCOMPARE(kit.entryList({"*.docx"}, QDir::Files).size(), 2);
    const auto before = w.parameters().json();
    const auto previousCode = code->toPlainText();
    QVERIFY(!w.openProject(QFINDTESTDATA("fixtures/analytic/ball-blended.step")));
    QVERIFY(!w.isReady() && !w.currentProject() && !w.exportButton->isEnabled());
    QVERIFY(!code->isVisible() && !w.exportTo(release.path()));
    auto* back = w.findChild<QPushButton*>("backFromStepError");
    QVERIFY(back && back->isVisible());
    screenshot(w, "automatic-ball-diagnostic");
    back->click();
    QTRY_VERIFY(w.isReady());
    QCOMPARE(w.parameters().json(), before);
    QCOMPARE(code->toPlainText(), previousCode);
    QCOMPARE(arcUiBytes(source), original);
    const pf::ui::InitialPart initial(QFINDTESTDATA("fixtures/analytic/shaft-r2.step"));
    QVERIFY(initial.step.isValid() && w.openInitialPart(initial));
    QTRY_VERIFY(w.isReady() && readRadius() == 2.);
    QCOMPARE(arcUiCircularCount(w.currentProject()->programs.first().text), 2);

    // Following the radius in the operation card must not select the land length.
    w.selectDocumentationSection(1);
    auto* rows = w.findChild<QTableWidget*>("cardRows");
    QVERIFY(rows && rows->isVisible());
    const auto cards = pf::cardDocument(*w.currentProject());
    const auto link = std::ranges::find_if(cards.bindings, [](const auto& b) {
        return b.key.endsWith(".finish.shoulderRadius");
    });
    QVERIFY(link != cards.bindings.end());
    int line = 0;
    while (line < rows->rowCount() && !rows->item(line, 1)->data(Qt::UserRole + 1).toString().contains(
                                           "href=\"" + link->key + "\""))
        ++line;
    QVERIFY(line < rows->rowCount());
    QApplication::processEvents();
    const auto pos = cardLinkPoint(rows, line, link->key);
    QVERIFY(rows->viewport()->rect().contains(pos));
    QTest::mouseClick(rows->viewport(), Qt::LeftButton, Qt::NoModifier, pos);
    QTRY_VERIFY(w.findChild<pf::ui::ProfileView*>("cardProfile"));
    auto* pane = w.findChild<pf::ui::ProfileView*>("cardProfile")->dimensionPanel();
    QVERIFY(pane && pane->isVisible() && pane->editor());
    QCOMPARE(pane->editingRow(), pane->row(key));
    QCOMPARE(pane->editor()->nominal->text(), QString("2"));
    screenshot(w, "automatic-fillet-card-radius");
}

void UiTests::analyticMachiningFromStep_data()
{
    QTest::addColumn<bool>("axioma");
    QTest::newRow("L60-R2-axioma") << true;
    QTest::newRow("L70-R15-sinumerik") << false;
}

void UiTests::analyticMachiningFromStep()
{
    QFETCH(bool, axioma);
    const auto source = QFINDTESTDATA(axioma ? "fixtures/analytic/shaft-r2.step"
                                          : "fixtures/analytic/shaft-r15-qualification.step");
    QVERIFY(!source.isEmpty());
    const auto original = arcUiBytes(source);
    QCOMPARE(QCryptographicHash::hash(original, QCryptographicHash::Sha256).toHex(),
             QByteArray(axioma ? "0b97b2d51fed0a10a7b0c0ec6487d67c9ff2fb6349c462c3964815e238742146"
                              : "dba3817a6cfa19bd510143e3d4093c6651008c993e31ce31bb53104bafb6d1d4"));
    QTemporaryDir release;
    QVERIFY(release.isValid());
    QSettings settings;
    const auto oldExportFolder = settings.value("files/exportDirectory");
    settings.setValue("files/exportDirectory", release.path());
    const auto restoreFolder = qScopeGuard([&]
    {
        if (oldExportFolder.isValid())
            settings.setValue("files/exportDirectory", oldExportFolder);
        else
            settings.remove("files/exportDirectory");
    });
    const QDir outputFolder(release.path());
    const auto filesInRelease = [&]
    {
        return outputFolder.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
    };

    pf::ui::Window w;
    QVERIFY(showActive(w, false, TestLayout::Wide));
    const auto dropFile = [&](const QString& path) { return arcUiDrop(w, path); };
    const QString pulleyName = "Шкив 90 с двумя канавками";
    QString pulleyCode;
    QJsonObject pulleyParameters;
    const auto pulleyRefused = [&]
    {
        QTRY_VERIFY_WITH_TIMEOUT(w.windowTitle().contains(pulleyName), 10000);
        auto* details = w.findChild<QTableWidget*>("statusDetailsTable");
        QVERIFY(details);
        const auto matchingCause = [&]
        {
            const auto* cause = details->item(0, 1);
            return cause && cause->text().contains("Ø28") && cause->text().contains("Ø44");
        };
        QTRY_VERIFY_WITH_TIMEOUT(matchingCause(), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(details->rowCount(), 1, 10000);
        QVERIFY(!w.isReady() && !w.currentProject().has_value());
    };
    if (!axioma)
    {
        const QDir root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto pulley = root.filePath("tests/fixtures/turning/" + pulleyName + ".step");
        QVERIFY(QFileInfo::exists(pulley) && dropFile(pulley));
        pulleyRefused();
        if (QTest::currentTestFailed())
            return;
        QCOMPARE(pf::profileOf(w.parameters()).total(), 76.);
        pulleyParameters = w.parameters().json();
        auto* navigation = w.pageButtons[2];
        QVERIFY(navigation->isVisible());
        QTest::mouseClick(navigation, Qt::LeftButton);
        QTRY_VERIFY(w.inspection->code->isVisible());
        pulleyCode = w.inspection->code->toPlainText();
        QCOMPARE(arcUiCircularCount(pulleyCode), 0);
    }
    // Handle only an actual unsaved-document prompt, never dismiss a failed import.
    QTimer discardPrompt;
    connect(&discardPrompt, &QTimer::timeout, &w, [&]
    {
        if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
            for (auto* discard : message->buttons())
                if (discard->isVisible() && message->buttonRole(discard) == QMessageBox::DestructiveRole &&
                    discard->text().contains("Не сохранять"))
                {
                    QTest::mouseClick(discard, Qt::LeftButton);
                    return;
                }
    });
    discardPrompt.start(20);
    QTemporaryDir archives;
    QVERIFY(dropFile(archivedFillet(archives, source, axioma ? 2. : 1.5)));
    const auto setupButton = [&] { return w.findChild<QAbstractButton*>("arcMachiningSetup"); };
    const auto inspectionButton = [&] { return w.findChild<QAbstractButton*>("arcMachiningInspection"); };
    const auto mayInspect = [&] { return inspectionButton() && inspectionButton()->isVisible() && inspectionButton()->isEnabled(); };
    auto* releaseButton = w.findChild<QPushButton*>("export");
    auto* controller = w.findChild<QComboBox*>("controller");
    auto* code = w.findChild<QPlainTextEdit*>("ncCode");
    QVERIFY(releaseButton && controller);
    QTRY_VERIFY_WITH_TIMEOUT(setupButton() && setupButton()->isVisible(), 10000);
    discardPrompt.stop();
    const auto stem = QFileInfo(source).completeBaseName();
    QTRY_VERIFY(w.windowTitle().contains(stem) && !w.windowTitle().contains(pulleyName));
    auto* modelRadius = w.findChild<QDoubleSpinBox*>("analyticStepTrialRadius");
    QVERIFY(modelRadius && modelRadius->isVisible());
    QCOMPARE(modelRadius->value(), axioma ? 2. : 1.5);
    QVERIFY(code && !code->isVisible());
    QVERIFY(!releaseButton->isEnabled() && !mayInspect() && filesInRelease().isEmpty());
    const QString selectedController = axioma ? "axioma" : "sinumerik840dsl";
    arcUiController(controller, selectedController);
    if (QTest::currentTestFailed())
        return;

    const auto openForm = [&]() -> QDialog*
    {
        QTest::mouseClick(setupButton(), Qt::LeftButton);
        QApplication::processEvents();
        for (auto* dialog : w.findChildren<QDialog*>("arcMachiningSettings"))
            if (dialog->isVisible())
                return dialog;
        return nullptr;
    };
    const auto confirmation = [](QDialog* form, const char* name)
    {
        auto* box = form->findChild<QCheckBox*>(name);
        if (!box || !box->isVisible() || !box->isEnabled())
            return false;
        for (auto* parent = box->parentWidget(); parent && parent != form; parent = parent->parentWidget())
            if (auto* scroll = qobject_cast<QScrollArea*>(parent))
                scroll->ensureWidgetVisible(box);
        if (!box->isChecked())
            QTest::mouseClick(box, Qt::LeftButton, Qt::NoModifier, QPoint(10, box->height() / 2));
        return box->isChecked();
    };
    const auto fillTechnology = [&](QDialog* form, bool validRear)
    {
        QVERIFY(form && form->isVisible());
        auto* tabs = form->findChild<QTabWidget*>("arcMachiningTabs");
        arcUiTab(tabs, 0);
        // Distinct declared stock shells, calibrations, clamp positions and
        // rectangular envelopes for two synthetic offline regression inputs.
        // These are not defaults or real tool measurements.
        const auto set = [&](const char* key, const char* l60, const char* l70)
        {
            return arcUiField(form, QString::fromLatin1(key), QString::fromLatin1(axioma ? l60 : l70));
        };
        QVERIFY(set("arcPartName", "Fixture L60", "Fixture L70"));
        QVERIFY(set("arcMaterial", "Steel 45", "Steel 40X"));
        QVERIFY(set("arcAllowance", "0.08", "0,07"));
        QVERIFY(set("arcCoatedBefore", "0.62", "0.65"));
        QVERIFY(set("arcCoatedAfter", "1.16", "1.6"));
        QVERIFY(set("arcRearTail", "0.22", "0.24"));
        QVERIFY(set("arcLeadBefore", "1.2", "1.3"));
        QVERIFY(set("arcLeadAfter", "1.8", "2.4"));
        QVERIFY(confirmation(form, "arcNominalConfirmed"));
        QVERIFY(confirmation(form, "arcStockConfirmed"));
        struct Setting { const char* key; const char* front60; const char* rear60; const char* front70; const char* rear70; };
        constexpr Setting values[]{
            {"Installation", "test-od-60", "test-face-60", "test-od-70", "test-face-70"},
            {"Station", "6", "8", "7", "9"}, {"Corrector", "3", "1", "2", "4"},
            {"Rpm", "900", "720", "940", "850"}, {"MaxRpm", "1250", "1100", "1350", "1180"},
            {"Feed", "0.18", "0.12", "0.16", "0.11"}, {"MaxFeed", "0.25", "0.2", "0.23", "0.19"},
            {"MaxDepth", "0.28", "0.4", "0.31", "0.44"}, {"NoseRadius", "0.4", "0.45", "0.45", "0.55"},
            {"OffsetZ", "-0.35", "-0.42", "-0.36", "-0.48"}, {"OffsetR", "-0.47", "0", "-0.32", "0"},
            {"HolderZMin", "0.95", "0.85", "1.05", "0.92"}, {"HolderZMax", "2.7", "2.8", "2.75", "2.9"},
            {"HolderRMin", "0.82", "0.68", "0.91", "0.78"}, {"HolderRMax", "2.9", "3", "2.8", "3.15"},
            {"ParkZ", "6", "5.7", "5.8", "5.45"}, {"ParkR", "37", "37", "35.6", "36.5"},
            {"TravelZMin", "-70", "-70", "-81", "-81"}, {"TravelZMax", "10", "10", "12", "12"},
            {"TravelRMin", "0", "0", "0", "0"}, {"TravelRMax", "45", "45", "41", "43"},
            {"EnvelopeZMin", "-70", "-70", "-81", "-81"}, {"EnvelopeZMax", "11", "11", "12", "12"},
            {"EnvelopeRMin", "0", "-0.8", "0", "-0.9"}, {"EnvelopeRMax", "45", "45", "42", "43"},
            {"JawZ", "-38", "-39", "-43.75", "-44"}, {"GripLength", "20", "20", "24", "24"},
            {"MinGrip", "19", "19.5", "22", "22"}, {"GripRadius", "30", "20", "27", "18"},
            {"Clearance", "0.18", "0.15", "0.2", "0.17"}
        };
        for (const bool front : {true, false})
        {
            arcUiTab(tabs, front ? 1 : 2);
            const QString prefix = front ? "arcFront" : "arcRear";
            for (const auto& entry : values)
            {
                const auto* value = axioma ? (front ? entry.front60 : entry.rear60) : (front ? entry.front70 : entry.rear70);
                if (!front && !validRear && qstrcmp(entry.key, "GripLength") == 0)
                    value = "12";
                QVERIFY(arcUiField(form, prefix + QString::fromLatin1(entry.key), QString::fromLatin1(value)));
            }
            QVERIFY(confirmation(form, front ? "arcFrontConfirmed" : "arcRearConfirmed"));
        }
    };
    auto* form = openForm();
    QVERIFY(form);
    auto* formPart = form->findChild<QLineEdit*>("arcPartName");
    QVERIFY(formPart && formPart->isVisible());
    QCOMPARE(formPart->text(), stem);
    fillTechnology(form, true);
    if (QTest::currentTestFailed())
        return;
    auto* calculate = form->findChild<QAbstractButton*>("arcMachiningCalculate");
    QVERIFY(calculate && calculate->isVisible() && calculate->isEnabled());
    QTest::mouseClick(calculate, Qt::LeftButton);
    const auto formError = [&]
    {
        for (auto* dialog : w.findChildren<QDialog*>("arcMachiningSettings"))
            if (dialog->isVisible())
                if (auto* submit = dialog->findChild<QAbstractButton*>("arcMachiningCalculate"); submit && submit->isEnabled())
                    if (auto* error = dialog->findChild<QLabel*>("arcMachiningError"); error && error->isVisible())
                        return error->text();
        return QString{};
    };
    const auto ready = [&] { return (code->isVisible() || mayInspect()) && releaseButton->isEnabled(); };
    QTRY_VERIFY_WITH_TIMEOUT(ready() || !formError().isEmpty(), 10000);
    QVERIFY2(ready(), qPrintable(formError()));
    QVERIFY(filesInRelease().isEmpty());
    const auto goToModel = [&]
    {
        auto* back = w.findChild<QAbstractButton*>("arcMachiningBack");
        QVERIFY(back && back->isVisible());
        QTest::mouseClick(back, Qt::LeftButton);
        QTRY_VERIFY(setupButton()->isVisible() && !code->isVisible());
    };
    if (code->isVisible())
        goToModel();
    QTRY_VERIFY(mayInspect());
    QTest::mouseClick(inspectionButton(), Qt::LeftButton);
    auto* tree = w.findChild<pf::ui::MachiningTree*>("machiningTree");
    QTRY_VERIFY(code && code->isVisible() && tree && tree->isVisible());
    QVERIFY(code->isReadOnly());

    // Independent commanded points:
    // L60 nominal C=(-23,22), offset (-.35,-.47), r=2-.4;
    // L70 nominal C=(-32.5,19.5), offset (-.36,-.32), r=1.5-.45.
    // X is twice the radius. I is a radial difference, NOT a diameter.
    const QString lead = axioma ? "G1 X39.86 Z-23.35 F0.18" : "G1 X36.26 Z-32.86 F0.16";
    const QString turn = axioma ? "G191 G02 X43.06 Z-24.95 I1.6 K0 F0.18" : "G2 X38.36 Z-33.91 I1.05 K0 F0.16";
    const QString runout = axioma ? "G1 X46.66 Z-24.95 F0.18" : "G1 X43.16 Z-33.91 F0.16";
    const QString face = axioma ? "G1 X0 Z0.03 F0.12" : "G1 X0 Z0.07 F0.11";
    const auto arc = arcUiBlock(code, turn);
    const auto before = arcUiBlock(code, lead), after = arcUiBlock(code, runout);
    QVERIFY2(arc.isValid() && before.isValid() && after.isValid(), qPrintable(code->toPlainText()));
    QCOMPARE(before.blockNumber() + 1, arc.blockNumber());
    QCOMPARE(arc.blockNumber() + 1, after.blockNumber());
    QCOMPARE(arcUiCircularCount(code->toPlainText()), 1);
    const auto firstCode = code->toPlainText();
    QVERIFY(firstCode != pulleyCode && !firstCode.contains(pulleyName));
    const auto revisionMatch = QRegularExpression("NC REV ([0-9A-F]{16})").match(firstCode);
    QVERIFY(revisionMatch.hasMatch() && firstCode.contains("NOT VERIFIED ON A MACHINE"));
    const auto revision = revisionMatch.captured(1);

    const auto exerciseArc = [&](const QTextBlock& displayedArc, bool clockwise, bool rotate3D, bool panZoom)
    {
        auto* path = w.inspection->trajectory;
        auto* fit = w.inspection->findChild<QToolButton*>("fitSelection");
        auto* mode2D = w.inspection->findChild<QToolButton*>("trajectoryView2D");
        auto* mode3D = w.inspection->findChild<QToolButton*>("trajectoryView3D");
        auto* model = path->findChild<pf::ui::Part3D*>("trajectory3D");
        QVERIFY(path->isVisible() && fit && mode2D && mode3D && model);
        if (path->showingModel())
            QTest::mouseClick(mode2D, Qt::LeftButton);
        QTRY_VERIFY(!path->showingModel());
        const auto capture = [&](const QString& view)
        {
            if (!output.isEmpty())
                screenshot(w, QString("analytic-machining-%1-%2-%3x-%4")
                    .arg(QString::fromLatin1(QTest::currentDataTag()), clockwise ? "G2" : "G3",
                         QString::number(w.devicePixelRatioF()), view));
        };
        const int arcRow = displayedArc.blockNumber();
        const auto logical = displayedArc.text().section(' ', 0, 0);
        const auto sense = clockwise ? QStringLiteral("G2") : QStringLiteral("G3");
        const auto actuallyActive = [&]
        {
            const auto description = code->accessibleDescription();
            return description.startsWith(logical + " ") && description.contains(sense + "   Дуга");
        };
        const auto markerIsArc = [&]
        {
            const auto marks = code->extraSelections();
            return std::any_of(marks.begin(), marks.end(), [&](const auto& mark) {
                return mark.cursor.blockNumber() == arcRow;
            });
        };
        // Scroll without setting the text cursor, then actually click the verified row.
        auto* bar = code->verticalScrollBar();
        bar->setValue(arcRow);
        const auto row = code->cursorRect(QTextCursor(displayedArc)).intersected(code->viewport()->rect());
        QVERIFY(!row.isEmpty());
        QTest::mouseClick(code->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(row.center().x() + 4, row.center().y()));
        QTRY_VERIFY(markerIsArc());
        QTRY_VERIFY(actuallyActive());
        QTest::mouseClick(fit, Qt::LeftButton);
        const double zc = axioma ? -23.35 : -32.86;
        const double rc = axioma ? 21.53 : 19.18;
        const double radius = axioma ? 1.6 : 1.05;
        const auto project = [&](double t)
        {
            const auto angle = (clockwise ? -(1. + t) : -2. + t) * std::numbers::pi / 2.;
            return path->projectPoint(zc + radius * std::cos(angle), rc + radius * std::sin(angle));
        };
        const auto checkL70Fit = [&](QWidget* canvas)
        {
            if (clockwise || axioma)
                return;
            // Independent portions of the actual neighboring G1 frames:
            // the radial shoulder run-in and the axial cylinder run-out.
            const auto inner = QRectF(canvas->rect()).adjusted(5, 5, -5, -5);
            QVERIFY(inner.contains(path->projectPoint(-33.91, 20.60)) &&
                    inner.contains(path->projectPoint(-31.70, 18.13)));
            // It's a local fit, but the normal 2D view must leave enough XZ
            // context to distinguish a fillet from an isolated curved glyph.
            if (canvas == path)
            {
                const double millimetre = QLineF(path->projectPoint(zc, rc), path->projectPoint(zc + 1., rc)).length();
                QVERIFY(millimetre > .07 * canvas->width() && millimetre < .18 * canvas->width());
            }
        };
        const QRgb ink = pf::ui::stageColor(pf::ui::PathStage::Finish).rgb();
        const auto hasArcInk = [&](const QImage& image, QWidget* canvas, const QPointF& point)
        {
            const QPoint rounded = QPointF(point.x() * image.width() / canvas->width(),
                                            point.y() * image.height() / canvas->height()).toPoint();
            const auto area = QRect(rounded - QPoint(5, 5), QSize(11, 11)).intersected(image.rect());
            for (int y = area.top(); y <= area.bottom(); ++y)
                for (int x = area.left(); x <= area.right(); ++x)
                {
                    const QRgb pixel = image.pixel(x, y);
                    if (std::abs(qRed(ink) - qRed(pixel)) + std::abs(qGreen(ink) - qGreen(pixel)) +
                        std::abs(qBlue(ink) - qBlue(pixel)) <= 25)
                        return true;
                }
            return false;
        };
        const auto checkStroke = [&](const QImage& image, QWidget* canvas)
        {
            QVERIFY(!image.isNull());
            for (const double t : {.19, .48, .81})
                QVERIFY(hasArcInk(image, canvas, project(t)));
            const auto chordMidpoint = (project(0.) + project(1.)) / 2.;
            QVERIFY(QLineF(project(.5), chordMidpoint).length() > 10.);
            QVERIFY(!hasArcInk(image, canvas, chordMidpoint));
        };
        const auto clickCurve = [&](QWidget* canvas)
        {
            // Click a real comment/header row to clear the active frame without
            // resetting this view's zoom, then select the glyph itself.
            const auto beforeClear = project(.5);
            code->verticalScrollBar()->setValue(0);
            const auto header = code->cursorRect(QTextCursor(code->document()->firstBlock()));
            QVERIFY(code->viewport()->rect().contains(header.center()));
            QTest::mouseClick(code->viewport(), Qt::LeftButton, Qt::NoModifier, header.center() + QPoint(4, 0));
            QTRY_VERIFY(!actuallyActive());
            QVERIFY(QLineF(project(.5), beforeClear).length() < 1.);
            const auto point = project(.5).toPoint();
            QVERIFY(canvas->rect().contains(point));
            QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, point);
            QTRY_VERIFY(markerIsArc());
            QTRY_VERIFY(actuallyActive());
            QCOMPARE(code->textCursor().blockNumber(), arcRow);
        };
        checkL70Fit(path);
        checkStroke(path->grab().toImage(), path);
        clickCurve(path);
        QTest::mouseClick(fit, Qt::LeftButton);
        capture("2D");

        if (panZoom)
        {
            const QPointF pivot(path->rect().center()), offset(24, -14);
            const auto oldPoint = project(.48);
            QMouseEvent press(QEvent::MouseButtonPress, pivot, path->mapToGlobal(pivot),
                              Qt::MiddleButton, Qt::MiddleButton, Qt::NoModifier);
            QMouseEvent move(QEvent::MouseMove, pivot + offset, path->mapToGlobal(pivot + offset),
                             Qt::NoButton, Qt::MiddleButton, Qt::NoModifier);
            QMouseEvent releaseMouse(QEvent::MouseButtonRelease, pivot + offset, path->mapToGlobal(pivot + offset),
                                     Qt::MiddleButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(path, &press);
            QApplication::sendEvent(path, &move);
            QApplication::sendEvent(path, &releaseMouse);
            QVERIFY(QLineF(project(.48) - oldPoint, offset).length() < 1.);
            clickCurve(path);
            const auto originalSpan = QLineF(project(0.), project(1.)).length();
            QWheelEvent wheel(pivot, path->mapToGlobal(pivot), QPoint(), QPoint(0, -120),
                              Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
            QApplication::sendEvent(path, &wheel);
            QVERIFY(QLineF(project(0.), project(1.)).length() < .96 * originalSpan);
            clickCurve(path);
        }

        if (rotate3D)
        {
            QTest::mouseClick(mode3D, Qt::LeftButton);
            QTRY_VERIFY(model->isVisible() && model->isValid());
            QTest::mouseClick(fit, Qt::LeftButton);
            const auto previousRotation = model->viewRotation();
            const auto from = QPointF(model->rect().center() + QPoint(-76, -10)), to = from + QPointF(51, 24);
            QMouseEvent press(QEvent::MouseButtonPress, from, model->mapToGlobal(from),
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent move(QEvent::MouseMove, to, model->mapToGlobal(to),
                             Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent releaseMouse(QEvent::MouseButtonRelease, to, model->mapToGlobal(to),
                                     Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(model, &press);
            QApplication::sendEvent(model, &move);
            QApplication::sendEvent(model, &releaseMouse);
            QVERIFY(model->viewRotation() != previousRotation);
            QTest::mouseClick(fit, Qt::LeftButton);
            const auto frame = model->grabFramebuffer();
            checkL70Fit(model);
            checkStroke(frame, model);
            clickCurve(model);
            QTest::mouseClick(fit, Qt::LeftButton);
            capture("3D");
            QTest::mouseClick(mode2D, Qt::LeftButton);
            QTRY_VERIFY(!path->showingModel() && model->isHidden());
            clickCurve(path);
        }

        if (!clockwise && !axioma && !output.isEmpty())
        {
            // Keep the exact-fit picking proof above. These extra captures
            // show the same selected frame in its surrounding geometry and
            // then over the whole shaft. Only normal camera controls change.
            auto* fitWhole = w.inspection->findChild<QToolButton*>("fitTrajectory");
            QVERIFY(fitWhole && fitWhole->isVisible());
            const auto contextFrame = [&](QWidget* canvas, const QString& tag)
            {
                QTest::mouseClick(fit, Qt::LeftButton);
                if (canvas == model)
                    model->grabFramebuffer();
                const auto span = [&] { return QLineF(project(0.), project(1.)).length(); };
                const double target = .105 * std::min(canvas->width(), canvas->height());
                const double wheelBase = canvas == model ? 1.12 : 1.15;
                const auto anchor = project(.5);
                for (int step = 0; step < 6; ++step)
                {
                    const double before = span();
                    QVERIFY(before > 0.);
                    if (std::abs(before - target) <= .02 * target)
                        break;
                    // A smooth wheel reports signed partial notches. At high
                    // DPI the strongly tilted 3D fit can start below target.
                    const int delta = std::clamp(qRound(120. * std::log(target / before) / std::log(wheelBase)),
                                                 -1200, 1200);
                    if (!delta)
                        break;
                    QWheelEvent wheel(anchor, canvas->mapToGlobal(anchor), QPoint(), QPoint(0, delta),
                                      Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
                    QApplication::sendEvent(canvas, &wheel);
                    if (std::abs(span() - before) < .02)
                        break;
                }
                QVERIFY2(std::abs(span() - target) <= .035 * target,
                         qPrintable(QString("%1 context: chord %2 px, wanted %3 px").arg(tag).arg(span()).arg(target)));
                QVERIFY(canvas->rect().contains(project(.5).toPoint()) && actuallyActive());
                if (canvas == model)
                    model->grabFramebuffer();
                capture(tag);
            };
            const auto overviewFrame = [&](QWidget* canvas, const QString& tag)
            {
                QTest::mouseClick(fitWhole, Qt::LeftButton);
                if (canvas == model)
                    model->grabFramebuffer();
                // Both widely separated lands must be in frame, not only
                // the fillet or a close projection of the two arc ends.
                const auto frame = QRectF(canvas->rect());
                QVERIFY(frame.contains(path->projectPoint(-69., 26.)) &&
                        frame.contains(path->projectPoint(-1., 17.)) && actuallyActive());
                capture(tag);
            };
            contextFrame(path, "2D-context");
            overviewFrame(path, "2D-overview");
            QTest::mouseClick(fit, Qt::LeftButton);

            QTest::mouseClick(mode3D, Qt::LeftButton);
            QTRY_VERIFY(model->isVisible() && model->isValid());
            QTest::mouseClick(fitWhole, Qt::LeftButton);
            const auto rotation = model->viewRotation();
            const auto shortSide = std::min(model->width(), model->height());
            const QPointF pivot(model->rect().center()), offset(.10 * shortSide, .05 * shortSide);
            const auto from = pivot - offset, to = pivot + offset;
            QMouseEvent press(QEvent::MouseButtonPress, from, model->mapToGlobal(from),
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent move(QEvent::MouseMove, to, model->mapToGlobal(to),
                             Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent releaseMouse(QEvent::MouseButtonRelease, to, model->mapToGlobal(to),
                                     Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(model, &press);
            QApplication::sendEvent(model, &move);
            QApplication::sendEvent(model, &releaseMouse);
            const auto dot = std::clamp(std::abs(QQuaternion::dotProduct(rotation, model->viewRotation())), 0.f, 1.f);
            QVERIFY(2. * std::acos(dot) > std::numbers::pi / 6.);
            overviewFrame(model, "3D-overview");
            contextFrame(model, "3D-context");
            QTest::mouseClick(mode2D, Qt::LeftButton);
            QTRY_VERIFY(!path->showingModel() && model->isHidden());
        }
    };
    exerciseArc(arc, true, axioma, axioma);
    if (QTest::currentTestFailed())
        return;
    clickBranch(w.inspection, 1);
    QTRY_VERIFY(arcUiBlock(code, face).isValid());
    QCOMPARE(arcUiCircularCount(code->toPlainText()), 0);
    const auto secondCode = code->toPlainText();
    QVERIFY(secondCode.contains("NC REV " + revision) && secondCode.contains("NOT VERIFIED ON A MACHINE"));

    int exported = -1;
    QTimer answer;
    connect(&answer, &QTimer::timeout, &w, [&]
    {
        if (auto* dialog = w.findChild<QDialog*>("exportResult"); dialog && dialog->isVisible())
        {
            if (auto* list = dialog->findChild<QListWidget*>("exportedFiles"))
                exported = list->count();
            dialog->accept();
        }
        else if (auto* error = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
        {
            qWarning() << error->text();
            exported = 0;
            error->accept();
        }
    });
    answer.start(20);
    QTest::mouseClick(releaseButton, Qt::LeftButton);
    QTRY_COMPARE(exported, 4);
    answer.stop();
    QCOMPARE(filesInRelease(), (QStringList{"Комплект 1"}));
    const QDir kit(outputFolder.filePath("Комплект 1"));
    const auto commands = kit.entryList({axioma ? "*.nc" : "*.MPF"}, QDir::Files);
    const auto cards = kit.entryList({"*.docx"}, QDir::Files);
    QCOMPARE(commands.size(), 2);
    QCOMPARE(cards.size(), 2);
    QCOMPARE(kit.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).size(), 4);
    QHash<QString, QByteArray> saved;
    for (const auto& name : commands)
    {
        const auto bytes = arcUiBytes(kit.filePath(name));
        auto lines = QString::fromUtf8(bytes);
        lines.replace("\r\n", "\n");
        const auto setup = QFileInfo(name).completeBaseName().right(3);
        QVERIFY(setup == "010" || setup == "020");
        QCOMPARE(lines.trimmed(), (setup == "010" ? firstCode : secondCode).trimmed());
        saved.insert(name, bytes);
    }
    for (const auto& name : cards)
    {
        const auto bytes = arcUiBytes(kit.filePath(name));
        const auto xml = wordXml(bytes);
        QVERIFY(xml.contains("010") && xml.contains("020") && xml.contains(revision.toLatin1()));
        QVERIFY(xml.contains("<w:tbl"));
        saved.insert(name, bytes);
    }

    if (axioma)
    {
        goToModel();
        form = openForm();
        fillTechnology(form, false);  // 020 has 12 mm of grip, below the declared 19.5 mm.
        if (QTest::currentTestFailed())
            return;
        calculate = form->findChild<QAbstractButton*>("arcMachiningCalculate");
        QVERIFY(calculate && calculate->isVisible());
        QTest::mouseClick(calculate, Qt::LeftButton);
        QTRY_VERIFY(!formError().isEmpty());
        QVERIFY2(formError().contains("020") && formError().contains("зажим", Qt::CaseInsensitive),
                 qPrintable(formError()));
        QVERIFY(!releaseButton->isEnabled());
        QTest::keyClick(form, Qt::Key_Escape);
        QTRY_VERIFY(!w.findChild<QDialog*>("arcMachiningSettings") && !mayInspect() && !releaseButton->isEnabled());
        QCOMPARE(filesInRelease(), (QStringList{"Комплект 1"}));

        form = openForm();
        fillTechnology(form, true);
        if (QTest::currentTestFailed())
            return;
        calculate = form->findChild<QAbstractButton*>("arcMachiningCalculate");
        QVERIFY(calculate && calculate->isVisible());
        QTest::mouseClick(calculate, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(ready() || !formError().isEmpty(), 10000);
        QVERIFY2(ready(), qPrintable(formError()));
        arcUiController(controller, "sinumerik840dsl");
        QTRY_VERIFY(!mayInspect() && !releaseButton->isEnabled() && !code->isVisible());
        arcUiController(controller, selectedController);
        QTRY_VERIFY(!mayInspect() && !releaseButton->isEnabled());
        QCOMPARE(filesInRelease(), (QStringList{"Комплект 1"}));
    }
    else
    {
        goToModel();
        form = openForm();
        QVERIFY(form);
        auto* tabs = form->findChild<QTabWidget*>("arcMachiningTabs");
        arcUiTab(tabs, 1);
        QVERIFY(confirmation(form, "arcReverseTraversal"));
        auto* permission = form->findChild<QCheckBox*>("arcBidirectionalTool");
        QVERIFY(permission && permission->isVisible() && !permission->isChecked());
        calculate = form->findChild<QAbstractButton*>("arcMachiningCalculate");
        QVERIFY(calculate && calculate->isVisible() && calculate->isEnabled());
        QTest::mouseClick(calculate, Qt::LeftButton);
        QTRY_VERIFY(!formError().isEmpty());
        QVERIFY2(formError().contains("в обе стороны"), qPrintable(formError()));
        QVERIFY(!releaseButton->isEnabled() && !mayInspect() && !code->isVisible());
        QCOMPARE(filesInRelease(), (QStringList{"Комплект 1"}));

        QVERIFY(confirmation(form, "arcBidirectionalTool"));
        QTest::mouseClick(calculate, Qt::LeftButton);
        QTRY_VERIFY_WITH_TIMEOUT(ready() || !formError().isEmpty(), 10000);
        QVERIFY2(ready(), qPrintable(formError()));
        QTRY_VERIFY(code->isVisible());
        clickBranch(w.inspection, 0);
        // Same C and R as before; endpoints and approach order are reversed.
        // The commissioned I/K therefore moves from radial I1.05 to axial K1.05.
        const auto reverseArc = arcUiBlock(code, "G3 X36.26 Z-32.86 I0 K1.05 F0.16");
        const auto reverseShoulder = arcUiBlock(code, "G1 X38.36 Z-33.91 F0.16");
        const auto reverseCylinder = arcUiBlock(code, "G1 X36.26 Z-31.56 F0.16");
        const auto reverseApproach = arcUiBlock(code, "G1 X43.16 Z-33.91 F0.16");
        QVERIFY2(reverseArc.isValid() && reverseShoulder.isValid() && reverseCylinder.isValid() &&
                 reverseApproach.isValid(), qPrintable(code->toPlainText()));
        QCOMPARE(reverseApproach.blockNumber() + 1, reverseShoulder.blockNumber());
        QCOMPARE(reverseShoulder.blockNumber() + 1, reverseArc.blockNumber());
        QCOMPARE(reverseArc.blockNumber() + 1, reverseCylinder.blockNumber());
        QCOMPARE(arcUiCircularCount(code->toPlainText()), 1);
        const auto reverseFirst = code->toPlainText();
        const auto reversedRevision = QRegularExpression("NC REV ([0-9A-F]{16})").match(reverseFirst);
        QVERIFY(reversedRevision.hasMatch() && reversedRevision.captured(1) != revision);
        exerciseArc(reverseArc, false, true, false);
        if (QTest::currentTestFailed())
            return;
        clickBranch(w.inspection, 1);
        QTRY_VERIFY(arcUiBlock(code, face).isValid());
        QCOMPARE(arcUiCircularCount(code->toPlainText()), 0);
        const auto reverseSecond = code->toPlainText();
        QVERIFY(reverseSecond.contains("NC REV " + reversedRevision.captured(1)));
        exported = -1;
        answer.start(20);
        QTest::mouseClick(releaseButton, Qt::LeftButton);
        QTRY_COMPARE(exported, 4);
        answer.stop();
        QCOMPARE(filesInRelease(), (QStringList{"Комплект 1", "Комплект 2"}));
        const QDir reverseKit(outputFolder.filePath("Комплект 2"));
        const auto reverseCommands = reverseKit.entryList({"*.MPF"}, QDir::Files);
        QCOMPARE(reverseCommands.size(), 2);
        QCOMPARE(reverseKit.entryList({"*.docx"}, QDir::Files).size(), 2);
        for (const auto& name : reverseCommands)
        {
            auto lines = QString::fromUtf8(arcUiBytes(reverseKit.filePath(name)));
            lines.replace("\r\n", "\n");
            const auto setup = QFileInfo(name).completeBaseName().right(3);
            QVERIFY(setup == "010" || setup == "020");
            QCOMPARE(lines.trimmed(), (setup == "010" ? reverseFirst : reverseSecond).trimmed());
        }

        goToModel();
        auto* previous = w.findChild<QPushButton*>("backFromStepError");
        QVERIFY(previous && previous->isVisible());
        QTest::mouseClick(previous, Qt::LeftButton);
        pulleyRefused();
        QCOMPARE(w.parameters().json(), pulleyParameters);
        auto* navigation = w.pageButtons[2];
        QVERIFY(navigation->isVisible());
        QTest::mouseClick(navigation, Qt::LeftButton);
        QTRY_VERIFY(code->isVisible());
        QCOMPARE(code->toPlainText(), pulleyCode);
    }
    for (auto it = saved.cbegin(); it != saved.cend(); ++it)
        QCOMPARE(arcUiBytes(kit.filePath(it.key())), it.value());
    QCOMPARE(arcUiBytes(source), original);
}
