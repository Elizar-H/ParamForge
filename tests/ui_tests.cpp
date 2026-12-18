#include "core/engine.h"
#include "core/documentation.h"
#include "core/card_additions.h"
#include <QPlainTextEdit>
#include <QTextDocument>
#include "files/kit_location.h"
#include "core/verifier.h"
#include "files/projects.h"
#include "test_word_xml.h"
#include "step_samples.h"
#include <QXmlStreamReader>
#include <QtMath>
#include <QRegularExpression>
#include <QTextEdit>
#include "core/geometry.h"
#include "core/planning.h"
#include "core/tolerances.h"
#include "core/turning_profile.h"
#include "desktop/cut_preview.h"
#include "desktop/dimension_pane.h"
#include "desktop/drawing.h"
#include "desktop/numeric_edit.h"
#include "desktop/machining_tree.h"
#include "desktop/profile_section.h"
#include "desktop/profile_view.h"
#include "desktop/section_dimensions.h"
#include "desktop/tool_catalog.h"
#include "desktop/tool_sketch.h"
#include "desktop/theme.h"
#include "desktop/window.h"
#include "documentation_ui_cases.h"
#include "generated_profile_cases.h"
#include "files/analytic_draft_session.h"
#include "files/part_file.h"
#include "files/step_import.h"
#include <QAbstractItemView>
#include <QAbstractNativeEventFilter>
#include <QApplication>
#include <QBackingStore>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHeaderView>
#include <QHash>
#include <QHelpEvent>
#include <QInputMethodEvent>
#include <QItemSelectionModel>
#include <QJsonDocument>
#include <QListWidget>
#include <QTreeWidget>
#include <QMatrix4x4>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QProcessEnvironment>
#include <QProgressDialog>
#include <QPromise>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSemaphore>
#include <QSettings>
#include <QStandardPaths>
#include <QSpinBox>
#include <QStyleOptionSpinBox>
#include <QStyleHints>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QThreadPool>
#include <QToolTip>
#include <QWindow>
#include <QVBoxLayout>
#include <QtTest>
#include <cmath>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

class TestMouseIsolation final : public QAbstractNativeEventFilter
{
    bool nativeEventFilter(const QByteArray&, void* message, qintptr*) override
    {
#ifdef Q_OS_WIN
        // Keep real input on the user's other screen out of this test process.
        // QtTest injects QPA events directly, so these checks still exercise the widgets.
        const auto native = static_cast<MSG*>(message);
        if ((native->message >= WM_MOUSEFIRST && native->message <= WM_MOUSELAST) ||
            (native->message >= WM_KEYFIRST && native->message <= WM_KEYLAST))
            return true;
        if (native->message == WM_KILLFOCUS)
        {
            DWORD nextProcess = 0;
            GetWindowThreadProcessId(reinterpret_cast<HWND>(native->wParam), &nextProcess);
            return nextProcess != GetCurrentProcessId();
        }
        return false;
#else
        Q_UNUSED(message);
        return false;
#endif
    }
};

class UiTests final : public QObject
{
    Q_OBJECT
  private:
    QString output;
    TestMouseIsolation mouseIsolation;
    static bool wheelDrawing(QWidget& canvas, QPointF point, int angle, int pixels = 0,
                             Qt::KeyboardModifiers keys = Qt::ControlModifier)
    {
        QWheelEvent event(point, canvas.mapToGlobal(point), {0, pixels}, {0, angle}, Qt::NoButton,
                          keys, Qt::NoScrollPhase, false);
        QApplication::sendEvent(&canvas, &event);
        canvas.grab();
        return event.isAccepted();
    }
    static int toolRow(QTableWidget* table, const QString& id)
    {
        for (int i = 0; i < table->rowCount(); ++i)
            if (table->item(i, 0)->data(Qt::UserRole).toString() == id)
                return i;
        return -1;
    }
    static QString selectedToolId(QTableWidget* table)
    {
        auto* item = table->item(table->currentRow(), 0);
        return item ? item->data(Qt::UserRole).toString() : QString{};
    }
    static void clickProjectTool(QTableWidget* table, const QString& id)
    {
        const int row = toolRow(table, id);
        QVERIFY(row >= 0);
        auto* item = table->item(row, 2);
        QVERIFY(item);
        table->scrollToItem(item);
        const auto point = table->visualItemRect(item).center();
        QTRY_VERIFY(table->viewport()->rect().contains(point));
        QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QTRY_COMPARE(selectedToolId(table), id);
        QCOMPARE(table->selectionModel()->selectedRows().size(), 1);
    }
    static bool hasAccentTint(const QColor& color, const QColor& accent)
    {
        const int difference = color.red() - color.blue();
        return std::abs(difference) > 20 && (difference > 0) == (accent.red() > accent.blue()) &&
               color.green() >= std::min(color.red(), color.blue()) && color.green() <= std::max(color.red(), color.blue());
    }
    static bool hasAccent(const QImage& image)
    {
        const auto accent = pf::ui::accentColor();
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
                if (hasAccentTint(image.pixelColor(x, y), accent))
                    return true;
        return false;
    }
    static int highlightedSurfacePixels(pf::ui::Part3D* model)
    {
        const auto image = model->grabFramebuffer();
        const auto axes = model->axisImage();
        const int offset = image.height() - axes.height();
        int pixels = 0;
        const auto accent = pf::ui::accentColor();
        for (int y = 0; y < image.height(); y += 2)
            for (int x = 0; x < image.width(); x += 2)
            {
                // Exclude only the actual overlay, including when a surface lies behind it.
                if (y >= offset && x < axes.width() && qAlpha(axes.pixel(x, y - offset)))
                    continue;
                const auto rgb = image.pixelColor(x, y);
                pixels += hasAccentTint(rgb, accent);
            }
        return pixels;
    }
    static int markedPixelsIn(const QImage& image, const QRectF& rect, int maxDistance = 24)
    {
        const auto dpr = image.devicePixelRatio();
        const auto pixels = QRectF(rect.topLeft() * dpr, rect.size() * dpr).toAlignedRect().intersected(image.rect());
        const auto accent = pf::ui::accentColor();
        int matches = 0;
        // Black and white text also has coloured ClearType fringes on Windows.
        for (int y = pixels.top(); y <= pixels.bottom(); ++y)
            for (int x = pixels.left(); x <= pixels.right(); ++x)
            {
                const auto color = image.pixelColor(x, y);
                matches += std::abs(color.red() - accent.red()) + std::abs(color.green() - accent.green()) +
                               std::abs(color.blue() - accent.blue()) <= maxDistance;
            }
        return matches;
    }
    pf::ui::NumericEdit* nominalEditor(pf::ui::Window& window, const QString& key = "length")
    {
        if (!window.part->dimensionPane() || window.part->dimensionPane()->nominal->objectName() != "parameter_" + key)
            window.part->openDimension(key);
        return window.part->dimensionPane()->nominal;
    }
    // Windows cascades unpositioned windows across monitors during long runs.
    // Choose the screen before sizing so a different DPI cannot rescale the fixture.
    static void placeOnPrimary(QWidget& widget)
    {
        auto* screen = QGuiApplication::primaryScreen();
        widget.winId();
        widget.windowHandle()->setScreen(screen);
        widget.move(screen->availableGeometry().topLeft() + QPoint(8, 24));
    }
    enum class TestLayout { Standard, Wide };
    // At 200% a 1080p desktop can clamp a native window to the compact
    // drawing layout. Request the full test size without changing the app's
    // minimum or the user's display settings for subsequent interactions.
    static void resizeFixture(QWidget& window, QSize size)
    {
        const auto minimum = window.minimumSize();
        window.setMinimumSize(minimum.expandedTo(size));
        window.resize(size);
        window.setMinimumSize(minimum);
        QApplication::processEvents();
        QTRY_COMPARE(window.size(), size);
        QCOMPARE(window.windowHandle()->size(), size);
    }
    static void verifyAdaptiveCutSummary(const QLabel* summary, const QStringList& expected)
    {
        // Compact labels intentionally omit secondary values. They must
        // stay complete and current in both accessible text and the tooltip.
        const auto full = summary->accessibleName();
        for (const auto& value : expected)
        {
            QVERIFY2(full.contains(value), qPrintable(full));
            QVERIFY2(summary->toolTip().contains(value), qPrintable(summary->toolTip()));
        }
        QTextDocument visible;
        visible.setDefaultFont(summary->font());
        visible.setDocumentMargin(0);
        visible.setHtml(summary->text());
        const auto shown = visible.toPlainText();
        QVERIFY(!shown.isEmpty());
        QVERIFY(qCeil(visible.idealWidth()) <= summary->contentsRect().width());
        QFont conservative = summary->font();
        conservative.setBold(true);
        const QFontMetrics metrics(conservative);
        if (std::any_of(expected.begin(), expected.end(), [&](const QString& value)
            { return metrics.horizontalAdvance(value) + 2 <= summary->contentsRect().width(); }))
            QVERIFY(std::any_of(shown.begin(), shown.end(), [](QChar character) { return character.isDigit(); }));
        if (metrics.horizontalAdvance(full) + 8 <= summary->contentsRect().width())
            for (const auto& value : expected)
                QVERIFY2(shown.contains(value), qPrintable(shown));
    }

    bool showActive(pf::ui::Window& window, bool useSleeve = true, TestLayout layout = TestLayout::Standard)
    {
        const auto screens = QGuiApplication::screens();
        const auto* primary = QGuiApplication::primaryScreen();
        const auto rightDell = std::find_if(screens.cbegin(), screens.cend(), [primary](const QScreen* display)
        {
            return display != primary && display->geometry().center().x() > primary->geometry().center().x() &&
                   display->model().contains(QStringLiteral("Dell"), Qt::CaseInsensitive);
        });
        auto* screen = rightDell != screens.cend() ? *rightDell : screens[std::min(1, int(screens.size()) - 1)];
        // Full summaries and the splitter growth check need room beyond the compact layout.
        if (layout == TestLayout::Wide && screen->availableGeometry().width() < 1080 + 40)
            for (auto* alternative : screens)
                if (alternative->availableGeometry().width() > screen->availableGeometry().width())
                    screen = alternative;
        const auto available = screen->availableGeometry();
        window.winId();
        window.windowHandle()->setScreen(screen);
        window.resize(std::min(1280, available.width() - 40), std::min(820, available.height() - 60));
        window.move(available.topLeft() + QPoint(15, 15));
        window.setAttribute(Qt::WA_ShowWithoutActivating);
        window.show();
        if (useSleeve && window.findChild<QWidget*>("startPage")->isVisible())
        {
            pf::Parameters fixture;
            fixture.set("autoStock", true);
            window.setParameters(fixture, false);
        }
        if (!QTest::qWaitForWindowExposed(&window))
            return false;
        // Exercise Qt focus without taking the foreground from the user's first screen.
        QT_WARNING_PUSH
        QT_WARNING_DISABLE_DEPRECATED
        QApplication::setActiveWindow(&window);
        QT_WARNING_POP
        QApplication::processEvents();
        // Window::showEvent queues the initial screen fit. Size the drawing after it runs.
        if (layout == TestLayout::Wide)
            resizeFixture(window, {1280, 820});
        window.part->canvas->repaint();
        return true;
    }
    bool showWithSidebar(pf::ui::Window& window)
    {
        if (!showActive(window))
            return false;
        auto* toggle = window.findChild<QToolButton*>("sidebarToggle");
        return toggle && toggle->isVisible() && !toggle->isChecked();
    }
    static void checkFilterPopup(QPushButton* button)
    {
        auto* window = button->window();
        auto* menu = button->menu();
        // Exercise Qt's popup dispatch. Sending directly to the button would
        // bypass a duplicate press forwarded by the menu after Escape.
        QSignalSpy openings(menu, &QMenu::aboutToShow);
        const auto arrow = button->mapTo(window, button->rect().center());
        for (int i = 1; i <= 4; ++i)
        {
            QTest::mouseClick(window->windowHandle(), Qt::LeftButton, Qt::NoModifier, arrow);
            QTRY_VERIFY(menu->isVisible());
            if (i % 2)
                QTest::mouseClick(window->windowHandle(), Qt::LeftButton, Qt::NoModifier, arrow);
            else
                QTest::keyClick(menu, Qt::Key_Escape);
            QApplication::processEvents();
            QCOMPARE(openings.size(), i);
            QTRY_VERIFY(!menu->isVisible() && !button->isDown());
        }
    }
    static bool atNavigationSection(const pf::ui::Window& window, int page, int section)
    {
        const auto* child = page == 2 ? window.pageButtons[page]
                                      : window.findChild<QToolButton*>(QString("section_%1_%2").arg(page).arg(section));
        if (page == 2 && window.inspection->setupIndex() != section)
            return false;
        if (!child)
            return false;
        const auto* expected = child->isVisible() ? child : window.pageButtons[page];
        int marked = 0;
        for (auto* item : window.findChildren<QToolButton*>())
            if (item->isVisible() && item->property("currentLocation").toBool())
                ++marked;
        return marked == 1 && expected->isVisible() && expected->property("currentLocation").toBool();
    }
    static void clickBranch(pf::ui::InspectionView* view, int setup, int row = -1,
                            Qt::KeyboardModifiers modifiers = Qt::NoModifier)
    {
        auto* tree = view->manager;
        auto* node = tree->topLevelItem(setup);
        QVERIFY(node && tree->isVisible());
        if (row >= 0)
        {
            node->setExpanded(true);
            node = node->child(row);
            QVERIFY(node);
        }
        tree->scrollToItem(node);
        const auto target = tree->visualItemRect(node).intersected(tree->viewport()->rect());
        QVERIFY(!target.isEmpty());
        QCOMPARE(tree->itemAt(target.center()), node);
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, modifiers, target.center());
    }
    static void createForCut(QComboBox* picker)
    {
        QVERIFY(picker->isVisible() && picker->isEnabled());
        QTest::mouseClick(picker, Qt::LeftButton, Qt::NoModifier, QPoint(picker->width() - 9, picker->height() / 2));
        auto* menu = picker->findChild<QMenu*>("cutToolMenu");
        QTRY_VERIFY(menu && menu->isVisible());
        QVERIFY(QTest::qWaitForWindowExposed(menu));
        auto* add = menu->findChild<QAction*>("catalogForCut");
        QVERIFY(add && add->isEnabled() && !menu->actionGeometry(add).isEmpty());
        const auto button = menu->actionGeometry(add).center();
        QTest::mouseMove(menu, button);
        QCOMPARE(menu->actionAt(button), add);
        QSignalSpy opened(add, &QAction::triggered);
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, button);
        QTRY_COMPARE(opened.count(), 1);
        auto* catalog = picker->window()->findChild<QTableWidget*>("standardToolLibrary");
        auto* apply = picker->window()->findChild<QPushButton*>("addStandardTool");
        QTRY_VERIFY(catalog && catalog->isVisible() && apply && apply->isVisible());
        for (int i = 0; i < catalog->rowCount(); ++i)
        {
            if (catalog->isRowHidden(i))
                continue;
            catalog->setCurrentCell(i, 0);
            if (apply->isEnabled())
                break;
        }
        QVERIFY(apply->isEnabled());
        QTest::mouseClick(apply, Qt::LeftButton);
    }

    static void useHollowStockWithoutDrill(pf::ui::Window& w)
    {
        auto p = w.parameters();
        auto profile = pf::profileOf(p);
        profile.tools.removeIf([](const auto& t) { return t.drill.has_value(); });
        profile.drilling = {};
        p.set("turning", profile.json());
        p.set("autoStockBore", true);
        w.setParameters(p);
        QVERIFY(w.parameters().n("stockBore") > 0);
    }

    static void withSpareTool(pf::ui::Window& w)
    {
        auto p = w.parameters();
        auto profile = pf::profileOf(p);
        QVERIFY(!profile.tool("finish"));
        profile.tools.append({"finish", "Наружный чистовой резец", false, 3, 1, 0, 0, .4});
        p.set("turning", profile.json());
        w.setParameters(p);
    }

    static void pickForSurface(pf::ui::Window& w, const QString& tool, const QString& surface)
    {
        w.selectMachiningSection(2);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* list = tech->findChild<QTableWidget*>("profileToolLibrary");
        auto* uses = tech->findChild<QTableWidget*>("toolSurfaces");
        QTRY_VERIFY(list->isVisible());
        const int row = toolRow(list, tool);
        QVERIFY(row >= 0);
        list->setCurrentCell(row, 0);
        int target = 0;
        while (target < uses->rowCount() && uses->item(target, 0)->data(Qt::UserRole).toString() != surface)
            ++target;
        QVERIFY(target < uses->rowCount());
        uses->scrollToItem(uses->item(target, 1));
        Q_EMIT uses->customContextMenuRequested(uses->visualItemRect(uses->item(target, 1)).center());
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        QVERIFY(menu);
        auto* action = menu->findChild<QAction*>("pickForSurface");
        QVERIFY(action && action->isEnabled());
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(action).center());
        QTRY_VERIFY(tech->findChild<QTableWidget*>("standardToolLibrary")->isVisible());
    }

    template <class Check>
    static void withLibrarySettings(pf::ui::Window& w, Check check)
    {
        auto* menu = w.findChild<QMenu*>("settingsMenu");
        auto* action = menu ? menu->findChild<QAction*>("manageToolLibrary") : nullptr;
        QVERIFY(action && action->isEnabled());
        bool opened = false;
        QTimer::singleShot(0, &w, [&]
        {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            const auto close = qScopeGuard([dialog] { dialog->close(); });
            QCOMPARE(dialog->objectName(), "toolLibrarySettings");
            opened = true;
            check(dialog);
        });
        action->trigger();
        QVERIFY(opened);
    }

    static void importLibraryTool(QDialog* settings, const QString& name)
    {
        auto* button = settings->findChild<QPushButton*>("importProjectTool");
        QVERIFY(button && button->menu());
        auto* menu = button->menu();
        menu->popup(button->mapToGlobal(QPoint(0, button->height())));
        QTRY_VERIFY(menu->isVisible());
        for (auto* item : menu->actions())
            if (item->text().endsWith(name))
            {
                QVERIFY(item->isEnabled());
                QTimer::singleShot(0, settings, [&]
                {
                    auto* editor = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                    QVERIFY(editor && editor != settings);
                    const auto close = qScopeGuard([editor] { if (editor->isVisible()) editor->reject(); });
                    auto* save = editor->findChild<QPushButton*>("saveCatalogTool");
                    QVERIFY(save && save->isEnabled());
                    QCOMPARE(editor->findChild<QLineEdit*>("catalogName")->text(), name);
                    save->click();
                });
                menu->close();
                item->trigger();
                return;
            }
        menu->close();
        QFAIL("Project tool missing in settings");
    }

    static void openToolCatalog(QWidget* pane)
    {
        auto* plus = pane->findChild<QPushButton*>("profileAddTool");
        auto* list = pane->findChild<QTableWidget*>("profileToolLibrary");
        auto* catalog = pane->findChild<QTableWidget*>("standardToolLibrary");
        QVERIFY(plus && plus->isVisible() && list && list->isVisible() && catalog && !catalog->isVisible());
        QVERIFY(!pane->findChild<QAbstractButton*>("standardTools") && !pane->findChild<QAbstractButton*>("allTools"));
        QTest::mouseClick(plus, Qt::LeftButton);
        auto* menu = plus->findChild<QMenu*>("addProjectToolMenu");
        QTRY_VERIFY(menu && menu->isVisible());
        auto* open = menu->findChild<QAction*>("addFromCatalog");
        QVERIFY(open && open->isEnabled());
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(open).center());
        QTRY_VERIFY(catalog->isVisible() && !list->isVisible());
        auto* filter = pane->findChild<QComboBox*>("standardToolFilter");
        QVERIFY(filter && filter->isVisible());
        QCOMPARE(filter->currentIndex(), 0);
        QVERIFY(pane->findChild<QLineEdit*>("standardToolSearch")->text().isEmpty());
        QVERIFY(pane->findChild<QPushButton*>("cancelCatalogPicker")->isVisible());
    }

    static void copyCatalogType(QWidget* pane, int kind)
    {
        openToolCatalog(pane);
        auto* catalog = pane->findChild<QTableWidget*>("standardToolLibrary");
        auto* filter = pane->findChild<QComboBox*>("standardToolFilter");
        auto* copy = pane->findChild<QPushButton*>("addStandardTool");
        QVERIFY(filter && catalog && copy);
        filter->setCurrentIndex(kind + 1);
        QVERIFY(catalog->currentRow() >= 0 && copy->isEnabled());
        QTest::mouseClick(copy, Qt::LeftButton);
        QTRY_VERIFY(!catalog->isVisible());
    }
    void showDimensions(pf::ui::Window& window)
    {
        auto* button = window.findChild<QToolButton*>("section_0_0");
        if (button && !button->isVisible() && window.pageButtons[0]->isVisible())
        {
            auto* heading = window.pageButtons[0];
            QTest::mouseClick(heading, Qt::LeftButton, Qt::NoModifier, QPoint(10, heading->height() / 2));
        }
        QVERIFY(button && button->isVisible());
        if (!button->isChecked())
            QTest::mouseClick(button, Qt::LeftButton);
        QVERIFY(button->isChecked());
    }
    void showGrades(pf::ui::DimensionPane* pane)
    {
        if (pane->toleranceToggle->isVisible() && !pane->toleranceToggle->isChecked())
            QTest::mouseClick(pane->toleranceToggle, Qt::LeftButton);
        QApplication::processEvents();
        QVERIFY(pane->standards->isVisible());
    }
    void chooseStandard(pf::ui::DimensionPane* pane, const QString& designation)
    {
        showGrades(pane);
        QVERIFY(pane->standards->isVisible());
        const auto matches = pane->standards->findItems(designation, Qt::MatchExactly);
        QCOMPARE(matches.size(), 1);
        auto* item = matches.first();
        pane->standards->scrollToItem(item);
        QTest::mouseClick(pane->standards->viewport(), Qt::LeftButton, Qt::NoModifier,
                          pane->standards->visualItemRect(item).center());
    }
    void chooseFromList(pf::ui::ChoiceList* choice, int index)
    {
        const QPointer<pf::ui::ChoiceList> guard(choice);
        QVERIFY(choice->isVisible());
        for (auto parent = choice->parentWidget(); parent; parent = parent->parentWidget())
            if (auto scroll = qobject_cast<QScrollArea*>(parent))
                scroll->ensureWidgetVisible(choice, 0, 8);
        QApplication::processEvents();
        const auto anchor = choice->mapTo(choice->window(), QPoint(choice->width() - 12, choice->height() / 2));
        QTest::mouseMove(choice->window()->windowHandle(), anchor);
        QTest::mouseClick(choice->window()->windowHandle(), Qt::LeftButton, Qt::NoModifier, anchor);
        QTRY_VERIFY(choice->view()->isVisible());
        const auto popup = choice->view()->window();
        QVERIFY(popup->geometry().top() >= choice->mapToGlobal(QPoint(0, choice->height())).y() ||
                popup->geometry().bottom() <= choice->mapToGlobal(QPoint()).y());
        const auto available = choice->screen()->availableGeometry();
        QVERIFY2(available.contains(popup->geometry()),
                 qPrintable(QString("Screen %1, popup %2, choice %3, DPR %4")
                                .arg(QDebug::toString(available), QDebug::toString(popup->geometry()),
                                     QDebug::toString(QRect(choice->mapToGlobal(QPoint()), choice->size())))
                                .arg(choice->devicePixelRatioF())));
        const auto item = choice->model()->index(index, 0);
        choice->view()->scrollTo(item);
        const auto point = choice->view()->viewport()->mapTo(popup, choice->view()->visualRect(item).center());
        QTest::mouseMove(popup->windowHandle(), point);
        QTest::mouseClick(popup->windowHandle(), Qt::LeftButton, Qt::NoModifier, point);
        QVERIFY(guard);
        QTRY_VERIFY(guard && !guard->view()->isVisible());
        QCOMPARE(choice->currentIndex(), index);
        QTRY_VERIFY(guard && guard->window()->isActiveWindow());
    }
    static QImage renderedArea(const QWidget* widget, const QRect& area)
    {
        auto* window = widget->window();
        return window->grab(QRect(widget->mapTo(window, area.topLeft()), area.size())).toImage();
    }
    static void verifySheetCenter(QWidget& canvas, int zDirection = 1)
    {
        auto image = canvas.grab().toImage().convertToFormat(QImage::Format_RGB32);
        const auto background = image.pixelColor(0, 0);
        // The fixed axes are a viewport legend; measure the drawing with all its dimensions and leaders.
        QPainter painter(&image);
        painter.setFont(canvas.font());
        const auto axes = pf::ui::drawCoordinateAxes(painter, canvas.size(), zDirection);
        painter.fillRect(axes.adjusted(-2, -2, 2, 2), background);
        painter.end();
        int first = image.height(), last = -1;
        const int paper = qGray(background.rgb());
        for (int y = 0; y < image.height(); ++y)
        {
            const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
            if (std::any_of(row, row + image.width(), [paper](QRgb pixel) { return std::abs(qGray(pixel) - paper) > 24; }))
            {
                first = std::min(first, y);
                last = y;
            }
        }
        QVERIFY(first < last);
        const auto area = pf::ui::dimensionSheetArea(canvas.size(), 1, canvas.fontMetrics(), zDirection,
                                                      canvas.contentsMargins().top());
        QVERIFY(area.top() >= canvas.contentsMargins().top() + pf::ui::DimensionTextGap);
        QVERIFY(canvas.height() - area.bottom() >= pf::ui::SidebarBandHeight + pf::ui::DimensionTextGap);
        const double above = first / image.devicePixelRatio() - area.top();
        const double below = area.bottom() - (last + 1) / image.devicePixelRatio();
        const auto gaps = QString("%1 %2x%3: clearances above %4, below %5")
                              .arg(canvas.objectName()).arg(canvas.width()).arg(canvas.height()).arg(above).arg(below);
        QVERIFY2(above >= -1 && below >= -1, qPrintable(gaps));
        QVERIFY2(std::abs(above - below) <= 8, qPrintable(gaps));
    }
    void screenshot(QWidget& w, const QString& name)
    {
        QApplication::processEvents();
        if (!output.isEmpty())
        {
            QDir().mkpath(output);
            QVERIFY(w.grab().save(QDir(output).filePath(name + ".png")));
        }
    }
    void prepareImported(pf::ui::Window& w, const QString& path)
    {
        QVERIFY(!w.findChild<QWidget*>("partPreparation"));
        QVERIFY(atNavigationSection(w, 0, 0));
        QVERIFY(w.saveProject(path));
        QVERIFY(w.exportButton->isEnabled());
        QTRY_VERIFY(w.isReady());
    }
    void showAllProfileDimensions(pf::ui::ProfileView* part, pf::ui::ProfileSection* sheet)
    {
        sheet->repaint();
        if (sheet->selectionOnly())
        {
            auto* fit = part->findChild<QToolButton*>("profiledrawingFitAll");
            QVERIFY(fit);
            QTRY_VERIFY(fit->isVisible());
            QSignalSpy clicked(fit, &QToolButton::clicked);
            QTest::mouseClick(fit, Qt::LeftButton);
            QCOMPARE(clicked.count(), 1);
        }
        QTRY_VERIFY(!sheet->selectionOnly());
    }
    pf::ui::DimensionPane* profileEditor(pf::ui::Window& w, const QString& key)
    {
        auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
        auto* panel = part->dimensionPanel();
        showDimensions(w);
        panel->closeEditor(false);
        auto* row = panel->row(key);
        if (!row)
            return nullptr;
        panel->focusRow(row);
        row->dimensionValue->click();
        return panel->editor();
    }
  private Q_SLOTS:
    void managerIdentifiesHolder()
    {
        auto parameters = pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"));
        auto profile = pf::profileOf(parameters);
        for (auto& tool : profile.tools)
            tool.name = QString("Оснастка %1").arg(tool.number);
        parameters.set("turning", profile.json());
        for (const auto* controller : {"axioma", "sinumerik840dsl"})
        {
            parameters.set("controller", controller);
            const auto result = pf::generate(parameters);
            QVERIFY(result.ok());
            pf::ui::InspectionView view;
            view.resize(520, 480);
            view.show();
            view.setProject(*result.project);
            QVERIFY(!view.findChild<QLabel*>("ncSelectionSummary"));
            QTRY_VERIFY(view.trajectory->isVisible());
            for (int setup = 0; setup < result.project->programs.size(); ++setup)
            {
                view.setSetup(setup);
                QApplication::processEvents();
                view.trajectory->grab();
                const auto origin = [&] { return view.trajectory->mapTo(&view, view.trajectory->projectPoint(0, 0)); };
                const auto initial = origin();
                const auto& transitions = result.project->programs[setup].transitions;
                auto* operation = view.manager->topLevelItem(setup);
                QCOMPARE(operation->childCount(), transitions.size());
                for (int row = 0; row < transitions.size(); ++row)
                {
                    const auto& t = transitions[row];
                    const auto number = t.tool + " D" + QString::number(t.corrector);
                    const auto full = number + " — " + t.toolName;
                    QCOMPARE(operation->child(row)->child(0)->text(0), number + "  " + t.toolName);
                    clickBranch(&view, setup, row);
                    QVERIFY(view.code->accessibleDescription().contains(full));
                    if (!t.blocks.isEmpty())
                    {
                        view.selectSurface(result.project->programs[setup].setupId, t.surface, t.blocks.first());
                        QApplication::processEvents();
                        QVERIFY(view.code->accessibleDescription().startsWith("N" + QString::number(t.blocks.first())));
                        const auto time = "G1 " + pf::localized(t.cutMinutes, 3) + " мин";
                        QVERIFY(view.code->accessibleDescription().split('\n').filter(time).size() == 1);
                        QCOMPARE(origin(), initial);
                    }
                }
                view.clearSelection();
                QApplication::processEvents();
                QVERIFY(view.code->accessibleDescription().isEmpty());
                QCOMPARE(origin(), initial);
            }
        }
    }

    void profileEditingAndRepeatOrder()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto firstRun = qEnvironmentVariable("PARAMFORGE_STEP_RESTART_TEST");
        const QDir shared(firstRun.isEmpty() ? dir.path() : firstRun);
        const auto work = output.isEmpty() ? shared.path() : QDir(output).filePath("step-orders");
        QVERIFY(QDir().mkpath(work));
        const auto source = shared.filePath("Вал.step"), json = QDir(work).filePath("Вал 107.pfpart");
        auto exportBoth = [&](pf::ui::Window& w, const QString& job)
        {
            for (const auto& controller : {QString("axioma"), QString("sinumerik840dsl")})
            {
                w.setController(controller);
                QVERIFY(w.exportTo(QDir(work).filePath(job + "/" + (controller == "axioma" ? "AxiOMA" : "SINUMERIK"))));
            }
        };
        if (!firstRun.isEmpty())
        {
            pf::ui::Window w;
            QVERIFY(showActive(w));
            QVERIFY(w.openProject(source));
            withSpareTool(w);
            prepareImported(w, json);
            auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
            QVERIFY(part && part->isVisible());
            auto* view = part->findChild<pf::ui::ProfileSection*>();
            QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier, view->projectPoint(-49, 12).toPoint());
            auto* pane = profileEditor(w, "od2/length");
            QVERIFY(pane);
            chooseStandard(pane, "IT8");
            screenshot(w, "step-shaft-tolerance");
            pane = profileEditor(w, "od2/diameter");
            QVERIFY(pane);
            QCOMPARE(pane->nominal->text(), QString("52"));
            pane->focusField(pane->lower);
            const auto prior = pf::profileOf(w.parameters()).outer[1].diameter.lower;
            QTest::keyClick(pane->lower, Qt::Key_A, Qt::ControlModifier);
            QTest::keyClicks(pane->lower, "-0,04");
            QCOMPARE(pf::profileOf(w.parameters()).outer[1].diameter.lower, -.04);
            QTest::keyClick(pane->lower, Qt::Key_Escape);
            QCOMPARE(pf::profileOf(w.parameters()).outer[1].diameter.lower, prior);
            pane->focusField(pane->lower);
            pane->lower->selectAll();
            QTest::keyClicks(pane->lower, "-0,04");
            QTest::keyClick(pane->lower, Qt::Key_Return);
            QCOMPARE(pf::profileOf(w.parameters()).outer[1].diameter.lower, -.04);
            w.selectMachiningSection(3);
            auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
            tech->selectCut("od2");
            auto* tool = tech->findChild<QComboBox*>("profileCutTool");
            tool->setCurrentIndex(tool->findData("finish"));
            tech->findChild<QDoubleSpinBox*>("profileFeed")->setValue(.18);
            auto* route = tech->findChild<QListWidget*>("profileSurfaces");
            const int pos = route->currentRow();
            QVERIFY(pos > 0 && !route->currentItem()->flags().testFlag(Qt::ItemIsDragEnabled));
            auto dragAbove = [&](int from, int to)
            {
                const auto source = route->visualItemRect(route->item(from)).center();
                const auto target = route->visualItemRect(route->item(to));
                const QPoint drop(target.center().x(), target.top() + 1);
                QTest::mousePress(route->viewport(), Qt::LeftButton, Qt::NoModifier, source);
                QTest::mouseMove(route->viewport(), drop);
                QTest::mouseRelease(route->viewport(), Qt::LeftButton, Qt::NoModifier, drop);
            };
            const auto reordered = pf::profileOf(w.parameters()).json();
            dragAbove(pos, pos - 1);
            QCOMPARE(pf::profileOf(w.parameters()).json(), reordered);
            dragAbove(pos - 1, 0);
            QCOMPARE(pf::profileOf(w.parameters()).json(), reordered);
            QTest::keyClick(route, Qt::Key_Down, Qt::AltModifier);
            QCOMPARE(pf::profileOf(w.parameters()).json(), reordered);
            w.setController("sinumerik840dsl");
            QTRY_VERIFY(w.isReady());
            QVERIFY(w.saveProject(json));
            exportBoth(w, "Вал 107");
            screenshot(w, "step-technology");
            w.selectPage(0);
            screenshot(w, "step-shaft");
            part->findChild<QToolButton*>("profileview3D")->click();
            QTest::qWait(100);
            auto* gl = part->findChild<pf::ui::Part3D*>("profile3D");
            QVERIFY(gl && gl->isVisible());
            const auto viewBeforeClick = gl->grabFramebuffer();
            QVERIFY(!viewBeforeClick.isNull());
            QTest::mouseClick(gl, Qt::LeftButton, Qt::NoModifier, gl->rect().center());
            QCOMPARE(gl->grabFramebuffer(), viewBeforeClick);
            screenshot(w, "step-shaft-3d");
            return;
        }
        QVERIFY(QFile::copy(QFINDTESTDATA("data/step/three-land-shaft.step"), source));
        // Close the creating process before moving its STEP and opening the saved order.
        QProcess creator;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("PARAMFORGE_STEP_RESTART_TEST", shared.absolutePath());
        creator.setProcessEnvironment(environment);
        creator.setProcessChannelMode(QProcess::MergedChannels);
        creator.start(QCoreApplication::applicationFilePath(), {QString::fromLatin1(QTest::currentTestFunction())});
        QVERIFY2(creator.waitForFinished(45000), qPrintable(creator.errorString()));
        const auto firstRunLog = creator.readAllStandardOutput();
        QVERIFY2(creator.exitStatus() == QProcess::NormalExit && creator.exitCode() == 0, firstRunLog.constData());
        QVERIFY(QFile::rename(source, shared.filePath("перенесён.step")));
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(json));
        QTRY_VERIFY(w.isReady());
        auto* pane = profileEditor(w, "od2/length");
        QVERIFY(pane);
        pane->nominal->setFocus();
        QTest::keyClick(pane->nominal, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClicks(pane->nominal, "56");
        const auto withOldGrade = pf::profileOf(w.parameters());
        QCOMPARE(withOldGrade.outer[1].length.lower, -.023);
        chooseStandard(pane, "IT7");
        QTRY_VERIFY(w.isReady());
        const auto changed = pf::profileOf(w.parameters());
        QCOMPARE(changed.outer[1].length.upper, .015);
        QCOMPARE(changed.outer[1].diameter.lower, -.04);
        const auto adjusted = std::find_if(changed.cuts.begin(), changed.cuts.end(),
            [](const auto& cut) { return cut.surface == "od2"; });
        QVERIFY(adjusted != changed.cuts.end());
        QCOMPARE(adjusted->tool, QString("finish"));
        QCOMPARE(adjusted->feed, .18);
        QCOMPARE(changed.total(), 128.);
        QVERIFY(w.saveProject(QDir(work).filePath("Вал 128.pfpart")));
        QCOMPARE(pf::profileOf(pf::readPartFile(json).parameters).total(), 107.);
        exportBoth(w, "Вал 128");
        w.selectPage(1);
        screenshot(w, "step-repeat-nc");
        QVERIFY(!w.openProject(QFINDTESTDATA("data/step/cross-drilled-shaft.step")));
        QVERIFY(!w.isReady());
        QVERIFY(!w.exportButton->isEnabled());
        QVERIFY(!w.exportTo(dir.path()));
        QVERIFY(!w.saveProject(dir.filePath("отклонённая модель.json")));
        QCOMPARE(pf::profileOf(w.parameters()).total(), 128.);
        const auto sleeve = shared.filePath("Втулка.step");
        QVERIFY(QFile::copy(QFINDTESTDATA("data/step/stepped-sleeve.step"), sleeve));
        QVERIFY(w.openProject(sleeve));
        prepareImported(w, QDir(work).filePath("Втулка.pfpart"));
        QVERIFY(w.exportButton->isEnabled());
        QTRY_VERIFY(w.isReady());
        QVERIFY(w.saveProject(QDir(work).filePath("Втулка.json")));
        exportBoth(w, "Втулка");
        w.selectPage(0);
        auto* sleeveView = w.findChild<pf::ui::ProfileView*>("profilePart");
        QVERIFY(sleeveView);
        auto* drawing = sleeveView->findChild<pf::ui::ProfileSection*>();
        QVERIFY(drawing);
        showAllProfileDimensions(sleeveView, drawing);
        const auto sleeveProfile = pf::profileOf(w.parameters());
        QVector<QRectF> onAxis;
        for (const auto* chain : {&sleeveProfile.outer, &sleeveProfile.inner})
            for (const auto& land : *chain)
            {
                const auto box = drawing->dimensionBounds(land.id, true);
                QVERIFY2(!box.isEmpty(), qPrintable(land.id));
                QCOMPARE(box.center().y(), drawing->projectPoint(0, 0).y());
                for (const auto& other : onAxis)
                    QVERIFY(!other.intersects(box));
                onAxis.append(box);
            }
        screenshot(w, "step-sleeve");
        QVERIFY(w.openProject(QFINDTESTDATA("data/v3.0.1-sleeve.json")));
        QTRY_VERIFY(w.isReady());
        // The engine version contributes to the ID. Recalculate imported 3.0.1 data once, then keep the new ID.
        QCOMPARE(w.parameters().n("length"), 116.);
        QCOMPARE(w.parameters().n("flangeDiameter"), 120.);
        QCOMPARE(w.parameters().n("boreDiameter"), 47.3);
        const auto migratedId = w.currentProject()->id;
        QVERIFY(migratedId.startsWith("V-") && migratedId != "V-0EC58D4821452622");
        const auto migratedPath = QDir(work).filePath("Втулка после переноса.pfpart");
        QVERIFY(w.saveProject(migratedPath));
        QVERIFY(w.openProject(migratedPath));
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.currentProject()->id, migratedId);
        exportBoth(w, "Втулка 3.0.1");
    }
    void groovedRollerInteraction()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        pf::ui::Window w;
        QVERIFY(showActive(w));
        const auto step = QFINDTESTDATA("data/step/grooved-roller.step");
        const QDir work(output.isEmpty() ? folder.path() : QDir(output).filePath("step-orders"));
        QVERIFY(QDir().mkpath(work.path()));
        const auto base = work.filePath("Ролик 70.pfpart");
        QVERIFY(w.openProject(step));
        auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
        auto* sizes = part->dimensionPanel();
        QVERIFY(sizes);
        showDimensions(w);
        screenshot(w, "roller-1-profile");
        auto* firstDiameter = sizes->row(pf::profileOf(w.parameters()).outer.first().id + "/diameter");
        QVERIFY(firstDiameter);
        firstDiameter->setFocus();
        QTest::keyClick(firstDiameter->dimensionValue, Qt::Key_F2);
        auto* firstName = firstDiameter->findChild<QLineEdit*>("surfaceNameEdit");
        QVERIFY(firstName && firstName->hasFocus());
        firstName->setText("Опорная шейка");
        QTest::keyClick(firstName, Qt::Key_Return);
        w.selectMachiningSection(1);
        screenshot(w, "roller-2-stock");
        w.selectMachiningSection(3);
        screenshot(w, "roller-3-route");
        QVERIFY(w.saveProject(base));
        w.selectPage(0);
        showDimensions(w);
        QTRY_VERIFY(w.isReady());
        QFile source(step);
        QVERIFY(source.open(QIODevice::ReadOnly));
        const auto persisted = pf::readPartFile(base);
        QCOMPARE(persisted.sourceStep, source.readAll());
        QCOMPARE(pf::profileOf(persisted.parameters).outer.first().name, QString("Опорная шейка"));
        auto* section = part->findChild<pf::ui::ProfileSection*>();
        auto profile = pf::profileOf(w.parameters());
        const auto id = profile.outer[1].id;
        const auto [start, end] = profile.span(id);
        section->repaint();
        auto* grooveDiameter = sizes->row(id + "/diameter");
        auto* grooveLength = sizes->row(id + "/length");
        QVERIFY(grooveDiameter && grooveLength);
        QCOMPARE(grooveDiameter->dimensionValue->text(), QString("60"));
        QCOMPARE(grooveLength->dimensionValue->text(), QString("6"));
        for (const auto& theme : {"light", "dark"})
        {
            pf::ui::applyTheme(theme);
            section->repaint();
            const auto drawing = section->grab().toImage();
            QTest::mouseClick(section, Qt::LeftButton, Qt::NoModifier,
                              section->projectPoint(-start - .2 * (end - start), -15).toPoint());
            QCOMPARE(section->grab().toImage(), drawing);
            QVERIFY(!sizes->editingRow());
            for (auto* row : {grooveDiameter, grooveLength})
                QVERIFY(!row->dimensionValue->isChecked());
            screenshot(w, QString("roller-") + theme);
            part->findChild<QToolButton*>("profileview3D")->click();
            QApplication::processEvents();
            screenshot(w, QString("roller-3d-") + theme);
            part->findChild<QToolButton*>("profileview2D")->click();
            section->repaint();
            QVERIFY(!section->dimensionBounds(id, false).isEmpty());
        }
        pf::ui::applyTheme("light");
        auto* rename = grooveDiameter->findChild<QAction*>("renameSurface");
        QVERIFY(rename && rename->shortcut() == QKeySequence(Qt::Key_F2));
        QCOMPARE(rename->text(), QString("Переименовать участок"));
        QVERIFY(!rename->isShortcutVisibleInContextMenu());
        QTest::mouseClick(grooveDiameter->dimensionValue, Qt::LeftButton);
        QVERIFY(sizes->editor());
        QVERIFY(grooveDiameter->dimensionValue->isChecked());
        QVERIFY(!grooveLength->dimensionValue->isChecked());
        QTest::keyClick(sizes->editor()->nominal, Qt::Key_F2);
        auto* entry = qobject_cast<QLineEdit*>(QApplication::focusWidget());
        QVERIFY(entry && grooveDiameter->isAncestorOf(entry) && !sizes->editor());
        entry->setText("Черновик");
        QTest::keyClick(entry, Qt::Key_Escape);
        QVERIFY(pf::profileOf(w.parameters()).outer[1].name.isEmpty());
        sizes->focusRow(grooveDiameter, Qt::ShortcutFocusReason);
        const QPoint labelPoint(grooveDiameter->dimensionValue->x() / 2, grooveDiameter->height() / 2);
        const auto anchor = grooveDiameter->mapTo(&w, labelPoint);
        const auto globalAnchor = w.mapToGlobal(anchor);
        QCOMPARE(w.childAt(anchor), grooveDiameter);
        QTest::mouseMove(w.windowHandle(), anchor);
        QSignalSpy renameTriggered(rename, &QAction::triggered);
        QTimer selectFromMenu;
        connect(&selectFromMenu, &QTimer::timeout, &w, [&]
        {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu || !menu->isVisible())
                return;
            selectFromMenu.stop();
            const auto dismiss = qScopeGuard([menu] { menu->close(); });
            QTRY_VERIFY(menu->windowHandle() && menu->windowHandle()->isExposed());
            const auto bounds = menu->actionGeometry(rename);
            auto point = bounds.center();
            if ((menu->mapToGlobal(point) - globalAnchor).manhattanLength() <= QApplication::startDragDistance())
                point.setX(bounds.right() - 2);
            QCOMPARE(menu->actionAt(point), rename);
            if (!output.isEmpty())
                menu->grab().save(QDir(output).filePath("rename-menu.png"));
            QTest::mouseMove(menu->windowHandle(), point);
            QTest::mouseClick(menu->windowHandle(), Qt::LeftButton, Qt::NoModifier, point);
        });
        selectFromMenu.start(10);
        QTest::mouseClick(w.windowHandle(), Qt::RightButton, Qt::NoModifier, anchor);
        QTRY_COMPARE(renameTriggered.count(), 1);
        QTRY_VERIFY((entry = qobject_cast<QLineEdit*>(QApplication::focusWidget())) &&
                    entry->objectName() == "surfaceNameEdit" && grooveDiameter->isAncestorOf(entry) && entry->isVisible());
        QVERIFY(!entry->geometry().intersects(grooveDiameter->dimensionValue->geometry()));
        entry->setText("Кольцевая канавка");
        QTest::keyClick(entry, Qt::Key_Return);
        QCOMPARE(pf::profileOf(w.parameters()).outer[1].name, QString("Кольцевая канавка"));
        for (const auto& name : {QString("Масляная канавка"), QString()})
        {
            grooveDiameter->setFocus();
            QTest::keyClick(grooveDiameter->dimensionValue, Qt::Key_F2);
            entry = qobject_cast<QLineEdit*>(QApplication::focusWidget());
            QVERIFY(entry && grooveDiameter->isAncestorOf(entry));
            entry->setText(name);
            QTest::keyClick(entry, Qt::Key_Return);
            const auto saved = pf::profileOf(w.parameters());
            QCOMPARE(saved.outer[1].name, name);
            QVERIFY(grooveDiameter->dimensionValue->accessibleName().simplified().contains(name.isEmpty() ? QString("канавки 2") : name));
            if (!name.isEmpty())
            {
                QVERIFY(w.exportTo(work.filePath("Именованный участок")));
                bool namedTransition = false;
                for (const auto& program : w.currentProject()->programs)
                    for (const auto& transition : program.transitions)
                        if (transition.surface == id)
                        {
                            QVERIFY(transition.title.contains(name));
                            namedTransition = true;
                        }
                QVERIFY(namedTransition);
            }
        }
        QTest::mouseClick(grooveDiameter->dimensionValue, Qt::LeftButton);
        auto* fromRow = sizes->editor();
        QVERIFY(fromRow && fromRow->isVisible());
        QCOMPARE(fromRow->nominal->text(), QString("60"));
        QTest::keyClick(fromRow->nominal, Qt::Key_Escape);
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        section->repaint();
        auto label = section->dimensionBounds(id, false);
        QVERIFY(!label.isEmpty());
        QTest::mouseClick(section, Qt::LeftButton, Qt::NoModifier, label.center().toPoint());
        auto* pane = w.findChild<pf::ui::DimensionPane*>();
        QVERIFY(pane && pane->isVisible());
        QCOMPARE(pane->nominal->text(), QString("6"));
        QTest::keyClick(pane->nominal, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClicks(pane->nominal, "-");
        QVERIFY(!w.isReady());
        QVERIFY(!w.exportTo(folder.path()));
        QVERIFY(!w.saveProject(folder.filePath("незавершённый размер.pfpart")));
        QTest::keyClick(pane->nominal, Qt::Key_Escape);
        QTRY_VERIFY(w.isReady());
        pane = profileEditor(w, "od2/length");
        QVERIFY(pane);
        QCOMPARE(pane->nominal->text(), QString("6"));
        QTest::keyClick(pane->nominal, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClicks(pane->nominal, "8");
        QTest::keyClick(pane->nominal, Qt::Key_Return);
        QTRY_VERIFY(w.isReady());
        profile = pf::profileOf(w.parameters());
        QCOMPARE(profile.total(), 72.);
        section->repaint();
        const auto edge = section->projectPoint(-profile.span(id).second, 33).toPoint();
        const auto distance = QLineF(section->projectPoint(0, 0), section->projectPoint(5, 0)).length();
        const auto to = edge - QPoint(qRound(distance), 0);
        QTest::mousePress(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, section->mapTo(&w, edge));
        QTest::mouseMove(w.windowHandle(), section->mapTo(&w, to));
        QTest::mouseRelease(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, section->mapTo(&w, to));
        QTRY_COMPARE(pf::profileOf(w.parameters()).outer[1].length.nominal, 13.);
        const auto shifted = pf::profileOf(w.parameters());
        QCOMPARE(shifted.total(), 72.);
        QCOMPARE(shifted.outer[0].length.nominal, profile.outer[0].length.nominal);
        QCOMPARE(shifted.outer[2].length.nominal, profile.outer[2].length.nominal - 5);
        // Only pulling the free end should also lengthen the roller.
        const auto endPoint = section->projectPoint(-shifted.total(), shifted.outer.last().diameter.nominal / 4).toPoint();
        const auto at = section->mapTo(&w, endPoint);
        QTest::mousePress(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, at);
        QTest::mouseMove(w.windowHandle(), at - QPoint(qRound(distance), 0));
        QTest::mouseRelease(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, at - QPoint(qRound(distance), 0));
        QTRY_COMPARE(pf::profileOf(w.parameters()).total(), 77.);
        QCOMPARE(pf::profileOf(w.parameters()).outer[1].length.nominal, 13.);
        QTRY_VERIFY(w.isReady());
        for (const auto& controller : {QString("axioma"), QString("sinumerik840dsl")})
        {
            w.setController(controller);
            QVERIFY(w.exportTo(work.filePath("Ролик 77/" + controller)));
        }
        QVERIFY(w.saveProject(work.filePath("Ролик 77.pfpart")));
        QVERIFY(w.openProject(base));
        QTRY_VERIFY(w.isReady());
        QCOMPARE(pf::profileOf(w.parameters()).total(), 70.);
        QVERIFY(!w.findChild<QWidget*>("partPreparation"));
        QVERIFY(w.openProject(step));
        QTRY_VERIFY(w.isReady());
        QCOMPARE(pf::profileOf(w.parameters()).total(), 70.);
        QVERIFY(!w.openProject(QFINDTESTDATA("data/step/cross-drilled-shaft.step")));
        screenshot(w, "unsupported-face");
        QVERIFY(!w.exportTo(folder.path()));
    }
    void profileDimensionActions_data()
    {
        QTest::addColumn<QString>("model");
        QTest::addColumn<int>("index");
        QTest::newRow("Ступенчатый вал") << QString("data/step/three-land-shaft.step") << 1;
        QTest::newRow("Ступенчатая втулка") << QString("data/step/stepped-sleeve.step") << 0;
    }
    void profileDimensionActions()
    {
        QFETCH(QString, model);
        QFETCH(int, index);
        QTemporaryDir folder;
        pf::ui::Window w;
        QVERIFY(showActive(w));
        showDimensions(w);
        QVERIFY(w.openProject(QFINDTESTDATA(qPrintable(model))));
        const auto base = folder.filePath("База.pfpart");
        prepareImported(w, base);
        auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
        auto* section = part->findChild<pf::ui::ProfileSection*>();
        const auto before = pf::profileOf(w.parameters());
        const auto id = before.outer[index].id;
        const auto length = before.outer[index].length.nominal;
        const auto edit = [&](pf::ui::DimensionPane* pane, double v)
        {
            QVERIFY(pane && pane->isVisible());
            QTest::keyClick(pane->nominal, Qt::Key_A, Qt::ControlModifier);
            QTest::keyClicks(pane->nominal, QString::number(v));
            QTest::keyClick(pane->nominal, Qt::Key_Return);
            QTRY_VERIFY(w.isReady());
        };
        auto* sizes = part->dimensionPanel();
        showDimensions(w);
        QVERIFY(sizes && !part->findChild<QTableWidget*>());
        auto* reference = w.part->rows().first();
        auto* row = sizes->row(id + "/length");
        QCOMPARE(row->dimensionValue->size(), reference->dimensionValue->size());
        QCOMPARE(row->dimensionValue->mapTo(sizes, QPoint()).x(),
                 reference->dimensionValue->mapTo(w.part->dimensionPanel(), QPoint()).x());
        QCOMPARE(sizes->rows().size(), 1 + 2 * (before.outer.size() + before.inner.size()));
        QVERIFY(sizes->row("total")->isEnabled());
        if (!before.inner.isEmpty())
        {
            QVERIFY(sizes->row(before.inner.last().id + "/length")->isEnabled());
            auto* bore = profileEditor(w, before.inner.first().id + "/diameter");
            QVERIFY(bore);
            chooseStandard(bore, "H7");
            QCOMPARE(pf::profileOf(w.parameters()).inner.first().diameter.grade, QString("H7"));
        }
        auto* diameter = profileEditor(w, id + "/diameter");
        QVERIFY(diameter);
        chooseStandard(diameter, "h7");
        QCOMPARE(pf::profileOf(w.parameters()).outer[index].diameter.grade, QString("h7"));
        auto* axial = profileEditor(w, id + "/length");
        section->repaint();
        QVERIFY(!section->dimensionBounds(id, false).isEmpty());
        if (section->selectionOnly())
            QVERIFY(section->dimensionBounds(id, true).isEmpty());
        edit(axial, length + 1);
        // Return closes the row. Use the same overview command as the user
        // before picking a non-selected label and checking all diameters.
        showAllProfileDimensions(part, section);
        auto label = section->dimensionBounds(id, false);
        QVERIFY(!label.isEmpty());
        QTest::mouseClick(section, Qt::LeftButton, Qt::NoModifier, label.center().toPoint());
        pf::ui::DimensionPane* visible = nullptr;
        for (auto* pane : w.findChildren<pf::ui::DimensionPane*>())
            if (pane->isVisible())
                visible = pane;
        edit(visible, length + 2);
        const auto current = pf::profileOf(w.parameters());
        section->repaint();
        const auto edge =
            section
                ->projectPoint(-current.span(id).second,
                               (current.outer[index].diameter.nominal + current.outer[index + 1].diameter.nominal) / 4)
                .toPoint();
        const auto delta = QPoint(qRound(QLineF(section->projectPoint(0, 0), section->projectPoint(5, 0)).length()), 0);
        const auto from = section->mapTo(&w, edge);
        QTest::mousePress(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, from);
        QTest::mouseMove(w.windowHandle(), from - delta);
        QTest::keyClick(section, Qt::Key_Escape);
        QTest::mouseRelease(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, from - delta);
        section->repaint();
        QCOMPARE(pf::profileOf(w.parameters()).total(), before.total() + 2);
        QCOMPARE(pf::profileOf(w.parameters()).outer[index].length.nominal, length + 2);
        for (const auto& land : current.outer)
            QVERIFY(!section->dimensionBounds(land.id, true).isEmpty());
        QTest::mousePress(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, from);
        QTest::mouseMove(w.windowHandle(), from - delta);
        QTest::mouseRelease(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, from - delta);
        QTRY_COMPARE(pf::profileOf(w.parameters()).outer[index].length.nominal, length + 7);
        const auto shifted = pf::profileOf(w.parameters());
        QCOMPARE(shifted.total(), before.total() + 2);
        QCOMPARE(shifted.outer[index + 1].length.nominal, current.outer[index + 1].length.nominal - 5);
        for (const auto& hole : current.inner)
            QCOMPARE(shifted.span(hole.id), current.span(hole.id));
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.currentProject()->calculations.targetLength, shifted.total());
        QVERIFY(w.exportTo(folder.path()));
        QVERIFY(w.openProject(base));
        QTRY_VERIFY(w.isReady());
        QCOMPARE(pf::profileOf(w.parameters()).total(), before.total());
    }
    void singleColumnSizeEditing()
    {
        QSettings settings;
        const auto key = QStringLiteral("appearance/twoColumnDimensions");
        const auto previous = settings.value(key);
        const auto restore = qScopeGuard([&] {
            if (previous.isValid())
                settings.setValue(key, previous);
            else
                settings.remove(key);
        });
        settings.setValue(key, true); // An old preference must not reserve an unused inspector.
        QTemporaryDir tmp;
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/stepped-sleeve.step")));
        const auto path = tmp.filePath("Размеры.pfpart");
        prepareImported(w, path);
        w.resize(w.minimumSize());
        showDimensions(w);
        auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
        auto* section = part->findChild<pf::ui::ProfileSection*>();
        auto* panel = part->dimensionPanel();
        QVERIFY(!panel->findChild<QAbstractButton*>("dimensionColumns"));
        QVERIFY(!panel->findChild<QWidget*>("dimensionInspector"));
        const int listWidth = panel->width();
        const auto bounds = [&](const QWidget* a) { return QRect(a->mapTo(&w, QPoint()), a->size()); };
        const auto click = [&](QWidget* a)
        {
            const auto pt = bounds(a).center();
            QCOMPARE(w.childAt(pt), a);
            QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, pt);
            QApplication::processEvents();
        };
        const auto profile = pf::profileOf(w.parameters());
        const auto first = profile.outer.first();
        auto* diameter = panel->row(first.id + "/diameter");
        auto* length = panel->row(first.id + "/length");
        QVERIFY(diameter && length);
        const auto height = diameter->height();
        click(diameter->dimensionValue);
        QTest::keyClick(w.windowHandle(), Qt::Key_Tab);
        QVERIFY(panel->editor()->toleranceToggle->hasFocus());
        QTest::keyClick(w.windowHandle(), Qt::Key_Tab);
        QCOMPARE(panel->editingRow(), length);
        QTest::keyClick(w.windowHandle(), Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(panel->editingRow(), diameter);
        const auto drawing = bounds(section);
        auto* editor = panel->editor();
        QVERIFY(editor && editor->nominal->hasFocus());
        QTest::mouseClick(editor->toleranceToggle, Qt::LeftButton);
        QTRY_VERIFY(editor->standards->isVisible());
        QVERIFY(w.rect().contains(bounds(editor->standards)));
        QCOMPARE(panel->width(), listWidth);
        QCOMPARE(bounds(section), drawing);
        chooseStandard(editor, "h7");
        QCOMPARE(pf::profileOf(w.parameters()).outer.first().diameter.grade, QString("h7"));
        QTest::keyClick(w.windowHandle(), Qt::Key_Escape);
        QTRY_VERIFY(!panel->editor() || !panel->editor()->standards->isVisible());
        click(length->dimensionValue);
        QCOMPARE(panel->editingRow(), length);
        QCOMPARE(bounds(section), drawing);
        QVERIFY(panel->editor()->nominal->hasSelectedText());
        const auto newLength = first.length.nominal + 1;
        const auto initialOrigin = section->projectPoint(0, 0);
        QTest::keyClicks(panel->editor()->nominal, QString::number(newLength));
        QCOMPARE(section->projectPoint(0, 0), initialOrigin);
        QCOMPARE(pf::profileOf(w.parameters()).outer.first().length.nominal, newLength);
        QCOMPARE(panel->width(), listWidth);
        QTRY_COMPARE(length->height(), height);
        QCOMPARE(panel->editor()->nominal->text(), pf::localized(newLength));
        QTest::keyClick(w.windowHandle(), Qt::Key_Return);
        click(panel->row("total")->dimensionValue);
        auto* total = panel->findChild<QLineEdit*>("newTotalLength");
        auto* adjust = panel->window()->findChild<QComboBox*>("lengthLand");
        QVERIFY(total && total->hasSelectedText() && adjust && adjust->isVisible());
        auto* disclose = panel->findChild<QToolButton*>("lengthStepToggle");
        QVERIFY(disclose && disclose->isChecked());
        click(disclose);
        QVERIFY(disclose->isVisible() && !disclose->isChecked() && !adjust->isVisible());
        click(disclose);
        QVERIFY(disclose->isChecked() && adjust->isVisible());
        total->setFocus();
        total->selectAll();
        QTest::keyClicks(total, "150");
        QTest::keyClick(w.windowHandle(), Qt::Key_Tab);
        QVERIFY(adjust->hasFocus());
        QTest::keyClick(w.windowHandle(), Qt::Key_Escape);
        QTRY_VERIFY(!panel->editingRow());
        QCOMPARE(pf::profileOf(w.parameters()).total(), profile.total() + 1);
        QCOMPARE(bounds(section), drawing);
        click(length->dimensionValue);
        QTest::keyClicks(panel->editor()->nominal, QString::number(newLength + 1));
        QVERIFY(w.saveProject(path));
        pf::ui::Window reopened;
        QVERIFY(showActive(reopened));
        QVERIFY(reopened.openProject(path));
        reopened.resize(w.size());
        showDimensions(reopened);
        auto* savedPanel = reopened.findChild<pf::ui::ProfileView*>("profilePart")->dimensionPanel();
        QTRY_COMPARE(savedPanel->width(), listWidth);
        const auto saved = pf::profileOf(reopened.parameters()).outer.first();
        QCOMPARE(saved.length.nominal, newLength + 1);
        QCOMPARE(saved.diameter.grade, QString("h7"));
    }

    void dimensionPanelStaysPut_data()
    {
        QTest::addColumn<bool>("compact");
        QTest::newRow("normal") << false;
        QTest::newRow("compact") << true;
    }
    void dimensionPanelStaysPut()
    {
        QFETCH(bool, compact);
        QTemporaryDir tmp;
        const auto initialTheme = QSettings().value("appearance/theme", "system").toString();
        const auto restoreTheme = qScopeGuard([&] { pf::ui::applyTheme(initialTheme); });
        pf::ui::applyTheme(compact ? "dark" : "light");
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/flanged-shaft.step")));
        const auto bounds = [&w](const QWidget* widget) { return QRect(widget->mapTo(&w, QPoint()), widget->size()); };
        const auto appearance = [](const QWidget* widget, const QRect& area)
        {
            const auto image = renderedArea(widget, area);
            return std::pair{image.pixelColor(image.width() / 2, 0),
                             image.pixelColor(image.width() / 2, qRound(4 * image.devicePixelRatio()))};
        };
        if (compact)
            w.resize(w.minimumSize());
        else
            prepareImported(w, tmp.filePath("Вал.pfpart"));
        QApplication::processEvents();
        auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
        auto* panel = part->dimensionPanel();
        auto* section = part->findChild<pf::ui::ProfileSection*>();
        showDimensions(w);
        const auto geometry = [&]
        {
            QList<QRect> result;
            for (auto* row : panel->rows())
                result.append(bounds(row->dimensionValue));
            return result;
        };
        const auto initial = geometry();
        const auto fullDrawing = bounds(section);
        QCOMPARE(fullDrawing.bottomRight(), bounds(part).bottomRight());
        for (auto* row : panel->rows())
        {
            for (auto* label : row->findChildren<QLabel*>())
                QVERIFY(label->alignment().testFlag(Qt::AlignLeft));
            QCOMPARE(row->contentsMargins().top(), 0);
        }
        auto* card = part->dimensionPanel()->findChild<QFrame*>("dimensionEditorCard");
        QVERIFY(card && !card->isVisible());
        const auto* toolbar = part->findChild<pf::ui::DrawingToolbar*>();
        QVERIFY(toolbar && bounds(section).contains(bounds(toolbar)));
        for (const auto& land : pf::profileOf(w.parameters()).outer)
            for (const bool diameter : {false, true})
                QVERIFY(!bounds(toolbar).intersects(section->dimensionBounds(land.id, diameter).toAlignedRect()
                                                    .translated(bounds(section).topLeft())));
        auto* flat = toolbar->findChild<QToolButton*>("profileview2D");
        auto* solid = toolbar->findChild<QToolButton*>("profileview3D");
        QVERIFY(flat && solid);
        QVERIFY(qAbs(bounds(section).right() - bounds(solid).right() - pf::ui::PanelInset) <= 1);
        QCOMPARE(bounds(solid).top() - bounds(section).top(), pf::ui::PanelInset);
        const auto insets = panel->findChild<QWidget*>("partParameters")->layout()->contentsMargins();
        QCOMPARE(insets, QMargins(0, pf::ui::PanelInset, 0, pf::ui::PanelInset));
        QCOMPARE(card->layout()->contentsMargins(), QMargins());
        const auto modeIdle = appearance(solid, solid->rect());
        for (auto* mode : {solid, flat})
        {
            QCOMPARE(w.childAt(bounds(mode).center()), mode);
            QTest::mouseMove(w.windowHandle(), QPoint(3, 3));
            QTest::mouseMove(w.windowHandle(), bounds(mode).center());
            QTRY_VERIFY2(mode->underMouse(), qPrintable(mode->objectName()));
            QTRY_VERIFY2(appearance(mode, mode->rect()).second == pf::ui::selection(),
                         qPrintable(QString("%1 hover at %2, %3").arg(mode->objectName())
                                        .arg(bounds(mode).x()).arg(bounds(mode).y())));
            QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, bounds(mode).center());
            QTest::mouseMove(w.windowHandle(), QPoint(3, 3));
            QVERIFY(mode->isChecked());
            QCOMPARE(appearance(mode, mode->rect()), std::make_pair(pf::ui::accentColor(), modeIdle.second));
            auto* other = mode == flat ? solid : flat;
            QCOMPARE(appearance(other, other->rect()), modeIdle);
        }
        const auto* sidebar = w.findChild<QWidget*>("navigationSidebar");
        QVERIFY(sidebar && panel->isVisible());
        const auto* list = panel->findChild<QWidget*>("partParameters");
        QVERIFY(list && list->isVisible());
        const auto* host = w.findChild<QStackedWidget*>("dimensionHost");
        QVERIFY2(host && bounds(host).contains(bounds(list)) && !bounds(host).intersects(bounds(section)),
                 qPrintable(QString("sidebar x=%1 width=%2, host x=%3 width=%4, list x=%5 width=%6, drawing x=%7")
                                .arg(bounds(sidebar).x()).arg(sidebar->width()).arg(bounds(host).x()).arg(host->width())
                                .arg(bounds(list).x()).arg(list->width()).arg(bounds(section).x())));
        QCOMPARE(bounds(section).width(), fullDrawing.width());
        const int initialPanelWidth = panel->width();
        const auto firstButton = panel->rows().first()->dimensionValue;
        const auto checkedCount = [&]
        {
            return std::count_if(panel->rows().cbegin(), panel->rows().cend(),
                                 [](const auto* row) { return row->dimensionValue->isChecked(); });
        };
        QCOMPARE(checkedCount(), 0);
        if (compact)
            screenshot(w, "compact-closed");
        QRect nominalBox;
        int gradeRowHeight = 0;
        const auto firstLand = pf::profileOf(w.parameters()).outer.first().id;
        auto* diameterRow = panel->row(firstLand + "/diameter");
        auto* diameterButton = diameterRow->dimensionValue;
        const auto buttonColors = [&] { return appearance(diameterButton, diameterButton->rect()); };
        QTest::mouseMove(w.windowHandle(), bounds(panel).topLeft() + QPoint(4, 4));
        QVERIFY(buttonColors().first != pf::ui::selection());
        QTest::mouseMove(w.windowHandle(), bounds(diameterRow).topLeft() + QPoint(15, diameterRow->height() / 2));
        QCOMPARE(buttonColors().first, pf::ui::selection());
        QCOMPARE(buttonColors().second, pf::ui::selection());
        for (auto* row : {panel->row(firstLand + "/diameter"), panel->row(firstLand + "/length"),
                          panel->row("total"), panel->row(firstLand + "/diameter")})
        {
            panel->focusRow(row);
            auto* button = row->dimensionValue;
            const auto closedRow = bounds(row);
            const auto numberArea = QRect(bounds(button).left(), closedRow.center().y() - button->fontMetrics().height() / 2,
                                          5 + button->fontMetrics().horizontalAdvance(QLatin1Char('0')),
                                          button->fontMetrics().height());
            const auto digitInk = [&] {
                const auto image = renderedArea(&w, numberArea);
                QRect ink;
                const auto textGray = qGray(pf::ui::ink().rgb());
                for (int y = 0; y < image.height(); ++y)
                    for (int x = 0; x < image.width(); ++x)
                        if (std::abs(qGray(image.pixel(x, y)) - textGray) < 30)
                            ink |= QRect(x, y, 1, 1);
                return ink;
            };
            const auto idleDigit = digitInk();
            QVERIFY(!idleDigit.isEmpty());
            QList<QPair<QLabel*, QRect>> captions;
            for (auto* caption : row->findChildren<QLabel*>())
                if (caption->isVisible())
                    captions.append({caption, bounds(caption)});
            QCOMPARE(w.childAt(bounds(button).center()), button);
            QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, bounds(button).center());
            QApplication::processEvents();
            if (row->key != "total")
            {
                // Inspect the pixels Qt actually presented after the input replaced the readout.
                const auto* device = w.backingStore()->paintDevice();
                QVERIFY(device && device->devType() == QInternal::Image);
                const auto* frame = static_cast<const QImage*>(device);
                const int y = closedRow.top() + 2;
                const auto left = frame->pixelColor(QPoint(closedRow.left() + 12, y) * frame->devicePixelRatio());
                const auto right = frame->pixelColor(QPoint(closedRow.right() - 3, y) * frame->devicePixelRatio());
                QCOMPARE(left, right);
                QVERIFY(left != pf::ui::selection());
            }
            QTest::mouseMove(w.windowHandle(), bounds(card).topLeft() + QPoint(28, 12));
            QApplication::processEvents();
            QCOMPARE(panel->editingRow(), row);
            QCOMPARE(bounds(row), closedRow);
            const auto editedDigit = digitInk();
            QCOMPARE(editedDigit.left(), idleDigit.left());
            QVERIFY(qAbs(editedDigit.top() - idleDigit.top()) <= 1);
            for (const auto& [label, rect] : captions)
                QCOMPARE(bounds(label), rect);
            QCOMPARE(checkedCount(), 1);
            QVERIFY(button->isChecked() && card->isVisible());
            QVERIFY(row->isVisible());
            QVERIFY(row->isAncestorOf(card));
            QCOMPARE(bounds(section), fullDrawing);
            QCOMPARE(panel->width(), initialPanelWidth);
            section->repaint();
            for (const auto& land : pf::profileOf(w.parameters()).outer)
                for (bool diameter : {false, true})
                {
                    const auto label = section->dimensionBounds(land.id, diameter);
                    QVERIFY(!label.isEmpty() && section->rect().contains(label.toAlignedRect()));
                    if (row->key != "total")
                        QCOMPARE(w.childAt(section->mapTo(&w, label.center().toPoint())), section);
                }
            if (auto* editor = panel->editor())
            {
                QVERIFY(!bounds(editor).intersects(bounds(section)));
                QVERIFY(panel->isAncestorOf(card) && card->isAncestorOf(editor));
                if (nominalBox.isNull())
                    nominalBox = bounds(editor->nominal);
                QCOMPARE(bounds(editor->nominal).size(), nominalBox.size());
                QVERIFY(bounds(row).contains(bounds(editor->nominal)));
                QCOMPARE(w.childAt(bounds(editor->nominal).center()), editor->nominal);
                QVERIFY(!bounds(editor->nominal).intersects(bounds(editor->toleranceToggle)));
                QVERIFY(!editor->upper->isVisible() && !editor->lower->isVisible());
                QVERIFY(!editor->standards->isVisible());
                QCOMPARE(editor->nominal->selectedText(), editor->nominal->text());
                QTest::mouseClick(editor->toleranceToggle, Qt::LeftButton);
                QVERIFY(editor->upper->isVisible() && editor->lower->isVisible());
                for (auto* caption : editor->upper->parentWidget()->findChildren<QLabel*>(QString(), Qt::FindDirectChildrenOnly))
                    if (caption->objectName() != "gradeTitle")
                        QVERIFY(bounds(editor->upper).right() < bounds(caption).left());
                QVERIFY(editor->standards->isVisible());
                QVERIFY(bounds(editor->standards).top() > bounds(editor->lower).bottom());
                const auto menu = bounds(editor->standards->parentWidget());
                QVERIFY(w.rect().contains(menu));
                const int preferredLeft = bounds(editor->toleranceToggle).right() + 6;
                QCOMPARE(menu.left(), std::clamp(preferredLeft, 4, w.width() - menu.width() - 4));
                QCOMPARE(bounds(row), closedRow);
                for (const auto& [label, rect] : captions)
                    QCOMPARE(bounds(label), rect);
                QCOMPARE(bounds(section), fullDrawing);
                const auto grid = editor->standards;
                if (gradeRowHeight == 0)
                    gradeRowHeight = grid->rowHeight(0);
                QCOMPARE(grid->rowHeight(0), gradeRowHeight);
                const auto lastColumn = grid->visualItemRect(grid->item(0, grid->columnCount() - 1));
                QCOMPARE(lastColumn.right(), grid->viewport()->rect().right());
                QTRY_COMPARE(grid->verticalScrollBar()->isVisible(),
                             grid->verticalHeader()->length() > grid->viewport()->height());
                if (!grid->verticalScrollBar()->isVisible())
                    QVERIFY(grid->viewport()->rect().contains(grid->visualItemRect(grid->item(grid->rowCount() - 1, 0))));
                if (compact && row->key.endsWith("/length"))
                    screenshot(w, "compact-length-grades");
            }
            else
            {
                const auto lengthBox = bounds(card->findChild<QLineEdit*>("newTotalLength"));
                QVERIFY(bounds(row).contains(lengthBox));
                QCOMPARE(w.childAt(lengthBox.center()), card->findChild<QLineEdit*>("newTotalLength"));
                QCOMPARE(lengthBox.width(), nominalBox.width());
            }
        }
        screenshot(w, compact ? "stable-compact" : "stable-normal");
        auto* grades = panel->editor()->standards;
        QVERIFY(grades->horizontalHeader()->isHidden() && grades->verticalHeader()->isHidden());
        QCOMPARE(grades->item(0, 0)->text(), QString("h6"));
        QCOMPARE(grades->item(0, 0)->data(Qt::UserRole + 3).toString(), QString("−0,016…0"));
        QCOMPARE(grades->item(0, 1)->text(), QString("js6"));
        QCOMPARE(grades->item(0, 1)->data(Qt::UserRole + 3).toString(), QString("±0,008"));
        const auto h6 = grades->visualItemRect(grades->item(0, 0));
        const auto h7 = grades->visualItemRect(grades->item(1, 0));
        auto* viewport = grades->viewport();
        const auto gradeColors = [&](const QRect& cell)
        {
            const auto image = renderedArea(viewport, cell);
            return std::pair{image.pixelColor(1, image.height() / 2),
                             image.pixelColor(qRound(pf::ui::StateStripeGap * image.devicePixelRatio()) + 1,
                                              image.height() / 2)};
        };
        const auto plainGrade = gradeColors(h7);
        const auto highlighted = std::make_pair(pf::ui::selection(), pf::ui::selection());
        const auto selectedGrade = std::make_pair(plainGrade.first, pf::ui::accentColor());
        QVERIFY(plainGrade.first != highlighted.first);
        const auto cellTail = [&](const QRect& cell)
        { return viewport->mapTo(&w, QPoint(cell.right() - 3, cell.center().y())); };
        QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, cellTail(h6));
        QVERIFY(grades->isVisible());
        showGrades(panel->editor());
        QTest::mouseMove(w.windowHandle(), cellTail(h7));
        QCOMPARE(grades->currentRow(), 0);
        QCOMPARE(gradeColors(h6), selectedGrade);
        QCOMPARE(gradeColors(h7), highlighted);
        const auto h6ByMouse = renderedArea(viewport, h6);
        QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, viewport->mapTo(&w, h7.center()));
        showGrades(panel->editor());
        QTest::mouseMove(w.windowHandle(), bounds(card).topLeft() + QPoint(28, 12));
        QCOMPARE(grades->currentRow(), 1);
        QCOMPARE(gradeColors(h6), plainGrade);
        QCOMPARE(gradeColors(h7), selectedGrade);
        screenshot(w, compact ? "selected-dimension-grade" : "selected-dimension-grade-light");
        QTest::keyClick(w.windowHandle(), Qt::Key_Up);
        QCOMPARE(grades->currentRow(), 0);
        QTest::keyClick(w.windowHandle(), Qt::Key_Right);
        QCOMPARE(grades->currentItem()->text(), QString("js6"));
        QTest::keyClick(w.windowHandle(), Qt::Key_Return);
        QCOMPARE(panel->editor()->upper->text(), QString("0,008"));
        QCOMPARE(panel->editor()->lower->text(), QString("-0,008"));
        showGrades(panel->editor());
        QTest::keyClick(w.windowHandle(), Qt::Key_Left);
        QCOMPARE(grades->currentItem()->text(), QString("h6"));
        QCOMPARE(panel->editor()->upper->text(), QString("0,008"));
        QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, viewport->mapTo(&w, h6.center()));
        showGrades(panel->editor());
        QCOMPARE(panel->editor()->upper->text(), QString("0"));
        QCOMPARE(panel->editor()->lower->text(), QString("-0,016"));
        QTest::mouseMove(w.windowHandle(), bounds(card).topLeft() + QPoint(28, 12));
        QCOMPARE(renderedArea(viewport, h6), h6ByMouse);
        QTest::keyClick(w.windowHandle(), Qt::Key_Escape);
        QVERIFY(!grades->isVisible() && !panel->editor()->upper->isVisible());
        QTest::keyClick(panel->editor()->nominal, Qt::Key_Escape);
        QApplication::processEvents();
        QVERIFY(!panel->editor());
        QVERIFY(!card->isVisible());
        QCOMPARE(checkedCount(), 0);
        auto* lengthButton = panel->row(firstLand + "/length")->dimensionValue;
        QTest::mouseClick(lengthButton, Qt::LeftButton);
        QCOMPARE(panel->editingRow(), panel->row(firstLand + "/length"));
        QTest::keyClick(w.windowHandle(), Qt::Key_Escape);
        QTest::mouseClick(firstButton, Qt::LeftButton);
        QApplication::processEvents();
        QVERIFY(card->isVisible() && firstButton->isChecked());
        QVERIFY(!card->findChild<QToolButton*>("closeDimensionEditor"));
        QTest::keyClick(w.windowHandle(), Qt::Key_Escape);
        QVERIFY(!card->isVisible());
        QTRY_COMPARE(bounds(section), fullDrawing);
        QCOMPARE(QApplication::focusWidget(), firstButton);
        QCOMPARE(checkedCount(), 0);
        QCOMPARE(geometry(), initial);
        const auto clickOnDrawing = [&](QPoint spot)
        {
            QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, section->mapTo(&w, spot));
            QApplication::processEvents();
            section->repaint();
        };
        section->repaint();
        clickOnDrawing(section->dimensionBounds(firstLand, true).center().toPoint());
        QCOMPARE(panel->editingRow(), diameterRow);
        clickOnDrawing(section->dimensionBounds(firstLand, false).center().toPoint());
        QCOMPARE(panel->editingRow(), panel->row(firstLand + "/length"));
        clickOnDrawing(QPoint(5, 5));
        QVERIFY(!card->isVisible());
        QVERIFY(!panel->editingRow());
        QCOMPARE(checkedCount(), 0);
        clickOnDrawing(section->dimensionBounds(firstLand, false).center().toPoint());
        QCOMPARE(panel->editingRow(), panel->row(firstLand + "/length"));
        QTest::keyClick(w.windowHandle(), Qt::Key_Escape);
        QVERIFY(!card->isVisible());
        QCOMPARE(bounds(section), fullDrawing);
        if (compact)
        {
            auto* bar = panel->findChild<QScrollBar*>("dimensionRowsScrollBar");
            QVERIFY(bar);
            panel->setFixedHeight(225);
            QTRY_VERIFY(bar->isVisible() && bar->maximum() > 0);
            bar->setValue(bar->maximum());
            const int scrolled = bar->value();
            auto* last = panel->rows().last();
            const int rowTop = bounds(last).top();
            const auto valueBox = bounds(last->dimensionValue);
            const auto position = valueBox.center();
            QCOMPARE(w.childAt(position), last->dimensionValue);
            QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, position);
            QApplication::processEvents();
            QCOMPARE(panel->editingRow(), last);
            QCOMPARE(bar->value(), scrolled);
            QCOMPARE(bounds(last).top(), rowTop);
            QCOMPARE(bounds(panel->editor()->nominal).left(), valueBox.left());
            showGrades(panel->editor());
            auto* table = panel->editor()->standards;
            QCOMPARE(table->verticalScrollBar()->isVisible(),
                     table->verticalHeader()->length() > table->viewport()->height());
            QCOMPARE(bar->value(), scrolled);
            auto* lastGrade = table->item(table->rowCount() - 1, 0);
            table->scrollToItem(lastGrade);
            QVERIFY(table->viewport()->rect().contains(table->visualItemRect(lastGrade)));
            QTRY_VERIFY(bounds(part).contains(bounds(section)));
            section->repaint();
            for (const auto& land : pf::profileOf(w.parameters()).outer)
                QVERIFY(section->rect().contains(section->dimensionBounds(land.id, true).toAlignedRect()));
            screenshot(w, "short-editor-scroll");
            panel->closeEditor();
            QCOMPARE(QApplication::focusWidget(), last->dimensionValue);
            const auto* rowViewport = panel->findChild<QScrollArea*>()->viewport();
            QTRY_VERIFY(rowViewport->rect().contains(last->mapTo(rowViewport, last->rect().center())));
        }
    }
    static pf::Parameters twoEndedSleeve()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        auto p = pf::importStep(root.filePath("Модели/Расточка/Втулка с расточками с двух торцов.step"));
        auto f = pf::profileOf(p);
        f.inner[0].length = {23, -.0065, .0065};
        f.inner[2].length.nominal = 29;
        f.resolveSizes();
        for (auto& tool : f.tools)
            if (tool.number == 2)
                tool.minBore = 32;
        p.set("turning", f.json());
        return p;
    }
    void closeDimensionWithInvalidTool()
    {
        auto p = twoEndedSleeve();
        auto f = pf::profileOf(p);
        f.inner[1].diameter.nominal = 42;
        p.set("turning", f.json());
        pf::ui::Window w;
        QVERIFY(showActive(w));
        w.setParameters(p, false);
        showDimensions(w);
        auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
        auto* panel = part->dimensionPanel();
        auto* sheet = part->findChild<pf::ui::ProfileSection*>("profileSection");
        auto* row = panel->row(f.inner.first().id + "/diameter");
        auto* status = w.findChild<QPushButton*>("validationStatus");
        QTRY_VERIFY(status && status->isVisible() && !w.isReady());
        QVERIFY(row && sheet && row->isVisible() && sheet->isVisible());
        const auto click = [&](QWidget* target, QPoint point)
        {
            QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, target->mapTo(&w, point));
            QApplication::processEvents();
        };
        const auto open = [&]
        {
            click(row->dimensionValue, row->dimensionValue->rect().center());
            QCOMPARE(panel->editingRow(), row);
            QVERIFY(row->dimensionValue->isChecked() && panel->editor());
        };
        open();
        QCOMPARE(panel->editor()->nominal->text(), QString("70"));
        QTest::keyClick(w.windowHandle(), Qt::Key_A, Qt::ControlModifier);
        QTest::keyClicks(panel->editor()->nominal, "71");
        click(sheet, {16, 60});
        QVERIFY(!panel->editingRow() && !row->dimensionValue->isChecked());
        QCOMPARE(pf::profileOf(w.parameters()).inner.first().diameter.nominal, 71.);
        open();
        click(panel, {120, panel->height() - 12});
        QVERIFY(!panel->editingRow());
        open();
        click(row, {60, row->height() / 2});
        QVERIFY(!panel->editingRow());
        open();
        QTest::keyClick(w.windowHandle(), Qt::Key_Return);
        QVERIFY(!panel->editingRow());
        open();
        QTest::keyClick(w.windowHandle(), Qt::Key_Escape);
        QVERIFY(!panel->editingRow());
        QCOMPARE(pf::profileOf(w.parameters()).inner.first().length.upper, .0065);
        QVERIFY(status->isVisible());
        screenshot(w, "dimension-closed-with-invalid-drill");
    }
    void toleranceEditsKeepDrawingStill_data()
    {
        QTest::addColumn<bool>("imported");
        QTest::addColumn<bool>("compact");
        QTest::newRow("shaft") << true << false;
        QTest::newRow("shaft-compact") << true << true;
        QTest::newRow("sleeve") << false << false;
        QTest::newRow("sleeve-compact") << false << true;
    }
    void toleranceEditsKeepDrawingStill()
    {
        QFETCH(bool, imported);
        QFETCH(bool, compact);
        pf::ui::Window w;
        QVERIFY(showActive(w));
        if (compact)
            w.resize(w.minimumSize());
        if (imported)
            QVERIFY(w.openProject(QFINDTESTDATA("data/step/three-land-shaft.step")));
        else
            w.part->openDimension("flangeWidth");
        auto* profile = w.findChild<pf::ui::ProfileView*>("profilePart");
        QVERIFY(!imported || profile);
        auto* section = imported ? profile->findChild<pf::ui::ProfileSection*>() : nullptr;
        auto* pane = imported ? profileEditor(w, "od3/diameter") : w.part->dimensionPane();
        QVERIFY(pane && (!imported || section));
        auto* tolerances = imported ? profile->findChild<QAction*>("profiledrawingTolerances")
                                    : w.part->findChild<QAction*>("drawingTolerances");
        QVERIFY(tolerances && tolerances->isChecked());
        auto* canvas = w.part->canvas;
        QWidget* view = imported ? static_cast<QWidget*>(section) : canvas;
        const auto drawingPosition = [&]
        {
            QApplication::processEvents();
            view->grab();
            const auto project = [&](double z, double radius)
            {
                return view->mapTo(&w, imported ? section->projectPoint(z, radius) : canvas->projectPoint(z, radius));
            };
            return QLineF(project(0, 0), project(-32, 16));
        };
        const auto initial = drawingPosition();
        for (const auto& grade : (imported ? QStringList{"h6", "js16"} : QStringList{"IT6", "IT16"}))
        {
            chooseStandard(pane, grade);
            QVERIFY(pane->standards->currentItem());
            QCOMPARE(pane->standards->currentItem()->text(), grade);
            QCOMPARE(drawingPosition(), initial);
        }
        pane->focusField(pane->upper);
        pane->upper->selectAll();
        QTest::keyClicks(pane->upper, "0,1234");
        const auto upper = imported ? pf::profileOf(w.parameters()).land("od3")->diameter.upper
                                    : w.parameters().n("flangeWidthUpperDeviation");
        QCOMPARE(upper, .1234);
        QCOMPARE(drawingPosition(), initial);
        for (bool visible : {false, true})
        {
            tolerances->setChecked(visible);
            QCOMPARE(drawingPosition(), initial);
        }
        const auto originalSize = w.size();
        w.resize(originalSize + QSize(40, 20));
        QVERIFY(drawingPosition() != initial);
        w.resize(originalSize);
        QCOMPARE(drawingPosition(), initial);
    }
    void compactProfileDrawingTargets()
    {
        pf::TurningProfile profile;
        for (int i = 0; i < 8; ++i)
            profile.outer.append({QString("od%1").arg(i + 1), {30. + 2 * (i % 3)}, {18.}});
        pf::ui::ProfileSection section;
        section.resize(410, 325);
        section.showProfile(profile);
        section.ensurePolished();
        section.grab();
        QSignalSpy edit(&section, &pf::ui::ProfileSection::dimensionRequested);
        for (const auto& land : profile.outer)
            for (bool diameter : {false, true})
            {
                const auto box = section.dimensionBounds(land.id, diameter);
                QVERIFY(!box.isEmpty() && section.rect().contains(box.toAlignedRect()));
                QTest::mouseClick(&section, Qt::LeftButton, Qt::NoModifier, box.center().toPoint());
                QCOMPARE(edit.count(), 1);
                QCOMPARE(edit.takeFirst(), QVariantList({land.id, diameter}));
            }
        profile.outer.first().diameter = {3., -.016, 0.};
        profile.firstEndLeft = true;
        section.showProfile(profile);
        section.grab();
        const auto id = profile.outer.first().id;
        const auto shortLine = section.dimensionLine(id, true);
        const auto outside = section.dimensionBounds(id, true);
        QVERIFY(outside.right() < shortLine.x1() && outside.top() > shortLine.y2());
        QVERIFY(section.rect().contains(outside.toAlignedRect()));
        for (const auto point : {outside.center(), QPointF(shortLine.x1(), outside.center().y())})
        {
            QTest::mouseClick(&section, Qt::LeftButton, Qt::NoModifier, point.toPoint());
            QCOMPARE(edit.count(), 1);
            QCOMPARE(edit.takeFirst(), QVariantList({id, true}));
        }
    }
    void steppedBoreDrawingFitsSheet()
    {
        pf::ui::ProfileSection section;
        section.setContentsMargins(0, 50, 0, 0); // Space occupied by the drawing toolbar.
        const QSize normal(1016, 690), compact(540, 390), transitions(457, 660);
        for (double endLength : {20., 54.})
        {
            pf::TurningProfile profile;
            profile.outer = {{"od1", {82.}, {26.}}, {"od2", {94.}, {13.}}, {"od3", {78.}, {23.}},
                             {"od4", {68.}, {endLength}}};
            profile.inner = {{"id1", {66.}, {16.}}, {"id2", {52.}, {46.}}, {"id3", {58.}, {endLength}}};
            section.showProfile(profile);
            double normalHeight = 0;
            for (const QSize size : {normal, QSize(1125, 1280), QSize(870, 1280), compact, transitions, QSize(252, 470), normal})
            {
                section.setSelection({});
                section.resize(size);
                QVERIFY(!section.grab().isNull());
                const auto sheet = pf::ui::dimensionSheetArea(size, 1, section.fontMetrics(), 1, section.contentsMargins().top());
                verifySheetCenter(section);
                const double height = section.projectPoint(-32.5, -47).y() - section.projectPoint(-32.5, 47).y();
                if (size == normal)
                {
                    const auto extent = QString("L=%1, contour %2 of %3").arg(profile.total()).arg(height).arg(sheet.height());
                    QVERIFY2(height >= sheet.height() * .6, qPrintable(extent));
                    if (normalHeight > 0)
                        QCOMPARE(height, normalHeight);
                    normalHeight = height;
                }
                else if (size.width() < normal.width() && size.height() < normal.height())
                    QVERIFY(height > 0 && height < normalHeight);

                const auto checkDimension = [&](const QString& id, bool diameter)
                {
                    auto label = section.dimensionBounds(id, diameter);
                    const QRectF page(section.contentsRect());
                    if (!sheet.contains(label))
                    {
                        section.setSelection({id}, id, diameter);
                        section.grab();
                        label = section.dimensionBounds(id, diameter);
                    }
                    const auto line = section.dimensionLine(id, diameter);
                    const auto drawn = diameter ? pf::ui::fullDiameterLine(line, label) : line;
                    const auto context = QString("L=%1, %2x%3, %4 %5")
                                             .arg(profile.total()).arg(size.width()).arg(size.height())
                                             .arg(id, diameter ? "diameter" : "length");
                    QVERIFY2(!label.isEmpty() && page.contains(label), qPrintable(context));
                    const auto nominal = diameter ? profile.land(id)->diameter.nominal :
                                         id == "total" ? profile.total() : profile.land(id)->length.nominal;
                    const auto uiLabel = pf::ui::measureDimensionLabel(section.fontMetrics(), nominal, 0, 0, diameter, true);
                    QCOMPARE(label.size(), uiLabel.bounds.size());
                    QVERIFY2(!line.isNull(), qPrintable(context));
                    if (size.width() >= normal.width())
                        QVERIFY2(page.contains(drawn.p1()) && page.contains(drawn.p2()), qPrintable(context));
                };
                for (const auto* chain : {&profile.outer, &profile.inner})
                    for (const auto& land : *chain)
                    {
                        checkDimension(land.id, true);
                        if (!profile.derivedBoreLength(land.id))
                            checkDimension(land.id, false);
                    }
                checkDimension("total", false);
            }
        }
        const auto adapter = qEnvironmentVariable("PARAMFORGE_NAV_PART");
        if (!output.isEmpty() && !adapter.isEmpty())
        {
            pf::ui::Window window;
            QVERIFY(showActive(window));
            QVERIFY(window.openProject(adapter));
            window.resize(1280, 1360);
            showDimensions(window);
            auto* pane = profileEditor(window, "od1/diameter");
            QVERIFY(pane && pane->isVisible());
            screenshot(window, "readable-half-screen-section");
        }
    }
    void drawingWheelZoom()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto shaft = pf::importStep(root.filePath("Модели/Расточка/Полый вал 118 с внутренней дугой R25.step"));
        const auto profile = pf::profileOf(shaft);
        const auto arc = profile.inner.first().id + "/boreArc";
        pf::ui::ProfileSection sheet;
        sheet.setToolbarSize({110, 36});
        sheet.showProfile(profile);
        // The 4K monitor at 150% with the list of dimensions open.
        sheet.resize(2127, 1343);
        sheet.grab();
        const auto width = [&] { return sheet.projectPoint(0, 0).x() - sheet.projectPoint(-118, 0).x(); };
        QVERIFY(width() > 990 && width() < 1250);
        const auto length = sheet.dimensionBounds("total", false);
        QVERIFY(!length.isEmpty() && length.bottom() < sheet.height() - 115);
        QVERIFY(!sheet.dimensionBounds(arc, false).isEmpty());
        QVERIFY(!sheet.dimensionBounds(profile.outer.first().id + "/shoulderRadius", false).isEmpty());
        screenshot(sheet, "drawing-118-large");
        sheet.resize(1120, 780);
        sheet.grab();
        const auto anchor = [&] { return sheet.projectPoint(-13, 27); };
        const auto at = anchor();
        const auto initial = width();
        const auto before = sheet.dimensionBounds(arc, false);
        QVERIFY(!before.isEmpty());
        QSignalSpy opened(&sheet, &pf::ui::ProfileSection::dimensionRequested);
        QSignalSpy changed(&sheet, &pf::ui::ProfileSection::sizeCommitted);
        QSignalSpy fit(&sheet, &pf::ui::ProfileSection::fitAvailabilityChanged);
        QVERIFY(!wheelDrawing(sheet, at, 120, 0, Qt::NoModifier));
        QVERIFY(!wheelDrawing(sheet, at, 0, -40, Qt::NoModifier));
        QCOMPARE(width(), initial);
        QCOMPARE(sheet.dimensionBounds(arc, false), before);
        QVERIFY(wheelDrawing(sheet, at, 360));
        QVERIFY(width() > initial * 1.4 && QLineF(anchor(), at).length() < .01);
        QVERIFY(!fit.isEmpty() && fit.last().at(0).toBool());
        const auto box = sheet.dimensionBounds(arc, false);
        QCOMPARE(box.size(), before.size());
        QVERIFY(QRectF(sheet.rect()).contains(box));
        QTest::mouseClick(&sheet, Qt::LeftButton, Qt::NoModifier, box.center().toPoint());
        QCOMPARE(opened.size(), 1);
        QCOMPARE(opened.takeFirst(), QVariantList({arc, false}));
        screenshot(sheet, "drawing-118-detail");
        const auto p = sheet.rect().center();
        const QPoint delta(-45, 28);
        QTest::mousePress(&sheet, Qt::MiddleButton, Qt::NoModifier, p);
        QMouseEvent move(QEvent::MouseMove, p + delta, sheet.mapToGlobal(p + delta), Qt::NoButton,
                         Qt::MiddleButton, Qt::NoModifier);
        QApplication::sendEvent(&sheet, &move);
        QTest::mouseRelease(&sheet, Qt::MiddleButton, Qt::NoModifier, p + delta);
        sheet.grab();
        QVERIFY(QLineF(anchor(), at + delta).length() < .01);
        const auto afterPan = anchor();
        const double magnified = width();
        sheet.resize(990, 720);
        sheet.grab();
        QCOMPARE(width(), magnified);
        QVERIFY(QLineF(anchor(), afterPan - QPointF(65, 30)).length() < .01);
        QTest::mouseDClick(&sheet, Qt::MiddleButton, Qt::NoModifier, sheet.rect().center());
        sheet.resize(1120, 780);
        sheet.grab();
        QCOMPARE(width(), initial);
        QCOMPARE(anchor(), at);
        QVERIFY(wheelDrawing(sheet, at, 0, -40));
        QVERIFY(width() < initial && QLineF(anchor(), at).length() < .01);
        QCOMPARE(sheet.dimensionBounds("total", false).size(), length.size());
        QTest::keyClick(&sheet, Qt::Key_Escape);
        sheet.grab();
        QCOMPARE(width(), initial);
        QCOMPARE(anchor(), at);
        QVERIFY(changed.isEmpty());

        // Zooming does not turn a contour drag into a view change. Escape
        // cancels the edit first, keeping the detail at its current scale.
        const auto edge = [&] { return sheet.projectPoint(-20, 36); };
        QVERIFY(wheelDrawing(sheet, edge(), 480));
        const auto start = edge().toPoint();
        const auto end = start - QPoint(0, 14);
        const auto atEdge = width();
        QTest::mousePress(&sheet, Qt::LeftButton, Qt::NoModifier, start);
        QMouseEvent drag(QEvent::MouseMove, end, sheet.mapToGlobal(end), Qt::NoButton,
                         Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&sheet, &drag);
        QVERIFY(sheet.movingEdge());
        QVERIFY(!wheelDrawing(sheet, end, 120));
        QCOMPARE(width(), atEdge);
        QTest::keyClick(&sheet, Qt::Key_Escape);
        QTest::mouseRelease(&sheet, Qt::LeftButton, Qt::NoModifier, end);
        sheet.grab();
        QVERIFY(!sheet.movingEdge() && changed.isEmpty());
        QCOMPARE(width(), atEdge);
        QCOMPARE(edge().toPoint(), start);

        const auto middle = sheet.projectPoint(-59, 0);
        QVERIFY(wheelDrawing(sheet, middle, -3600));
        QVERIFY(std::abs(width() / initial - .4) < .001);
        sheet.resetFit();
        sheet.grab();
        const auto rear = sheet.projectPoint(-110, 30);
        QVERIFY(wheelDrawing(sheet, rear, 3600));
        QVERIFY(std::abs(width() / initial - 16.) < .001);
        QVERIFY(QLineF(rear, sheet.projectPoint(-110, 30)).length() < .01);
        for (const auto& key : {arc, profile.outer.first().id + "/shoulderRadius"})
        {
            sheet.setSelection({}, key, false);
            sheet.grab();
            const auto label = sheet.dimensionBounds(key, false);
            QVERIFY2(!label.isEmpty() && QRectF(sheet.contentsRect()).contains(label), qPrintable(key));
            QVERIFY(std::abs(width() / initial - 16.) < .001);
            QVERIFY(QLineF(label.center(), sheet.contentsRect().center()).length() < 100.);
            const auto focused = sheet.projectPoint(0, 0);
            QTest::mouseClick(&sheet, Qt::LeftButton, Qt::NoModifier, label.center().toPoint());
            QCOMPARE(opened.size(), 1);
            QCOMPARE(opened.takeFirst(), QVariantList({key, false}));
            sheet.grab();
            QCOMPARE(sheet.projectPoint(0, 0), focused);
        }

        sheet.resetFit();
        sheet.resize(470, 445);
        sheet.setSelection({}, arc);
        sheet.grab();
        QVERIFY(sheet.selectionOnly());
        const auto pivot = sheet.projectPoint(-18, 26);
        QVERIFY(wheelDrawing(sheet, pivot, 240));
        QVERIFY(sheet.selectionOnly() && sheet.dimensionBounds("total", false).isEmpty());
        QVERIFY(!sheet.dimensionBounds(arc, false).isEmpty());
        QVERIFY(QLineF(sheet.projectPoint(-18, 26), pivot).length() < .01);
        sheet.fitDimensions();
        sheet.grab();
        QVERIFY(!sheet.selectionOnly() && !sheet.dimensionBounds("total", false).isEmpty());
        const auto overview = sheet.projectPoint(-48, 0);
        QVERIFY(wheelDrawing(sheet, overview, 120));
        QVERIFY(QLineF(sheet.projectPoint(-48, 0), overview).length() < .01);
        QCOMPARE(sheet.annotationScale(), 1.);
        QVERIFY(!sheet.selectionOnly());
        pf::ui::PartCanvas sleeve;
        sleeve.resize(1000, 700);
        sleeve.setParameters(pf::Parameters());
        sleeve.grab();
        const auto point = sleeve.projectPoint(-40, 0);
        const auto zero = sleeve.projectPoint(0, 0);
        const auto size = sleeve.dimensionBounds("length").size();
        QVERIFY(!size.isEmpty());
        QTest::mousePress(&sleeve, Qt::MiddleButton, Qt::NoModifier, p);
        QMouseEvent slide(QEvent::MouseMove, p + delta, sleeve.mapToGlobal(p + delta), Qt::NoButton,
                          Qt::MiddleButton, Qt::NoModifier);
        QApplication::sendEvent(&sleeve, &slide);
        QTest::mouseRelease(&sleeve, Qt::MiddleButton, Qt::NoModifier, p + delta);
        sleeve.grab();
        QCOMPARE(sleeve.projectPoint(0, 0), zero + delta);
        QTest::mouseDClick(&sleeve, Qt::MiddleButton, Qt::NoModifier, p);
        sleeve.grab();
        QCOMPARE(sleeve.projectPoint(0, 0), zero);
        QVERIFY(!wheelDrawing(sleeve, point, -120, 0, Qt::NoModifier));
        QCOMPARE(sleeve.projectPoint(0, 0), zero);
        QVERIFY(wheelDrawing(sleeve, point, -120));
        QVERIFY(QLineF(point, sleeve.projectPoint(-40, 0)).length() < .01);
        QVERIFY(QLineF(point, sleeve.projectPoint(0, 0)).length() < QLineF(point, zero).length());
        QCOMPARE(sleeve.dimensionBounds("length").size(), size);
        QSignalSpy edit(&sleeve, &pf::ui::PartCanvas::editRequested);
        QTest::mouseClick(&sleeve, Qt::LeftButton, Qt::NoModifier, sleeve.dimensionBounds("length").center().toPoint());
        QCOMPARE(edit.size(), 1);
        QCOMPARE(edit.takeFirst().first().toString(), "length");
        QTest::mouseDClick(&sleeve, Qt::MiddleButton, Qt::NoModifier, sleeve.rect().center());
        sleeve.grab();
        QCOMPARE(sleeve.projectPoint(0, 0), zero);
    }
    void zoomedOutDrawingShowsSelectedDimension()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto shaft = pf::importStep(root.filePath("Модели/Расточка/Вал 118 с глухой расточкой 64 и дугой R25.step"));
        const auto profile = pf::profileOf(shaft);
        const auto arc = profile.inner.first().id + "/boreArc";
        const auto groove = profile.outer.at(3).id;
        pf::ui::ProfileSection sheet;
        sheet.setToolbarSize({110, 36});
        sheet.showProfile(profile);
        sheet.resize(814, 638);
        sheet.grab();
        const auto width = [&] { return sheet.projectPoint(0, 0).x() - sheet.projectPoint(-118, 0).x(); };
        const auto pivot = [&] { return sheet.projectPoint(-48, 12); };
        const auto at = pivot();
        const auto initial = width();
        QVERIFY(!sheet.selectionOnly());
        QVERIFY(!sheet.dimensionBounds("total", false).isEmpty());
        QVERIFY(!sheet.dimensionBounds(arc, false).isEmpty());

        // The viewport still fits all the text, but the witness lines crowd the reduced section.
        for (int i = 0; i < 6; ++i)
            QVERIFY(wheelDrawing(sheet, at, -120));
        const auto reduced = width();
        QVERIFY(reduced < initial * .45);
        QVERIFY(QLineF(pivot(), at).length() < .01);
        QVERIFY(sheet.selectionOnly());
        QVERIFY(sheet.dimensionBounds("total", false).isEmpty());
        QVERIFY(sheet.dimensionBounds(arc, false).isEmpty());
        QVERIFY(sheet.dimensionBounds(groove, true).isEmpty());
        screenshot(sheet, "zoom-out-clear");

        sheet.setSelection({}, arc);
        sheet.grab();
        const auto label = sheet.dimensionBounds(arc, false);
        QVERIFY(!label.isEmpty() && QRectF(sheet.contentsRect()).contains(label));
        QVERIFY(sheet.dimensionBounds("total", false).isEmpty());
        screenshot(sheet, "zoom-out-radius");
        QSignalSpy opened(&sheet, &pf::ui::ProfileSection::dimensionRequested);
        QTest::mouseClick(&sheet, Qt::LeftButton, Qt::NoModifier, label.center().toPoint());
        QCOMPARE(opened.size(), 1);
        QCOMPARE(opened.takeFirst(), QVariantList({arc, false}));
        sheet.setSelection({}, groove, true);
        sheet.grab();
        QVERIFY(sheet.dimensionBounds(arc, false).isEmpty());
        QVERIFY(!sheet.dimensionBounds(groove, true).isEmpty());
        QVERIFY(sheet.dimensionBounds(profile.outer.at(5).id, true).isEmpty());
        QCOMPARE(width(), reduced);
        QVERIFY(QLineF(pivot(), at).length() < .01);

        sheet.resize(470, 445);
        sheet.grab();
        QVERIFY(sheet.selectionOnly());
        sheet.resize(814, 638);
        sheet.grab();
        QVERIFY(sheet.selectionOnly());
        QVERIFY(wheelDrawing(sheet, at, 720));
        QVERIFY(!sheet.selectionOnly());
        QVERIFY(!sheet.dimensionBounds("total", false).isEmpty());
        QVERIFY(!sheet.dimensionBounds(arc, false).isEmpty());
        QVERIFY(std::abs(width() - initial) < .01);
        QVERIFY(QLineF(pivot(), at).length() < .01);

        QVERIFY(wheelDrawing(sheet, at, 0, -240));
        QVERIFY(sheet.selectionOnly() && !sheet.dimensionBounds(groove, true).isEmpty());
        sheet.fitDimensions();
        sheet.grab();
        QVERIFY(!sheet.selectionOnly() && !sheet.dimensionBounds("total", false).isEmpty());

        // Auto-fit can enlarge the contour once the full set of labels is hidden.
        // Zooming out from there must not briefly bring the labels back.
        sheet.resize(600, 638);
        sheet.resetFit();
        sheet.grab();
        QVERIFY(sheet.selectionOnly());
        for (int i = 0; i < 6; ++i)
        {
            QVERIFY(wheelDrawing(sheet, pivot(), -120));
            QVERIFY(sheet.selectionOnly());
            QVERIFY(sheet.dimensionBounds("total", false).isEmpty());
            QVERIFY(!sheet.dimensionBounds(groove, true).isEmpty());
        }
    }
    void dimensionDisplayMenu()
    {
        using namespace pf::ui;
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto shaft = pf::importStep(root.filePath("Модели/Расточка/Вал 118 с глухой расточкой 64 и дугой R25.step"));
        const auto profile = pf::profileOf(shaft);
        const auto arc = profile.inner.first().id + "/boreArc";
        const auto groove = profile.outer.at(3).id;
        QWidget host;
        ProfileSection sheet(&host);
        Part3D model;
        DrawingToolbar toolbar("test", &sheet, &model, &host);
        toolbar.setDimensionOptions(true);
        sheet.showProfile(profile);
        placeOnPrimary(host);
        host.resize(814, 638);
        sheet.resize(host.size());
        host.show();
        auto* flat = toolbar.findChild<QToolButton*>("testview2D");
        auto* deviations = toolbar.findChild<QToolButton*>("testtoggleTolerances");
        auto* fit = toolbar.findChild<QToolButton*>("testdrawingFitAll");
        QVERIFY(flat && flat->isChecked() && flat->menu() && deviations && fit);
        auto* menu = flat->menu();
        QList<QAction*> choices;
        for (auto* item : menu->actions())
            if (item->isCheckable())
                choices.append(item);
        QCOMPARE(choices.size(), 3);
        auto* automatic = choices.at(0);
        auto* always = choices.at(1);
        auto* hidden = choices.at(2);
        QVERIFY(automatic->isChecked() && !always->isChecked() && !hidden->isChecked());
        QSettings settings;
        const auto key = QStringLiteral("appearance/dimensions");
        const auto original = settings.value(key);
        const auto restore = qScopeGuard([&] {
            if (!automatic->isChecked())
                automatic->trigger();
            if (original.isValid())
                settings.setValue(key, original);
            else
                settings.remove(key);
        });
        QTRY_VERIFY(!sheet.dimensionBounds("total", false).isEmpty() && deviations->isVisible());
        const auto button = flat->mapTo(&host, QPoint());
        const auto pick = [&](QAction* item) {
            QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(item).center());
            return menu->isVisible() && item->isChecked() &&
                   std::count_if(choices.cbegin(), choices.cend(), [](QAction* a) { return a->isChecked(); }) == 1;
        };
        sheet.setSelection({}, arc);
        const auto point = sheet.projectPoint(-56, 12);
        QVERIFY(wheelDrawing(sheet, point, -720));
        QVERIFY(sheet.selectionOnly() && !sheet.dimensionBounds(arc, false).isEmpty());
        QVERIFY(sheet.dimensionBounds("total", false).isEmpty() && sheet.dimensionBounds(groove, true).isEmpty());
        const auto datum = sheet.projectPoint(0, 0);
        QTest::mouseClick(flat, Qt::LeftButton, Qt::NoModifier, {flat->width() - 5, flat->height() / 2});
        QTRY_VERIFY(menu->isVisible());
        screenshot(*menu, "drawing-dimension-menu");
        QSignalSpy closed(menu, &QMenu::aboutToHide);
        QVERIFY(pick(always));
        QTRY_VERIFY(!sheet.selectionOnly() && !sheet.dimensionBounds(groove, true).isEmpty());
        QVERIFY(!sheet.dimensionBounds("total", false).isEmpty() && !sheet.dimensionBounds(arc, false).isEmpty());
        QCOMPARE(settings.value(key).toString(), "always");
        QCOMPARE(sheet.projectPoint(0, 0), datum);
        QCOMPARE(flat->mapTo(&host, QPoint()), button);
        QVERIFY(pick(hidden));
        QTRY_VERIFY(sheet.dimensionBounds(arc, false).isEmpty() && !deviations->isVisible());
        QVERIFY(pick(always));
        QTRY_VERIFY(!sheet.dimensionBounds(arc, false).isEmpty() && deviations->isVisible());
        QCOMPARE(closed.size(), 0);
        QTest::mouseClick(flat, Qt::LeftButton);
        QTRY_VERIFY(!menu->isVisible());
        QVERIFY(wheelDrawing(sheet, point, -120));
        const auto caption = sheet.dimensionBounds("total", false);
        QVERIFY(!caption.isEmpty() && !sheet.dimensionBounds(arc, false).isEmpty());
        const auto zoomed = sheet.projectPoint(0, 0);
        QTest::keyClick(flat, Qt::Key_Down, Qt::AltModifier);
        QTRY_VERIFY(menu->isVisible());
        menu->setActiveAction(hidden);
        QTest::keyClick(menu, Qt::Key_Return);
        QVERIFY(menu->isVisible() && hidden->isChecked() && !always->isChecked() && !automatic->isChecked());
        QTRY_VERIFY(sheet.dimensionBounds("total", false).isEmpty() && !deviations->isVisible());
        QVERIFY(sheet.dimensionBounds(arc, false).isEmpty() && sheet.dimensionBounds(groove, true).isEmpty());
        QCOMPARE(settings.value(key).toString(), "hidden");
        QCOMPARE(sheet.projectPoint(0, 0), zoomed);
        QCOMPARE(flat->mapTo(&host, QPoint()), button);
        QTest::keyClick(menu, Qt::Key_Escape);
        QTRY_VERIFY(!menu->isVisible());
        QSignalSpy opened(&sheet, &ProfileSection::dimensionRequested);
        QTest::mouseClick(&sheet, Qt::LeftButton, Qt::NoModifier, caption.center().toPoint());
        QCOMPARE(opened.size(), 0);
        sheet.setSelection({}, groove, true);
        sheet.grab();
        QVERIFY(sheet.dimensionBounds(groove, true).isEmpty());
        screenshot(sheet, "drawing-dimensions-hidden");

        // A newly created drawing uses the same setting, including the built-in sleeve.
        QWidget second;
        PartCanvas sleeve(&second);
        Part3D otherModel;
        DrawingToolbar other("other", &sleeve, &otherModel, &second);
        sleeve.resize(900, 630);
        sleeve.setParameters(pf::Parameters{});
        sleeve.grab();
        QVERIFY(sleeve.dimensionBounds("length").isEmpty());
        toolbar.selectMode(1);
        QVERIFY(!flat->menu());
        toolbar.selectMode(0);
        QCOMPARE(flat->menu(), menu);
        QVERIFY(hidden->isChecked() && !menu->isVisible());
        QTest::mouseClick(flat, Qt::LeftButton);
        QTRY_VERIFY(menu->isVisible());
        QVERIFY(pick(automatic));
        QTRY_VERIFY(sheet.selectionOnly() && deviations->isVisible() && deviations->isChecked());
        QVERIFY(!sheet.dimensionBounds(groove, true).isEmpty() && sheet.dimensionBounds(arc, false).isEmpty());
        QCOMPARE(sheet.projectPoint(0, 0), zoomed);
        QCOMPARE(settings.value(key).toString(), "auto");
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->mapFromGlobal(sheet.mapToGlobal(QPoint(20, 100))));
        QTRY_VERIFY(!menu->isVisible());
        sleeve.grab();
        QVERIFY(!sleeve.dimensionBounds("length").isEmpty());

        sheet.setSurfaceTable(true);
        sheet.resize(348, 300);
        sheet.resetFit();
        sheet.grab();
        QVERIFY(sheet.dimensionBounds("total", false).isEmpty());
        always->trigger();
        sheet.grab();
        QVERIFY(!sheet.dimensionBounds("total", false).isEmpty() && !sheet.dimensionBounds(arc, false).isEmpty());
        sheet.resize(348, 280);
        sheet.grab();
        const auto pivot = sheet.projectPoint(-59, 0);
        const auto fillet = profile.outer.first().id + "/shoulderRadius";
        QVERIFY(wheelDrawing(sheet, pivot, -720));
        QVERIFY(!sheet.dimensionBounds(groove, true).isEmpty());
        QVERIFY(!sheet.dimensionBounds(arc, false).isEmpty() && !sheet.dimensionBounds(fillet, false).isEmpty());
        QVERIFY(QLineF(pivot, sheet.projectPoint(-59, 0)).length() < .01);
        const auto reduced = sheet.projectPoint(0, 0);
        hidden->trigger();
        sheet.grab();
        QCOMPARE(sheet.projectPoint(0, 0), reduced);
        QVERIFY(sheet.dimensionBounds(arc, false).isEmpty());
        always->trigger();
        sheet.grab();
        QCOMPARE(sheet.projectPoint(0, 0), reduced);
        QVERIFY(sheet.annotationScale() < 1.);
        const auto radius = sheet.dimensionBounds(arc, false);
        QVERIFY(!radius.isEmpty() && QRectF(sheet.contentsRect()).contains(radius));
        QTest::mouseClick(&sheet, Qt::LeftButton, Qt::NoModifier, radius.center().toPoint());
        QCOMPARE(opened.size(), 1);
        QCOMPARE(opened.takeFirst(), QVariantList({arc, false}));
        const auto start = pivot.toPoint();
        const auto end = start + QPoint(15, 7);
        QTest::mousePress(&sheet, Qt::MiddleButton, Qt::NoModifier, start);
        QMouseEvent move(QEvent::MouseMove, QPointF(end), sheet.mapToGlobal(QPointF(end)),
                         Qt::NoButton, Qt::MiddleButton, Qt::NoModifier);
        QApplication::sendEvent(&sheet, &move);
        QTest::mouseRelease(&sheet, Qt::MiddleButton, Qt::NoModifier, end);
        sheet.grab();
        QCOMPARE(sheet.dimensionBounds(arc, false), radius.translated(end - start));
        sheet.resetFit();
        hidden->trigger();
        sheet.grab();
        QTRY_VERIFY(!fit->isVisible());
        QVERIFY(sheet.dimensionBounds("total", false).isEmpty() && sheet.dimensionBounds(arc, false).isEmpty());
        automatic->trigger();
        QTRY_VERIFY(fit->isVisible());
    }
    void drawingZoomToolbar()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w, false, TestLayout::Wide));
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        QVERIFY(w.openProject(root.filePath("Модели/Расточка/Полый вал 118 с внутренней дугой R25.step")));
        showDimensions(w);
        auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
        QVERIFY(part);
        auto* sheet = part->findChild<pf::ui::ProfileSection*>("profileSection");
        auto* fit = part->findChild<QToolButton*>("profiledrawingFitAll");
        auto* flat = part->findChild<QToolButton*>("profileview2D");
        auto* solid = part->findChild<QToolButton*>("profileview3D");
        QVERIFY(sheet && flat && solid && fit);
        QTRY_VERIFY(w.isReady() && sheet->isVisible() && !sheet->dimensionBounds("total", false).isEmpty());
        QTRY_VERIFY(!fit->isVisible());
        const auto params = w.parameters().json();
        const auto width = [&] { return sheet->projectPoint(0, 0).x() - sheet->projectPoint(-118, 0).x(); };
        const auto initial = width();
        const auto anchor = [&] { return sheet->projectPoint(-18, 30); };
        const auto at = anchor();
        const auto modePosition = flat->mapTo(part, QPoint());
        QWheelEvent wheel(at, sheet->mapToGlobal(at), {}, {0, 600}, Qt::NoButton, Qt::ControlModifier,
                          Qt::NoScrollPhase, false);
        QApplication::sendEvent(sheet, &wheel);
        QTRY_VERIFY(fit->isVisible() && width() > 1.9 * initial);
        QCOMPARE(flat->mapTo(part, QPoint()), modePosition);
        QVERIFY(QLineF(anchor(), at).length() < .01);
        const auto zoomed = width();
        QTest::mouseClick(solid, Qt::LeftButton);
        QTRY_VERIFY(!sheet->isVisible() && solid->isChecked());
        QTest::mouseClick(flat, Qt::LeftButton);
        QTRY_VERIFY(sheet->isVisible() && flat->isChecked() && fit->isVisible());
        sheet->grab();
        QCOMPARE(width(), zoomed);
        QVERIFY(QLineF(anchor(), at).length() < .01);
        const auto opposite = pf::profileOf(w.parameters()).outer.last().id;
        part->showDrawingSize(opposite, false);
        QTRY_VERIFY(sheet->contentsRect().contains(sheet->dimensionBounds(opposite, false).toAlignedRect()));
        QCOMPARE(width(), zoomed);
        QTest::keyClick(w.windowHandle(), Qt::Key_Escape);
        QTest::mouseClick(fit, Qt::LeftButton);
        QTRY_VERIFY(!fit->isVisible() && !sheet->dimensionBounds("total", false).isEmpty());
        QCOMPARE(width(), initial);
        QCOMPARE(flat->mapTo(part, QPoint()), modePosition);
        QCOMPARE(w.parameters().json(), params);
    }
    void drawingPanAndSelection()
    {
        pf::TurningProfile profile;
        for (int i = 0; i < 10; ++i)
            profile.outer.append({QString("step%1").arg(i), {60. + i}, {12.}});
        profile.inner = {{"through", {25.}, {120.}}};
        pf::ui::ProfileSection section;
        section.resize(270, 520);
        section.showProfile(profile);
        section.grab();
        const auto page = pf::ui::dimensionSheetArea(section.size(), 1, section.fontMetrics());
        QString outside;
        for (const auto& land : profile.outer)
            if (!page.contains(section.dimensionBounds(land.id, true)))
                outside = land.id;
        QVERIFY(!outside.isEmpty());
        const auto before = section.projectPoint(0, 0);
        section.setSelection({outside}, outside, true);
        section.grab();
        const auto label = section.dimensionBounds(outside, true);
        QVERIFY(page.contains(label));
        QSignalSpy opened(&section, &pf::ui::ProfileSection::dimensionRequested);
        QTest::mouseClick(&section, Qt::LeftButton, Qt::NoModifier, label.center().toPoint());
        QCOMPARE(opened.count(), 1);
        QCOMPARE(opened.takeFirst(), QVariantList({outside, true}));
        const auto shift = before - section.projectPoint(0, 0);
        QVERIFY(std::abs(shift.x()) > 1);
        const auto start = section.rect().center();
        QTest::mousePress(&section, Qt::MiddleButton, Qt::NoModifier, start);
        const auto end = start + QPoint(shift.x() > 0 ? 20 : -20, 0);
        QMouseEvent move(QEvent::MouseMove, QPointF(end), section.mapToGlobal(QPointF(end)),
                         Qt::NoButton, Qt::MiddleButton, Qt::NoModifier);
        QApplication::sendEvent(&section, &move);
        QTest::mouseRelease(&section, Qt::MiddleButton, Qt::NoModifier, end);
        section.grab();
        QCOMPARE(section.dimensionBounds(outside, true).left() - label.left(), double(end.x() - start.x()));
        QCOMPARE(opened.count(), 0);
    }
    void sleeveCentersWithRoomAboveAndBelow()
    {
        pf::Parameters sleeve;
        sleeve.set("length", 220.);
        pf::ui::PartCanvas drawing;
        drawing.setContentsMargins(0, 48, 0, 0);
        drawing.setParameters(sleeve);
        for (const auto size : {QSize(457, 660), QSize(900, 820)})
        {
            drawing.resize(size);
            QVERIFY(!drawing.grab().isNull());
            verifySheetCenter(drawing);
            for (const auto& dimension : pf::dimensions())
                QVERIFY(QRectF(drawing.contentsRect()).contains(drawing.dimensionBounds(dimension.nominal)));
        }
    }
    void editSeveralSurfaces()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w, false));
        const QDir root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        QVERIFY(w.openProject(root.filePath("Модели/Втулка с расточкой 28 мм.step")));
        useHollowStockWithoutDrill(w);
        w.resize(1290, 900);
        w.selectMachiningSection(3);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* rows = tech->findChild<QListWidget*>("profileSurfaces");
        auto* table = tech->findChild<QTableWidget*>("cutPreviewPass");
        auto* feed = tech->findChild<QDoubleSpinBox*>("profileFeed");
        auto* finish = tech->findChild<QDoubleSpinBox*>("profileFinishFeed");
        auto* speed = tech->findChild<QDoubleSpinBox*>("profileSpeed");
        auto* rpm = tech->findChild<QDoubleSpinBox*>("profileFixedRpm");
        auto* reset = tech->findChild<QPushButton*>("profileAutoRpm");
        auto* picker = tech->findChild<QComboBox*>("profileCutTool");
        QVERIFY(rows && feed && table && rpm && speed && finish && reset && picker);
        QTRY_VERIFY(w.isReady() && rows->isVisible() && rows->count() == 6);
        const auto initial = pf::profileOf(w.parameters());
        const auto click = [&](int row, Qt::KeyboardModifiers keys = Qt::NoModifier, int x = 56)
        {
            rows->scrollToItem(rows->item(row));
            const auto rect = rows->visualItemRect(rows->item(row));
            const auto p = QPoint(x > 0 ? x : rect.width() + x, rect.center().y());
            QCOMPARE(rows->itemAt(p), rows->item(row));
            QTest::mouseClick(rows->viewport(), Qt::LeftButton, keys, p);
        };
        const auto picked = [&]
        {
            QSet<QString> result;
            for (auto* item : rows->selectedItems())
                result.insert(item->data(Qt::UserRole).toString());
            return result;
        };
        const auto id = [&](int index) { return rows->item(index)->data(Qt::UserRole).toString(); };
        const QSet<QString> adjacent{id(1), id(2), id(3)};
        const QSet<QString> separate{id(1), id(3), id(4)};
        const auto front = id(1), other = id(3);
        click(1);
        click(3, Qt::ShiftModifier);
        QCOMPARE(picked(), adjacent);
        QVERIFY(!picker->isVisible());
        const auto joined = rows->viewport()->grab().toImage();
        const auto factor = joined.devicePixelRatio();
        const int boundary = qRound(rows->visualItemRect(rows->item(2)).top() * factor);
        int stripe = -1;
        for (int x = 0; x < qRound(12 * factor); ++x)
            if (joined.pixelColor(x, boundary) == pf::ui::accentColor())
                stripe = x;
        QVERIFY(stripe >= 0);
        for (int y = boundary - 4; y <= boundary + 4; ++y)
            QCOMPARE(joined.pixelColor(stripe, y), pf::ui::accentColor());
        click(2, Qt::ControlModifier);
        click(4, Qt::ControlModifier);
        QCOMPARE(picked(), separate);
        QVERIFY(rows->viewport()->grab().toImage().pixelColor(stripe, boundary) != pf::ui::accentColor());
        click(1, Qt::NoModifier, -76);
        QTRY_VERIFY(feed->hasFocus());
        const auto beforeBatch = w.parameters();
        QTest::keyClicks(feed, "0.237");
        QTest::keyClick(feed, Qt::Key_Return);
        QCOMPARE(picked(), separate);
        QTRY_VERIFY(w.isReady());
        const auto batch = w.parameters();
        QVERIFY(batch != beforeBatch);
        QTest::keyClick(w.windowHandle(), Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(w.parameters(), beforeBatch);
        QCOMPARE(picked(), separate);
        QTest::keyClick(w.windowHandle(), Qt::Key_Y, Qt::ControlModifier);
        QCOMPARE(w.parameters(), batch);
        QTRY_VERIFY(w.isReady());
        QCOMPARE(picked(), separate);
        click(3, Qt::NoModifier, -126);
        QTRY_VERIFY(rpm->hasFocus());
        QTest::keyClicks(rpm, "357");
        QTest::keyClick(rpm, Qt::Key_Return);
        QTRY_VERIFY(w.isReady() && reset->isVisible() && !speed->isEnabled());
        const auto updated = pf::profileOf(w.parameters());
        for (int i = 0; i < initial.cuts.size(); ++i)
        {
            const auto& a = initial.cuts[i];
            const auto& b = updated.cuts[i];
            QCOMPARE(a.surface, b.surface);
            QCOMPARE(b.feed, separate.contains(b.surface) ? .237 : a.feed);
            QCOMPARE(b.fixedRpm, separate.contains(b.surface) ? 357 : 0);
            QCOMPARE(b.finishFeed, a.finishFeed);
            QCOMPARE(b.speed, a.speed);
            QCOMPARE(b.tool, a.tool);
            QCOMPARE(b.depth, a.depth);
        }
        QCOMPARE(picked(), separate);
        QSet<QString> seen;
        QTRY_VERIFY(table->rowCount() > 2);
        for (int i = 1; i < table->rowCount(); ++i)
        {
            seen.insert(table->item(i, 0)->data(Qt::UserRole + 2).toString());
            QCOMPARE(table->item(i, 3)->text(), QString("357"));
        }
        QCOMPARE(seen, (QSet<QString>{front, other}));
        auto font = table->horizontalHeader()->font();
        font.setBold(true);
        QCOMPARE(table->horizontalHeaderItem(3)->text(), QString("об/мин"));
        // The pass table uses 4 px on each side, unlike the default 8 px header.
        QVERIFY(table->columnWidth(3) >= QFontMetrics(font).horizontalAdvance("об/мин") + 2 * 4);
        QVERIFY(table->columnWidth(3) >= table->horizontalHeader()->sectionSizeHint(3));
        const auto beforeSort = w.parameters();
        for (const auto& action : {"surfaceToolOrder", "surfaceOperationOrder", "surfaceProgramOrder"})
        {
            auto* order = tech->findChild<QAbstractButton*>(action);
            QVERIFY(order && order->isVisible());
            QTest::mouseClick(order, Qt::LeftButton);
            QCOMPARE(picked(), separate);
            QCOMPARE(w.parameters(), beforeSort);
            if (order->objectName() == "surfaceToolOrder")
                QCOMPARE(id(3), initial.cuts[4].surface);
            if (order->objectName() == "surfaceOperationOrder")
                QCOMPARE(id(1), QString("back"));
        }
        QCOMPARE(id(1), front);
        QCOMPARE(id(3), other);
        QVERIFY(rows->item(1)->toolTip().contains("357 об/мин"));
        QTest::mouseClick(reset, Qt::LeftButton);
        QTRY_VERIFY(w.isReady() && speed->isEnabled() && !reset->isVisible());
        QVERIFY(rows->item(1)->toolTip().contains("м/мин"));
        for (const auto& c : pf::profileOf(w.parameters()).cuts)
            QCOMPARE(c.fixedRpm, 0);
        click(1);
        click(2, Qt::ShiftModifier);
        QCOMPARE(feed->text(), QString("Разные"));
        QVERIFY(picker->isVisible());
        feed->setFocus();
        feed->selectAll();
        QTest::keyClicks(feed, "0,237");
        QTest::keyClick(feed, Qt::Key_Return);
        QCOMPARE(pf::profileOf(w.parameters()).cuts[2].feed, .237);
        QCOMPARE(rows->selectedItems().size(), 2);
        QTest::mouseClick(tech->findChild<QToolButton*>("profileNoFinish"), Qt::LeftButton);
        QVERIFY(!finish->isVisible());
        const auto after = pf::profileOf(w.parameters());
        for (int i = 0; i < initial.cuts.size(); ++i)
            QCOMPARE(after.cuts[i].finishPass, i == 1 || i == 2 ? false : initial.cuts[i].finishPass);
        click(1);
        QCOMPARE(rows->selectedItems().size(), 1);
        QTRY_VERIFY(w.isReady());
        w.resize(1290, 1530);
        click(0);
        click(rows->count() - 1, Qt::ShiftModifier);
        QTRY_VERIFY(table->rowCount() > 9);
        if (w.height() >= 1400)
            QTRY_COMPARE(table->verticalScrollBar()->maximum(), 0);
        click(1);
        auto* splitter = tech->findChild<QSplitter*>();
        QVERIFY(splitter);
        w.resize(w.minimumSize());
        QTRY_VERIFY(rows->verticalScrollBar()->maximum() > 0);
        splitter->setSizes({1, 2000});
        const auto roomForRows = [&] {
            for (int i = 0; i < rows->count(); ++i)
                if (rows->visualItemRect(rows->item(i)).height() < rows->sizeHintForRow(i))
                    return false;
            return true;
        };
        QTRY_VERIFY(roomForRows());
        const int right = rows->viewport()->width();
        const auto* toolHeader = tech->findChild<QAbstractButton*>("surfaceToolOrder");
        QVERIFY(toolHeader && toolHeader->isVisible());
        const int afterTool = toolHeader->mapTo(tech, QPoint(toolHeader->width(), 0)).x() -
                              rows->viewport()->mapTo(tech, QPoint()).x();
        const auto fm = rows->fontMetrics();
        QVERIFY(right - afterTool >= fm.horizontalAdvance("Обороты") + fm.horizontalAdvance("Подача, мм/об"));
        // Click inside the rpm range at the splitter's left stop.
        click(1, Qt::NoModifier, afterTool + fm.horizontalAdvance("Обороты") / 2);
        QTRY_VERIFY(rpm->hasFocus());
        QVERIFY(table->columnWidth(0) >= QFontMetrics(font).horizontalAdvance("Проход") + 12);
        click(0);
        click(3, Qt::ShiftModifier);
        QTRY_VERIFY(w.isReady() && table->rowCount() > 2);
        const auto wrapped = [&]
        {
            for (int i = 1; i < table->rowCount(); ++i)
                if (table->item(i, 0)->text().contains('\n'))
                    return i;
            return 0;
        };
        QTRY_VERIFY(wrapped() > 0);
        const int row = wrapped();
        QVERIFY(table->rowHeight(row) >= static_cast<QAbstractItemView*>(table)->sizeHintForRow(row));
        const auto frames = table->item(row, 4)->text();
        w.resize(1290, 900);
        splitter->setSizes({620, 480});
        QTRY_COMPARE(wrapped(), 0);
        QCOMPARE(table->item(row, 4)->text(), frames);
    }
    void mixedToolAndDrillSelection()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        auto p = pf::importStep(root.filePath("Модели/Втулка с расточкой 28 мм.step"));
        auto source = pf::profileOf(p);
        source.tools.append({"spare", "Наружный резец", false, 5, 1, 0, 0, .4});
        source.cuts[1].tool = "spare";
        source.cuts[1].finishPass = false;
        source.cuts[1].speed = 95;
        source.cuts[2].fixedRpm = 380;
        p.set("turning", source.json());
        pf::ui::Window w;
        QVERIFY(showActive(w));
        w.setParameters(p);
        w.selectMachiningSection(3);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* list = tech->findChild<QListWidget*>("profileSurfaces");
        auto* speed = tech->findChild<QDoubleSpinBox*>("profileSpeed");
        auto* finish = tech->findChild<QDoubleSpinBox*>("profileFinishFeed");
        auto* feed = tech->findChild<QDoubleSpinBox*>("profileFeed");
        auto* rpm = tech->findChild<QDoubleSpinBox*>("profileFixedRpm");
        auto* tool = tech->findChild<QComboBox*>("profileCutTool");
        auto* reset = tech->findChild<QPushButton*>("profileAutoRpm");
        auto* on = tech->findChild<QToolButton*>("profileFinishPass");
        auto* off = tech->findChild<QToolButton*>("profileNoFinish");
        QVERIFY(tech && list && speed && finish && feed && rpm && tool && reset && on && off);
        QTRY_VERIFY(list->isVisible() && list->count() == 7);
        list->setCurrentRow(1);
        list->setFocus();
        QTest::keyClick(list, Qt::Key_Down, Qt::ShiftModifier);
        QCOMPARE(list->selectedItems().size(), 2);
        QCOMPARE(tool->currentIndex(), -1);
        QCOMPARE(rpm->text(), QString("Разные"));
        QVERIFY(!speed->isEnabled() && !finish->isVisible() && !on->isChecked() && !off->isChecked());
        QTest::mouseClick(reset, Qt::LeftButton);
        QVERIFY(speed->isEnabled() && speed->text() == "Разные");
        const auto automatic = pf::profileOf(w.parameters());
        QCOMPARE(automatic.cuts[1].speed, 95.);
        QCOMPARE(automatic.cuts[2].speed, source.cuts[2].speed);
        QCOMPARE(automatic.cuts[2].fixedRpm, 0);
        QTest::mouseClick(on, Qt::LeftButton);
        QVERIFY(finish->isVisible());
        tool->setCurrentIndex(tool->findData("spare"));
        finish->setValue(.117);
        speed->setValue(97.);
        const auto both = pf::profileOf(w.parameters());
        for (const int index : {1, 2})
        {
            QCOMPARE(both.cuts[index].tool, "spare");
            QCOMPARE(both.cuts[index].speed, 97.);
            QCOMPARE(both.cuts[index].finishFeed, .117);
            QVERIFY(both.cuts[index].finishPass);
        }
        QCOMPARE(both.cuts.front().tool, source.cuts.front().tool);
        QTRY_VERIFY(w.isReady());
        QListWidgetItem* drill = nullptr;
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->data(Qt::UserRole).toString() == "drill")
                drill = list->item(i);
        QVERIFY(drill);
        list->scrollToItem(drill);
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::ControlModifier,
                          QPoint(55, list->visualItemRect(drill).center().y()));
        QCOMPARE(list->selectedItems().size(), 3);
        QVERIFY(!tool->isVisible() && !speed->isEnabled() && !finish->isVisible() && rpm->isVisible());
        QCOMPARE(feed->text(), QString("Разные"));
        QCOMPARE(rpm->text(), QString("Разные"));
        feed->setValue(.156);
        rpm->setValue(423);
        QTRY_VERIFY(w.isReady());
        auto mixed = pf::profileOf(w.parameters());
        QCOMPARE(mixed.drilling.rpm, 423);
        QCOMPARE(mixed.drilling.feed, .156);
        for (const int index : {1, 2})
        {
            QCOMPARE(mixed.cuts[index].feed, .156);
            QCOMPARE(mixed.cuts[index].fixedRpm, 423);
            QCOMPARE(mixed.cuts[index].finishFeed, .117);
        }
        QCOMPARE(mixed.cuts[0].feed, source.cuts[0].feed);
        QCOMPARE(mixed.cuts[0].fixedRpm, 0);
        QTest::mouseClick(reset, Qt::LeftButton);
        QCOMPARE(rpm->text(), QString("Авто"));
        QVERIFY(speed->isEnabled());
        QCOMPARE(speed->text(), QString("Разные"));
        speed->setValue(67.);
        QTRY_VERIFY(w.isReady());
        const auto batch = pf::profileOf(w.parameters());
        QCOMPARE(batch.drilling.rpm, 0);
        QCOMPARE(batch.drilling.speed, 67.);
        for (const int index : {1, 2})
        {
            QCOMPARE(batch.cuts[index].fixedRpm, 0);
            QCOMPARE(batch.cuts[index].speed, 67.);
            QCOMPARE(batch.cuts[index].feed, .156);
        }
        QCOMPARE(batch.cuts[0].speed, source.cuts[0].speed);
        auto* passes = tech->findChild<QTableWidget*>("cutPreviewPass");
        QTRY_VERIFY(passes && passes->rowCount() > 2);
        int target = 0;
        for (int i = 1; i < passes->rowCount(); ++i)
            if (passes->item(i, 0)->data(Qt::UserRole + 2).toString() == "drill")
                target = i;
        QVERIFY(target > 0);
        QSignalSpy opened(tech, &pf::ui::ProfileView::programRequested);
        auto* link = passes->item(target, 4);
        const auto line = link->data(Qt::UserRole).toInt();
        passes->scrollToItem(link);
        QTest::mouseClick(passes->viewport(), Qt::LeftButton, Qt::NoModifier, passes->visualItemRect(link).center());
        QCOMPARE(opened.size(), 1);
        QCOMPARE(opened.front().at(1).toString(), "drill");
        QCOMPARE(opened.front().at(2).toInt(), line);
        QTRY_VERIFY(w.inspection->isVisible());
    }
    void profileRouteListFitsAvailableHeight()
    {
        pf::Parameters parameters;
        pf::TurningProfile profile;
        for (int i = 0; i < 12; ++i)
            profile.outer.append({QString("od%1").arg(i + 1), {86. - i * 2}, {26.}});
        pf::proposeRoute(profile, parameters);
        parameters.set("turning", profile.json());
        pf::ui::ProfileView tech(true);
        tech.setParameters(pf::resolveProfile(parameters));
        tech.setSection(2);
        auto* list = tech.findChild<QListWidget*>("profileSurfaces");
        QVERIFY(list && list->count() == profile.cuts.size());
        auto* form = list->parentWidget()->findChild<QScrollArea*>();
        QVERIFY(form);
        const auto margins = list->parentWidget()->layout()->contentsMargins();
        QCOMPARE(margins.left(), pf::ui::ContentSideInset);
        QCOMPARE(margins.right(), pf::ui::ContentSideInset);
        QCOMPARE(form->widget()->layout()->contentsMargins().left(), 0);
        for (const int height : {1500, 380, 1500})
        {
            tech.resize(1100, height);
            tech.grab();
            QVERIFY(form->height() >= height * .4);
            if (height == 380)
                QVERIFY(list->verticalScrollBar()->maximum() > 0);
            else
            {
                QCOMPARE(list->verticalScrollBar()->maximum(), 0);
                QVERIFY(list->viewport()->rect().contains(list->visualItemRect(list->item(list->count() - 1))));
            }
        }
        profile.outer[2].name = "Посадка под подшипник";
        profile.outer[2].length.nominal = 24.5;
        parameters.set("turning", profile.json());
        tech.setParameters(parameters);
        QListWidgetItem* edited = nullptr;
        for (int i = 0; i < list->count(); ++i)
        {
            auto* row = list->item(i);
            const auto id = row->data(Qt::UserRole).toString();
            if (id == "od3")
                edited = row;
            if (id == "front" || id == "back")
                QVERIFY(!row->text().contains("Ø"));
        }
        QVERIFY(edited);
        for (const auto& text : {edited->text(), edited->toolTip(), edited->data(Qt::AccessibleTextRole).toString()})
        {
            QVERIFY(text.contains("Посадка под подшипник"));
            QVERIFY(text.contains("Ø82 × 24,5 мм"));
        }
        const int row = list->row(edited);
        list->setFixedWidth(156);
        tech.grab();
        QCOMPARE(list->horizontalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
        QVERIFY(list->sizeHintForRow(row) > 2 * list->fontMetrics().height());
        QCOMPARE(list->visualItemRect(edited).width(), list->viewport()->width());
    }
    void splitBoreSetupCaption()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        pf::TurningProfile profile;
        profile.outer = {{"seat", {75.}, {138.}}};
        profile.inner = {{"bore", {52.}, {138.}}};
        pf::proposeRoute(profile, p);
        pf::ui::ProfileView tech(true);
        auto* label = tech.findChild<QLabel*>("assignedOperation");
        auto* list = tech.findChild<QListWidget*>("profileSurfaces");
        QVERIFY(label && list);
        for (const double length : {138., 55., 138.})
        {
            profile.outer.first().length.nominal = length;
            p.set("turning", profile.json());
            tech.setParameters(pf::resolveProfile(p));
            tech.selectCut("bore");
            const bool split = length == 138.;
            QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), "bore");
            QCOMPARE(list->currentItem()->text().contains("010 + 020"), split);
            QCOMPARE(label->text().contains("020"), split);
            QCOMPARE(label->text(), split ? QStringLiteral("Операция 010 — 69,8 мм\nОперация 020 — 69,8 мм")
                                          : QStringLiteral("Операция 010"));
            QVERIFY(label->wordWrap());
            if (split)
            {
                tech.setSection(1);
                auto* tools = tech.findChild<QTableWidget*>("profileToolLibrary");
                tools->setCurrentCell(toolRow(tools, "boring"), 0);
                auto* fit = tech.findChild<QDoubleSpinBox*>("profileReach");
                QVERIFY(fit && fit->toolTip().contains("69,8") && !fit->toolTip().contains("138"));
                QVERIFY(fit->toolTip().contains("010") && fit->toolTip().contains("020"));
                tech.selectCut("bore");
            }
        }
        if (!output.isEmpty())
        {
            tech.resize(970, 690);
            tech.show();
            screenshot(tech, "transition-split-depths");
        }
    }
    void cutEditorsFromProgram()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        auto p = pf::importStep(root.filePath("Модели/Втулка с расточкой 28 мм.step"));
        pf::ui::Window w;
        w.resize(960, 480);
        QVERIFY(showActive(w));
        w.setParameters(p);
        w.selectMachiningSection(0);
        QTRY_VERIFY(w.isReady());
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* tree = w.inspection->manager;
        auto* list = tech->findChild<QListWidget*>("profileSurfaces");
        auto* summary = tech->findChild<QLabel*>("cutPreviewSummary");
        auto* pass = tech->findChild<QTableWidget*>("cutPreviewPass");
        auto* open = w.findChild<QToolButton*>("returnToSection");
        auto* finish = tech->findChild<QDoubleSpinBox*>("profileFinishFeed");
        auto* feed = tech->findChild<QDoubleSpinBox*>("profileFeed");
        auto* rpm = tech->findChild<QDoubleSpinBox*>("profileFixedRpm");
        auto* speed = tech->findChild<QDoubleSpinBox*>("profileSpeed");
        QVERIFY(tree && list && summary && pass && open && finish && feed && rpm && speed);
        const auto program = w.currentProject()->programs.first();
        const auto& steps = program.transitions;
        int rough = -1, fine = -1, drill = -1;
        for (int i = 0; i < steps.size(); ++i)
        {
            if (steps[i].kind == "drill")
                drill = i;
            else if (!steps[i].finishing && steps[i].strokes.size() >= 2)
                rough = i;
        }
        QVERIFY(rough >= 0 && drill >= 0);
        for (int i = 0; i < steps.size(); ++i)
            if (steps[i].surface == steps[rough].surface && steps[i].finishing)
                fine = i;
        QVERIFY(fine >= 0);
        const auto click = [&](int row, int field)
        {
            auto* step = tree->topLevelItem(0)->child(row);
            step->setExpanded(true);
            auto* node = step->child(field);
            tree->scrollToItem(node);
            const auto rect = tree->visualItemRect(node);
            const QPoint position(rect.right() - 24, rect.center().y());
            QCOMPARE(tree->itemAt(position), node);
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, position);
        };
        click(fine, 1);
        QTRY_VERIFY(finish->hasFocus() && finish->visibleRegion().boundingRect().contains(finish->rect()));
        QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), steps[fine].surface);
        QCOMPARE(finish->value(), steps[fine].feed);
        QCOMPARE(feed->value(), steps[rough].feed);
        QVERIFY(pass->currentRow() > 0 && pass->item(pass->currentRow(), 0)->text().contains("Чистовой"));
        QVERIFY(summary->text().contains(pf::localized(steps[fine].rpm) + " об/мин"));
        const auto row = list->visualItemRect(list->currentItem());
        const int half = std::max(list->fontMetrics().horizontalAdvance("0,001") + 12,
                                   list->fontMetrics().horizontalAdvance("Чист.") + 16);
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                          {row.right() - 8 - 3 * half / 2, row.center().y()});
        QTRY_VERIFY(feed->hasFocus());
        QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                          {row.right() - 8 - half / 2, row.center().y()});
        QTRY_VERIFY(finish->hasFocus());
        const double changed = finish->value() + .01;
        finish->setValue(changed);
        QTRY_VERIFY(w.isReady());
        QVERIFY(pass->currentRow() > 0 && pass->item(pass->currentRow(), 0)->text().contains("Чистовой"));
        QVERIFY(list->currentItem()->toolTip().contains(pf::localized(changed)));
        QVERIFY(open->isVisible() && open->text().contains("УП"));
        open->click();
        QCOMPARE(w.inspection->selectedTransitions(), QSet<QString>{steps[fine].id});
        QCOMPARE(w.currentProject()->programs.first().transitions[fine].feed, changed);
        QCOMPARE(w.currentProject()->programs.first().transitions[rough].feed, steps[rough].feed);
        click(rough, 2);
        QTRY_VERIFY(speed->hasFocus());
        QCOMPARE(rpm->text(), QString("Авто"));
        pass->setCurrentCell(2, 0);
        const auto caption = pass->currentItem()->text();
        auto* path = tech->findChild<pf::ui::TrajectoryCanvas*>("cutPreviewPath");
        Q_EMIT path->blockClicked(steps[rough].blocks[steps[rough].strokes.first().moveCount], Qt::NoModifier);
        QCOMPARE(w.inspection->selectedTransitions(), QSet<QString>{steps[rough].id});
        QTest::keyClick(tree, Qt::Key_F2);
        QTRY_VERIFY(feed->hasFocus());
        QCOMPARE(pass->currentItem()->text(), caption);
        QTest::keyClick(&w, Qt::Key_Left, Qt::AltModifier);
        QTRY_VERIFY(w.inspection->isVisible());
        click(drill, 2);
        QTRY_VERIFY(rpm->hasFocus() && !speed->isEnabled());
        QCOMPARE(rpm->value(), 340.);
        QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), "drill");
        QVERIFY(summary->text().contains("340 об/мин"));
        auto* reset = tech->findChild<QPushButton*>("profileAutoRpm");
        QVERIFY(reset && reset->isVisible());
        const auto manual = w.parameters();
        QTest::mouseClick(reset, Qt::LeftButton);
        QTRY_VERIFY(w.isReady() && speed->isEnabled() && !reset->isVisible());
        QCOMPARE(rpm->text(), QString("Авто"));
        QCOMPARE(speed->value(), 48.067);
        QCOMPARE(w.currentProject()->programs.first().transitions[drill].rpm, 340.);
        QTest::keyClick(w.windowHandle(), Qt::Key_Z, Qt::ControlModifier);
        QTRY_VERIFY(w.isReady() && w.parameters() == manual);
        QCOMPARE(rpm->value(), 340.);
        QTest::keyClick(w.windowHandle(), Qt::Key_Y, Qt::ControlModifier);
        QTRY_VERIFY(w.isReady() && speed->isEnabled());
        speed->setValue(60.);
        QTRY_VERIFY(w.isReady() && summary->text().contains("424 об/мин"));
        screenshot(w, "drill-auto");
        w.selectMachiningSection(0);
        QTRY_VERIFY(w.inspection->isVisible());
        click(drill, 2);
        QTRY_VERIFY(speed->hasFocus());
        QCOMPARE(speed->value(), 60.);
        rpm->setValue(350);
        QTRY_VERIFY(w.isReady() && reset->isVisible() && !speed->isEnabled());
        QCOMPARE(w.currentProject()->programs.first().transitions[drill].rpm, 350.);
        QTest::mouseClick(reset, Qt::LeftButton);
        QTRY_VERIFY(w.isReady() && speed->value() == 60.);
        QCOMPARE(w.currentProject()->programs.first().transitions[drill].rpm, 424.);
    }
    void assignSeveralToolSurfaces()
    {
        auto p = twoEndedSleeve();
        auto f = pf::profileOf(p);
        f.inner[1].diameter.nominal = 42.;
        for (auto& tool : f.tools)
            if (tool.drill)
                tool.drill->diameter = 40.;
        auto spare = *f.tool("boring");
        spare.id = "spare";
        spare.number = 4;
        spare.minBore = 24;
        spare.reach = 120;
        f.tools.append(spare);
        auto fine = spare;
        fine.id = "fine";
        fine.number = 5;
        f.tools.append(fine);
        const auto first = f.inner.first().id, middle = f.inner[1].id, last = f.inner.last().id;
        for (auto& cut : f.cuts)
            if (cut.surface == last)
                cut.finishTool = fine.id;
        p.set("turning", f.json());
        pf::ui::Window w;
        QVERIFY(showActive(w));
        w.setParameters(p, false);
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(2);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* library = tech->findChild<QTableWidget*>("profileToolLibrary");
        auto* table = tech->findChild<QTableWidget*>("toolSurfaces");
        auto* drawing = tech->findChild<pf::ui::ProfileSection*>("profileSection");
        auto* apply = tech->findChild<QPushButton*>("applyToolAssignment");
        QVERIFY(library && table && drawing && apply);
        library->setCurrentCell(toolRow(library, spare.id), 0);
        QTRY_VERIFY(table->isVisible() && apply->isVisible() && drawing->isVisible());
        QCOMPARE(table->rowCount(), 3);
        const auto select = [&](int row, Qt::KeyboardModifiers modifiers)
        {
            auto* item = table->item(row, 1);
            table->scrollToItem(item);
            QTest::mouseClick(table->viewport(), Qt::LeftButton, modifiers, table->visualItemRect(item).center());
        };
        const auto count = [&] { return table->selectionModel()->selectedRows().size(); };
        QSignalSpy changes(tech, &pf::ui::ProfileView::changed);
        select(0, Qt::NoModifier);
        select(2, Qt::ControlModifier);
        QCOMPARE(count(), 2);
        QVERIFY(apply->isEnabled() && apply->text().endsWith("(2)"));
        select(0, Qt::ControlModifier);
        QCOMPARE(count(), 1);
        select(2, Qt::ControlModifier);
        QVERIFY(!apply->isEnabled() && count() == 0);
        select(0, Qt::NoModifier);
        select(2, Qt::ShiftModifier);
        QCOMPARE(count(), 3);
        QTest::keyClick(table, Qt::Key_Escape);
        QVERIFY(!apply->isEnabled() && count() == 0);
        QTest::keyClick(table, Qt::Key_A, Qt::ControlModifier);
        QCOMPARE(count(), 3);
        QTest::keyClick(table, Qt::Key_Escape);
        drawing->grab();
        const auto pick = [&](const QString& id, Qt::KeyboardModifiers modifiers)
        {
            const auto [start, end] = f.span(id);
            const auto pos = drawing->projectPoint(-(start + end) / 2., f.land(id)->diameter.nominal / 2.);
            QTest::mouseClick(drawing, Qt::LeftButton, modifiers, pos.toPoint());
        };
        pick(middle, Qt::NoModifier);
        pick(last, Qt::ControlModifier);
        QCOMPARE(count(), 2);
        QVERIFY(apply->isEnabled());
        QVERIFY(changes.isEmpty());
        screenshot(w, "tools-group-preview");
        QTest::mouseClick(apply, Qt::LeftButton);
        QTRY_VERIFY(w.isReady());
        QCOMPARE(changes.size(), 1);
        QCOMPARE(table->rowCount(), 2);
        QCOMPARE(count(), 2);
        const auto after = pf::profileOf(w.parameters());
        for (const auto& cut : after.cuts)
        {
            if (cut.surface == middle || cut.surface == last)
                QCOMPARE(cut.tool, spare.id);
            if (cut.surface == first)
                QCOMPARE(cut.tool, QString("boring"));
            if (cut.surface == last)
                QCOMPARE(cut.finishTool, fine.id);
        }
        for (const auto& program : w.currentProject()->programs)
            for (const auto& t : program.transitions)
                if (t.surface == middle || t.surface == last)
                    QCOMPARE(t.tool, t.surface == last && t.finishing ? QString("T5") : QString("T4"));
        QTest::keyClick(w.windowHandle(), Qt::Key_Z, Qt::ControlModifier);
        QTRY_VERIFY(w.isReady());
        QCOMPARE(pf::profileOf(w.parameters()).json(), f.json());
        QTest::keyClick(w.windowHandle(), Qt::Key_Y, Qt::ControlModifier);
        QTRY_VERIFY(w.isReady());
        QCOMPARE(pf::profileOf(w.parameters()).json(), after.json());
    }

    void independentFinishToolAndPendingPreview()
    {
        QTemporaryDir tmp;
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto file = tmp.filePath("two-tools.pfpart");
        pf::ui::Window w;
        w.resize(1190, 850);
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(root.filePath("Модели/Втулка с расточкой 28 мм.step")));
        prepareImported(w, file);
        w.selectMachiningSection(3);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        const auto surface = pf::profileOf(w.parameters()).outer.first().id;
        tech->selectCut(surface);
        auto* rough = tech->findChild<QComboBox*>("profileCutTool");
        auto* fine = tech->findChild<QComboBox*>("profileFinishTool");
        auto* together = tech->findChild<QToolButton*>("profileFinishPass");
        auto* single = tech->findChild<QToolButton*>("profileNoFinish");
        auto* pass = tech->findChild<QTableWidget*>("cutPreviewPass");
        auto* path = tech->findChild<pf::ui::TrajectoryCanvas*>("cutPreviewPath");
        auto* catalog = tech->findChild<QTableWidget*>("standardToolLibrary");
        auto* add = tech->findChild<QPushButton*>("addStandardTool");
        QVERIFY(rough && fine && together && single && pass && path && catalog && add);
        QTRY_VERIFY(fine->isVisible() && path->isVisible());
        const auto original = rough->currentData().toString();
        QVERIFY(!original.isEmpty() && fine->currentData().toString().isEmpty());
        QTest::mouseClick(fine, Qt::LeftButton);
        auto* menu = fine->findChild<QMenu*>("finishToolMenu");
        QVERIFY(menu);
        QTRY_VERIFY(menu->isVisible());
        auto* action = menu->findChild<QAction*>("catalogForFinish");
        QVERIFY(action);
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(action).center());
        QTRY_VERIFY(catalog->isVisible());
        int choice = -1;
        for (int i = 0; i < catalog->rowCount(); ++i)
            if (!catalog->isRowHidden(i) && catalog->item(i, 0) && catalog->item(i, 0)->text().contains("чистовой"))
            {
                choice = i;
                break;
            }
        QVERIFY(choice >= 0);
        catalog->setCurrentCell(choice, 0);
        QTest::mouseClick(add, Qt::LeftButton);
        QTRY_VERIFY(w.isReady() && fine->isVisible() && path->isVisible());
        const auto separate = fine->currentData().toString();
        QVERIFY(!separate.isEmpty() && original != separate);
        QCOMPARE(rough->currentData().toString(), original);
        const auto profile = pf::profileOf(w.parameters());
        const auto* tool = profile.tool(separate);
        QVERIFY(tool && profile.tool(original));
        const auto number = QString::number(tool->number);
        const auto initial = path->geometry();
        QTest::mouseClick(single, Qt::LeftButton);
        QVERIFY(!w.isReady() && path->isVisible() && !fine->isVisible());
        QVERIFY(path->testAttribute(Qt::WA_TransparentForMouseEvents));
        Q_EMIT path->blockClicked(0, Qt::NoModifier);
        QVERIFY(!w.inspection->isVisible());
        QTRY_VERIFY(w.isReady() && !path->testAttribute(Qt::WA_TransparentForMouseEvents));
        QCOMPARE(path->geometry(), initial);
        for (int i = 1; i < pass->rowCount(); ++i)
            QCOMPARE(pass->item(i, 1)->text(), QString::number(profile.tool(original)->number));
        QTest::mouseClick(together, Qt::LeftButton);
        QVERIFY(path->isVisible() && fine->isVisible());
        QTRY_VERIFY(w.isReady());
        QCOMPARE(path->geometry(), initial);
        QCOMPARE(fine->currentData().toString(), separate);
        w.selectMachiningSection(2);
        auto* library = tech->findChild<QTableWidget*>("profileToolLibrary");
        auto* drawing = tech->findChild<pf::ui::ProfileSection*>();
        QVERIFY(library && drawing && drawing->isVisible());
        const auto selectedTool = [&] {
            auto* item = library->item(library->currentRow(), 0);
            return item ? item->data(Qt::UserRole).toString() : QString{};
        };
        QCOMPARE(selectedTool(), separate);
        Q_EMIT drawing->surfacePicked(surface);
        QCOMPARE(selectedTool(), separate);
        QVERIFY(w.saveProject(file) && w.openProject(file));
        w.selectMachiningSection(3);
        tech->selectCut(surface);
        QTRY_VERIFY(w.isReady() && pass->isVisible() && pass->rowCount() > 2);
        QCOMPARE(rough->currentData().toString(), original);
        QCOMPARE(fine->currentData().toString(), separate);
        QCOMPARE(pass->item(1, 1)->text(), QString::number(profile.tool(original)->number));
        const int last = pass->rowCount() - 1;
        QCOMPARE(pass->item(last, 1)->text(), number);
        auto* link = pass->item(last, 4);
        const auto first = link->text().section(QChar(0x2013), 0, 0);
        QVERIFY(first.startsWith('N'));
        pass->scrollToItem(link);
        QTest::mouseClick(pass->viewport(), Qt::LeftButton, Qt::NoModifier, pass->visualItemRect(link).center());
        QTRY_VERIFY(w.inspection->isVisible());
        QVERIFY(w.inspection->code->textCursor().block().text().startsWith(first + " "));
    }

    void transitionPreviewTracksGeneratedProgram()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w, true, TestLayout::Wide));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/three-land-shaft.step")));
        w.selectMachiningSection(3);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        const auto shape = pf::profileOf(w.parameters());
        const auto surface = shape.outer.first().id;
        tech->selectCut(surface);
        QVERIFY(!tech->findChild<QToolButton*>("viewPasses"));
        auto* pass = tech->findChild<QTableWidget*>("cutPreviewPass");
        auto* toolbar = tech->findChild<pf::ui::DrawingToolbar*>();
        auto* path = tech->findChild<pf::ui::TrajectoryCanvas*>("cutPreviewPath");
        auto* summary = tech->findChild<QLabel*>("cutPreviewSummary");
        auto* notice = tech->findChild<QLabel*>("cutPreviewNotice");
        auto* rough = tech->findChild<QToolButton*>("cutPreviewRoughing");
        auto* fine = tech->findChild<QToolButton*>("cutPreviewFinishing");
        QVERIFY(!tech->findChild<QToolButton*>("cutPreviewNext"));
        QVERIFY(!tech->findChild<QToolButton*>("cutPreviewPrevious"));
        QVERIFY(!tech->findChild<QPushButton*>("cutPreviewOpen"));
        auto* depth = tech->findChild<QDoubleSpinBox*>("profileDepth");
        QVERIFY(toolbar && !toolbar->isVisible() && pass && path && summary && notice && rough && fine && depth);
        QTRY_VERIFY(w.isReady() && path->isVisible());
        auto* rapid = tech->findChild<QToolButton*>("cutPreviewRapids");
        QVERIFY(rapid && rapid->isVisible() && rapid->isChecked());
        const auto rapidPath = path->grab().toImage();
        QTest::mouseClick(rapid, Qt::LeftButton);
        QVERIFY(!rapid->isChecked() && path->grab().toImage() != rapidPath);
        QTest::mouseClick(rapid, Qt::LeftButton);
        const auto original = summary->accessibleName();
        const auto firstImage = path->grab().toImage();
        depth->setValue(120.);
        QVERIFY(!w.isReady() && notice->isVisible() && !path->isVisible() && !pass->isVisible());
        QVERIFY(notice->text().contains("глубину"));
        depth->setValue(.75);
        QVERIFY(!path->isVisible());
        QTRY_VERIFY(w.isReady() && path->isVisible());
        QVERIFY(original != summary->accessibleName() && path->grab().toImage() != firstImage);
        QSet<QString> ids;
        int passes = 0;
        double deepest = 0, time = 0;
        for (const auto& step : w.currentProject()->programs.first().transitions)
            if (step.surface == surface)
            {
                ids.insert(step.id);
                passes += step.passCount();
                deepest = std::max(deepest, step.actualMaximumDepth());
                time += step.cutMinutes;
            }
        QVERIFY(passes > 1 && pass->currentRow() == 0 && pass->currentItem()->text() == QString("Все проходы (%1)").arg(passes));
        QCOMPARE(pass->rowCount(), passes + 1);
        verifyAdaptiveCutSummary(summary, {pf::localized(deepest) + " мм", pf::localized(time, 3) + " мин"});
        screenshot(w, "transition-preview");
        auto* focus = tech->findChild<QToolButton*>("cutPreviewFitSelection");
        auto* reset = tech->findChild<QToolButton*>("cutPreviewFitTrajectory");
        QVERIFY(focus && focus->isVisible() && reset && reset->isVisible());
        QVERIFY(pass->item(1, 4)->text().contains('N') && pass->item(1, 2)->text().contains('X'));
        const auto location = [tech](QWidget* item) { return item->mapTo(tech, QPoint()); };
        const auto top = location(path).y();
        QVERIFY(location(pass).x() + pass->width() <= location(path).x());
        for (auto* control : QList<QWidget*>{focus, reset, rough, fine, rapid})
            QVERIFY(location(control).y() + control->height() <= top);
        QVERIFY(location(focus).x() < location(reset).x() && location(reset).x() < location(rapid).x());
        auto* details = tech->findChild<QPushButton*>("cutToolDetails");
        auto* heading = tech->findChild<QLabel*>("toolHeading");
        auto* nose = tech->findChild<QDoubleSpinBox*>("profileNose");
        auto* tools = tech->findChild<QTableWidget*>("profileToolLibrary");
        QVERIFY(!details && heading && nose && tools && !tools->isVisible());
        QVERIFY(rough->isVisible() && fine->isVisible() && pass->isVisible());
        const auto all = path->grab().toImage();
        rough->click();
        QVERIFY(!rough->isChecked() && path->grab().toImage() != all);
        const auto choosePass = [pass](int row)
        {
            pass->scrollToItem(pass->item(row, 0));
            QTest::mouseClick(pass->viewport(), Qt::LeftButton, Qt::NoModifier, pass->visualItemRect(pass->item(row, 0)).center());
            QCOMPARE(pass->currentRow(), row);
        };
        choosePass(1);
        QVERIFY(rough->isChecked());
        QTest::keyClick(pass, Qt::Key_Up);
        QCOMPARE(pass->currentRow(), 0);
        QCOMPARE(path->grab().toImage(), all);
        choosePass(passes);
        QVERIFY(pass->currentItem()->text().contains("Чистовой"));
        fine->click();
        QCOMPARE(pass->currentRow(), passes);
        QVERIFY(!fine->isChecked());
        fine->click();
        choosePass(0);
        w.selectMachiningSection(2);
        resizeFixture(w, {1260, 1300});
        QTRY_VERIFY(nose->isVisible() && heading->isVisible() && tools->isVisible());
        QApplication::processEvents();
        QVERIFY(location(heading).y() - location(tools).y() - tools->height() < 24);
        QTRY_VERIFY(location(nose).y() - location(heading).y() - heading->height() < 24);
        w.selectMachiningSection(3);
        tech->selectCut(surface);
        resizeFixture(w, {1080, 750});
        QApplication::processEvents();
        const auto scale = [&] { return path->projectPoint(1, 0).x() - path->projectPoint(0, 0).x(); };
        const double fullScale = scale();
        focus->click();
        QVERIFY(scale() > fullScale);
        reset->click();
        QCOMPARE(scale(), fullScale);
        Q_EMIT path->blockClicked(0, Qt::NoModifier);
        QVERIFY(w.inspection->isVisible());
        QCOMPARE(w.inspection->selectedTransitions(), ids);
        QVERIFY(!w.inspection->code->extraSelections().isEmpty());
        w.selectMachiningSection(3);
        QVERIFY(path->isVisible());
        path->grab();
        const auto& program = w.currentProject()->programs.first();
        const auto& moves = program.verification.moves;
        const auto selected = w.inspection->code->extraSelections().first();
        QCOMPARE(w.inspection->code->textCursor().blockNumber(), selected.cursor.blockNumber());
        QSignalSpy hit(path, &pf::ui::TrajectoryCanvas::blockClicked);
        for (qsizetype i = 1; i < moves.size(); ++i)
        {
            const auto& a = moves[i - 1];
            const auto& b = moves[i];
            if (b.mode != "G1" || a.tool != b.tool || std::abs(a.z - b.z) < 5 ||
                !std::any_of(program.transitions.cbegin(), program.transitions.cend(),
                    [&](const pf::Transition& step) { return step.surface == surface && step.blocks.contains(b.line); }))
                continue;
            const auto point = path->projectPoint((a.z + b.z) / 2., (a.x + b.x) / 4.).toPoint();
            QTest::mouseClick(path, Qt::LeftButton, Qt::NoModifier, point);
            break;
        }
        QCOMPARE(hit.size(), 1);
        QVERIFY(w.inspection->isVisible());
        const auto clickedLine = hit.first().first().toInt();
        const auto clicked = std::find_if(moves.cbegin(), moves.cend(), [clickedLine](const pf::ParsedMove& move)
            { return move.line == clickedLine; });
        QVERIFY(clicked != moves.cend());
        QCOMPARE(w.inspection->code->textCursor().blockNumber(), clicked->physicalLine - 1);
        auto* back = w.findChild<QToolButton*>("returnToSection");
        QVERIFY(back && back->isVisible());
        back->click();
        QVERIFY(path->isVisible() && !back->isVisible());
        tech->selectCut("back");
        QVERIFY(summary->isVisible() && summary->toolTip().contains("020"));
        Q_EMIT path->blockClicked(0, Qt::NoModifier);
        QCOMPARE(w.inspection->setupIds()[w.inspection->setupIndex()], QString("020"));
        w.selectMachiningSection(2);
        QVERIFY(toolbar->isVisible() && !path->isVisible() && tech->findChild<pf::ui::ProfileSection*>()->isVisible());
    }
    void boringEntryDepthAndPasses()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        pf::TurningProfile profile;
        profile.outer = {{"body", {40.}, {40.}}};
        profile.inner = {{"bore", {24.}, {40.}}};
        pf::proposeRoute(profile, p);
        for (auto& step : profile.cuts)
            if (step.surface == "bore")
            {
                step.finishPass = false;
                step.feed = .2;
                step.depth = 1.;
            }
        for (auto& tool : profile.tools)
            if (tool.id == "boring")
            {
                tool.name = "Оправка 16";
                tool.minBore = 16.;
                tool.reach = 45.;
            }
        p.set("turning", profile.json());
        pf::ui::Window w;
        QVERIFY(showActive(w, true, TestLayout::Wide));
        w.setParameters(p);
        w.selectMachiningSection(2);
        QCOMPARE(w.parameters().n("stockBore"), 22.);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* tools = tech->findChild<QTableWidget*>("profileToolLibrary");
        tools->setCurrentCell(toolRow(tools, "boring"), 0);
        auto* minimum = tech->findChild<QDoubleSpinBox*>("profileMinBore");
        QVERIFY(minimum->toolTip().contains("Ø18 мм") && minimum->toolTip().contains("Запас 2 мм"));
        const auto depthLine = minimum->toolTip().section('\n', 1, 1);
        QVERIFY(depthLine.contains("Запас"));
        minimum->setValue(20);
        QVERIFY(minimum->toolTip().contains("Не хватает 2 мм"));
        QCOMPARE(minimum->toolTip().section('\n', 1, 1), depthLine);
        minimum->setValue(16);
        w.selectMachiningSection(3);
        tech->selectCut("bore");
        auto* summary = tech->findChild<QLabel*>("cutPreviewSummary");
        auto* pass = tech->findChild<QTableWidget*>("cutPreviewPass");
        auto* path = tech->findChild<pf::ui::TrajectoryCanvas*>("cutPreviewPath");
        QTRY_VERIFY(w.isReady() && summary->isVisible());
        QVERIFY(pass->rowCount() == 2 && pass->isVisible() && pass->isRowHidden(0) && pass->currentRow() == 1);
        tech->findChild<QDoubleSpinBox*>("profileDepth")->setValue(.5);
        QTRY_VERIFY(w.isReady() && pass->isVisible());
        QCOMPARE(pass->rowCount(), 3);
        QVERIFY(!pass->isRowHidden(0) && pass->item(0, 0)->text().contains("(2)"));
        const auto displayedMinutes = [summary] {
            const auto duration = QRegularExpression(QStringLiteral("([0-9]+(?:,[0-9]+)?)\\s+мин")).match(summary->accessibleName());
            return duration.captured(1).replace(',', '.').toDouble();
        };
        const auto initialTime = displayedMinutes();
        QVERIFY(initialTime > 0);
        const auto before = path->grab().toImage();
        tech->findChild<QDoubleSpinBox*>("profileFeed")->setValue(.1);
        QTRY_VERIFY(w.isReady());
        QVERIFY(qAbs(displayedMinutes() - 2 * initialTime) <= .0015);
        QCOMPARE(path->grab().toImage(), before);
        const auto position = path->projectPoint(0, 0);
        pass->setCurrentCell(1, 0);
        QVERIFY(pass->item(1, 2)->text().contains("X 23"));
        verifyAdaptiveCutSummary(summary, {QStringLiteral("23 мм")});
        const auto first = path->grab().toImage();
        QVERIFY(first != before);
        QCOMPARE(path->projectPoint(0, 0), position);
        pass->setCurrentCell(2, 0);
        QVERIFY(pass->item(2, 2)->text().contains("X 24"));
        verifyAdaptiveCutSummary(summary, {QStringLiteral("24 мм")});
        QVERIFY(path->grab().toImage() != first);
        QCOMPARE(path->projectPoint(0, 0), position);
        screenshot(w, "boring-second-pass");
        const auto& steps = w.currentProject()->programs.first().transitions;
        const auto boreStep = std::find_if(steps.cbegin(), steps.cend(), [](const auto& t) { return t.surface == "bore"; });
        QVERIFY(boreStep != steps.cend() && boreStep->strokes.size() >= 2);
        Q_EMIT path->blockClicked(boreStep->blocks[boreStep->strokes.first().moveCount], Qt::NoModifier);
        const auto& job = w.currentProject()->programs[w.inspection->setupIndex()];
        const auto line = w.inspection->code->textCursor().blockNumber() + 1;
        const auto selected = std::find_if(job.verification.moves.cbegin(), job.verification.moves.cend(),
            [line](const auto& move) { return move.physicalLine == line; });
        QVERIFY(selected != job.verification.moves.cend());
        QCOMPARE(selected->x, 24.);

        profile.outer.first().length.nominal = 52.;
        profile.resolveSizes();
        p.set("turning", profile.json());
        w.setParameters(p);
        w.selectMachiningSection(2);
        tools->setCurrentCell(toolRow(tools, "boring"), 0);
        QVERIFY(minimum->toolTip().contains("Запас 2 мм"));
        // A single pass no longer reaches through. Check the actual two-sided plan first.
        QVERIFY(minimum->toolTip().contains("010 — ") && minimum->toolTip().contains("020 — "));
        QVERIFY(minimum->toolTip().section('\n', 1, 1) != depthLine);
        QVERIFY(minimum->toolTip().section('\n', 1, 1).contains("Запас"));
        tech->findChild<QDoubleSpinBox*>("profileReach")->setValue(20);
        QVERIFY(minimum->toolTip().section('\n', 1, 1).contains("Не хватает"));
        QVERIFY(!minimum->toolTip().contains("020 — ") || !minimum->toolTip().contains("010 — "));
    }
    void catalogRechecksBoreDepth()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        pf::TurningProfile profile;
        profile.outer = {{"seat", {75.}, {110.}}};
        profile.inner = {{"bore", {52.}, {110.}}};
        pf::proposeRoute(profile, p);
        p.set("turning", profile.json());
        pf::ui::Window w;
        QVERIFY(showActive(w));
        w.setParameters(pf::resolveProfile(p));
        w.selectMachiningSection(3);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        tech->selectCut("bore");
        auto* picker = tech->findChild<QComboBox*>("profileCutTool");
        auto* search = tech->findChild<QLineEdit*>("standardToolSearch");
        auto* uses = tech->findChild<QTableWidget*>("toolSurfaces");
        auto* apply = tech->findChild<QPushButton*>("addStandardTool");
        auto* summary = tech->findChild<QLabel*>("assignedOperation");
        QVERIFY(picker && search && uses && apply && summary);
        const auto choose = [&] {
            pickForSurface(w, picker->currentData().toString(), "bore");
            QTRY_VERIFY(search->isVisible() && apply->isVisible());
        };
        QTRY_VERIFY(w.isReady());
        const auto original = w.parameters();
        QCOMPARE(summary->text(), "Операция 010");
        choose();
        search->setText("Ø20 100");
        QCOMPARE(w.parameters().json(), original.json());
        auto* selection = tech->findChild<QLabel*>("catalogSelectionInfo");
        QVERIFY(!uses->isVisible() && selection && selection->isVisible());
        screenshot(w, "catalog-two-setups");
        QVERIFY(selection->text().contains("010 — 55,8 мм · 020 — 55,8 мм"));
        QVERIFY(apply->isEnabled());
        QTest::mouseClick(apply, Qt::LeftButton);
        w.selectMachiningSection(3);
        tech->selectCut("bore");
        QTRY_VERIFY(w.isReady());
        QCOMPARE(summary->text(), "Операция 010 — 55,8 мм\nОперация 020 — 55,8 мм");
        choose();
        search->setText("A32T");
        QVERIFY(selection->text().contains("010 — 112 мм"));
        QVERIFY(!selection->text().contains("020"));
        QVERIFY(apply->isEnabled());
        QTest::mouseClick(apply, Qt::LeftButton);
        w.selectMachiningSection(3);
        tech->selectCut("bore");
        QTRY_VERIFY(w.isReady());
        QCOMPARE(summary->text(), "Операция 010");
    }
    void splitBorePreviewSelectsBothSetups()
    {
        pf::Parameters p;
        p.set("autoStock", true);
        pf::TurningProfile profile;
        profile.outer = {{"seat", {75.}, {138.}}};
        profile.inner = {{"bore", {52.}, {138.}}};
        pf::proposeRoute(profile, p);
        p.set("turning", profile.json());
        pf::ui::Window w;
        QVERIFY(showActive(w));
        w.setParameters(p);
        w.selectMachiningSection(3);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        tech->selectCut("bore");
        QTRY_VERIFY(w.isReady());
        auto* setups = tech->findChild<pf::ui::SetupSelector*>("cutPreviewSetups");
        auto* summary = tech->findChild<QLabel*>("cutPreviewSummary");
        QVERIFY(setups && setups->isVisible() && summary->toolTip().contains("010"));
        setups->button(1)->click();
        QVERIFY(summary->toolTip().contains("020"));
        Q_EMIT tech->findChild<pf::ui::TrajectoryCanvas*>("cutPreviewPath")->blockClicked(0, Qt::NoModifier);
        QCOMPARE(w.inspection->setupIds()[w.inspection->setupIndex()], QString("020"));
        QVERIFY(!w.inspection->selectedTransitions().isEmpty());
        for (const auto& step : w.currentProject()->programs.last().transitions)
            QCOMPARE(w.inspection->selectedTransitions().contains(step.id), step.surface == "bore");

        w.selectMachiningSection(2);
        auto* tools = tech->findChild<QTableWidget*>("profileToolLibrary");
        auto* uses = tech->findChild<QTableWidget*>("toolSurfaces");
        QVERIFY(tools && uses);
        clickProjectTool(tools, "boring");
        QTRY_COMPARE(uses->rowCount(), 1);
        QCOMPARE(uses->item(0, 0)->text(), QString("010\n020"));
        const auto links = [&] { return uses->cellWidget(0, 4)->findChildren<QToolButton*>("toolProgramFrame"); };
        QTRY_VERIFY(uses->cellWidget(0, 4) && links().size() == 4);
        QTRY_VERIFY(links().at(0)->y() < links().at(2)->y());
        for (int i = 0; i < 4; ++i)
        {
            auto* link = links().at(i);
            QVERIFY(!link->menu());
            QVERIFY(link->accessibleName().startsWith(i < 2 ? "010." : "020."));
            QCOMPARE(link->text(), (i % 2 == 0 ? QString("Черновой") : QString("Чистовой")));
        }
        screenshot(w, "split-bore-tool-stages");
        const auto destination = links().last()->accessibleName().section(' ', 0, 0);
        QTest::mouseClick(links().last(), Qt::LeftButton);
        QTRY_VERIFY(w.inspection->isVisible());
        QCOMPARE(w.inspection->setupIndex(), 1);
        QCOMPARE(w.inspection->selectedTransitions(), QSet<QString>{destination});
    }
    void profileRouteDiameterCaptions()
    {
        pf::TurningProfile profile;
        profile.outer = {{"od1", {82.}, {26.}}, {"od2", {94.}, {13.}}, {"od3", {78.}, {23.}}, {"od4", {68.}, {20.}}};
        profile.inner = {{"id1", {66.}, {16.}}, {"id2", {52.}, {46.}}, {"id3", {58.}, {20.}}};
        profile.outer[2].name = "Посадка";
        pf::ui::ProfileSection sheet;
        sheet.showProfile(profile);
        for (const auto size : {QSize(1016, 690), QSize(510, 400)})
            for (const QString& selected : {QString{}, QString("od3")})
            {
                sheet.resize(size);
                sheet.setSelection(selected.isEmpty() ? QStringList{} : QStringList{selected});
                sheet.grab();
                const auto fm = sheet.fontMetrics();
                const auto axial = sheet.dimensionBounds("od1", false);
                const double scale = axial.height() / pf::ui::measureDimensionLabel(fm, 26, 0, 0, false, true).bounds.height();
                const double minimumGap = 5.9 * scale;
                QVERIFY(sheet.dimensionLine("od1", false).y1() - axial.bottom() >= minimumGap);
                QPainterPath contour;
                const auto outline = pf::profileOutline(profile);
                for (int sign : {-1, 1})
                    for (qsizetype i = 0; i < outline.points.size(); ++i)
                    {
                        const auto a = outline.points[i], b = outline.points[(i + 1) % outline.points.size()];
                        contour.moveTo(sheet.projectPoint(a.x(), sign * a.y()));
                        contour.lineTo(sheet.projectPoint(b.x(), sign * b.y()));
                    }
                for (const auto& edge : pf::sectionProjectionEdges(profile))
                {
                    contour.moveTo(sheet.projectPoint(edge.x1(), edge.y1()));
                    contour.lineTo(sheet.projectPoint(edge.x2(), edge.y2()));
                }
                QPainterPathStroker clearance;
                clearance.setWidth(2 * minimumGap);
                const auto edgesWithMargin = clearance.createStroke(contour);
                for (const auto* chain : {&profile.outer, &profile.inner})
                    for (const auto& land : *chain)
                    {
                        const auto box = sheet.dimensionBounds(land.id, true);
                        const auto expected = pf::ui::measureDimensionLabel(fm, land.diameter.nominal, 0, 0, true, true);
                        QCOMPARE(expected.nominal, "Ø" + pf::localized(land.diameter.nominal));
                        const auto line = sheet.dimensionLine(land.id, true);
                        const bool leader = std::abs(line.dx()) > .01;
                        if (leader)
                        {
                            const double radius = land.diameter.nominal / 2;
                            const auto tip = line.p2();
                            QCOMPARE(tip.y(), sheet.projectPoint(0, chain == &profile.inner ? radius : -radius).y());
                            QVERIFY(!box.contains(tip));
                        }
                        else
                            QVERIFY2(std::abs(box.height() - expected.bounds.height() * scale) < .01, qPrintable(land.id));
                        QVERIFY(QRectF(sheet.rect()).contains(box));
                        QVERIFY2(!edgesWithMargin.intersects(box), qPrintable(land.id));
                        if (!leader)
                            QVERIFY2(line.x1() - box.right() >= minimumGap, qPrintable(land.id));
                    }
                // The Ø66 counterbore opens at the first face, including when its label needs an extension.
                const double middle = sheet.projectPoint(-profile.total() / 2, 0).x();
                const double opening = sheet.projectPoint(0, 0).x();
                QVERIFY((sheet.dimensionLine("id1", true).center().x() - middle) * (opening - middle) > 0);
            }
    }
    void profileErrorPanelAcrossPages()
    {
        pf::Parameters params;
        params.set("partName", "Фланцевый переходник");
        params.set("autoStock", true);
        pf::TurningProfile profile;
        profile.outer = {{"od1", {82.}, {26.}}, {"od2", {94.}, {13.}}, {"od3", {84.}, {23.}}, {"od4", {75.}, {20.}}};
        profile.inner = {{"id1", {67.}, {16.}}, {"id2", {42.}, {46.}}, {"id3", {58.}, {20.}}};
        pf::proposeRoute(profile, params);
        profile.tools.append({"narrow", "Малая оправка", true, 5, 1, 16., 90., .4, 0.});
        params.set("turning", profile.json());

        pf::ui::Window w;
        QVERIFY(showActive(w, false));
        w.setParameters(params, false);
        showDimensions(w);
        auto* details = w.findChild<QFrame*>("statusDetails");
        auto* toggle = w.findChild<QToolButton*>("statusDetailsToggle");
        auto* table = w.findChild<QTableWidget*>("statusDetailsTable");
        auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
        auto* process = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        QVERIFY(details && toggle && table && part && process);
        const auto issues = pf::validateProfile(params);
        QCOMPARE(issues.size(), 1);
        const auto issue = issues.first().message;
        for (const auto& fragment : {"T2", "Ø40", "Ø44", "Отверстие 1", "Отверстие 2", "Отверстие 3"})
            QVERIFY2(issue.contains(fragment), qPrintable(issue));
        if (!output.isEmpty())
            QVERIFY(w.saveProject(QDir(output).filePath("Переходник — подбор оправки.pfpart")));
        QTRY_VERIFY(toggle->isVisible());
        QTest::mouseClick(toggle, Qt::LeftButton);
        const auto bounds = [&w](QWidget* item) { return QRect(item->mapTo(&w, QPoint()), item->size()); };
        const auto previous = QSettings().value("appearance/theme", "system").toString();
        const auto restore = qScopeGuard([&] { pf::ui::applyTheme(previous); });
        for (const auto* theme : {"dark", "light"})
        {
            pf::ui::applyTheme(theme);
            showDimensions(w);
            QTRY_VERIFY(details->isVisible() && table->rowCount() > 0);
            QCOMPARE(table->rowCount(), pf::validateProfile(params).size());
            auto* footer = w.findChild<QWidget*>("statusRow");
            QVERIFY(footer && footer->isVisible());
            QTRY_COMPARE(bounds(details).bottom() + 1, bounds(footer).top());
            QCOMPARE(bounds(footer).bottom(), bounds(w.centralWidget()).bottom());
            QVERIFY(!table->isColumnHidden(2));
            QCOMPARE(table->item(0, 2)->text(), QString("Выбрать оправку…"));
            const auto last = table->model()->index(table->rowCount() - 1, 1);
            QTRY_VERIFY(table->viewport()->rect().contains(table->visualRect(last)));
            QTRY_VERIFY(bounds(part->dimensionPanel()).bottom() < bounds(details).top());
            QVERIFY(bounds(part).bottom() < bounds(details).top());
            const auto dock = bounds(details);
            screenshot(w, QString("profile-errors-dimensions-") + theme);
            for (int row = 0; row < table->rowCount(); ++row)
            {
                const auto cell = table->visualRect(table->model()->index(row, pf::ui::dark() ? 2 : 1));
                QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, cell.center());
                QTRY_VERIFY(w.findChild<QDialog*>("boringToolPicker"));
                auto* picker = w.findChild<QDialog*>("boringToolPicker");
                QVERIFY(picker->isVisible());
                auto* candidates = picker->findChild<QComboBox*>("boringToolCandidates");
                QVERIFY(candidates && candidates->count() == 1 && candidates->currentData() == "narrow");
                QVERIFY(candidates->currentText().contains(" D"));
                const auto* fit = picker->findChild<QLabel*>("replacementFit");
                QVERIFY(fit && fit->isVisible() && fit->text().contains("Глубина до"));
                screenshot(*picker, QString("profile-replacement-") + theme);
                auto* change = picker->findChild<QPushButton*>("replacementCatalog");
                auto* catalog = picker->findChild<QTableWidget*>("standardToolLibrary");
                QVERIFY(change && change->isVisible() && catalog && !catalog->isVisible());
                QTest::mouseClick(change, Qt::LeftButton);
                QTRY_VERIFY(catalog->isVisible() && !candidates->isVisible());
                QTest::mouseClick(change, Qt::LeftButton);
                QTRY_VERIFY(candidates->isVisible() && !catalog->isVisible());
                QCOMPARE(candidates->currentData().toString(), "narrow");
                picker->reject();
                QTRY_VERIFY(!w.findChild<QDialog*>("boringToolPicker"));
                QTRY_COMPARE(bounds(details), dock);
            }
        }
        w.selectMachiningSection(3);
        process->selectCut(issues.first().affectedBores.first());
        auto* assigned = process->findChild<QComboBox*>("profileCutTool");
        auto* library = process->findChild<QTableWidget*>("profileToolLibrary");
        auto* detailsButton = process->findChild<QPushButton*>("cutToolDetails");
        auto* uses = process->findChild<QTableWidget*>("toolSurfaces");
        QVERIFY(assigned && library && !detailsButton && uses);
        QVERIFY(assigned->isVisible() && !library->isVisible());
        const auto oldId = assigned->currentData();
        w.selectMachiningSection(2);
        library->setCurrentCell(toolRow(library, oldId.toString()), 0);
        QCOMPARE(uses->rowCount(), 3);
        screenshot(w, "boring-tool-uses");
        auto* surface = uses->item(2, 1);
        QVERIFY(surface->text().contains("Отверстие"));
        QTest::mouseClick(uses->viewport(), Qt::LeftButton, {}, uses->visualItemRect(surface).center());
        QTRY_VERIFY(uses->currentRow() == 2 && atNavigationSection(w, 1, 1));
        w.selectMachiningSection(3);
        QTRY_VERIFY(assigned->isVisible() && assigned->currentData() == oldId);
        auto* replacement = process->findChild<QPushButton*>("replaceBoringTool");
        QVERIFY(replacement && replacement->isVisible());
        QTest::mouseClick(replacement, Qt::LeftButton);
        QVERIFY(atNavigationSection(w, 1, 1));
        auto* apply = w.findChild<QPushButton*>("applyReplacementHolder");
        QVERIFY(apply && apply->isVisible() && apply->text().contains("3"));
        QTest::mouseClick(apply, Qt::LeftButton);
        QTRY_VERIFY(w.isReady());
        QVERIFY(!replacement->isVisible());
        const auto repaired = pf::profileOf(w.parameters());
        for (const auto& before : profile.cuts)
        {
            const auto after = std::find_if(repaired.cuts.cbegin(), repaired.cuts.cend(), [&](const auto& c) { return c.surface == before.surface; });
            QVERIFY(after != repaired.cuts.cend());
            QCOMPARE(after->tool, before.tool == "boring" ? QString("narrow") : before.tool);
            QCOMPARE(after->feed, before.feed);
            QCOMPARE(after->finishPass, before.finishPass);
        }
        w.selectMachiningSection(2);
        library->setCurrentCell(toolRow(library, "narrow"), 0);
        auto* number = process->findChild<QDoubleSpinBox*>("profileToolNo");
        QVERIFY(number && number->isVisible());
        number->setValue(2.);
        QTRY_COMPARE(table->rowCount(), 1);
        QVERIFY(!toggle->isChecked());
        toggle->click();
        const auto duplicate = table->item(0, 1)->text();
        QVERIFY2(duplicate.contains("T2") && duplicate.contains("уже занят") && duplicate.contains("Малая оправка"), qPrintable(duplicate));
        w.selectPage(0);
        QTest::mouseClick(table->viewport(), Qt::LeftButton, {}, table->visualItemRect(table->item(0, 1)).center());
        QTRY_VERIFY(number->hasFocus());
        QCOMPARE(selectedToolId(library), QString("narrow"));
        number->setValue(5.);
        QTRY_VERIFY(w.isReady());
        QTemporaryDir tmp;
        QVERIFY(w.exportTo(tmp.path()));
    }
    void chooseHolderForImportedPulley()
    {
        QSettings settings;
        settings.beginGroup("tools/templates");
        const auto initial = settings.childKeys();
        const auto clean = qScopeGuard([&] {
            for (const auto& key : settings.childKeys())
                if (!initial.contains(key))
                    settings.remove(key);
        });
        pf::ui::Window w;
        QVERIFY(showActive(w));
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        QVERIFY(w.openProject(root.filePath("tests/fixtures/turning/Шкив 90 с двумя канавками.step")));
        w.selectMachiningSection(1);
        auto* stock = w.findChild<QComboBox*>("profileStockType");
        QVERIFY(stock && stock->currentIndex() == 1);
        stock->setCurrentIndex(0);
        // The user enlarged the smaller finished bore from the sample's Ø30 to Ø32.
        auto edited = w.parameters();
        QCOMPARE(edited.n("stockBore"), 28.);
        auto geometry = pf::profileOf(edited);
        auto smallBore = std::min_element(geometry.inner.begin(), geometry.inner.end(), [](const auto& a, const auto& b) {
            return a.diameter.nominal < b.diameter.nominal;
        });
        QVERIFY(smallBore != geometry.inner.end());
        smallBore->diameter.nominal = 32.;
        edited.set("turning", geometry.json());
        w.setParameters(edited, true);
        const auto original = w.parameters();
        QCOMPARE(original.n("stockBore"), 30.);
        const auto before = pf::profileOf(original);
        auto* table = w.findChild<QTableWidget*>("statusDetailsTable");
        auto* toggle = w.findChild<QToolButton*>("statusDetailsToggle");
        QVERIFY(table && toggle);
        QTRY_COMPARE(table->rowCount(), 1);
        for (const auto& fragment : {"Ø30", "Ø44", "Ø26"})
            QVERIFY2(table->item(0, 1)->text().contains(fragment), qPrintable(table->item(0, 1)->text()));
        if (!table->isVisible())
            toggle->click();
        QTRY_VERIFY(table->isVisible());
        const auto open = [&] {
            QTest::mouseClick(table->viewport(), Qt::LeftButton, {}, table->visualItemRect(table->item(0, 1)).center());
            return w.findChild<QDialog*>("boringToolPicker");
        };
        for (const bool cancel : {true, false})
        {
            auto* picker = open();
            QVERIFY(picker && picker->isVisible());
            Q_EMIT table->cellActivated(0, 1);
            QCOMPARE(w.findChildren<QDialog*>("boringToolPicker").size(), 1);
            auto* apply = picker->findChild<QPushButton*>("applyReplacementHolder");
            auto* candidates = picker->findChild<QComboBox*>("boringToolCandidates");
            auto* catalog = picker->findChild<QTableWidget*>("standardToolLibrary");
            auto* search = picker->findChild<QLineEdit*>("standardToolSearch");
            auto* number = picker->findChild<QSpinBox*>("replacementNumber");
            auto* offset = picker->findChild<QSpinBox*>("replacementCorrector");
            auto* problem = picker->findChild<QLabel*>("replacementProblem");
            auto* create = picker->findChild<QPushButton*>("newCatalogTool");
            QVERIFY(apply && candidates && !candidates->isVisible() && catalog && catalog->isVisible());
            QVERIFY(search && number && offset && problem && create);
            QCOMPARE(apply->text(), QString("Назначить на оба отверстия"));
            QVERIFY(QTest::qWaitForWindowExposed(picker));
            const auto save = [&](QPushButton* action, double depth)
            {
                bool accepted = false;
                QTimer::singleShot(0, picker, [&] {
                    auto* editor = picker->findChild<QDialog*>("catalogEditor");
                    if (!editor)
                        return;
                    const auto close = qScopeGuard([editor] { if (editor->isVisible()) editor->reject(); });
                    auto* name = editor->findChild<QLineEdit*>("catalogName");
                    auto* min = editor->findChild<QDoubleSpinBox*>("catalogOpening");
                    auto* reach = editor->findChild<QDoubleSpinBox*>("catalogReach");
                    auto* submit = editor->findChild<QPushButton*>("saveCatalogTool");
                    QVERIFY(name && min && reach && submit && min->isVisible());
                    name->setText("Оправка для шкива");
                    min->setValue(24.);
                    reach->setValue(depth);
                    QVERIFY(submit->isEnabled());
                    QTest::mouseClick(submit, Qt::LeftButton);
                    accepted = editor->result() == QDialog::Accepted;
                });
                QTest::mouseClick(action, Qt::LeftButton);
                QVERIFY(accepted);
            };
            if (cancel)
            {
                screenshot(*picker, "pulley-holder-selection");
                search->setText("A40T");
                QVERIFY(!apply->isEnabled());
                QVERIFY2(problem->isVisible() && problem->text().contains("24 мм"), qPrintable(problem->text()));
                search->setText("Ø24 120");
                QTRY_VERIFY(apply->isEnabled());
                QCOMPARE(catalog->item(catalog->currentRow(), 1)->text(), "24");
                QCOMPARE(catalog->item(catalog->currentRow(), 3)->text(), "0,4");
                QCOMPARE(catalog->item(catalog->currentRow(), 2)->text(), "120");
                const auto station = number->value();
                number->setValue(before.tool("boring")->number);
                QVERIFY(!apply->isEnabled() && problem->text().contains("занят"));
                number->setValue(station);
                QVERIFY(apply->isEnabled());
                save(create, 2.);
                QVERIFY(!apply->isEnabled() && problem->isVisible() && problem->text().contains("52,4 мм"));
                QVERIFY(problem->toolTip().contains("020"));
                QTRY_VERIFY(problem->height() >= problem->heightForWidth(problem->width()));
                screenshot(*picker, "pulley-holder-too-short");
                // Leave room for the title and task bar on a 540-dp desktop.
                picker->resize(picker->width(), 480);
                QTRY_VERIFY(picker->height() <= 480);
                QTRY_VERIFY(problem->height() >= problem->heightForWidth(problem->width()));
                QVERIFY(catalog->viewport()->height() >= 32);
                QVERIFY(picker->rect().contains(apply->mapTo(picker, apply->rect().bottomRight())));
                QCOMPARE(create->text(), "Изменить…");
            }
            else
                QVERIFY(catalog->findItems("Оправка для шкива", Qt::MatchStartsWith).isEmpty());
            save(create, 125.);
            QCOMPARE(settings.childKeys(), initial);
            QVERIFY(catalog->currentRow() >= 0);
            QVERIFY(catalog->item(catalog->currentRow(), 0)->text().startsWith("Оправка для шкива"));
            QCOMPARE(catalog->item(catalog->currentRow(), 2)->text(), "125");
            offset->setValue(2);
            QCOMPARE(w.parameters().json(), original.json());
            const auto* fit = picker->findChild<QLabel*>("replacementFit");
            QVERIFY(fit && fit->isVisible());
            QVERIFY(fit->text().contains("Вход с отводом Ø26 мм. Запас 2 мм") && fit->text().contains("Глубина до 54,4 мм"));
            QTRY_VERIFY(fit->height() >= fit->heightForWidth(fit->width()));
            if (cancel)
                screenshot(*picker, "pulley-holder-checked");
            QVERIFY(apply->isEnabled());
            if (cancel)
                picker->reject();
            else
                apply->click();
            QTRY_VERIFY(!w.findChild<QDialog*>("boringToolPicker"));
            if (cancel)
                QCOMPARE(w.parameters().json(), original.json());
        }
        QTRY_VERIFY(w.isReady());
        const auto after = pf::profileOf(w.parameters());
        QCOMPARE(after.tools.size(), before.tools.size() + 1);
        QCOMPARE(after.tool("boring")->minBore, 40.);
        QCOMPARE(after.boresUsing(after.tools.last().id).size(), 2);
        QCOMPARE(after.tools.last().corrector, 2);
        QCOMPARE(after.tools.last().reach, 125.);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        w.selectMachiningSection(2);
        openToolCatalog(tech);
        auto* shared = tech->findChild<QTableWidget*>("standardToolLibrary");
        QVERIFY(shared->findItems("Оправка для шкива", Qt::MatchStartsWith).isEmpty());
        auto* projectList = tech->findChild<QTableWidget*>("profileToolLibrary");
        QVERIFY(toolRow(projectList, after.tools.last().id) >= 0);
        QTest::keyClick(shared, Qt::Key_Escape);
        QTRY_VERIFY(projectList->isVisible());
        QCOMPARE(w.parameters().n("stockBore"), 30.);
        QTemporaryDir tmp;
        const auto path = QDir(tmp.path()).filePath("Шкив.pfpart");
        QVERIFY(w.saveProject(path) && w.openProject(path));
        QTRY_VERIFY(w.isReady());
        QCOMPARE(pf::profileOf(w.parameters()).json(), after.json());
    }

    void editedProfileDimensionHighlight()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w, false));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/grooved-roller.step")));
        showDimensions(w);
        auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
        auto* sheet = part->findChild<pf::ui::ProfileSection*>();
        auto* panel = part->dimensionPanel();
        const auto profile = pf::profileOf(w.parameters());
        const auto& first = profile.outer.first();
        const auto& last = profile.outer.last();
        QCOMPARE(first.diameter.nominal, last.diameter.nominal);
        const auto labelPixels = [&](const QString& id, bool diameter)
        {
            const auto image = sheet->grab().toImage();
            // Neutral ClearType digits in the dark theme can have blue subpixels close to the accent.
            return markedPixelsIn(image, sheet->dimensionBounds(id, diameter), 0);
        };
        const auto surfacePixels = [&](double z, double r)
        {
            const auto accent = pf::ui::accentColor();
            const auto point = sheet->projectPoint(z, r).toPoint();
            // A thin antialiased contour may cover only part of each device pixel.
            const auto pixels = sheet->grab(QRect(point - QPoint(2, 2), QSize(5, 5))).toImage();
            int colorPixels = 0;
            for (int y = 0; y < pixels.height(); ++y)
                for (int x = 0; x < pixels.width(); ++x)
                {
                    const auto c = pixels.pixelColor(x, y);
                    colorPixels += hasAccentTint(c, accent);
                }
            return colorPixels;
        };
        const auto previous = QSettings().value("appearance/theme", "system").toString();
        const auto restore = qScopeGuard([&] { pf::ui::applyTheme(previous); });
        for (const auto* theme : {"light", "dark"})
        {
            pf::ui::applyTheme(theme);
            panel->row(first.id + "/diameter")->dimensionValue->click();
            QVERIFY(labelPixels(first.id, true) > 0);
            // Both lands use the same callout, but only the edited land lights up.
            QCOMPARE(sheet->dimensionBounds(first.id, true), sheet->dimensionBounds(last.id, true));
            const double r = first.diameter.nominal / 2;
            QVERIFY(surfacePixels(-first.length.nominal * .3, r) > 0);
            QCOMPARE(surfacePixels(-profile.total() + last.length.nominal * .3, r), 0);
            auto* pane = panel->editor();
            QVERIFY(pane);
            pane->focusField(pane->upper);
            QTest::keyClick(pane->upper, Qt::Key_A, Qt::ControlModifier);
            QTest::keyClicks(pane->upper, "0.02");
            QCOMPARE(pf::profileOf(w.parameters()).outer.first().diameter.upper, .02);
            QCOMPARE(pf::profileOf(w.parameters()).outer.last().diameter.upper, 0.);
            QVERIFY(labelPixels(first.id, true) > 0);
            QVERIFY(sheet->dimensionBounds(first.id, true) != sheet->dimensionBounds(last.id, true));
            QCOMPARE(labelPixels(last.id, true), 0);
            screenshot(w, QString("dimension-roller-") + theme);
            QTest::keyClick(pane->upper, Qt::Key_A, Qt::ControlModifier);
            QTest::keyClicks(pane->upper, "0");
            QCOMPARE(pf::profileOf(w.parameters()).outer.first().diameter.upper, 0.);
            QVERIFY(labelPixels(first.id, true) > 0);
            QCOMPARE(sheet->dimensionBounds(first.id, true), sheet->dimensionBounds(last.id, true));
            panel->row(first.id + "/length")->dimensionValue->click();
            QVERIFY(labelPixels(first.id, false) > 0);
            QCOMPARE(labelPixels(first.id, true), 0);
            panel->row("total")->dimensionValue->click();
            QVERIFY(labelPixels("total", false) > 0);
            QVERIFY(surfacePixels(0, r * .6) > 0);
            QVERIFY(surfacePixels(-profile.total(), r * .6) > 0);
            part->findChild<QToolButton*>("profileview3D")->click();
            auto* model = part->findChild<pf::ui::Part3D*>();
            QTRY_VERIFY(model->isValid());
            const auto rotation = model->viewRotation();
            QVERIFY(highlightedSurfacePixels(model) > 10);
            // Read a visible cylinder, never a hidden surface behind the model.
            QPoint point(0, model->height() / 2);
            const pf::Land* visible = nullptr;
            for (; point.x() < model->width(); point.rx() += 10)
                if ((visible = profile.land(model->surfaceAt(point))))
                    break;
            QVERIFY(visible);
            QHelpEvent help(QEvent::ToolTip, point, model->mapToGlobal(point));
            QCoreApplication::sendEvent(model, &help);
            QVERIFY(QToolTip::text().contains("Ø" + pf::localized(visible->diameter.nominal) + " мм"));
            QVERIFY(QToolTip::text().contains(" " + pf::localized(visible->length.nominal) + " мм"));
            QToolTip::hideText();
            panel->closeEditor();
            QCOMPARE(highlightedSurfacePixels(model), 0);
            QCOMPARE(model->viewRotation(), rotation);
            part->findChild<QToolButton*>("profileview2D")->click();
            QCOMPARE(labelPixels("total", false), 0);
        }
        panel->row(first.id + "/diameter")->dimensionValue->click();
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/stepped-sleeve.step")));
        QVERIFY(!panel->editingRow());
        QCOMPARE(labelPixels(pf::profileOf(w.parameters()).outer.first().id, true), 0);
        showDimensions(w);
        const auto bore = pf::profileOf(w.parameters()).inner.front().id;
        panel->row(bore + "/diameter")->dimensionValue->click();
        QVERIFY(labelPixels(bore, true) > 0);
        part->findChild<QToolButton*>("profileview3D")->click();
        part->findChild<QAction*>("profilemodelSection")->setChecked(true);
        auto* model = part->findChild<pf::ui::Part3D*>();
        QTRY_VERIFY(model->isValid());
        QVERIFY(highlightedSurfacePixels(model) > 10);
        screenshot(w, "dimension-stepped-bore-3d");
    }
    void selectedDimensionKeepsSharedWitness()
    {
        using namespace pf::ui;
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto profile = pf::profileOf(pf::importStep(root.filePath("tests/fixtures/turning/Шкив 90 с двумя канавками.step")));
        const auto prior = QSettings().value("appearance/theme", "system").toString();
        const auto restore = qScopeGuard([&] { applyTheme(prior); });
        const auto colouredAt = [](const QImage& image, QPointF position)
        {
            const auto pt = position * image.devicePixelRatio();
            const int y = int(std::floor(pt.y()));
            for (int x = int(std::floor(pt.x())) - 1; x <= int(std::ceil(pt.x())); ++x)
                if (image.valid(x, y) && hasAccentTint(image.pixelColor(x, y), accentColor()))
                    return true;
            return false;
        };
        for (const auto* theme : {"light", "dark"})
        {
            applyTheme(theme);
            ProfileSection sheet;
            sheet.resize(1120, 800);
            sheet.showProfile(profile);
            const auto neutral = sheet.grab().toImage();
            const double top = sheet.projectPoint(0, 45).y();
            int checked = 0;
            for (int i = 1; i < profile.outer.size(); ++i)
            {
                const auto& a = profile.outer[i - 1];
                const auto& b = profile.outer[i];
                const auto la = sheet.dimensionLine(a.id, false), lb = sheet.dimensionLine(b.id, false);
                const double x = std::min(la.x1(), la.x2());
                QVERIFY(qAbs(x - std::max(lb.x1(), lb.x2())) < .5);
                const QPointF witness(x, (std::max(la.y1(), lb.y1()) + top) / 2);
                QVERIFY(!colouredAt(neutral, witness));
                for (const auto& id : {a.id, b.id})
                {
                    sheet.setSelection({id}, id, false);
                    QVERIFY2(colouredAt(sheet.grab().toImage(), witness), qPrintable(id));
                }
                ++checked;
            }
            QCOMPARE(checked, 5);
            const auto& land = profile.outer.last();
            const auto bevelId = land.id + "/backChamfer";
            const auto bevel = sheet.dimensionLine(bevelId, false), axial = sheet.dimensionLine(land.id, false);
            QVERIFY(!bevel.isNull() && !axial.isNull());
            const QPointF crossing(std::min(axial.x1(), axial.x2()), bevel.y1());
            for (const auto& id : {land.id, bevelId})
            {
                sheet.setSelection({id}, id, false);
                QVERIFY2(colouredAt(sheet.grab().toImage(), crossing), qPrintable(id));
            }
            screenshot(sheet, QString("pulley-chamfer-crossing-") + theme);
            sheet.setSelection({});
            QVERIFY(!colouredAt(sheet.grab().toImage(), crossing));
            const auto caption = sheet.dimensionBounds(bevelId, false).center();
            QMouseEvent move(QEvent::MouseMove, caption, sheet.mapToGlobal(caption),
                             Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(&sheet, &move);
            QVERIFY(colouredAt(sheet.grab().toImage(), crossing));
            QEvent leave(QEvent::Leave);
            QApplication::sendEvent(&sheet, &leave);
            QVERIFY(!colouredAt(sheet.grab().toImage(), crossing));

            PartCanvas sleeve;
            pf::Parameters p;
            sleeve.resize(1080, 780);
            sleeve.setParameters(p);
            sleeve.grab();
            const auto face = sleeve.projectPoint(0, -p.n("flangeDiameter") / 2);
            const QPointF shared(face.x(), (face.y() + sleeve.dimensionBounds("counterboreDepth").bottom()) / 2);
            for (const auto& id : {"length", "counterboreDepth"})
            {
                sleeve.setSelection(id, {});
                QVERIFY2(colouredAt(sleeve.grab().toImage(), shared), id);
            }
        }
    }

    void editedSleeveDimensionHighlight()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        showDimensions(w);
        auto* canvas = w.part->canvas;
        const auto labelPixels = [&](const QString& key)
        {
            const auto image = canvas->grab().toImage();
            return markedPixelsIn(image, canvas->dimensionBounds(key));
        };
        w.part->openDimension("counterboreDepth");
        screenshot(w, "dimension-legacy-counterbore");
        QVERIFY(w.part->dimensionPanel()->editingRow());
        QCOMPARE(w.part->dimensionPanel()->editingRow()->key, QString("counterboreDepth"));
        QVERIFY(labelPixels("counterboreDepth") > 0);
        QCOMPARE(labelPixels("counterboreDiameter"), 0);
        const auto p = w.parameters();
        const auto point = canvas->projectPoint(-p.n("counterboreDepth") * .4, p.n("counterboreDiameter") / 2).toPoint();
        QVERIFY(markedPixelsIn(canvas->grab().toImage(), QRect(point - QPoint(2, 2), QSize(5, 5))) > 0);
        w.part->views->setCurrentIndex(1);
        auto* model = w.part->model;
        QTRY_VERIFY(model->isValid());
        w.part->findChild<QAction*>("modelSection")->setChecked(true);
        QVERIFY(highlightedSurfacePixels(model) > 10);
        screenshot(w, "dimension-legacy-counterbore-3d");
        w.part->closeDimension();
        QCOMPARE(highlightedSurfacePixels(model), 0);
        w.part->views->setCurrentIndex(0);
        QCOMPARE(labelPixels("counterboreDepth"), 0);
    }
    void profileRouteSurfaceSelection()
    {
        QTemporaryDir directory;
        pf::ui::Window w;
        QVERIFY(showActive(w, false));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/stepped-sleeve.step")));
        useHollowStockWithoutDrill(w);
        withSpareTool(w);
        w.selectMachiningSection(3);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* list = tech->findChild<QListWidget*>("profileSurfaces");
        auto* sheet = tech->findChild<pf::ui::ProfileSection*>();
        auto* path = tech->findChild<pf::ui::TrajectoryCanvas*>("cutPreviewPath");
        QVERIFY(list && sheet && list->isVisible() && path && !sheet->isVisible());
        const auto profile = pf::profileOf(w.parameters());
        QMap<QString, QLineF> surfaces;
        for (const auto* chain : {&profile.outer, &profile.inner})
        {
            double z = 0;
            for (const auto& land : *chain)
            {
                const auto r = land.diameter.nominal / 2;
                surfaces.insert(land.id, {z, r, z - land.length.nominal, r});
                z -= land.length.nominal;
            }
        }
        surfaces.insert("front", {0, profile.inner.first().diameter.nominal / 2,
                                  0, profile.outer.first().diameter.nominal / 2});
        surfaces.insert("back", {-profile.total(), profile.inner.last().diameter.nominal / 2,
                                 -profile.total(), profile.outer.last().diameter.nominal / 2});
        QCOMPARE(list->count(), int(surfaces.size()));
        const auto project = [&](QPointF pt)
        {
            const auto id = list->currentItem()->data(Qt::UserRole).toString();
            const auto& job = w.currentProject()->programs.last();
            const bool flipped = std::any_of(job.transitions.cbegin(), job.transitions.cend(),
                                             [&](const auto& step) { return step.surface == id; });
            return path->projectPoint(flipped ? -profile.total() - pt.x() : pt.x(), -pt.y());
        };
        const auto nearColor = [&](const QImage& image, QPointF modelPoint, const QColor& color)
        {
            const auto center = (project(modelPoint) * image.devicePixelRatio()).toPoint();
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                {
                    const auto sample = image.pixelColor(center + QPoint(dx, dy));
                    if (std::abs(sample.red() - color.red()) + std::abs(sample.green() - color.green()) +
                            std::abs(sample.blue() - color.blue()) < 120)
                        return true;
                }
            return false;
        };
        for (bool saved : {false, true})
        {
            if (saved)
            {
                const auto savedPath = directory.filePath("route.pfpart");
                QVERIFY(w.saveProject(savedPath));
                QVERIFY(w.openProject(savedPath));
                w.selectMachiningSection(3);
            }
            QTRY_VERIFY(w.isReady() && path->isVisible());
            list->scrollToTop();
            QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, list->visualItemRect(list->item(0)).center());
            for (int row = 0; row < list->count(); ++row)
            {
                if (row)
                    QTest::keyClick(list, Qt::Key_Down);
                QCOMPARE(list->currentRow(), row);
                const auto id = list->currentItem()->data(Qt::UserRole).toString();
                // The lower half has no tool moves. Selection must leave its outline intact and neutral.
                const auto image = path->grab().toImage();
                for (auto it = surfaces.cbegin(); it != surfaces.cend(); ++it)
                {
                    int hits = 0;
                    for (double fraction : {.22, .39, .63, .81})
                    {
                        const auto point = it.value().pointAt(fraction);
                        QVERIFY(!nearColor(image, point, pf::ui::accentColor()));
                        // On the second setup the jaw boundary covers part of the finished diameter.
                        hits += nearColor(image, point, pf::ui::ink()) || nearColor(image, point, pf::ui::muted());
                    }
                    QVERIFY2(hits >= 2, qPrintable(id + " / " + it.key()));
                }
                QVERIFY(!nearColor(image, {0, profile.inner.first().diameter.nominal / 4}, pf::ui::accentColor()));
            }
            for (auto it = surfaces.cbegin(); it != surfaces.cend(); ++it)
            {
                const auto point = it.value().pointAt(.39);
                path->grab();
                QTest::mouseClick(path, Qt::LeftButton, Qt::NoModifier, project(point).toPoint());
                QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), it.key());
            }
            QCOMPARE(pf::profileOf(w.parameters()).json(), profile.json());
        }
        w.selectMachiningSection(2);
        auto* tools = tech->findChild<QTableWidget*>("profileToolLibrary");
        QVERIFY(tools && tools->isVisible());
        tech->findChild<QToolButton*>("processProfileview3D")->click();
        auto* model = tech->findChild<pf::ui::Part3D*>();
        QTRY_VERIFY(model && model->isValid());
        auto* sectionMode = tech->findChild<QAction*>("processProfilemodelSection");
        // The new initial XZ view shows an end as an edge. Orbit to expose
        // the front face before exercising the mesh picker on its interior.
        const auto center = model->rect().center();
        const auto oblique = center - QPoint(model->width() / 6, model->height() / 12);
        QTest::mousePress(model, Qt::LeftButton, Qt::NoModifier, center);
        QTest::mouseMove(model, oblique);
        QTest::mouseRelease(model, Qt::LeftButton, Qt::NoModifier, oblique);
        for (bool sectioned : {false, true})
        {
            sectionMode->setChecked(sectioned);
            const QStringList ids = sectioned ? QStringList{profile.outer.first().id, profile.inner.first().id}
                                              : QStringList{profile.outer.first().id, "front"};
            for (const auto& id : ids)
            {
                // An unassigned tool would preview a proposed assignment instead.
                tools->setCurrentCell(toolRow(tools, "boring"), 0);
                sheet->surfacePicked(id);
                const auto cut = std::find_if(profile.cuts.cbegin(), profile.cuts.cend(),
                                              [&](const auto& step) { return step.surface == id; });
                QVERIFY(cut != profile.cuts.cend());
                const auto expectedTool = cut->tool;
                QCOMPARE(selectedToolId(tools), expectedTool);
                const auto frame = model->grabFramebuffer();
                const auto accent = pf::ui::accentColor();
                const auto surfacePixel = [&](int x, int y)
                {
                    const auto rgb = frame.pixelColor(x, y);
                    return hasAccentTint(rgb, accent);
                };
                QPoint target(-1, -1);
                for (int y = 4; y < frame.height() - 4 && target.x() < 0; y += 3)
                    for (int x = 4; x < frame.width() - 4; x += 3)
                        if (surfacePixel(x, y) && surfacePixel(x - 3, y) && surfacePixel(x + 3, y) &&
                            surfacePixel(x, y - 3) && surfacePixel(x, y + 3))
                        {
                            target = QPointF(double(x) * model->width() / frame.width(),
                                             double(y) * model->height() / frame.height()).toPoint();
                            break;
                        }
                QVERIFY2(target.x() >= 0, qPrintable(id));
                QSignalSpy picked(model, &pf::ui::Part3D::surfacePicked);
                QTest::mouseClick(model, Qt::LeftButton, {}, target);
                QCOMPARE(picked.size(), 1);
                QCOMPARE(picked.first().first().toString(), id);
                QCOMPARE(selectedToolId(tools), expectedTool);
                QTest::mouseClick(model, Qt::LeftButton, {}, {2, 2});
                QCOMPARE(selectedToolId(tools), expectedTool);
            }
        }
        screenshot(w, "selected-bore-in-3d");
        // The highlight follows the selected tool rather than the previous cut.
        tools->setCurrentCell(toolRow(tools, "finish"), 0);
        QCOMPARE(selectedToolId(tools), QString("finish"));
        QCOMPARE(highlightedSurfacePixels(model), 0);
        tools->setCurrentCell(toolRow(tools, "boring"), 0);
        QVERIFY(highlightedSurfacePixels(model) > 0);
        tech->findChild<QToolButton*>("processProfileview2D")->click();
        sheet->grab();
        for (const auto& step : profile.cuts)
        {
            const auto pt = surfaces[step.surface].pointAt(.39);
            QTest::mouseClick(sheet, Qt::LeftButton, {}, sheet->projectPoint(pt.x(), pt.y()).toPoint());
            QVERIFY(tools->isVisible() && !list->isVisible());
            QCOMPARE(selectedToolId(tools), step.tool);
        }
        QCOMPARE(pf::profileOf(w.parameters()).json(), profile.json());
    }
    void shaftDiameterInside_data()
    {
        QTest::addColumn<QString>("model");
        QTest::newRow("shaft") << QString("data/step/three-land-shaft.step");
        QTest::newRow("collar") << QString("data/step/flanged-shaft.step");
    }
    void shaftDiameterInside()
    {
        QFETCH(QString, model);
        QTemporaryDir tmp;
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(QFINDTESTDATA(qPrintable(model))));
        prepareImported(w, tmp.filePath("Вал.pfpart"));
        auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
        auto* section = part->findChild<pf::ui::ProfileSection*>();
        const auto pr = pf::profileOf(w.parameters());
        auto* displayTolerances = part->findChild<QAction*>("profiledrawingTolerances");
        QVERIFY(displayTolerances);
        if (qstrcmp(QTest::currentDataTag(), "collar") == 0)
            w.resize(w.minimumSize());
        for (const auto& edge : {pr.outer.first(), pr.outer.last()})
        {
            auto* editor = profileEditor(w, edge.id + "/diameter");
            QVERIFY(editor);
            chooseStandard(editor, edge.id == pr.outer.first().id ? "h6" : "js6");
            QTest::keyClick(editor->standards, Qt::Key_Escape);
        }
        for (const auto& theme : {"light", "dark"})
        {
            pf::ui::applyTheme(theme);
            for (const auto& edge : {pr.outer.first(), pr.outer.last()})
            {
                QApplication::processEvents();
                // Grabbing the widget can complete a pending resize. Read the label positions from this same paint.
                const auto drawing = section->grab().toImage();
                QVERIFY(!section->dimensionBounds(pr.outer[1].id, true).isEmpty());
                const auto line = section->dimensionLine(edge.id, true);
                QVERIFY(!line.isNull());
                QCOMPARE(line.x1(), line.x2());
                const auto radius = edge.diameter.nominal / 2;
                QCOMPARE(line.y1(), section->projectPoint(0, radius).y());
                QCOMPARE(line.y2(), section->projectPoint(0, -radius).y());
                const auto label = section->dimensionBounds(edge.id, true);
                QVERIFY(label.right() < line.x1());
                const auto metrics = section->fontMetrics();
                const auto textWidth = metrics.horizontalAdvance("Ø" + pf::localized(edge.diameter.nominal));
                const double annotationScale = section->annotationScale();
                QVERIFY(label.height() >= textWidth * annotationScale && label.width() >= metrics.height() * annotationScale);
                const bool onExtension = label.top() > line.y2() || label.bottom() < line.y1();
                if (onExtension)
                {
                    const double arrowClearance = 2 * (std::min(10., line.length() * .325) + 2);
                    QVERIFY(line.length() < label.height() + arrowClearance);
                    QVERIFY(section->rect().contains(label.toAlignedRect()));
                    const auto extension = pf::ui::fullDiameterLine(line, label);
                    QVERIFY(extension.y1() <= label.top() && extension.y2() >= label.bottom());
                }
                else
                {
                    QVERIFY(label.center().y() >= line.y1() && label.center().y() <= line.y2());
                    QVERIFY(label.top() > line.y1() && label.bottom() < line.y2());
                }
                const auto margin = QPointF(label.left() + 1, label.center().y());
                QCOMPARE(drawing.pixelColor((margin * drawing.devicePixelRatio()).toPoint()), pf::ui::paper());
                screenshot(w, QString(QTest::currentDataTag()) + "-" + edge.id + "-" + theme);
                displayTolerances->setChecked(false);
                QTRY_VERIFY(section->dimensionBounds(edge.id, true).height() < label.height());
                displayTolerances->setChecked(true);
                QTRY_COMPARE(section->dimensionBounds(edge.id, true), label);
                const auto click = section->mapTo(&w, QPointF(label.center().x(), label.top() + 6).toPoint());
                QCOMPARE(w.childAt(click), section);
                QSignalSpy picked(section, &pf::ui::ProfileSection::dimensionRequested);
                QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, click);
                QCOMPARE(picked.count(), 1);
                QCOMPARE(picked.takeFirst(), QVariantList({edge.id, true}));
                auto* panel = part->dimensionPanel();
                QTRY_VERIFY(panel->editor() && panel->editor()->isVisible());
                QCOMPARE(panel->editingRow()->key, edge.id + "/diameter");
                const auto* sourceRow = panel->editingRow();
                const auto* pane = panel->editor();
                const auto* card = part->dimensionPanel()->findChild<QFrame*>("dimensionEditorCard");
                QVERIFY(card->isAncestorOf(pane));
                const auto* list = panel->findChild<QWidget*>("partParameters");
                QVERIFY(list && list->isVisible());
                QCOMPARE(list->geometry().left(), 0);
                QCOMPARE(panel->width(), list->width());
                QVERIFY(sourceRow->isVisible() && sourceRow->isAncestorOf(card));
                QVERIFY(pane->nominal->visibleRegion().contains(pane->nominal->rect().center()));
                section->repaint();
                const auto resizedLabel = section->dimensionBounds(edge.id, true);
                QCOMPARE(part->childAt(section->mapTo(part, resizedLabel.center().toPoint())), section);
                if (qstrcmp(QTest::currentDataTag(), "collar") == 0 && edge.id == pr.outer.last().id)
                    screenshot(w, QString("diameter-editor-") + theme);
                QTest::keyClick(panel->editor()->nominal, Qt::Key_Escape);
                section->repaint();
                const auto onLine = section->dimensionLine(edge.id, true).pointAt(.35);
                QTest::mouseClick(section, Qt::LeftButton, Qt::NoModifier, onLine.toPoint());
                QTRY_VERIFY(panel->editor());
                QCOMPARE(panel->editingRow()->key, edge.id + "/diameter");
                QTest::keyClick(panel->editor()->nominal, Qt::Key_Escape);
                QTest::mouseClick(section, Qt::LeftButton, Qt::NoModifier, QPoint(7, 7));
                section->repaint();
                for (const auto& l : pr.outer)
                {
                    const auto caption = section->dimensionBounds(l.id, true);
                    QVERIFY(!caption.isEmpty());
                    const auto measured = section->dimensionLine(l.id, true);
                    QVERIFY(caption.right() < measured.x1());
                    QVERIFY(section->rect().contains(caption.toAlignedRect()));
                    if (caption.top() <= measured.y2() && caption.bottom() >= measured.y1())
                        QVERIFY(caption.top() >= measured.y1() && caption.bottom() <= measured.y2());
                    else
                    {
                        const auto extension = pf::ui::fullDiameterLine(measured, caption);
                        QVERIFY(extension.y1() <= caption.top() && extension.y2() >= caption.bottom());
                        QSignalSpy selected(section, &pf::ui::ProfileSection::dimensionRequested);
                        QTest::mouseClick(section, Qt::LeftButton, Qt::NoModifier,
                                          QPoint(qRound(extension.x2()), qRound(caption.center().y())));
                        QCOMPARE(selected.count(), 1);
                        QCOMPARE(selected.takeFirst(), QVariantList({l.id, true}));
                        QTest::keyClick(panel->editor()->nominal, Qt::Key_Escape);
                        section->repaint();
                    }
                    for (const auto& other : pr.outer)
                        if (other.id != l.id)
                            // Opening and closing an editor can relayout the drawing; compare the same frame.
                            QVERIFY(!section->dimensionBounds(l.id, true).intersects(section->dimensionBounds(other.id, true)));
                }
            }
        }
        pf::ui::applyTheme("light");
    }
    void stockEndPickedOnFixture()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/flanged-shaft.step")));
        w.selectMachiningSection(1);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* sheet = tech->findChild<pf::ui::ProfileSection*>();
        auto* preview = tech->findChild<pf::ui::SetupSelector*>("fixturePreview");
        auto* left = tech->findChild<QToolButton*>("firstEndLeft");
        auto* right = tech->findChild<QToolButton*>("firstEndRight");
        auto* deficit = tech->findChild<QPushButton*>("gripProblem");
        QVERIFY(sheet && preview && left && right && deficit);
        QVERIFY(left->toolTip().contains("20/25") && right->isChecked());
        QVERIFY(left->mapTo(tech, left->rect().topRight()).x() < sheet->mapTo(tech, QPoint()).x());
        QCOMPARE(left->geometry().center().y(), right->geometry().center().y());
        screenshot(w, "stock-first-end-and-preview");
        auto shape = pf::profileOf(w.parameters());
        const auto initial = shape.json();
        preview->button(1)->click();
        QCOMPARE(pf::profileOf(w.parameters()).json(), initial);
        const auto pick = [&](bool back, int setupIndex)
        {
            QApplication::processEvents();
            sheet->repaint();
            const auto p = w.parameters();
            const auto pr = pf::profileOf(p);
            const auto c = pf::calculate(p);
            auto fixture = setupIndex ? pf::secondSetupFixture(p, c) : pf::firstSetupFixture(p, c);
            if (setupIndex)
            {
                fixture.gripDiameter = c.softJawPocketDiameter;
                fixture.gripLength = c.secondClampEnd - c.secondClampStart;
            }
            const auto map = pf::ui::fitSetup(sheet->contentsRect().adjusted(8, 8, -8, -8), p, fixture, pf::ui::SetupView::Fixture, true);
            const auto& band = back ? pr.outer.last() : pr.outer.first();
            const double inner = pr.inner.isEmpty() ? 0. : (back ? pr.inner.last() : pr.inner.first()).diameter.aim();
            const double z = (back != bool(setupIndex)) ? -c.targetLength : 0.;
            const auto pos = map.map(z, (band.diameter.aim() + inner) / 4.).toPoint();
            QVERIFY(sheet->rect().contains(pos));
            QSignalSpy picked(sheet, &pf::ui::ProfileSection::firstEndPicked);
            QTest::mouseMove(sheet, pos);
            QTest::mouseClick(sheet, Qt::LeftButton, Qt::NoModifier, pos);
            QVERIFY2(picked.count() == 1, qPrintable(QString("No face at %1, %2 on %3 × %4 (setup %5)")
                         .arg(pos.x()).arg(pos.y()).arg(sheet->width()).arg(sheet->height()).arg(setupIndex)));
            QCOMPARE(picked.first().first().toBool(), pr.firstEndLeft != back);
        };
        pick(true, 1);
        QVERIFY(pf::profileOf(w.parameters()).firstEndLeft);
        QCOMPARE(preview->currentIndex(), 0);
        QVERIFY(deficit->isVisible());
        deficit->click();
        QCOMPARE(preview->currentIndex(), 1);
        QVERIFY(pf::profileOf(w.parameters()).firstEndLeft);
        pick(true, 1);
        QVERIFY(!pf::profileOf(w.parameters()).firstEndLeft);
        QCOMPARE(preview->currentIndex(), 0);
        QVERIFY(right->isChecked() && !deficit->isVisible());
        for (auto* end : {left, right, right, left, right})
        {
            QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, end->mapTo(&w, end->rect().center()));
            QCOMPARE(pf::profileOf(w.parameters()).firstEndLeft, end == left);
            for (auto* button : {left, right})
            {
                QCOMPARE(button->isChecked(), button == end);
                const auto pixels = button->grab().toImage();
                QCOMPARE(pixels.pixelColor(pixels.width() / 2, 0),
                         button == end ? pf::ui::accentColor() : pf::ui::inactiveStripeColor());
            }
        }
    }
    void machiningNumbersFitWhenEditing()
    {
        pf::ui::Window w;
        w.resize(980, 720);
        QVERIFY(showActive(w));
        w.selectMachiningSection(1);
        auto* legacy = w.process->findChild<QLineEdit*>("parameter_stockBore");
        QVERIFY(legacy && legacy->isVisible());
        QVERIFY(legacy->width() >= legacy->fontMetrics().horizontalAdvance("9999,9999") + 12);

        QVERIFY(w.openProject(QFINDTESTDATA("data/step/stepped-sleeve.step")));
        const QList<QPair<int, QString>> fields{{1, "profile_blankLength"}, {2, "profileNose"}, {3, "profileSpeed"}};
        for (const auto& [page, name] : fields)
        {
            w.selectMachiningSection(page);
            auto* spin = w.findChild<QDoubleSpinBox*>(name);
            QVERIFY2(spin && spin->isVisible(), qPrintable(name));
            auto* input = spin->findChild<QLineEdit*>();
            QVERIFY(input);
            const auto digits = spin->locale().toString(spin->maximum() - .001, 'f', spin->decimals());
            const int needed = input->fontMetrics().horizontalAdvance(digits) + 5;
            QVERIFY2(input->width() >= needed, qPrintable(name));
            // Repeat at the smallest size accepted by the form's layout.
            spin->setFixedWidth(spin->minimumSizeHint().width());
            QApplication::processEvents();
            QVERIFY2(input->width() >= needed, qPrintable(name));
        }
    }

    void projectHistoryAcrossSections()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        QVERIFY(w.openProject(root.filePath("Модели/Втулка с расточкой 28 мм.step")));
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(1);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* stock = tech->findChild<QDoubleSpinBox*>("profile_stockDiameter");
        auto* controller = w.findChild<QComboBox*>("controller");
        QVERIFY(stock && stock->isVisible() && controller);
        const auto start = w.parameters();
        stock->setValue(stock->value() + 2.);
        const auto manual = w.parameters();
        QCOMPARE(manual.n("stockDiameter"), start.n("stockDiameter") + 2.);
        controller->setCurrentIndex(1 - controller->currentIndex());
        const auto switched = w.parameters();
        QVERIFY(switched.s("controller") != manual.s("controller"));
        w.selectDocumentationSection(2);
        w.process->focusField("partName");
        auto* name = w.findChild<pf::ui::NumericEdit*>("parameter_partName");
        QTRY_VERIFY(name && name->hasFocus());
        name->selectAll();
        QTest::keyClicks(name, "Test sleeve");
        QTest::keyClick(name, Qt::Key_Return);
        QCOMPARE(w.parameters().s("partName"), "Test sleeve");
        w.selectMachiningSection(3);
        auto* feed = tech->findChild<QDoubleSpinBox*>("profileFeed");
        QVERIFY(feed && feed->isVisible());
        const auto named = w.parameters();
        auto enter = [&](const char* value)
        {
            feed->setFocus();
            feed->selectAll();
            QTest::keyClicks(feed, value);
            QTest::keyClick(feed, Qt::Key_Return);
        };
        auto undo = [&] { QTest::keyClick(w.windowHandle(), Qt::Key_Z, Qt::ControlModifier); };
        auto redo = [&] { QTest::keyClick(w.windowHandle(), Qt::Key_Y, Qt::ControlModifier); };
        enter("0,211");
        const auto first = w.parameters();
        enter("0.213");
        QCOMPARE(feed->value(), .213);
        undo();
        QCOMPARE(w.parameters(), first);
        undo();
        QCOMPARE(w.parameters(), named);
        undo();
        QCOMPARE(w.parameters(), switched);
        undo();
        QCOMPARE(w.parameters(), manual);
        QCOMPARE(controller->currentData().toString(), manual.s("controller"));
        undo();
        QCOMPARE(w.parameters(), start);
        redo();
        QCOMPARE(w.parameters(), manual);
        enter("0,222");
        const auto branch = w.parameters();
        QVERIFY(branch != manual);
        redo();
        QCOMPARE(w.parameters(), branch);
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.currentProject()->parameters, w.parameters());
    }

    void independentStockOverridesAndLegacyLoad()
    {
        QTemporaryDir tmp;
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/flanged-shaft.step")));
        w.selectMachiningSection(1);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        const auto spin = [&](const QString& key) { return tech->findChild<QDoubleSpinBox*>("profile_" + key); };
        const auto mode = [&](const QString& key) { return tech->findChild<QCheckBox*>("profile_" + pf::stockAutoFlag(key)); };
        const auto initial = w.parameters();
        for (const QString key : {"stockDiameter", "stockBore", "blankLength", "blankOverhang"})
        {
            QVERIFY(mode(key) && mode(key)->isChecked() && spin(key) && spin(key)->isEnabled());
            spin(key)->setFocus();
            spin(key)->selectAll();
            QTest::keyClicks(spin(key), "100");
            QTest::keyClick(spin(key), Qt::Key_Escape);
            QCOMPARE(spin(key)->value(), initial.n(key));
            QVERIFY(mode(key)->isChecked());
            spin(key)->setValue(initial.n(key) + 1);
            QVERIFY(!mode(key)->isChecked());
            for (const QString other : {"stockDiameter", "stockBore", "blankLength", "blankOverhang"})
                if (other != key) QVERIFY(mode(other)->isChecked());
            mode(key)->click();
            QCOMPARE(spin(key)->value(), initial.n(key));
        }
        spin("stockDiameter")->setValue(initial.n("stockDiameter") + 2);
        const auto path = tmp.filePath("Пруток.pfpart");
        QVERIFY(w.saveProject(path));
        QVERIFY(w.openProject(path));
        QVERIFY(!w.parameters().b("autoStockDiameter") && w.parameters().b("autoStockBore"));
        QCOMPARE(w.parameters().n("stockDiameter"), initial.n("stockDiameter") + 2);
        for (const bool automatic : {true, false})
        {
            auto values = initial.json();
            values.remove("autoStockDiameter");
            values.remove("autoStockBore");
            values.insert("autoStock", automatic);
            const pf::Parameters old(values);
            QCOMPARE(old.b("autoStockDiameter"), automatic);
            QCOMPARE(old.b("autoStockBore"), automatic);
        }
    }
    void stockIndicatorsUseRawBoundaries()
    {
        for (const auto& p : {pf::Parameters(), pf::importStep(QFINDTESTDATA("data/step/flanged-shaft.step"))})
        {
            const auto c = pf::calculate(p);
            const auto setup = pf::firstSetupFixture(p, c);
            const auto front = p.n("frontFacingAllowance");
            for (const QString key : {"stockDiameter", "stockBore", "blankLength", "blankOverhang", "frontFacingAllowance", "trimAllowance"})
            {
                if (key == "stockBore" && p.n(key) == 0) continue;
                QImage image(960, 580, QImage::Format_RGB32);
                QPainter painter(&image);
                const auto m = pf::ui::drawSetup(painter, image.rect(), p, setup, key);
                QCOMPARE(m.extensionLines.size(), 2);
                const auto a = m.extensionLines.first().p1(), b = m.extensionLines.last().p1();
                if (key == "stockDiameter" || key == "stockBore")
                {
                    QCOMPARE(a, m.map(front, p.n(key) / 2));
                    QCOMPARE(b, m.map(front, -p.n(key) / 2));
                }
                else
                {
                    const double begin = key == "blankLength" ? -c.stockLength : key == "blankOverhang" ? c.jawsFrontZ :
                                         key == "trimAllowance" ? -c.targetLength : 0.;
                    const double end = key == "trimAllowance" ? -c.cutLength : front;
                    QCOMPARE(a.x(), m.map(begin, 0).x());
                    QCOMPARE(b.x(), m.map(end, 0).x());
                }
            }
        }
    }
    void stockHoverHints()
    {
        pf::ui::Window w;
        // The test window is deliberately shown without taking the user's desktop focus.
        w.setAttribute(Qt::WA_AlwaysShowToolTips);
        QVERIFY(showActive(w));
        showDimensions(w);
        auto* value = w.part->rows().first()->dimensionValue;
        auto plain = w.parameters();
        const auto key = w.part->rows().first()->key;
        for (const auto& dimension : pf::dimensions())
            if (dimension.nominal == key)
            {
                plain.set(dimension.lower, 0.);
                plain.set(dimension.upper, 0.);
                plain.set(dimension.designation, QString());
            }
        w.setParameters(plain, false);
        showDimensions(w);
        const auto middle = value->rect().center();
        QHelpEvent hover(QEvent::ToolTip, middle, value->mapToGlobal(middle));
        QToolTip::hideText();
        QTRY_VERIFY(QToolTip::text().isEmpty());
        QVERIFY(value->toolTip().isEmpty());
        QApplication::sendEvent(value, &hover);
        QVERIFY(hover.isAccepted() && QToolTip::text().isEmpty());
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/flanged-shaft.step")));
        w.selectMachiningSection(1);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        QVERIFY(tech);
        for (const auto* flagName : {"profile_autoStockDiameter", "profile_autoBlankLength"})
        {
            auto* flag = tech->findChild<QCheckBox*>(flagName);
            QTRY_VERIFY(flag && flag->isVisible() && !flag->toolTip().isEmpty());
            QCOMPARE(flag->style()->styleHint(QStyle::SH_ToolTip_WakeUpDelay, nullptr, flag), 350);
            QCOMPARE(flag->style()->styleHint(QStyle::SH_ToolTip_FallAsleepDelay, nullptr, flag), 0);
            const QPoint pos(12, flag->height() / 2);
            QTest::mouseMove(w.windowHandle(), flag->mapTo(&w, pos));
            QTRY_COMPARE_WITH_TIMEOUT(QToolTip::text(), flag->toolTip(), 800);
            QTest::qWait(150);
            QCOMPARE(QToolTip::text(), flag->toolTip());
        }
        QToolTip::hideText();
    }
    void collarFromStep()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto out = output.isEmpty() ? tmp.path() : QDir(output).filePath("collar");
        QVERIFY(QDir().mkpath(out));
        const auto base = QDir(out).filePath("Вал 65.pfpart");
        pf::ui::Window w;
        QVERIFY(showActive(w));
        const auto step = QFINDTESTDATA("data/step/flanged-shaft.step");
        QVERIFY(w.openProject(step));
        auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
        auto* section = part->findChild<pf::ui::ProfileSection*>();
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* datum = tech->findChild<QToolButton*>("firstEndLeft");
        auto* rightDatum = tech->findChild<QToolButton*>("firstEndRight");
        QVERIFY(datum && rightDatum);
        auto* preview = tech->findChild<pf::ui::SetupSelector*>("fixturePreview");
        QVERIFY(!w.findChild<QWidget*>("partPreparation"));
        QVERIFY(atNavigationSection(w, 0, 0));
        QVERIFY(datum && !datum->isVisible());
        w.selectPage(1);
        QVERIFY(w.inspection->isVisible());
        w.selectMachiningSection(1);
        auto* theme = w.findChild<QMenu*>("themeMenu");
        const auto initialTheme = QSettings().value("appearance/theme", "system").toString();
        const auto restoreTheme = qScopeGuard([&] { pf::ui::applyTheme(initialTheme); });
        theme->actions().last()->trigger();
        QCOMPARE(QSettings().value("appearance/theme").toString(), "dark");
        QVERIFY(datum->isVisible());
        w.selectPage(0);
        section->repaint();
        const auto initial = pf::profileOf(w.parameters());
        QVERIFY(!initial.firstEndLeft);
        QCOMPARE(initial.outer.first().diameter.nominal, 32.);
        QVERIFY(section->projectPoint(0, 0).x() > section->projectPoint(-initial.total(), 0).x());
        const auto& collar = initial.outer[1];
        auto* tolerances = part->findChild<QAction*>("profiledrawingTolerances");
        QVERIFY(tolerances);
        const auto& length = collar.length;
        const auto unscaled = pf::ui::measureDimensionLabel(section->fontMetrics(), length.nominal, length.lower,
                                                            length.upper, false, tolerances->isChecked());
        const auto caption = section->dimensionBounds(collar.id, false);
        QVERIFY(unscaled.bounds.height() > 0 && !caption.isEmpty());
        QVERIFY(section->rect().contains(caption.toAlignedRect()));
        const auto sheetScale = caption.height() / unscaled.bounds.height();
        QVERIFY(sheetScale > 0 && sheetScale <= 1);
        const auto gap =
            section->projectPoint(0, collar.diameter.nominal / 2).y() - section->dimensionLine(collar.id, false).y1();
        const auto contourHeight = section->projectPoint(0, -collar.diameter.nominal / 2).y() -
                                   section->projectPoint(0, collar.diameter.nominal / 2).y();
        // A short viewport uses a proportional clearance until the normal gap fits.
        QCOMPARE(gap / sheetScale, std::clamp(.13 * contourHeight / sheetScale, 16., pf::ui::DimensionContourGap));
        screenshot(w, "collar-profile");
        w.selectMachiningSection(1);
        QVERIFY(datum->isVisible());
        QVERIFY(rightDatum->isChecked());
        screenshot(w, "collar-clamping");
        auto* lengthMode = tech->findChild<QCheckBox*>("profile_autoBlankLength");
        auto* overhangMode = tech->findChild<QCheckBox*>("profile_autoBlankOverhang");
        auto* overhang = tech->findChild<QDoubleSpinBox*>("profile_blankOverhang");
        auto* stockLength = tech->findChild<QDoubleSpinBox*>("profile_blankLength");
        for (const auto& key : {QString("autoStockDiameter"), QString("autoBlankLength"), QString("autoBlankOverhang")})
        {
            auto* flag = tech->findChild<QCheckBox*>("profile_" + key);
            QVERIFY(flag && flag->isVisible());
            QVERIFY(!tech->findChild<QToolButton*>("explain_" + key));
            const auto result = key == "autoStockDiameter" ? "52 мм" : key == "autoBlankLength" ? "107 мм" : "82 мм";
            QVERIFY(flag->toolTip().contains(result));
            const auto position = QPoint(8, flag->height() / 2);
            QHelpEvent hover(QEvent::ToolTip, position, flag->mapToGlobal(position));
            QApplication::sendEvent(flag, &hover);
            QTRY_COMPARE(QToolTip::text(), flag->toolTip());
            QToolTip::hideText();
            if (key == "autoBlankLength")
            {
                overhangMode->click();
                overhang->setValue(84);
                QCOMPARE(stockLength->value(), 109.);
                QVERIFY(flag->toolTip().contains("109 мм"));
                lengthMode->click();
                stockLength->setValue(112);
                QVERIFY(flag->toolTip().contains("Вручную задано 112 мм"));
                overhangMode->click();
                lengthMode->click();
            }
        }
        const auto* gripAdvice = tech->findChild<QPushButton*>("gripProblem");
        QVERIFY(gripAdvice && !gripAdvice->isVisible());
        QVERIFY(!tech->findChild<QLabel*>("fixtureSummary"));
        QVERIFY(preview->button(0)->toolTip().contains("правый торец чертежа Ø32"));
        QVERIFY(!datum->text().contains('\n') && !rightDatum->text().contains('\n'));
        QCOMPARE(datum->y(), rightDatum->y());
        QVERIFY(datum->toolTip().contains("Пояс 20/25 мм"));
        QVERIFY(rightDatum->toolTip().contains("/25 мм"));
        QTest::mouseClick(preview->button(1), Qt::LeftButton);
        QVERIFY(rightDatum->isChecked());
        QVERIFY(!gripAdvice->isVisible());
        QVERIFY(preview->button(1)->toolTip().contains("левый торец чертежа Ø24"));
        QVERIFY(preview->button(1)->toolTip().contains("Зажим Ø32 × 25 мм"));
        datum->click();
        auto pr = pf::profileOf(w.parameters());
        QCOMPARE(pr.outer.first().diameter.nominal, 24.);
        const auto blocked = pf::generate(w.parameters());
        QVERIFY(!blocked.ok());
        QVERIFY(gripAdvice->isVisible());
        const auto note = gripAdvice->text();
        QVERIFY(datum->isChecked());
        QVERIFY(note.contains("Не хватает 5 мм"));
        QVERIFY(rightDatum->isVisible() && rightDatum->text().contains("Ø32"));
        QVERIFY(gripAdvice->toolTip().contains("не хватает 5 мм"));
        auto* errorToggle = w.findChild<QToolButton*>("statusDetailsToggle");
        auto* messages = w.findChild<QTableWidget*>("statusDetailsTable");
        QVERIFY(errorToggle && messages);
        QTRY_VERIFY(errorToggle->isVisible());
        if (!errorToggle->isChecked())
            errorToggle->click();
        QTRY_VERIFY(messages->isVisible() && messages->rowCount() > 0);
        QVERIFY(messages->item(0, 1)->text().contains("не хватает 5 мм"));
        QTest::mouseClick(messages->viewport(), Qt::LeftButton, Qt::NoModifier,
                          messages->visualItemRect(messages->item(0, 1)).center());
        QCOMPARE(preview->currentIndex(), 1);
        QVERIFY(preview->button(1)->toolTip().contains("Недостаточный зажим"));
        QVERIFY(preview->button(1)->toolTip().contains("20 из 25 мм"));
        QCOMPARE(pr.json(), pf::profileOf(w.parameters()).json());
        screenshot(w, "collar-short-fixture");
        rightDatum->click();
        QCOMPARE(preview->currentIndex(), 0);
        QVERIFY(rightDatum->isChecked());
        QTRY_VERIFY(w.isReady());
        QVERIFY(!gripAdvice->isVisible());
        datum->click();
        w.selectMachiningSection(3);
        screenshot(w, "collar-short-route");
        w.selectMachiningSection(1);
        QVERIFY(datum->isChecked());
        w.selectMachiningSection(3);
        const auto leftFile = tmp.filePath("Короткий торец.pfpart");
        QVERIFY(w.saveProject(leftFile));
        QVERIFY(w.openProject(leftFile));
        QVERIFY(pf::profileOf(w.parameters()).firstEndLeft);
        QVERIFY(!w.exportTo(tmp.filePath("Недоступный комплект")));
        w.selectMachiningSection(1);
        rightDatum->click();
        QCOMPARE(preview->currentIndex(), 0);
        QCOMPARE(pf::profileOf(w.parameters()).outer.first().diameter.nominal, 32.);
        QTRY_VERIFY(w.isReady());
        QVERIFY(w.openProject(step));
        QVERIFY(rightDatum->isChecked());
        prepareImported(w, base);
        QVERIFY(w.findChild<QWidget*>("navigationSidebar")->isVisible());
        QCOMPARE(w.currentProject()->calculations.softJawPocketDiameter, 32.);
        QCOMPARE(w.currentProject()->programs.size(), 2);
        QCOMPARE(w.currentProject()->programs[1].setup.gripDiameter, 32.);
        QVERIFY(w.currentProject()->programs[0].text.contains("RIGHT DRAWING END D32"));
        QVERIFY(w.currentProject()->programs[1].text.contains("LEFT DRAWING END D24"));
        QVERIFY(w.currentProject()->operations[1].description.contains("правый торец чертежа Ø32"));
        section->repaint();
        for (const auto& l : pr.outer)
        {
            QVERIFY(!section->dimensionBounds(l.id, true).isEmpty());
            QVERIFY(!section->dimensionBounds(l.id, false).isEmpty());
        }
        auto total = section->dimensionBounds("total", false);
        QVERIFY(!total.isEmpty());
        QTest::mouseClick(section, Qt::LeftButton, Qt::NoModifier, total.center().toPoint());
        auto* number = part->dimensionPanel()->findChild<QLineEdit*>("newTotalLength");
        auto* apply = w.findChild<QPushButton*>("applyTotalLength");
        QVERIFY(number && number->isVisible() && apply && !apply->isEnabled());
        auto* sizes = part->dimensionPanel();
        auto* lengthForm = part->dimensionPanel()->findChild<QWidget*>("totalLengthEditor");
        QVERIFY(part->dimensionPanel()->findChild<QFrame*>("dimensionEditorCard")->isAncestorOf(lengthForm));
        QCOMPARE(sizes->editingRow(), sizes->row("total"));
        const auto* totalRow = sizes->editingRow();
        QVERIFY(totalRow->isVisible());
        QVERIFY(totalRow->isAncestorOf(lengthForm));
        QTRY_VERIFY(lengthForm->mapTo(&w, lengthForm->rect().topRight()).x() < section->mapTo(&w, QPoint()).x());
        auto* segment = w.findChild<QComboBox*>("lengthLand");
        QVERIFY(segment);
        QTest::keyClick(number, Qt::Key_Down, Qt::AltModifier);
        QTRY_VERIFY(segment->view()->isVisible());
        QTest::keyClick(segment->view()->window()->windowHandle(), Qt::Key_Escape);
        QTRY_VERIFY(!segment->view()->isVisible());
        QVERIFY(lengthForm->isVisible());
        QTest::keyClick(number, Qt::Key_Escape);
        QVERIFY(!lengthForm->isVisible());
        QTest::keyClick(sizes->row("total")->dimensionValue, Qt::Key_7);
        QCOMPARE(number->text(), QString("7"));
        QTest::keyClicks(number, "0");
        QApplication::processEvents();
        section->repaint();
        const auto middle = section->projectPoint(-39, 12).toPoint();
        QTest::mouseClick(section, Qt::LeftButton, Qt::NoModifier, middle);
        QVERIFY(apply->isEnabled());
        QCOMPARE(pf::profileOf(w.parameters()).total(), 65.);
        screenshot(w, "collar-length-preview");
        apply->click();
        pr = pf::profileOf(w.parameters());
        QCOMPARE(pr.outer[0].length.nominal, 33.);
        QCOMPARE(pr.outer[1].length.nominal, 17.);
        QCOMPARE(pr.outer[2].length.nominal, 20.);
        QCOMPARE(pr.total(), 70.);
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.currentProject()->calculations.targetLength, 70.);
        QVERIFY(w.currentProject()->programs[0].text.contains("L 70 MM"));
        QVERIFY(w.currentProject()->operations[3].description.contains("70 мм"));
        QTest::mouseClick(section, Qt::LeftButton, Qt::NoModifier, QPoint(7, 7));
        section->repaint();
        for (const auto& l : pr.outer)
            QVERIFY(!section->dimensionBounds(l.id, true).isEmpty());
        screenshot(w, "collar-all-70");
        part->findChild<QToolButton*>("profileview3D")->click();
        QApplication::processEvents();
        QVERIFY(!part->findChild<pf::ui::Part3D*>()->grabFramebuffer().isNull());
        screenshot(w, "collar-3d-70");
        QVERIFY(w.exportTo(QDir(out).filePath("Комплект 70")));
        const auto variant = QDir(out).filePath("Вал 70.pfpart");
        QVERIFY(w.saveProject(variant));
        QVERIFY(w.openProject(variant));
        QCOMPARE(pf::profileOf(w.parameters()).outer[1].length.nominal, 17.);
        QVERIFY(w.openProject(base));
        QTRY_VERIFY(w.isReady());
        QCOMPARE(pf::profileOf(w.parameters()).total(), 65.);
        QVERIFY(!pf::profileOf(w.parameters()).firstEndLeft);
        QVERIFY(w.exportTo(QDir(out).filePath("Комплект 65")));
    }
    void recentPartsMenu()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        QSettings settings;
        const auto old = settings.value("files/recentParts");
        struct RestoreHistory
        {
            QSettings& settings;
            QVariant old;
            ~RestoreHistory()
            {
                if (old.isValid())
                    settings.setValue("files/recentParts", old);
                else
                    settings.remove("files/recentParts");
            }
        } restore{settings, old};
        settings.remove("files/recentParts");
        pf::ui::Window w;
        QVERIFY(!w.openInitialPart());
        QVERIFY(w.findChild<QWidget*>("dimensionHost")->isHidden());
        QVERIFY(w.findChild<QToolButton*>("showDimensions")->isHidden());
        QVERIFY(showActive(w, false));
        QVERIFY(w.findChild<QWidget*>("startPage")->isVisible());
        QVERIFY(!w.exportButton->isEnabled());
        QVERIFY(!w.exportTo(folder.path()));
        w.setParameters(pf::Parameters{}, false);
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.controller->currentData().toString(), QString("sinumerik840dsl"));
        w.setController("axioma");
        for (int i = 1; i <= 12; ++i)
            QVERIFY(w.saveProject(folder.filePath(QString::number(i) + ".pfpart")));
        auto* menu = w.findChild<QMenu*>("recentParts");
        QVERIFY(menu);
        QVERIFY(QMetaObject::invokeMethod(menu, "aboutToShow"));
        QCOMPARE(menu->actions().size(), 12); // Ten files, separator and full history.
        QCOMPARE(menu->actions().first()->text(), QString("12.pfpart"));
        QCOMPARE(menu->actions()[9]->text(), QString("3.pfpart"));
        int historyCount = -1;
        QTimer::singleShot(0, &w,
                           [&]
                           {
                               if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
                               {
                                   if (auto* list = dialog->findChild<QListWidget*>())
                                       historyCount = list->count();
                                   dialog->reject();
                               }
                           });
        menu->actions().last()->trigger();
        QCOMPARE(historyCount, 12);
        menu->actions().at(4)->trigger();
        QVERIFY(QMetaObject::invokeMethod(menu, "aboutToShow"));
        QCOMPARE(menu->actions().first()->text(), QString("8.pfpart"));
        QCOMPARE(settings.value("files/recentParts").toStringList().size(), 12);

        pf::ui::Window reopened;
        QVERIFY(reopened.openInitialPart());
        QCOMPARE(reopened.controller->currentData().toString(), QString("axioma"));
        QCOMPARE(QFileInfo(reopened.windowFilePath()), QFileInfo(folder.filePath("8.pfpart")));
        QVERIFY(reopened.windowTitle().contains("8"));
        const auto other = folder.filePath("4.pfpart");
        pf::ui::Window requested;
        QVERIFY(requested.openInitialPart(other));
        QCOMPARE(QFileInfo(requested.windowFilePath()), QFileInfo(other));
        QVERIFY(QFile::rename(other, folder.filePath("moved.pfpart")));
        pf::ui::Window missing;
        QVERIFY(!missing.openInitialPart());
        QVERIFY(showActive(missing, false));
        QVERIFY(missing.findChild<QWidget*>("startPage")->isVisible());
        QVERIFY(!missing.exportButton->isEnabled());
        QVERIFY(!missing.saveProject(folder.filePath("empty.pfpart")));
        QCOMPARE(QFileInfo(settings.value("files/recentParts").toStringList().first()), QFileInfo(other));
        QFile bad(other);
        QVERIFY(bad.open(QIODevice::WriteOnly));
        bad.write("invalid");
        bad.close();
        QVERIFY(!missing.openInitialPart());
        QVERIFY(missing.findChild<QWidget*>("startPage")->isVisible());
        QVERIFY(!missing.isReady());
    }
    void focusedProfileDetailsAndDatumSave()
    {
        QTemporaryDir dir;
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/flanged-shaft.step")));
        const auto file = dir.filePath("Деталь.pfpart");
        prepareImported(w, file);
        w.selectMachiningSection(1);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        w.selectDocumentationSection(2);
        for (const auto& item : pf::schema()["cardFields"].toArray())
        {
            const auto field = item.toObject();
            auto* edit = w.findChild<QLineEdit*>("profileCard_" + field["key"].toString());
            QVERIFY(edit);
            QCOMPARE(edit->maxLength(), field["maximum"].toInt());
        }
        const auto initialPrograms = w.currentProject()->programs;
        auto* author = w.findChild<QLineEdit*>("profileCard_developer");
        author->setFocus();
        author->selectAll();
        QTest::keyClicks(author, "A-01");
        QTest::keyClick(author, Qt::Key_S, Qt::ControlModifier);
        QTRY_COMPARE(pf::readPartFile(file).parameters.s("developer"), QString("A-01"));
        QTest::keyClicks(author, "-new");
        QVERIFY(w.exportTo(dir.filePath("Выпуск")));
        QCOMPARE(w.currentProject()->parameters.s("developer"), QString("A-01-new"));
        QCOMPARE(w.currentProject()->programs, initialPrograms);
        for (const auto& program : initialPrograms)
        {
            QFile saved(dir.filePath("Выпуск/Комплект 1/" + program.fileName));
            QVERIFY2(saved.open(QIODevice::ReadOnly), qPrintable(saved.fileName()));
            QCOMPARE(saved.readAll(), program.text.toUtf8());
        }
        w.selectMachiningSection(1);
        auto* datum = tech->findChild<QToolButton*>("firstEndLeft");
        auto* rightDatum = tech->findChild<QToolButton*>("firstEndRight");
        QVERIFY(datum && rightDatum);
        const bool oldEnd = pf::profileOf(w.parameters()).firstEndLeft;
        (oldEnd ? rightDatum : datum)->click();
        QCOMPARE(pf::profileOf(w.parameters()).firstEndLeft, !oldEnd);
        QTimer::singleShot(0, &w, [&w]
        {
            if (auto* dialog = w.findChild<QFileDialog*>())
                dialog->reject();
        });
        QTest::keyClick(datum, Qt::Key_S, Qt::ControlModifier);
        QTRY_COMPARE(pf::profileOf(pf::readPartFile(file).parameters).firstEndLeft, !oldEnd);
    }
    void firstDrawingAndDimensionArrows()
    {
        QTemporaryDir directory;
        const auto step = QFINDTESTDATA("data/step/flanged-shaft.step");
        pf::ui::InitialPart initial(step);
        pf::ui::Window w;
        initial.step.waitForFinished();
        QVERIFY(w.openInitialPart(initial));
        auto* host = w.findChild<QStackedWidget*>("dimensionHost");
        auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
        QVERIFY(part && host && !host->isHidden() && host->currentWidget() == part->dimensionPanel());
        QVERIFY(w.findChild<QWidget*>("startPage")->isHidden());
        QVERIFY(!w.findChild<QProgressDialog*>("stepImportProgress"));
        QVERIFY(showActive(w, false));
        QTRY_VERIFY(w.isReady());
        auto* drawing = part->findChild<pf::ui::ProfileSection*>();
        auto* hide = part->dimensionPanel()->findChild<QToolButton*>("hideDimensions");
        auto* show = w.findChild<QToolButton*>("showDimensions");
        auto* sizes = w.findChild<QToolButton*>("section_0_0");
        auto* rail = w.findChild<QToolButton*>("sidebarToggle");
        QVERIFY(drawing && hide && show && sizes && rail && !rail->isChecked());
        QVERIFY(host->isVisible() && hide->isVisible() && sizes->isChecked() && !show->isVisible());
        QCOMPARE(hide->arrowType(), Qt::LeftArrow);
        QCOMPARE(show->arrowType(), Qt::RightArrow);
        QCOMPARE(show->toolTip(), QString("Показать размеры"));
        const auto click = [&](QToolButton* arrow)
        {
            const auto point = arrow->mapTo(&w, arrow->rect().center());
            QCOMPARE(w.childAt(point), arrow);
            QVERIFY(!arrow->findChild<QWidget*>("controlFrame"));
            QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, point);
            QApplication::processEvents();
        };
        for (int i = 0; i < 2; ++i)
        {
            const auto width = drawing->width();
            const auto y = hide->mapTo(&w, hide->rect().center()).y();
            click(hide);
            QVERIFY(!host->isVisible() && show->isVisible() && !sizes->isChecked());
            QCOMPARE(drawing->width(), width + host->width());
            QCOMPARE(show->mapTo(&w, show->rect().center()).y(), y);
            QCOMPARE(show->mapTo(&w, QPoint()), drawing->mapTo(&w, QPoint()));
            click(show);
            QVERIFY(host->isVisible() && !show->isVisible() && sizes->isChecked());
            QCOMPARE(drawing->width(), width);
            rail->click();
            QApplication::processEvents();
        }
        click(hide);
        w.selectPage(1);
        QVERIFY(!host->isVisible() && !show->isVisible());
        const auto file = directory.filePath("Вал.pfpart");
        QVERIFY(w.saveProject(file));
        QVERIFY(w.openProject(file));
        QVERIFY(host->isVisible() && !show->isVisible() && sizes->isChecked());
        QVERIFY(!rail->isChecked());
    }
    void slowStartupImportCanBeCancelled()
    {
        pf::ui::InitialPart initial(QFINDTESTDATA("data/step/flanged-shaft.step"));
        QPromise<pf::ui::StepRead> delayed;
        delayed.start();
        auto read = initial.step;
        initial.step = delayed.future();
        pf::ui::Window w;
        QVERIFY(w.openInitialPart(initial));
        QVERIFY(!w.isVisible());
        QVERIFY(showActive(w, false));
        auto* progress = w.findChild<QProgressDialog*>("stepImportProgress");
        QTRY_VERIFY(progress && progress->isVisible());
        auto* start = w.findChild<QWidget*>("startPage");
        QVERIFY(start->isVisible() && w.windowFilePath().isEmpty());
        const auto history = QSettings().value("files/recentParts");
        read.waitForFinished();
        progress->findChild<QPushButton*>()->click();
        QVERIFY(initial.stop.stop_requested());
        delayed.addResult(read.result());
        delayed.finish();
        QApplication::processEvents();
        QVERIFY(start->isVisible() && w.windowFilePath().isEmpty());
        QCOMPARE(QSettings().value("files/recentParts"), history);
    }
    void asynchronousStepKeepsCurrentPart()
    {
        QTemporaryDir dir;
        pf::ui::Window w;
        QVERIFY(showActive(w));
        const auto file = dir.filePath("Исходная.pfpart");
        QVERIFY(w.saveProject(file));
        w.editValue("feedFinish", "0,09");
        const auto before = w.parameters().json();
        const auto history = QSettings().value("files/recentParts");
        QVERIFY(w.openInitialPart(QFINDTESTDATA("data/step/flanged-shaft.step")));
        auto* progress = w.findChild<QProgressDialog*>("stepImportProgress");
        QVERIFY(progress && progress->isVisible());
        QCOMPARE(w.parameters().json(), before);
        progress->findChild<QPushButton*>()->click();
        QVERIFY(!progress->isVisible());
        QCOMPARE(w.windowFilePath(), file);
        QVERIFY(w.openInitialPart(QFINDTESTDATA("data/step/cross-drilled-shaft.step")));
        bool eventProcessed = false;
        QTimer::singleShot(0, &w, [&eventProcessed] { eventProcessed = true; });
        QTRY_VERIFY(w.findChild<QPushButton*>("backFromStepError") &&
                    w.findChild<QPushButton*>("backFromStepError")->isVisible());
        QVERIFY(eventProcessed);
        QCOMPARE(w.parameters().json(), before);
        QCOMPARE(w.windowFilePath(), file);
        QCOMPARE(QSettings().value("files/recentParts"), history);
        QTimer::singleShot(0, &w, [&w]
        {
            if (auto* dialog = w.findChild<QMessageBox*>())
                for (auto* button : dialog->buttons())
                    if (dialog->buttonRole(button) == QMessageBox::AcceptRole)
                    {
                        button->click();
                        break;
                    }
        });
        QVERIFY(w.close());
        QCOMPARE(pf::readPartFile(file).parameters.n("feedFinish"), .09);
    }
    // The old diagnostic and evidence workflow remains available for saved drafts.
    // These are normal machinable parts when opened as STEP, even at the original radius.
    static QString archivedFillet(const QTemporaryDir& folder, const QString& input, double radius = 2.)
    {
        QFile f(input);
        if (!folder.isValid() || !f.open(QIODevice::ReadOnly))
            return {};
        const auto path = folder.filePath(QFileInfo(input).completeBaseName() + ".pfarc");
        pf::saveVerifiedAnalyticDraftCopy(path, {f.readAll(), "cad.fillet.1", radius});
        return path;
    }
    void stepAnalyticDetailOnlyPreviewsRejectedFile()
    {
        const auto arcFile = QFINDTESTDATA("fixtures/analytic/shaft-r2.step");
        const auto unsupported = QFINDTESTDATA("data/step/cross-drilled-shaft.step");
        QVERIFY(!arcFile.isEmpty() && !unsupported.isEmpty());
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        pf::ui::Window w;
        QVERIFY(showActive(w));
        const auto source = directory.filePath("Исходная деталь.pfpart");
        QVERIFY(w.saveProject(source));
        w.selectMachiningSection(0);
        QTRY_VERIFY(w.isReady());
        const auto prior = w.parameters().json();
        const auto oldProgram = w.inspection->code->toPlainText();
        QVERIFY(!oldProgram.isEmpty());
        const auto recent = QSettings().value("files/recentParts");
        const auto existingFiles = QDir(directory.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
        const auto sourceBytes = [&]
        {
            QFile file(source);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
        };
        const auto bytes = sourceBytes();
        QVERIFY(!bytes.isEmpty());

        QTemporaryDir archives;
        const auto archived = archivedFillet(archives, arcFile);
        QVERIFY(w.openProject(archived));
        QVERIFY(!w.isReady());
        auto* detail = w.findChild<QWidget*>("rejectedStepAnalyticPreview");
        auto* model = w.findChild<QLabel*>("rejectedStepGeometry");
        auto* back = w.findChild<QPushButton*>("backFromStepError");
        auto* save = w.findChild<QAction*>("saveProject");
        auto* saveAs = w.findChild<QAction*>("saveProjectAs");
        auto* stepExport = w.findChild<QAction*>("exportStep");
        QVERIFY(detail && model && back && save && saveAs && stepExport);
        const auto verifyPreview = [&]
        {
            QTRY_VERIFY(back->isVisible());
            if (auto* toggle = w.findChild<QToolButton*>("rejectedStepDiagnosticToggle");
                toggle && toggle->isVisible() && !toggle->isChecked())
                toggle->click();
            QTRY_VERIFY(detail->isVisible() && model->isVisible());
            QVERIFY(!model->pixmap().isNull());
            QVERIFY(detail->accessibleName().contains("радиус 2 мм"));
            QVERIFY(detail->accessibleDescription().contains("Не ноль станка"));
            auto placement = [&](QWidget* widget) { return QRect(widget->mapTo(&w, QPoint()), widget->size()); };
            QVERIFY(!placement(model).intersects(placement(detail)));
            QVERIFY(w.rect().contains(placement(back)));
            QVERIFY(!w.isReady() && !w.currentProject().has_value());
            // A certified geometry draft can use CAD-only copies; the original
            // document and machining export must remain entirely unavailable.
            QVERIFY(!save->isEnabled() && saveAs->isEnabled() && stepExport->isEnabled() &&
                    !w.exportButton->isEnabled());
            w.selectMachiningSection(0);
            QVERIFY(!w.inspection->isVisible());
            QVERIFY(!w.saveProject(directory.filePath("Дуга.pfpart")));
            QVERIFY(!w.exportTo(directory.path()));
            QCOMPARE(w.parameters().json(), prior);
            QCOMPARE(w.windowFilePath(), source);
            QCOMPARE(QSettings().value("files/recentParts").toStringList(),
                     QStringList{QFileInfo(archived).canonicalFilePath()} + recent.toStringList());
            QCOMPARE(QDir(directory.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot), existingFiles);
            QCOMPARE(sourceBytes(), bytes);

            // Inspect the painted shape, not just text or the DTO. The authentic
            // quarter R2 falls from the upper-right rim toward the lower-left
            // point. At half its width the arc is well below its straight chord.
            const auto image = detail->grab().toImage().convertToFormat(QImage::Format_RGB32);
            const auto color = pf::ui::rapidColor().rgb();
            QVector<QPoint> line;
            QRect extents;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    if (image.pixel(x, y) == color)
                    {
                        const QPoint point(x, y);
                        line.append(point);
                        extents = extents.united(QRect(point, QSize(1, 1)));
                    }
            QVERIFY(line.size() > 25 && extents.width() > 20 && extents.height() > 20);
            QVERIFY(std::abs(extents.width() - extents.height()) < 0.1 * extents.height() + 2);
            bool curved = false, chord = false;
            for (const auto& point : line)
            {
                const auto x = double(point.x() - extents.left()) / extents.width();
                const auto y = double(point.y() - extents.top()) / extents.height();
                if (x >= .44 && x <= .56)
                {
                    curved |= y > .72 && y < .98;
                    chord |= y > .35 && y < .65;
                }
            }
            QVERIFY(curved && !chord);
        };
        verifyPreview();
        screenshot(w, "step-r2-read-only-light");
        back->click();
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.inspection->code->toPlainText(), oldProgram);
        QCOMPARE(w.parameters().json(), prior);

        const auto previousTheme = pf::ui::dark() ? QStringLiteral("dark") : QStringLiteral("light");
        const auto restoreTheme = qScopeGuard([&] { pf::ui::applyTheme(previousTheme); });
        pf::ui::applyTheme("dark");
        const pf::ui::InitialPart initial(archived);
        QVERIFY(initial.step.isValid());
        QVERIFY(w.openInitialPart(initial));
        verifyPreview();
        screenshot(w, "step-r2-read-only-dark");

        // A subsequent ordinary rejection must never inherit the old detail;
        // it keeps the original B-rep explanation and the way back.
        QVERIFY(!w.openProject(unsupported));
        QVERIFY(!detail->isVisible() && model->isVisible() && back->isVisible());
        QVERIFY(!saveAs->isEnabled() && !stepExport->isEnabled());
        back->click();
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.inspection->code->toPlainText(), oldProgram);
        QCOMPARE(w.parameters().json(), prior);
        QCOMPARE(w.windowFilePath(), source);
        QCOMPARE(sourceBytes(), bytes);
    }
    void stepFullAnalyticProfileShowsExactSectionAndRevolution()
    {
        const auto arcFile = QFINDTESTDATA("fixtures/analytic/shaft-r2.step");
        const auto unsupported = QFINDTESTDATA("data/step/cross-drilled-shaft.step");
        QVERIFY(!arcFile.isEmpty() && !unsupported.isEmpty());
        pf::ui::Window w;
        QVERIFY(showActive(w));
        const auto previous = w.parameters().json();
        QTRY_VERIFY(w.isReady());
        QTemporaryDir archives;
        const auto archived = archivedFillet(archives, arcFile);
        QVERIFY(w.openProject(archived));
        QVERIFY(!w.isReady());
        auto* profile = w.findChild<QWidget*>("analyticStepProfilePreview");
        auto* section = w.findChild<QWidget*>("analyticStepSectionCanvas");
        auto* to2D = w.findChild<QToolButton*>("analyticStepShow2D");
        auto* to3D = w.findChild<QToolButton*>("analyticStepShow3D");
        auto* diagnostic = w.findChild<QToolButton*>("rejectedStepDiagnosticToggle");
        auto* back = w.findChild<QPushButton*>("backFromStepError");
        QVERIFY(profile && section && to2D && to3D && diagnostic && back);
        QTRY_VERIFY(profile->isVisible() && section->isVisible() && to2D->isChecked() && diagnostic->isVisible());
        QVERIFY(!w.currentProject().has_value() && !w.exportButton->isEnabled());
        QCOMPARE(w.parameters().json(), previous);
        const auto colorMatch = [](QRgb a, QRgb b)
        {
            return std::abs(qRed(a) - qRed(b)) + std::abs(qGreen(a) - qGreen(b)) +
                   std::abs(qBlue(a) - qBlue(b)) < 45;
        };
        const auto measurePixels = [&](const QImage& image, QRgb color)
        {
            QRect bounds;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    if (colorMatch(image.pixel(x, y), color))
                        bounds = bounds.united(QRect(x, y, 1, 1));
            return bounds;
        };
        const auto draw = section->grab().toImage().convertToFormat(QImage::Format_RGB32);
        const auto outline = measurePixels(draw, pf::ui::contourColor().rgb());
        QVERIFY(outline.width() > 35 && outline.height() > 35);
        const auto fillets = measurePixels(draw, pf::ui::rapidColor().rgb());
        QVERIFY(!fillets.isEmpty());
        // The real shaft is 60 mm, max R30. Its R2 feature lies at
        // Z=-25..-23 and R=20..22, drawn symmetrically about the axis.
        const auto featureX = double(fillets.center().x() - outline.left()) / outline.width();
        const auto featureTop = double(fillets.top() - outline.top()) / outline.height();
        const auto featureBottom = double(fillets.bottom() - outline.top()) / outline.height();
        QVERIFY(featureX > .55 && featureX < .65);
        QVERIFY(featureTop > .08 && featureTop < .22 && featureBottom > .78 && featureBottom < .92);
        screenshot(w, "step-full-r2-section");

        QTest::mouseClick(to3D, Qt::LeftButton);
        auto* solid = w.findChild<QOpenGLWidget*>("analyticStepRevolvedCanvas");
        QVERIFY(solid);
        QTRY_VERIFY(solid->isVisible() && solid->isValid() && to3D->isChecked());
        const auto shaded = solid->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
        QVERIFY(!shaded.isNull());
        const auto bg = pf::ui::paper().rgb();
        int bodyPixels = 0, filletPixels = 0;
        for (int y = 0; y < shaded.height(); ++y)
            for (int x = 0; x < shaded.width(); ++x)
            {
                const auto p = shaded.pixel(x, y);
                bodyPixels += !colorMatch(p, bg);
                filletPixels += qRed(p) - qGreen(p) > 30 && qRed(p) - qBlue(p) > 25;
            }
        QVERIFY(bodyPixels > shaded.width() * shaded.height() / 20);
        QVERIFY(filletPixels > 25);
        if (!output.isEmpty())
            QVERIFY(shaded.save(QDir(output).filePath("step-full-r2-revolved.png")));

        const QPointF center(solid->rect().center()), offset(48, 16);
        QMouseEvent press(QEvent::MouseButtonPress, center, solid->mapToGlobal(center),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent move(QEvent::MouseMove, center + offset, solid->mapToGlobal(center + offset),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, center + offset, solid->mapToGlobal(center + offset),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(solid, &press);
        QApplication::sendEvent(solid, &move);
        QApplication::sendEvent(solid, &release);
        QVERIFY(solid->grabFramebuffer().convertToFormat(QImage::Format_RGB32) != shaded);
        QTest::mouseClick(to2D, Qt::LeftButton);
        QVERIFY(section->isVisible() && !solid->isVisible());
        QVERIFY(!w.currentProject().has_value());

        QTest::mouseClick(diagnostic, Qt::LeftButton);
        QVERIFY(w.findChild<QWidget*>("rejectedStepAnalyticPreview")->isVisible());
        QVERIFY(!profile->isVisible());
        QTest::mouseClick(diagnostic, Qt::LeftButton);
        QVERIFY(section->isVisible() && !diagnostic->isChecked());
        w.resize(w.minimumSize());
        QApplication::processEvents();
        QVERIFY(w.rect().contains(QRect(back->mapTo(&w, QPoint()), back->size())));
        screenshot(w, "step-full-r2-compact");

        QVERIFY(!w.openProject(unsupported));
        QVERIFY(!profile->isVisible() && !diagnostic->isVisible());
        back->click();
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().json(), previous);
    }
    void stepRadiusTrialIsLocalAndTransactional()
    {
        const auto input = QFINDTESTDATA("fixtures/analytic/shaft-r2.step");
        QVERIFY(!input.isEmpty());
        const auto sourceBytes = [&]
        {
            QFile f(input);
            return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
        };
        const auto originalBytes = sourceBytes();
        QVERIFY(!originalBytes.isEmpty());

        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        pf::ui::Window w;
        QVERIFY(showActive(w));
        const auto partPath = directory.filePath("Исходная деталь.pfpart");
        QVERIFY(w.saveProject(partPath));
        w.selectMachiningSection(0);
        QTRY_VERIFY(w.isReady());
        const auto previous = w.parameters().json();
        const auto priorProgram = w.inspection->code->toPlainText();
        const auto files = QDir(directory.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);

        QTemporaryDir archives;
        const auto archived = archivedFillet(archives, input);
        QVERIFY(w.openProject(archived));
        QVERIFY(!w.isReady());
        auto* section = w.findChild<QWidget*>("analyticStepSectionCanvas");
        auto* field = w.findChild<QDoubleSpinBox*>("analyticStepTrialRadius");
        auto* apply = w.findChild<QPushButton*>("analyticStepApplyRadius");
        auto* reset = w.findChild<QPushButton*>("analyticStepResetRadius");
        auto* feedback = w.findChild<QLabel*>("analyticStepRadiusFeedback");
        auto* to2D = w.findChild<QToolButton*>("analyticStepShow2D");
        auto* to3D = w.findChild<QToolButton*>("analyticStepShow3D");
        auto* diagnostic = w.findChild<QToolButton*>("rejectedStepDiagnosticToggle");
        auto* back = w.findChild<QPushButton*>("backFromStepError");
        QVERIFY(section && field && apply && reset && feedback && to2D && to3D && diagnostic && back);
        auto* editor = field->findChild<QLineEdit*>();
        QVERIFY(editor && field->isVisible());
        QCOMPARE(field->value(), 2.);
        QVERIFY(feedback->text().contains("исходный R2"));
        const auto paintedValue = [&]
        {
            // Merely reading the spin box value misses a real Qt stylesheet
            // regression: the frameless edit field can lay out at zero width.
            const auto view = field->grab().toImage();
            const auto dpr = view.devicePixelRatio();
            const auto inner = QRectF(editor->geometry()).adjusted(2, 4, -5, -4);
            const auto inkArea = QRectF(inner.topLeft() * dpr, inner.size() * dpr).toAlignedRect().intersected(view.rect());
            const auto expected = editor->palette().color(QPalette::Text);
            int pixels = 0;
            for (int y = inkArea.top(); y <= inkArea.bottom(); ++y)
                for (int x = inkArea.left(); x <= inkArea.right(); ++x)
                {
                    const auto pixel = view.pixelColor(x, y);
                    pixels += pixel.alpha() > 200 && std::abs(pixel.red() - expected.red()) +
                              std::abs(pixel.green() - expected.green()) + std::abs(pixel.blue() - expected.blue()) < 72;
                }
            return pixels;
        };
        QVERIFY(editor->width() > field->width() / 2 && paintedValue() > 2);

        const auto typeRadius = [&](const QString& text)
        {
            QTest::mouseClick(editor, Qt::LeftButton);
            editor->selectAll();
            QTest::keyClicks(editor, text);
        };
        const auto redWidth = [&](const QImage& image)
        {
            const QRgb red = pf::ui::rapidColor().rgb();
            int left = image.width(), right = -1;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    if (image.pixel(x, y) == red)
                    {
                        left = std::min(left, x);
                        right = std::max(right, x);
                    }
            return std::max(0, right - left + 1);
        };
        const auto frame = [&] { return section->grab().toImage().convertToFormat(QImage::Format_RGB32); };
        const auto old2D = frame();
        QVERIFY(redWidth(old2D) > 5);
        typeRadius("3.0");
        QVERIFY(feedback->text().contains("исходный R2"));
        QTest::mouseClick(apply, Qt::LeftButton);
        QTRY_VERIFY(feedback->text().contains("пробный R3 мм"));
        QCOMPARE(editor->text(), QStringLiteral("3"));
        QVERIFY(paintedValue() > 2);
        const auto edited2D = frame();
        QVERIFY(redWidth(edited2D) > 1.24 * redWidth(old2D));
        QCOMPARE(w.parameters().json(), previous);
        screenshot(w, "step-full-r3-trial");

        typeRadius("4");
        QTest::keyClick(editor, Qt::Key_Escape);
        QTRY_VERIFY(editor->text().startsWith("3") && feedback->text().contains("пробный R3 мм"));
        QCOMPARE(frame(), edited2D);

        QTest::mouseClick(to3D, Qt::LeftButton);
        auto* solid = w.findChild<QOpenGLWidget*>("analyticStepRevolvedCanvas");
        QTRY_VERIFY(solid && solid->isValid() && solid->isVisible());
        const auto r3 = solid->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
        QVERIFY(!r3.isNull());
        typeRadius("3,5");
        QTest::keyClick(editor, Qt::Key_Return);
        QTRY_VERIFY(feedback->text().contains("пробный R3,5 мм"));
        QVERIFY(solid->isVisible() && to3D->isChecked());
        const auto r35 = solid->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
        QVERIFY(r35 != r3);
        if (!output.isEmpty())
            QVERIFY(r35.save(QDir(output).filePath("step-full-r35-trial-mesh.png")));

        typeRadius("10");
        QTest::mouseClick(apply, Qt::LeftButton);
        QTRY_VERIFY(feedback->text().contains("На экране R3,5 мм") && feedback->text().contains("меньше 10 мм"));
        QVERIFY(solid->isVisible());
        QCOMPARE(solid->grabFramebuffer().convertToFormat(QImage::Format_RGB32), r35);
        QVERIFY(!w.isReady() && !w.currentProject().has_value() && !w.exportButton->isEnabled());
        QVERIFY(!w.saveProject(directory.filePath("Пробный профиль.pfpart")));
        QVERIFY(!w.exportTo(directory.path()));
        QCOMPARE(QDir(directory.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot), files);

        QTest::mouseClick(reset, Qt::LeftButton);
        QCOMPARE(field->value(), 2.);
        QVERIFY(feedback->text().contains("исходный R2") && solid->isVisible());
        QVERIFY(solid->grabFramebuffer().convertToFormat(QImage::Format_RGB32) != r35);
        QTest::mouseClick(to2D, Qt::LeftButton);
        QCOMPARE(frame(), old2D);
        QTest::mouseClick(diagnostic, Qt::LeftButton);
        QVERIFY(w.findChild<QWidget*>("rejectedStepAnalyticPreview")->accessibleName().contains("радиус 2 мм"));
        QCOMPARE(sourceBytes(), originalBytes);
        back->click();
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().json(), previous);
        QCOMPARE(w.inspection->code->toPlainText(), priorProgram);
        QCOMPARE(w.windowFilePath(), partPath);
    }
    void stepAnalyticDraftUsesExistingFileActions()
    {
        const auto input = QFINDTESTDATA("fixtures/analytic/shaft-r2.step");
        QVERIFY(!input.isEmpty());
        const auto fileBytes = [](const QString& name)
        {
            QFile file(name);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
        };
        const auto sourceBytes = fileBytes(input);
        QVERIFY(!sourceBytes.isEmpty());

        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto savedPart = directory.filePath("Исходная деталь.pfpart");
        const auto savedDraft = directory.filePath("Проба.pfarc");
        const auto copy = directory.filePath("Копия.stp");
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.saveProject(savedPart));
        const auto savedPartBytes = fileBytes(savedPart);
        QVERIFY(!savedPartBytes.isEmpty());
        w.selectMachiningSection(0);
        QTRY_VERIFY(w.isReady());
        const auto prior = w.parameters().json();
        const auto priorProgram = w.inspection->code->toPlainText();
        const auto priorController = w.controller->currentText();
        QVERIFY(!priorProgram.isEmpty());

        auto* menu = w.findChild<QMenu*>("fileMenu");
        auto* saveAs = w.findChild<QAction*>("saveProjectAs");
        auto* save = w.findChild<QAction*>("saveProject");
        auto* exportStep = w.findChild<QAction*>("exportStep");
        QVERIFY(menu && saveAs && save && exportStep);
        QAction* open = nullptr;
        for (auto* action : menu->actions())
            if (action->shortcut().matches(QKeySequence(QKeySequence::Open)) == QKeySequence::ExactMatch)
                open = action;
        QVERIFY(open);
        const bool previousNative = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        const auto restoreNative = qScopeGuard([&]
        {
            QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, previousNative);
        });
        const auto choose = [&](QAction* action, const QString& path, const QString& filter)
        {
            bool picker = false;
            QTimer::singleShot(0, &w, [&]
            {
                if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
                {
                    picker = dialog->selectedNameFilter().contains(filter);
                    if (picker)
                    {
                        dialog->selectFile(path);
                        QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
                    }
                    else
                        dialog->reject();
                }
            });
            action->trigger();
            return picker;
        };
        const auto activeProgress = [&](const QString& name) -> QProgressDialog*
        {
            for (auto* dialog : w.findChildren<QProgressDialog*>(name))
                if (dialog->isVisible())
                    return dialog;
            return nullptr;
        };
        bool queuedOk = true;
        const auto cancelBeforeWorkerStarts = [&](QAction* action, const QString& path, const QString& filter,
                                                  const QString& progressName)
        {
            // Occupy the only worker until the real modal action is cancelled.
            // No timing or intentionally stalled CAD executable is required.
            auto* pool = QThreadPool::globalInstance();
            const auto priorThreads = pool->maxThreadCount();
            const auto started = std::make_shared<QSemaphore>();
            const auto release = std::make_shared<QSemaphore>();
            pool->setMaxThreadCount(1);
            const auto unblock = qScopeGuard([&]
            {
                release->release();
                const bool drained = pool->waitForDone(10'000);
                pool->setMaxThreadCount(priorThreads);
                queuedOk &= drained;
            });
            pool->start([started, release] { started->release(); release->acquire(); });
            QVERIFY(started->tryAcquire(1, 2000));
            QVERIFY(choose(action, path, filter));
            auto* progress = activeProgress(progressName);
            QVERIFY(progress);
            auto* cancel = progress->findChild<QPushButton*>();
            QVERIFY(cancel && cancel->isVisible());
            QTest::mouseClick(cancel, Qt::LeftButton);
            QVERIFY(!activeProgress(progressName));
        };

        QTemporaryDir archives;
        const auto archived = archivedFillet(archives, input);
        QVERIFY(w.openProject(archived));
        QVERIFY(!w.isReady());
        auto* field = w.findChild<QDoubleSpinBox*>("analyticStepTrialRadius");
        auto* apply = w.findChild<QPushButton*>("analyticStepApplyRadius");
        auto* back = w.findChild<QPushButton*>("backFromStepError");
        QVERIFY(field && apply && back);
        auto* editor = field->findChild<QLineEdit*>();
        QVERIFY(editor && field->isVisible());
        QCOMPARE(field->value(), 2.);
        QTest::mouseClick(editor, Qt::LeftButton);
        editor->selectAll();
        QTest::keyClicks(editor, "3");
        QTest::mouseClick(apply, Qt::LeftButton);
        QCOMPARE(field->value(), 3.);
        QVERIFY(!save->isEnabled() && saveAs->isEnabled() && exportStep->isEnabled() && !w.exportButton->isEnabled());
        const auto skippedDraft = directory.filePath("Отмена.pfarc");
        cancelBeforeWorkerStarts(saveAs, skippedDraft, "*.pfarc", "analyticCopyProgress");
        QVERIFY(queuedOk && !QFileInfo::exists(skippedDraft));
        QCOMPARE(field->value(), 3.);
        QVERIFY(!w.currentProject().has_value() && !w.exportButton->isEnabled());
        QVERIFY(choose(saveAs, savedDraft, "*.pfarc"));
        QVERIFY(activeProgress("analyticCopyProgress"));
        QTRY_VERIFY(!activeProgress("analyticCopyProgress"));
        const auto draftBytes = fileBytes(savedDraft);
        QVERIFY(!draftBytes.isEmpty());
        const auto draft = pf::readVerifiedAnalyticDraft(savedDraft);
        QCOMPARE(draft.file.sourceStep, sourceBytes);
        QCOMPARE(draft.file.radiusMm, 3.);
        QVERIFY(draft.source.analyticProfile.has_value());
        const auto outerArcRadius = [](const pf::compute::MeridianProfile& profile)
        {
            for (const auto& edge : profile.outer())
                if (const auto* arc = std::get_if<pf::compute::MeridianArc>(&edge.curve))
                    return std::hypot(arc->from.z - arc->center.z, arc->from.r - arc->center.r);
            return 0.;
        };
        QVERIFY(std::abs(outerArcRadius(*draft.source.analyticProfile) - 2.) < 1.e-7);
        QVERIFY(std::abs(outerArcRadius(draft.edited) - 3.) < 1.e-7);
        QVERIFY(!w.saveProject(savedDraft));  // Refuses an overwrite even for the same draft.
        QCOMPARE(fileBytes(savedDraft), draftBytes);
        const auto skippedCopy = directory.filePath("Отмена.step");
        cancelBeforeWorkerStarts(exportStep, skippedCopy, "*.stp", "analyticCopyProgress");
        QVERIFY(queuedOk && !QFileInfo::exists(skippedCopy));
        QCOMPARE(field->value(), 3.);
        QVERIFY(choose(exportStep, copy, "*.stp"));
        QVERIFY(activeProgress("analyticCopyProgress"));
        QTRY_VERIFY(!activeProgress("analyticCopyProgress"));
        const auto copyBytes = fileBytes(copy);
        QVERIFY(!copyBytes.isEmpty() && copyBytes != sourceBytes && copyBytes != draftBytes);
        const auto physicalCopy = pf::inspectAnalyticStepSource(copyBytes);
        QVERIFY(physicalCopy.analyticProfile.has_value());
        QVERIFY(std::abs(outerArcRadius(*physicalCopy.analyticProfile) - 3.) < 1.e-7);
        QVERIFY(choose(exportStep, copy, "*.stp"));
        QTRY_VERIFY(!activeProgress("analyticCopyProgress"));
        QCOMPARE(fileBytes(copy), copyBytes);
        QVERIFY(!w.exportTo(directory.path()));
        QCOMPARE(w.parameters().json(), prior);
        QCOMPARE(w.controller->currentText(), priorController);
        QCOMPARE(w.windowFilePath(), savedPart);

        back->click();
        QTRY_VERIFY(w.isReady());
        cancelBeforeWorkerStarts(open, savedDraft, "*.pfarc", "analyticOpenProgress");
        QVERIFY(queuedOk && w.isReady() && !field->isVisible());
        QCOMPARE(w.inspection->code->toPlainText(), priorProgram);
        QCOMPARE(w.windowFilePath(), savedPart);
        QVERIFY(choose(open, savedDraft, "*.pfarc"));
        QVERIFY(activeProgress("analyticOpenProgress"));
        QTRY_VERIFY(field->isVisible() && field->value() == 3.);
        QVERIFY(!activeProgress("analyticOpenProgress"));
        QVERIFY(!w.isReady() && !w.currentProject().has_value() && !save->isEnabled() && !w.exportButton->isEnabled());
        QVERIFY(!w.saveProject(directory.filePath("Чужая.pfpart")));
        QVERIFY(!w.exportTo(directory.path()));
        QCOMPARE(w.parameters().json(), prior);
        QCOMPARE(w.controller->currentText(), priorController);
        QCOMPARE(w.windowFilePath(), savedPart);
        QCOMPARE(fileBytes(input), sourceBytes);
        QCOMPARE(fileBytes(savedPart), savedPartBytes);
        QCOMPARE(QDir(directory.path()).entryList(QDir::Files),
                 (QStringList{"Исходная деталь.pfpart", "Копия.stp", "Проба.pfarc"}));
        back->click();
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.inspection->code->toPlainText(), priorProgram);
        QCOMPARE(w.parameters().json(), prior);
    }
    void dropStepFromExplorer()
    {
        QTemporaryDir dir;
        const auto step = dir.filePath("Вал с буртиком.STP");
        QVERIFY(QFile::copy(QFINDTESTDATA("data/step/flanged-shaft.step"), step));
        pf::ui::Window w;
        QVERIFY(showActive(w, false));
        QVERIFY(w.acceptDrops());
        auto* area = w.findChild<QFrame*>("stepDropArea");
        auto* filename = w.findChild<QLabel*>("stepDropFile");
        auto* title = w.findChild<QLabel*>("stepDropTitle");
        QVERIFY(area && filename && title);
        const auto initialTheme = QSettings().value("appearance/theme", "system").toString();
        const auto restoreTheme = qScopeGuard([&] { pf::ui::applyTheme(initialTheme); });
        pf::ui::applyTheme("light");

        QMimeData mime;
        QPoint target = w.rect().center();
        auto enter = [&]
        {
            QDragEnterEvent e(QPointF(target), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(w.windowHandle(), &e);
            return e.isAccepted();
        };
        auto drop = [&]
        {
            QDropEvent e(target, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(w.windowHandle(), &e);
            return e.isAccepted() && e.dropAction() == Qt::CopyAction;
        };
        const auto url = QUrl::fromLocalFile(step);
        mime.setUrls({QUrl::fromLocalFile(dir.path())});
        QVERIFY(!enter());
        mime.setUrls({url, url});
        QVERIFY(!enter());
        mime.setUrls({QUrl("https://example.org/shaft.step")});
        QVERIFY(!enter());
        QVERIFY(!area->isVisible());

        mime.setUrls({url});
        QVERIFY(enter());
        QVERIFY(area->isVisible());
        QCOMPARE(title->text(), "Отпустите, чтобы создать деталь из STEP");
        const auto* pages = w.part->parentWidget();
        const auto* toolbar = w.findChild<QWidget*>("navigationSidebar");
        QTRY_COMPARE(area->geometry(), pages->geometry());
        QVERIFY(toolbar && area->geometry().left() > toolbar->geometry().right());
        QCOMPARE(filename->text(), QFileInfo(step).fileName());
        screenshot(w, "step-drop");
        QDragLeaveEvent leave;
        QCoreApplication::sendEvent(w.windowHandle(), &leave);
        QVERIFY(!area->isVisible());
        QVERIFY(!pf::hasProfile(w.parameters()));

        const auto savedPart = dir.filePath("Сохранённая втулка.PFPART");
        pf::Parameters saved;
        saved.set("feedFinish", .11);
        pf::writePartFile(savedPart, {saved, {}});
        mime.setUrls({QUrl::fromLocalFile(savedPart)});
        QVERIFY(enter());
        QVERIFY(area->isVisible());
        QCOMPARE(title->text(), "Отпустите, чтобы открыть деталь");
        QCOMPARE(filename->text(), QFileInfo(savedPart).fileName());
        screenshot(w, "pfpart-drop-start");
        QVERIFY(drop());
        QTRY_COMPARE(QFileInfo(w.windowFilePath()), QFileInfo(savedPart));
        QCOMPARE(w.parameters().n("feedFinish"), .11);
        QVERIFY(!area->isVisible());

        QFile broken(dir.filePath("Повреждённая деталь.pfpart"));
        QVERIFY(broken.open(QIODevice::WriteOnly));
        broken.write("damaged");
        broken.close();
        mime.setUrls({QUrl::fromLocalFile(broken.fileName())});
        QVERIFY(enter());
        QVERIFY(drop());
        bool reported = false;
        QTimer::singleShot(0, &w, [&]
        {
            if (auto* message = w.findChild<QMessageBox*>())
            {
                reported = message->windowTitle() == "Файл не открыт";
                message->accept();
            }
        });
        QTRY_VERIFY(reported);
        QCOMPARE(QFileInfo(w.windowFilePath()), QFileInfo(savedPart));
        QCOMPARE(w.parameters().n("feedFinish"), .11);

        mime.setUrls({url});
        QVERIFY(enter());
        QVERIFY(drop());
        QTRY_VERIFY(w.isReady() && pf::hasProfile(w.parameters()));
        QCOMPARE(QFileInfo(w.windowFilePath()), QFileInfo(step));
        QCOMPARE(pf::profileOf(w.parameters()).total(), 65.);
        QVERIFY(!area->isVisible());
        pf::ui::applyTheme("dark");
        QVERIFY(enter());
        QVERIFY(area->isVisible());
        QTRY_COMPARE(area->geometry(), pages->geometry());
        QVERIFY(area->geometry().left() > toolbar->geometry().right());
        screenshot(w, "step-drop-drawing-dark");
        QCoreApplication::sendEvent(w.windowHandle(), &leave);
        QVERIFY(!area->isVisible());

        w.setParameters(pf::Parameters{}, false);
        w.editValue("feedFinish", "0,09");
        w.selectMachiningSection(1);
        w.process->focusField("feedFinish");
        auto* field = w.process->findChild<QLineEdit*>("parameter_feedFinish");
        QVERIFY(field && field->isVisible());
        target = field->mapTo(&w, field->rect().center());
        bool answered = false;
        auto answer = [&](QMessageBox::ButtonRole role)
        {
            answered = false;
            QTimer::singleShot(0, &w, [&, role]
            {
                if (auto* dialog = w.findChild<QMessageBox*>())
                    for (auto* button : dialog->buttons())
                        if (dialog->buttonRole(button) == role)
                        {
                            answered = true;
                            button->click();
                            return;
                        }
            });
        };
        mime.setUrls({QUrl::fromLocalFile(savedPart)});
        QVERIFY(enter());
        QCOMPARE(title->text(), "Отпустите, чтобы открыть деталь");
        screenshot(w, "pfpart-drop-existing");
        QVERIFY(drop());
        answer(QMessageBox::RejectRole);
        QTRY_VERIFY(answered);
        QVERIFY(!pf::hasProfile(w.parameters()));
        QCOMPARE(w.parameters().n("feedFinish"), .09);
        QVERIFY(enter());
        QVERIFY(drop());
        answer(QMessageBox::DestructiveRole);
        QTRY_COMPARE(QFileInfo(w.windowFilePath()), QFileInfo(savedPart));
        QTRY_VERIFY(answered);
        QCOMPARE(w.parameters().n("feedFinish"), .11);
        mime.setUrls({url});
        QVERIFY(enter());
        QVERIFY(drop());
        QTRY_VERIFY(w.isReady() && pf::hasProfile(w.parameters()));
        const auto second = QFINDTESTDATA("data/step/three-land-shaft.step");
        mime.setUrls({QUrl::fromLocalFile(second)});
        QVERIFY(enter());
        QVERIFY(drop());
        answer(QMessageBox::RejectRole);
        QTRY_VERIFY(answered);
        QCOMPARE(QFileInfo(w.windowFilePath()), QFileInfo(step));
        QVERIFY(enter());
        QVERIFY(drop());
        answer(QMessageBox::DestructiveRole);
        QTRY_VERIFY(answered);
        QTRY_COMPARE(QFileInfo(w.windowFilePath()), QFileInfo(second));
        QCOMPARE(pf::profileOf(w.parameters()).total(), 107.);
        QVERIFY(QFileInfo::exists(step));
    }
    void createPartFromStart()
    {
        QTemporaryDir folder;
        const auto history = QSettings().value("files/recentParts");
        const auto exportDirectory = QSettings().value("files/exportDirectory");
        const bool noNative = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        const auto restore = qScopeGuard(
            [&]
            {
                QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, noNative);
                if (history.isValid())
                    QSettings().setValue("files/recentParts", history);
                else
                    QSettings().remove("files/recentParts");
                if (exportDirectory.isValid())
                    QSettings().setValue("files/exportDirectory", exportDirectory);
                else
                    QSettings().remove("files/exportDirectory");
            });
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        QSettings().remove("files/recentParts");
        const auto step = folder.filePath("Вал с буртиком.step");
        QFile source(QFINDTESTDATA("data/step/flanged-shaft.step"));
        QVERIFY(source.copy(step));
        QVERIFY(source.open(QIODevice::ReadOnly));
        const auto original = source.readAll();
        source.close();
        const auto base = folder.filePath("Новый вал.pfpart");
        {
            pf::ui::Window w;
            QVERIFY(showActive(w, false));
            auto* start = w.findChild<QWidget*>("startPage");
            auto* create = qobject_cast<QPushButton*>(start->focusProxy());
            QVERIFY(create);
            const auto actions = start->findChildren<QPushButton*>();
            QCOMPARE(actions.size(), 2);
            const auto group = actions[0]->geometry().united(actions[1]->geometry());
            QVERIFY((group.center() - start->rect().center()).manhattanLength() <= 2);
            for (auto* label : start->findChildren<QLabel*>())
                QVERIFY(!label->isVisible());
            screenshot(w, "start-step");
            bool stepPicker = false;
            auto selectModel = [&]
            {
                QTimer::singleShot(0, &w,
                                   [&]
                                   {
                                       if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
                                       {
                                           stepPicker = dialog->selectedNameFilter().contains("*.step") &&
                                                        !dialog->selectedNameFilter().contains("*.pfpart");
                                           dialog->selectFile(step);
                                           QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
                                       }
                                   });
                create->click();
            };
            selectModel();
            QVERIFY(stepPicker);
            QTRY_VERIFY(w.isReady());
            QCOMPARE(QFileInfo(w.windowFilePath()), QFileInfo(step));
            QVERIFY(atNavigationSection(w, 0, 0));
            QVERIFY(!w.findChild<QAction*>("newSleeve"));
            QVERIFY(!w.saveProject(step));
            QFile preserved(step);
            QVERIFY(preserved.open(QIODevice::ReadOnly));
            QCOMPARE(preserved.readAll(), original);
            preserved.close();
            QTimer::singleShot(0, &w, [&]
            {
                if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
                {
                    dialog->selectFile(folder.filePath("Новый вал"));
                    QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
                }
            });
            w.findChild<QAction*>("saveProject")->trigger();
            QCOMPARE(QFileInfo(w.windowFilePath()), QFileInfo(base));
            QCOMPARE(pf::readPartFile(base).sourceStep, original);
            QCOMPARE(pf::profileOf(w.parameters()).total(), 65.);
            QVERIFY(w.close());
        }
        pf::ui::Window resumed;
        QVERIFY(resumed.openInitialPart());
        QVERIFY(showActive(resumed, false));
        QVERIFY(!resumed.findChild<QWidget*>("partPreparation"));
        QTRY_VERIFY(resumed.isReady());
        QCOMPARE(pf::profileOf(resumed.parameters()).total(), 65.);
        QCOMPARE(QFileInfo(resumed.windowFilePath()), QFileInfo(base));
        QSettings().setValue("files/exportDirectory", folder.path());
        int exportedCount = 0;
        QTimer::singleShot(0, &resumed, [&]
        {
            if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
            {
                if (auto* files = dialog->findChild<QListWidget*>("exportedFiles"))
                    exportedCount = files->count();
                dialog->accept();
            }
        });
        resumed.exportButton->click();
        QCOMPARE(exportedCount, 4);
        const QDir kit(folder.filePath("Комплект 1"));
        QCOMPARE(kit.entryList({"*.MPF"}, QDir::Files).size(), 2);
        QVERIFY(kit.exists("Маршрутная карта.docx") && kit.exists("Операционная карта.docx"));
        resumed.setController("axioma");
        QVERIFY(resumed.openProject(step));
        QCOMPARE(resumed.parameters().s("controller"), QString("sinumerik840dsl"));
        QTimer::singleShot(0, &resumed,
                           [&]
                           {
                               if (auto* prompt = resumed.findChild<QMessageBox*>())
                                   for (auto* button : prompt->buttons())
                                       if (prompt->buttonRole(button) == QMessageBox::DestructiveRole)
                                       {
                                           button->click();
                                           break;
                                       }
                           });
        QVERIFY(resumed.close());
        pf::ui::Window raw;
        QVERIFY(showActive(raw, false));
        QVERIFY(raw.openInitialPart());
        QTRY_VERIFY(raw.isReady());
        QCOMPARE(QFileInfo(raw.windowFilePath()), QFileInfo(step));
    }
    void initTestCase()
    {
        QCoreApplication::setOrganizationName("ParamForgeTests");
        QCoreApplication::setApplicationName("ParamForgeTests");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        output = qEnvironmentVariable("PARAMFORGE_QA_DIR");
        if (!output.isEmpty())
            QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QDir(output).filePath("settings"));
        pf::ui::initializeWidgetStyle();
        pf::ui::applyTheme("light");
        qApp->installNativeEventFilter(&mouseIsolation);
    }
    void startupAndInput()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY_WITH_TIMEOUT(w.isReady(), 5000);
        QCOMPARE(w.pageButtons.size(), 4);
        QCOMPARE(w.pageButtons[1]->text(), QString("Технология"));
        QCOMPARE(w.pageButtons[2]->text(), QString("Код и траектория"));
        auto* toggle = w.findChild<QToolButton*>("sidebarToggle");
        auto* file = w.findChild<QToolButton*>("fileMenuButton");
        QVERIFY(toggle && !toggle->isChecked() && file && file->isVisible());
        QVERIFY(w.pageButtons[0]->isVisible() && w.pageButtons[2]->isVisible());
        QTest::mouseClick(toggle, Qt::LeftButton);
        QVERIFY(toggle->isChecked() && !w.pageButtons[0]->isVisible() && w.pageButtons[2]->isVisible());
        QCOMPARE(w.pageButtons[2]->toolTip(), w.pageButtons[2]->text());
        QCOMPARE(w.pageButtons[2]->accessibleName(), QString("Управляющая программа"));
        auto input = nominalEditor(w);
        const auto initialLength = w.parameters().n("length");
        QTest::mouseClick(input, Qt::LeftButton);
        QCOMPARE(input->selectedText(), input->text());
        input->setCursorPosition(1);
        QTest::keyClick(input, Qt::Key_A, Qt::ControlModifier);
        QCOMPARE(input->selectedText(), input->text());
        QTest::keyClicks(input, "110");
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().n("length"), 110.);
        QTest::keyClick(input, Qt::Key_Escape);
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().n("length"), initialLength);
        QVERIFY(!w.part->dimensionPane());
        screenshot(w, "01-part-light");
    }
    void longStatusMessages()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        auto status = w.findChild<QPushButton*>("validationStatus");
        auto toggle = w.findChild<QToolButton*>("statusDetailsToggle");
        auto details = w.findChild<QFrame*>("statusDetails");
        auto table = w.findChild<QTableWidget*>("statusDetailsTable");
        auto* statusRow = w.findChild<QWidget*>("statusRow");
        auto* sidebar = w.findChild<QWidget*>("navigationSidebar");
        auto* dimensions = w.findChild<QStackedWidget*>("dimensionHost");
        auto* pages = w.part->parentWidget();
        const auto bounds = [&w](QWidget* item) { return QRect(item->mapTo(w.centralWidget(), QPoint()), item->size()); };
        QVERIFY(status && toggle && details && table && statusRow && statusRow->isVisible() && sidebar && dimensions);
        QVERIFY(toggle->isVisible() && !toggle->isChecked() && toggle->text() == "0");
        QVERIFY(!details->isVisible());
        for (const auto& theme : {QString("light"), QString("dark")})
        {
            pf::ui::applyTheme(theme);
            w.resize(w.minimumSize());
            QApplication::processEvents();
            const auto controller = bounds(w.controller);
            const auto release = bounds(w.exportButton);
            const auto messages = bounds(statusRow);
            QVERIFY(messages.contains(controller) && messages.contains(release));
            QVERIFY(controller.right() < release.left());
            QVERIFY(std::abs(controller.center().y() - release.center().y()) <= 1);
            w.editValue("length", "240");
            QVERIFY(!w.isReady());
            QVERIFY(status->text().contains("растачивается"));
            QTRY_VERIFY(toggle->isVisible());
            QCOMPARE(toggle->text(), QString("1"));
            QVERIFY(!toggle->icon().isNull());
            QVERIFY(status->isVisible());
            QVERIFY(bounds(status).right() < controller.left());
            QCOMPARE(bounds(w.controller), controller);
            QCOMPARE(bounds(w.exportButton), release);
            QCOMPARE(bounds(statusRow), messages);
            const auto size = w.size();
            const auto originalHeight = pages->height();
            QTest::mouseClick(status, Qt::LeftButton);
            QVERIFY(details->isVisible());
            QCOMPARE(w.size(), size);
            QCOMPARE(table->rowCount(), 1);
            QCOMPARE(table->item(0, 0)->text(), QString("1"));
            QVERIFY(table->item(0, 1)->text().contains(status->text()));
            QCOMPARE(table->editTriggers(), QAbstractItemView::NoEditTriggers);
            QVERIFY(table->wordWrap() && table->textElideMode() == Qt::ElideNone);
            const auto fm = table->fontMetrics();
            const auto& text = table->item(0, 1)->text();
            const auto lineWidth = table->columnWidth(1) - 6;
            QVERIFY(fm.horizontalAdvance(text) > lineWidth);
            const auto wrapped = fm.boundingRect(QRect(0, 0, lineWidth, 10000), Qt::TextWordWrap, text).height();
            QTRY_VERIFY(table->rowHeight(0) >= wrapped + 3);
            QTRY_COMPARE(table->verticalScrollBar()->maximum(), 0);
            showDimensions(w);
            QTRY_VERIFY(dimensions->isVisible() && bounds(dimensions).bottom() < bounds(details).top());
            QTRY_VERIFY(bounds(pages).bottom() < bounds(details).top());
            const auto panel = bounds(details);
            QCOMPARE(panel.left(), bounds(sidebar).right() + 1);
            QCOMPARE(panel.right(), w.centralWidget()->rect().right());
            QCOMPARE(panel.bottom() + 1, messages.top());
            QVERIFY(toggle->isChecked());
            screenshot(w, "status-expanded-" + theme);
            w.selectMachiningSection(1);
            QTRY_COMPARE(bounds(details), panel);
            QVERIFY(bounds(pages).bottom() < panel.top());
            w.selectPage(1);
            QTRY_COMPARE(bounds(details), panel);
            w.selectDocumentationSection(2);
            QTRY_COMPARE(bounds(details), panel);
            w.selectPage(0);
            QTRY_COMPARE(bounds(details), panel);
            table->setFocus();
            QTest::keyClick(table, Qt::Key_Escape);
            QVERIFY(!details->isVisible());
            QTRY_COMPARE(pages->height(), originalHeight);
            QTest::mouseClick(toggle, Qt::LeftButton);
            QTRY_COMPARE(bounds(details), panel);
            w.showFullScreen();
            QApplication::processEvents();
            QVERIFY(details->isVisible());
            QTRY_COMPARE(bounds(details).bottomRight() + QPoint(0, 1), bounds(statusRow).topRight());
            QVERIFY(bounds(pages).bottom() < bounds(details).top());
            screenshot(w, "status-fullscreen-" + theme);
            w.showNormal();
            w.setParameters(pf::Parameters(), false);
            QTRY_VERIFY(w.isReady());
            QVERIFY(!details->isVisible() && !toggle->isChecked());
            QCOMPARE(table->rowCount(), 0);
            QVERIFY(toggle->isVisible() && toggle->text() == "0");
            QTest::mouseClick(toggle, Qt::LeftButton);
            QVERIFY(details->isVisible() && toggle->isChecked());
            QCOMPARE(details->findChild<QLabel*>("statusDetailsTitle")->text(), QString("Ошибок нет"));
            QTRY_COMPARE(bounds(details).bottom() + 1, bounds(statusRow).top());
            QCOMPARE(bounds(details).height(), pf::ui::SidebarBandHeight);
            QTest::mouseClick(toggle, Qt::LeftButton);
            QVERIFY(!details->isVisible());
            QVERIFY(toggle->isVisible());
            QVERIFY(statusRow->isVisible());
            QCOMPARE(bounds(w.controller), controller);
            QCOMPARE(bounds(w.exportButton), release);
            QCOMPARE(bounds(statusRow), messages);
        }
        QTemporaryDir folder;
        QVERIFY(w.exportTo(folder.filePath("kit")));
        QCOMPARE(status->text(), QString("Комплект сохранён"));
        QVERIFY(toggle->isVisible() && !toggle->isChecked());
        pf::ui::applyTheme("light");
    }
    void multipleStatusErrors()
    {
        pf::ui::Window w;
        QVERIFY(showWithSidebar(w));
        QTRY_VERIFY(w.isReady());
        auto toggle = w.findChild<QToolButton*>("statusDetailsToggle");
        auto details = w.findChild<QFrame*>("statusDetails");
        auto table = w.findChild<QTableWidget*>("statusDetailsTable");
        auto* pages = w.part->parentWidget();
        const auto bounds = [&w](const QWidget* item)
        { return QRect(item->mapTo(w.centralWidget(), QPoint()), item->size()); };
        w.editValue("length", "240");
        QCOMPARE(toggle->text(), QString("1"));
        w.editValue("feedRough", "abc");
        QCOMPARE(toggle->text(), QString("2"));
        w.editValue("depthOutside", "abc");
        QCOMPARE(toggle->text(), QString("3"));
        w.editValue("feedRough", "0,2");
        QCOMPARE(toggle->text(), QString("2"));
        QTemporaryDir folder;
        QVERIFY(!w.exportTo(folder.filePath("invalid")));
        QCOMPARE(toggle->text(), QString("2"));
        QTest::mouseClick(toggle, Qt::LeftButton);
        QVERIFY(details->isVisible());
        QCOMPARE(table->rowCount(), 2);
        QCOMPARE(table->item(0, 0)->text(), QString("1"));
        QCOMPARE(table->item(1, 0)->text(), QString("2"));
        QVERIFY(table->item(1, 1)->text().contains("растачивается"));
        QVERIFY(table->item(0, 1)->text().contains(pf::field("depthOutside").label));
        QVERIFY(table->fontMetrics().horizontalAdvance(table->item(0, 1)->text()) < table->columnWidth(1) - 6);
        screenshot(w, "status-multiple-errors");
        QCOMPARE(table->rowHeight(0), table->fontMetrics().height() + 4);
        const auto twoErrors = bounds(details);
        const auto cell = table->visualRect(table->model()->index(0, 1));
        QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, cell.bottomRight() - QPoint(8, 4));
        QVERIFY(details->isVisible());
        QVERIFY(toggle->isChecked());
        QVERIFY(atNavigationSection(w, 1, 2));
        QCOMPARE(w.process->sectionIndex(), pf::ui::ProcessView::Regimes);
        const auto depth = w.findChild<pf::ui::NumericEdit*>("parameter_depthOutside");
        QCOMPARE(QApplication::focusWidget(), depth);
        QTRY_COMPARE(bounds(details), twoErrors);
        QVERIFY(bounds(depth).bottom() < twoErrors.top());
        QTest::keyClicks(depth, "2");
        QCOMPARE(toggle->text(), QString("1"));
        QVERIFY(details->isVisible());
        QCOMPARE(table->rowCount(), 1);
        QVERIFY(table->item(0, 1)->text().contains("растачивается"));
        QTRY_COMPARE(bounds(details), twoErrors);
        QCOMPARE(bounds(details).bottomLeft(), twoErrors.bottomLeft());
        const auto oneError = bounds(details);
        const auto remainingCell = table->visualRect(table->model()->index(0, 1));
        QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier,
                          remainingCell.bottomRight() - QPoint(8, 4));
        QVERIFY(details->isVisible());
        QVERIFY(atNavigationSection(w, 0, 0));
        QVERIFY(w.part->dimensionPane());
        const auto length = w.part->dimensionPane()->nominal;
        QCOMPARE(QApplication::focusWidget(), length);
        QTRY_COMPARE(bounds(details), oneError);
        QVERIFY(bounds(length).bottom() < oneError.top());
        QTest::keyClicks(length, "116");
        QTRY_VERIFY(w.isReady());
        QVERIFY(!details->isVisible() && !toggle->isChecked() && toggle->isVisible());
        QCOMPARE(toggle->text(), QString("0"));
        w.editValue("boringClamp", "100");
        w.editValue("length", "240");
        QCOMPARE(toggle->text(), QString("2"));
        w.editValue("checker", "\n");
        QCOMPARE(toggle->text(), QString("3"));
        QVERIFY(!toggle->isChecked());
        QTest::mouseClick(toggle, Qt::LeftButton);
        QCOMPARE(table->rowCount(), 3);
        QVERIFY(table->item(0, 1)->text().contains("растачивается"));
        QVERIFY(table->item(1, 1)->text().contains("Длина зажима оправки"));
        QVERIFY(table->item(2, 1)->text().contains("Реквизит"));
        screenshot(w, "status-errors-across-sections");
        auto* collapse = w.findChild<QToolButton*>("sidebarToggle");
        QVERIFY(collapse);
        const auto warningBounds = [&]
        {
            const auto image = toggle->grab().toImage();
            QRect ink;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                {
                    const auto c = image.pixelColor(x, y);
                    if (c.red() > c.green() + 80 && c.red() > c.blue() + 80)
                        ink |= QRect(x, y, 1, 1);
                }
            const auto dpr = image.devicePixelRatio();
            return QRectF(toggle->mapTo(&w, QPoint()) + QPointF(ink.topLeft()) / dpr, QSizeF(ink.size()) / dpr);
        };
        const auto expandedIcon = warningBounds();
        QVERIFY(!expandedIcon.isEmpty());
        const auto topCenter = collapse->mapTo(&w, QRectF(collapse->rect()).center());
        const auto countSpan = toggle->fontMetrics().horizontalAdvance(toggle->text()) + 2;
        QVERIFY(std::abs(expandedIcon.center().x() + countSpan / 2. - topCenter.x()) <= 1.5);
        QTest::mouseClick(collapse, Qt::LeftButton);
        QTRY_VERIFY(toggle->isVisible() && toggle->isChecked() && !toggle->icon().isNull());
        QCOMPARE(toggle->text(), QString("3"));
        QVERIFY(QLineF(expandedIcon.center(), warningBounds().center()).length() <= 1);
        screenshot(w, "status-errors-compact");
        const auto iconPosition = expandedIcon.center().toPoint();
        QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, iconPosition);
        QVERIFY(!details->isVisible());
        QTest::mouseClick(collapse, Qt::LeftButton);
        QTRY_COMPARE(toggle->text(), QString("3"));
        QVERIFY(QLineF(expandedIcon.center(), warningBounds().center()).length() <= 1);
        QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, iconPosition);
        QVERIFY(details->isVisible());
        QTest::mouseClick(collapse, Qt::LeftButton);
        const auto* sidebar = w.findChild<QWidget*>("navigationSidebar");
        QVERIFY(sidebar);
        QTRY_VERIFY(std::abs(warningBounds().center().x() + countSpan / 2. - topCenter.x()) <= 1.5);
        QTRY_COMPARE(bounds(toggle).left(), bounds(sidebar).right() - bounds(toggle).right());
        QTRY_COMPARE(bounds(details).left(), bounds(sidebar).right() + 1);
        QTRY_VERIFY(bounds(pages).bottom() < bounds(details).top());
        const auto compactPanel = bounds(details);
        QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier,
                          table->visualRect(table->model()->index(2, 1)).center());
        QTRY_VERIFY(atNavigationSection(w, 3, 2) && !w.pageButtons[3]->isVisible());
        QTRY_COMPARE(bounds(details), compactPanel);
        w.resize(w.minimumSize());
        for (const auto* key : {"depthOutside", "depthInside", "feedRough", "feedFinish", "rpmMax", "clearanceX",
                                "clearanceZ", "stockDiameter", "stockBore", "cutoffWidth", "trimAllowance"})
            w.editValue(key, "abc");
        QTRY_VERIFY(table->verticalScrollBar()->maximum() > 0);
        QVERIFY(bounds(pages).height() >= details->height());
        QTRY_COMPARE(bounds(details).bottomRight() + QPoint(0, 1), bounds(w.findChild<QWidget*>("statusRow")).topRight());
        table->scrollToBottom();
        const auto lastError = table->model()->index(table->rowCount() - 1, 1);
        QTRY_VERIFY(table->viewport()->rect().intersects(table->visualRect(lastError)));
    }
    void sidebarHoverAfterErrorNavigation()
    {
        pf::ui::Window w;
        QVERIFY(showWithSidebar(w));
        QTRY_VERIFY(w.isReady());
        w.editValue("length", "240");
        w.editValue("depthOutside", "abc");
        auto* toggle = w.findChild<QToolButton*>("statusDetailsToggle");
        auto* table = w.findChild<QTableWidget*>("statusDetailsTable");
        QVERIFY(toggle && table);
        toggle->click();
        QTRY_COMPARE(table->rowCount(), 2);
        const auto moveTo = [&](QWidget* widget, QPoint position)
        {
            QTest::mouseMove(w.windowHandle(), widget->mapTo(&w, position));
        };
        const auto hoveredRows = [&]
        {
            QStringList names;
            for (auto* row : w.findChildren<QToolButton*>())
                if (row->isVisible() && row->property("navigationItem").toBool() &&
                    row->grab().toImage().pixelColor(qRound(9 * row->devicePixelRatioF()), 1)
                        == pf::ui::selection())
                    names.append(row->objectName());
            return names;
        };
        for (int pass = 0; pass < 3; ++pass)
        {
            auto* heading = w.pageButtons[pass];
            moveTo(heading, {16, heading->height()/2});
            QTRY_COMPARE(hoveredRows(), QStringList{heading->objectName()});
            const auto cell = table->visualRect(table->model()->index(pass % 2, 1)).center();
            moveTo(table->viewport(), cell);
            QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, table->viewport()->mapTo(&w, cell));
            // A relayout can leave stale Qt flags on multiple rows. The rendered hover belongs to one pointer.
            w.pageButtons[0]->setAttribute(Qt::WA_UnderMouse);
            w.pageButtons[1]->setAttribute(Qt::WA_UnderMouse);
            QVERIFY(hoveredRows().isEmpty());
        }
        auto* collapse = w.findChild<QToolButton*>("sidebarToggle");
        QVERIFY(collapse);
        collapse->click();
        auto* tab = w.findChild<QToolButton*>("section_1_0");
        QVERIFY(tab && tab->isVisible());
        moveTo(tab, tab->rect().center());
        QTRY_COMPARE(hoveredRows(), QStringList{tab->objectName()});
        moveTo(table->viewport(), table->rect().center());
        QTRY_VERIFY(hoveredRows().isEmpty());
    }
    void sidebarSectionSymbols()
    {
        const auto initial = QSettings().value("appearance/theme", "system").toString();
        const auto restore = qScopeGuard([&] { pf::ui::applyTheme(initial); });
        for (const auto theme : {"light", "dark"})
        {
            pf::ui::applyTheme(theme);
            pf::ui::Window w;
            QVERIFY(showActive(w));
            auto* sidebar = w.findChild<QWidget*>("navigationSidebar");
            auto* toggle = w.findChild<QToolButton*>("sidebarToggle");
            QVERIFY(sidebar && toggle && toggle->isVisible());
            // The first window can inherit the other monitor's size on a DPI change.
            // Fit it to this screen before checking the initial navigation mode.
            w.resize(w.size().boundedTo(w.screen()->availableSize()));
            QTRY_COMPARE(toggle->isChecked(), w.width() < 800);
            if (toggle->isChecked())
                toggle->click();
            QVERIFY(!toggle->isChecked());
            for (int group : {0, 1, 3})
                if (!w.pageButtons[group]->isChecked())
                    w.pageButtons[group]->click();
            const QStringList names{"section_0_0", "section_1_0", "section_1_2", "section_1_1",
                                    "page_2", "section_3_0", "section_3_1", "section_3_2"};
            QHash<QString, QSize> openSize;
            enum Layout { WithText, Rail, ShortRail };
            for (const auto layout : {WithText, Rail, ShortRail})
            {
                const bool compact = layout != WithText;
                if (layout == Rail)
                    toggle->click();
                if (layout == ShortRail)
                {
                    // Simulate a short viewport without changing the window's minimum size.
                    sidebar->setFixedHeight(284);
                    QTRY_COMPARE(w.pageButtons[2]->height(), 24);
                }
                QTest::mouseMove(w.windowHandle(), w.rect().center());
                QApplication::processEvents();
                QCOMPARE(toggle->isChecked(), compact);
                QList<QImage> symbols;
                int bottom = 0;
                for (const auto& name : names)
                {
                    auto* row = w.findChild<QToolButton*>(name);
                    QVERIFY2(row && row->isVisible(), qPrintable(name));
                    if (compact)
                        QVERIFY2(!row->toolTip().isEmpty(), qPrintable(name));
                    bottom = std::max(bottom, row->mapTo(sidebar, QPoint(0, row->height())).y());
                    // Exclude the current-row stripe and the caption from the sample.
                    const int cx = compact ? row->width() / 2 : 22;
                    const int half = std::min(13, row->height() / 2);
                    const auto icon = row->grab(QRect(cx - half, row->height() / 2 - half, 2 * half, 2 * half)).toImage();
                    const auto ratio = icon.devicePixelRatio();
                    const int paper = qGray(icon.pixel(0, 0));
                    QRect bounds;
                    for (int y = 0; y < icon.height(); ++y)
                        for (int x = 0; x < icon.width(); ++x)
                            if (std::abs(qGray(icon.pixel(x, y)) - paper) > 60)
                                bounds |= QRect(x, y, 1, 1);
                    QVERIFY2(bounds.width() >= 10 * ratio && bounds.height() >= 9 * ratio, qPrintable(name));
                    QVERIFY2(icon.rect().adjusted(1, 1, -1, -1).contains(bounds), qPrintable(name));
                    QVERIFY2(QLineF(bounds.center(), icon.rect().center()).length() <= 2 * ratio, qPrintable(name));
                    if (compact)
                    {
                        QVERIFY2(bounds.width() > openSize.value(name).width() + 2 * ratio, qPrintable(name));
                        QVERIFY2(bounds.height() > openSize.value(name).height() + 2 * ratio, qPrintable(name));
                    }
                    else
                    {
                        QVERIFY2(bounds.width() <= 15 * ratio && bounds.height() <= 15 * ratio, qPrintable(name));
                        openSize.insert(name, bounds.size());
                    }
                    QVERIFY2(!symbols.contains(icon), qPrintable(name));
                    symbols.append(icon);
                }
                if (!output.isEmpty())
                {
                    const auto mode = layout == WithText ? "open" : layout == Rail ? "rail" : "short";
                    const auto name = QString("sidebar-%1-%2.png").arg(mode, theme);
                    QVERIFY(sidebar->grab(QRect(0, 0, sidebar->width(), bottom + 6)).save(QDir(output).filePath(name)));
                }
            }
        }
    }
    void sidebarHierarchyAndRail()
    {
        const auto initialTheme = QSettings().value("appearance/theme", "system").toString();
        const auto restoreTheme = qScopeGuard([&] { pf::ui::applyTheme(initialTheme); });
        for (const auto theme : {"light", "dark"})
        {
            pf::ui::applyTheme(theme);
            pf::ui::Window w;
            QVERIFY(showWithSidebar(w));
            const auto fixture = qEnvironmentVariable("PARAMFORGE_NAV_PART");
            if (!fixture.isEmpty())
                QVERIFY(w.openProject(fixture));
            w.resize(1040, 660);
            QApplication::processEvents();

            auto* sidebar = w.findChild<QWidget*>("navigationSidebar");
            auto* collapse = w.findChild<QToolButton*>("sidebarToggle");
            auto* sizes = w.findChild<QToolButton*>("section_0_0");
            auto* stock = w.findChild<QToolButton*>("section_1_0");
            auto* route = w.findChild<QToolButton*>("section_1_2");
            auto* card = w.findChild<QToolButton*>("section_3_1");
            auto* file = w.findChild<QToolButton*>("fileMenuButton");
            QVERIFY(sidebar && collapse && route && stock && sizes && card && file);
            const auto click = [&](QWidget* target, QPoint pos)
            {
                QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, target->mapTo(&w, pos));
            };
            const auto label = [&](QToolButton* item) { click(item, item->property("navHeading").toBool() ? QPoint(16, item->height()/2) : item->rect().center()); };
            const auto moveTo = [&](QWidget* item)
            {
                QTest::mouseMove(w.windowHandle(), item->mapTo(&w, item->property("navHeading").toBool() ? QPoint(16, item->height()/2) : item->rect().center()));
            };
            const auto indicatorX = [](QToolButton* item) { return item->property("navHeading").toBool() ? 16 : 32; };
            const auto indicator = [&](QToolButton* item)
            {
                moveTo(collapse);
                return item->grab(QRect(indicatorX(item) - 6, item->height() / 2 - 6, 13, 13)).toImage();
            };
            const auto edgeRow = [&](QToolButton* item)
            {
                const int y = item->mapTo(sidebar, QPoint()).y();
                return sidebar->grab(QRect(0, y, sidebar->width(), item->height())).toImage();
            };
            const auto checkStripe = [&](QToolButton* item)
            {
                const auto img = edgeRow(item);
                const int start = qRound(pf::ui::StateStripeGap * img.devicePixelRatio());
                const int center = img.height() / 2;
                if (item->property("compactTab").toBool())
                {
                    int stripe = 0;
                    for (int y = 0; y < img.height(); ++y)
                        stripe += img.pixelColor(start + 1, y) == pf::ui::accentColor();
                    QVERIFY(std::abs(stripe - 18 * img.devicePixelRatio()) < 2.);
                }
                for (int y : {1, center, img.height() - 2})
                {
                    QCOMPARE(img.pixelColor(img.width() - 1, y), pf::ui::border());
                    for (int x = start; x < start + 3; ++x)
                        QCOMPARE(img.pixelColor(x, y) == pf::ui::accentColor(), y == center);
                    QVERIFY(img.pixelColor(img.width() - start - 2, y) != pf::ui::accentColor());
                }
            };

            auto* partHeading = w.pageButtons[0];
            auto* techHeading = w.pageButtons[1];
            auto* code = w.pageButtons[2];
            auto* docsHeading = w.pageButtons[3];
            showDimensions(w);
            auto* view = w.findChild<pf::ui::ProfileView*>("profilePart");
            const bool profiled = view && view->isVisible();
            auto* drawing = profiled ? static_cast<QWidget*>(view) : w.part;
            auto* panel = profiled ? view->dimensionPanel() : w.part->dimensionPanel();
            auto* row = panel->row("flangeDiameter");
            if (profiled)
                for (auto* candidate : panel->rows())
                    if (candidate->key.endsWith("/diameter"))
                    {
                        row = candidate;
                        break;
                    }
            QVERIFY(row);
            row->dimensionValue->click();
            QTRY_VERIFY(panel->editor() && panel->editingRow() == row);
            QPointer<pf::ui::DimensionPane> editor = panel->editor();
            const auto validNominal = editor->nominal->text();
            QTest::keyClick(editor->nominal, Qt::Key_A, Qt::ControlModifier);
            QTest::keyClicks(editor->nominal, "-");
            QCOMPARE(editor->nominal->text(), QString("-"));
            const QRect before(drawing->mapTo(&w, QPoint()), drawing->size());

            QVERIFY(partHeading->isChecked());
            QSignalSpy techToggles(techHeading, &QToolButton::toggled);
            QSignalSpy docsToggles(docsHeading, &QToolButton::toggled);
            QVERIFY(techHeading->isChecked() && docsHeading->isChecked() && !code->isCheckable());
            moveTo(route);
            const auto expandedIndicator = indicator(techHeading);
            QTRY_VERIFY(hasAccent(collapse->grab().toImage()));
            for (auto* heading : {partHeading, techHeading, docsHeading})
            {
                click(heading, heading->rect().center());
                click(heading, QPoint(heading->width() - 3, heading->height() / 2));
                QVERIFY(heading->isChecked());
            }
            QCOMPARE(techToggles.count(), 0);
            QCOMPARE(docsToggles.count(), 0);
            label(techHeading);
            QCOMPARE(techToggles.count(), 1);
            QCOMPARE(techHeading->arrowType(), Qt::RightArrow);
            QVERIFY(!stock->isVisible() && !code->isVisible());
            QVERIFY(indicator(techHeading) != expandedIndicator);
            click(techHeading, techHeading->rect().center());
            QVERIFY(!stock->isVisible() && !code->isVisible());
            label(techHeading);
            QCOMPARE(techToggles.count(), 2);
            QVERIFY(stock->isVisible() && sizes->isVisible());
            QTest::keyClick(techHeading, Qt::Key_Space);
            QVERIFY(!stock->isVisible() && !techHeading->isChecked());
            QTest::keyClick(techHeading, Qt::Key_Space);
            QVERIFY(stock->isVisible() && techHeading->isChecked());
            label(docsHeading);
            QCOMPARE(docsToggles.count(), 1);
            QVERIFY(!docsHeading->isChecked() && !card->isVisible() && code->isVisible() && sizes->isVisible());
            label(partHeading);
            QVERIFY(!partHeading->isChecked() && !sizes->isVisible() && code->isVisible());
            QVERIFY(atNavigationSection(w, 0, 0) && partHeading->property("currentLocation").toBool());
            checkStripe(partHeading);
            QVERIFY(editor && editor->isVisible() && panel->editor() == editor && panel->editingRow() == row);
            QCOMPARE(editor->nominal->text(), QString("-"));
            QCOMPARE(QRect(drawing->mapTo(&w, QPoint()), drawing->size()), before);
            QCOMPARE(editor->nominal->font().pointSizeF(), qreal(pf::ui::interfaceFontSize()));
            QCOMPARE(techHeading->font().pointSizeF(), qreal(pf::ui::interfaceFontSize() + 1));
            const auto togglePoint = collapse->mapTo(&w, collapse->rect().center());
            const auto dimensionLayout = [&]
            {
                QList<QRect> areas;
                const auto record = [&](const QWidget* field)
                {
                    areas.append(QRect(field->mapTo(panel, QPoint()), field->size()));
                };
                for (auto* item : panel->rows())
                {
                    record(item);
                    record(item->dimensionValue);
                }
                record(editor->nominal);
                record(editor->upper);
                record(editor->lower);
                record(editor->standards);
                return areas;
            };
            const auto originalLayout = dimensionLayout();
            const auto originalLeft = panel->mapTo(&w, QPoint()).x();
            click(collapse, collapse->rect().center());
            QTRY_VERIFY(panel->mapTo(&w, QPoint()).x() < originalLeft);
            QCOMPARE(dimensionLayout(), originalLayout);
            QCOMPARE(collapse->mapTo(&w, collapse->rect().center()), togglePoint);
            QCOMPARE(QApplication::focusWidget(), editor->nominal);
            QVERIFY(panel->isVisible() && editor->isVisible());
            QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, togglePoint);
            QTRY_COMPARE(panel->mapTo(&w, QPoint()).x(), originalLeft);
            QCOMPARE(dimensionLayout(), originalLayout);
            QCOMPARE(QApplication::focusWidget(), editor->nominal);
            QCOMPARE(editor->nominal->text(), QString("-"));
            auto* sheet = profiled ? static_cast<QWidget*>(view->findChild<pf::ui::ProfileSection*>()) : w.part->canvas;
            click(sheet, {2, sheet->height() / 2});
            QVERIFY(!panel->editor() && !panel->editingRow());
            QCOMPARE(QRect(drawing->mapTo(&w, QPoint()), drawing->size()), before);
            row->dimensionValue->click();
            QTRY_VERIFY(panel->editor() && panel->editingRow() == row);
            editor = panel->editor();
            // Closing a field must preserve even an unfinished draft.
            QCOMPARE(editor->nominal->text(), QString("-"));
            editor->nominal->setFocus(Qt::TabFocusReason);
            QTest::keyClick(editor->nominal, Qt::Key_A, Qt::ControlModifier);
            QTest::keyClicks(editor->nominal, validNominal);
            screenshot(w, QString("adapter-size-") + theme);

            QTRY_VERIFY(w.isReady());
            QVERIFY(!w.inspection->findChild<QWidget*>("ncProgramTabs"));
            QVERIFY(!w.findChild<QToolButton*>("section_2_0") && !w.findChild<QToolButton*>("section_2_1"));
            QCOMPARE(code->arrowType(), Qt::NoArrow);
            click(code, code->rect().center());
            QTRY_VERIFY(w.inspection->isVisible() && atNavigationSection(w, 2, 0));
            QVERIFY(!panel->isVisible() && !panel->editingRow());
            auto* tree = w.inspection->manager;
            QCOMPARE(tree->topLevelItemCount(), 2);
            QVERIFY(tree->topLevelItem(0)->text(0).startsWith("010"));
            QVERIFY(tree->topLevelItem(1)->text(0).startsWith("020"));
            clickBranch(w.inspection, 1);
            QCOMPARE(w.inspection->setupIds().value(w.inspection->setupIndex()), QString("020"));
            const auto& transitions = w.currentProject()->programs.at(1).transitions;
            const int transitionRow = std::min(3, int(transitions.size()) - 1);
            QVERIFY(transitionRow >= 0);
            clickBranch(w.inspection, 1, transitionRow);
            const auto selectedTransition = w.inspection->selectedTransitions();
            QCOMPARE(selectedTransition, QSet<QString>{transitions[transitionRow].id});
            QVERIFY(stock->isVisible());
            label(techHeading);
            QVERIFY(!code->isVisible() && techHeading->property("currentLocation").toBool());
            QVERIFY(tree->isVisible() && w.inspection->selectedTransitions() == selectedTransition);
            label(techHeading);
            QVERIFY(code->isVisible() && code->property("currentLocation").toBool());
            label(stock);
            QVERIFY(!w.inspection->isVisible() && atNavigationSection(w, 1, 0));
            label(code);
            QVERIFY(atNavigationSection(w, 2, 1));
            QCOMPARE(w.inspection->selectedTransitions(), selectedTransition);
            moveTo(collapse);
            checkStripe(code);
            screenshot(w, QString("adapter-program-020-") + theme);
            if (!output.isEmpty())
            {
                const int menuBottom = docsHeading->mapTo(sidebar, docsHeading->rect().bottomLeft()).y() + 5;
                const auto menu = sidebar->grab(QRect(0, 0, sidebar->width(), menuBottom));
                QVERIFY(menu.save(QDir(output).filePath(QString("adapter-menu-020-%1.png").arg(theme))));
            }
            collapse->click();
            QVERIFY(code->isVisible() && tree->isVisible() && atNavigationSection(w, 2, 1));
            QCOMPARE(w.inspection->selectedTransitions(), selectedTransition);
            checkStripe(code);
            moveTo(collapse);
            {
                auto* tab = code;
                const auto img = sidebar->grab(QRect(tab->mapTo(sidebar, QPoint()), tab->size())).toImage();
                const qreal scale = img.devicePixelRatio();
                const int start = 1;
                const auto plain = qGray(img.pixel(2, start));
                QRect ink;
                for (int y = start; y < img.height() - 1; ++y)
                    for (int x = 4 + qRound(pf::ui::StateStripeGap * scale); x < img.width() - 3; ++x)
                        if (std::abs(qGray(img.pixel(x, y)) - plain) > 60)
                            ink |= QRect(x, y, 1, 1);
                QVERIFY2(!ink.isEmpty(), qPrintable(tab->text()));
                QVERIFY(std::abs(ink.center().x() - img.rect().center().x()) <= 2 * scale);
                QVERIFY(ink.top() > start && ink.bottom() < img.height() - 2);
                QVERIFY(ink.height() > 5 * scale && !tab->toolTip().isEmpty());
            }
            screenshot(w, QString("adapter-rail-program-020-") + theme);
            clickBranch(w.inspection, 0);
            QVERIFY(atNavigationSection(w, 2, 0));
            clickBranch(w.inspection, 1);
            QVERIFY(w.inspection->selectedTransitions().isEmpty());
            collapse->click();
            QTRY_COMPARE(w.childAt(code->mapTo(&w, code->rect().center())), code);
            label(code);
            QVERIFY(tree->isVisible());
            QVERIFY(w.inspection->isVisible());
            QVERIFY(atNavigationSection(w, 2, 1));
            checkStripe(code);
            click(route, route->rect().center());
            QTRY_VERIFY(!w.inspection->isVisible() && atNavigationSection(w, 1, 2));
            moveTo(collapse);
            checkStripe(route);
            const auto background = [](QToolButton* item)
            {
                const auto img = item->grab().toImage();
                return img.pixelColor(1, 1);
            };
            const auto idle = background(code);
            QCOMPARE(background(route), idle);
            QVERIFY(idle != pf::ui::selection());
            const auto checkHover = [&](QToolButton* item)
            {
                moveTo(item);
                QTRY_VERIFY(item->underMouse());
                const auto image = item->grab().toImage();
                const auto inside = image.rect().adjusted(1, 1, -1, -1);
                const bool heading = item->property("navHeading").toBool();
                for (const auto corner : {inside.topLeft(), inside.topRight(), inside.bottomLeft(), inside.bottomRight()})
                    QCOMPARE(image.pixelColor(corner), heading && corner.x() == inside.right() ? idle : pf::ui::selection());
                QCOMPARE(image.pixelColor(qRound(4 * image.devicePixelRatio()), image.height() / 2),
                         pf::ui::selection());
                if (heading)
                {
                    QVERIFY(hasAccent(item->grab(QRect(8, item->height() / 2 - 6, 12, 12)).toImage()));
                    QTest::mouseMove(w.windowHandle(), item->mapTo(&w, item->rect().center()));
                    QTRY_COMPARE(background(item), idle);
                    QVERIFY(!hasAccent(item->grab(QRect(8, item->height() / 2 - 6, 12, 12)).toImage()));
                }
                QVERIFY(atNavigationSection(w, 1, 2));
                checkStripe(route);
            };
            checkHover(techHeading);
            checkHover(code);
            QCOMPARE(background(techHeading), idle);
            const auto markerColor = [&](QToolButton* item)
            {
                const auto img = edgeRow(item);
                return img.pixelColor(qRound(pf::ui::StateStripeGap * img.devicePixelRatio()) + 1, img.height() / 2);
            };
            QCOMPARE(markerColor(route), pf::ui::accentColor());
            QCOMPARE(markerColor(code), pf::ui::selection());
            QVERIFY(techHeading->font().weight() > route->font().weight());
            QVERIFY(code->width() >= 32 + code->fontMetrics().horizontalAdvance(code->text()));
            QCOMPARE(route->width(), sidebar->width() - 1);
            QCOMPARE(sidebar->height() + pf::ui::SidebarBandHeight, w.centralWidget()->height());
            screenshot(w, QString("adapter-transitions-") + theme);
            moveTo(collapse);
            QCOMPARE(background(code), idle);
            collapse->click();
            QVERIFY(sidebar->width() <= 50 && !techHeading->isVisible() && file->isVisible());
            QVERIFY(sizes->isVisible() && card->isVisible() && atNavigationSection(w, 1, 2));
            QVERIFY(w.controller->isVisible() && w.exportButton->isVisible() &&
                    w.exportButton->text() == "Выпустить комплект");
            QVERIFY(w.exportButton->mapTo(&w, QPoint()).x() > w.width() / 2);
            QVERIFY(w.controller->mapTo(&w, QPoint()).x() > sidebar->width());
            const auto separators = sidebar->findChildren<QWidget*>("navigationGroupDivider");
            QCOMPARE(separators.size(), 2);
            for (auto* line : separators)
                QVERIFY(line->isVisible() && line->height() > 1);
            for (int section = 0; section < 3; ++section)
            {
                auto* item = w.findChild<QToolButton*>(QString("section_1_%1").arg(section));
                QVERIFY(item && !item->visibleRegion().isEmpty());
                QTRY_COMPARE(w.childAt(item->mapTo(&w, item->rect().center())), item);
                click(item, item->rect().center());
                QVERIFY(item->property("currentLocation").toBool() && sidebar->width() <= 50);
                QVERIFY(!item->toolTip().isEmpty());
                checkStripe(item);
            }
            moveTo(collapse);
            const auto railIdle = background(stock);
            checkHover(stock);
            moveTo(collapse);
            QCOMPARE(background(stock), railIdle);
            checkStripe(route);
            screenshot(w, QString("adapter-rail-") + theme);
            collapse->click();
            QVERIFY(atNavigationSection(w, 1, 2) && techHeading->isChecked() && !partHeading->isChecked());
            w.selectPage(0);
            QVERIFY(!panel->isVisible() && !sizes->isChecked());
            QCOMPARE(sizes->arrowType(), Qt::NoArrow);
            QCOMPARE(sizes->toolTip(), QString("Показать размеры"));
            label(partHeading);
            click(sizes, sizes->rect().center());
            QVERIFY(panel->isVisible() && !panel->editingRow());
            QCOMPARE(sizes->arrowType(), Qt::NoArrow);
            QCOMPARE(sizes->toolTip(), QString("Скрыть размеры"));
            click(row->dimensionValue, row->dimensionValue->rect().center());
            QVERIFY(panel->editingRow() == row);
            label(docsHeading);
            click(card, card->rect().center());
            QVERIFY(atNavigationSection(w, 3, 1) && !panel->isVisible() && !panel->editingRow());
            click(sizes, sizes->rect().center());
            QVERIFY(atNavigationSection(w, 0, 0) && panel->isVisible() && !panel->editingRow());
        }
    }
    void interfaceFontPreference()
    {
        QSettings settings;
        const auto fontKey = QStringLiteral("appearance/fontSize");
        const auto previousSize = settings.value(fontKey);
        const auto theme = settings.value("appearance/theme", "system").toString();
        const auto restore = qScopeGuard([&]
        {
            if (previousSize.isValid())
                settings.setValue(fontKey, previousSize);
            else
                settings.remove(fontKey);
            pf::ui::applyTheme(theme);
        });
        settings.remove(fontKey);
        pf::ui::applyTheme("light");
        QCOMPARE(pf::ui::interfaceFontSize(), 9);
        pf::ui::Window w;
        QVERIFY(showWithSidebar(w));
        w.resize(w.minimumSize());
        showDimensions(w);
        auto* panel = w.part->dimensionPanel();
        auto* row = panel->row("flangeDiameter");
        QVERIFY(row);
        QTest::mouseClick(row->dimensionValue, Qt::LeftButton);
        auto* pane = panel->editor();
        QVERIFY(pane && pane->isVisible());
        showGrades(pane);
        const auto initialValue = pane->nominal->text();
        const auto typeValue = [&](const QString& value)
        {
            pane->nominal->setFocus();
            QTest::keyClick(pane->nominal, Qt::Key_A, Qt::ControlModifier);
            QTest::keyClicks(pane->nominal, value);
        };
        screenshot(w, "interface-font-9");
        typeValue("-");
        QCOMPARE(pane->nominal->text(), QString("-"));

        auto* file = w.findChild<QToolButton*>("fileMenuButton");
        QVERIFY(file && file->menu());
        auto* preferences = w.findChild<QMenu*>("settingsMenu");
        auto* fontMenu = w.findChild<QMenu*>("fontSizeMenu");
        QVERIFY(preferences && file->menu()->actions().contains(preferences->menuAction()));
        QVERIFY(fontMenu && preferences->actions().contains(fontMenu->menuAction()));
        QCOMPARE(preferences->title(), QString("Настройки"));
        QCOMPARE(fontMenu->title(), QString("Размер текста"));
        const QStringList choices{"Мелкий (9 пт)", "Средний (10 пт)", "Крупный (11 пт)"};
        for (const int size : {9, 10, 11, 9})
        {
            const auto name = QString("interfaceFont%1").arg(size);
            auto* action = fontMenu->findChild<QAction*>(name);
            QVERIFY(action && fontMenu->actions().contains(action));
            QCOMPARE(action->text(), choices[size - 9]);
            if (size == 9 && !settings.contains(fontKey))
                QVERIFY(action->isChecked());
            if (size == 10)
            {
                auto* menu = file->menu();
                QSignalSpy selected(fontMenu, &QMenu::triggered);
                QTimer::singleShot(0, menu, [&]
                {
                    const auto dismiss = qScopeGuard([&] { menu->close(); });
                    const auto choose = [](QMenu* popup, QAction* target)
                    {
                        QTRY_VERIFY(popup->isVisible());
                        for (int i = 0; i <= popup->actions().size() && popup->activeAction() != target; ++i)
                            QTest::keyClick(popup, Qt::Key_Down);
                        QCOMPARE(popup->activeAction(), target);
                        QTest::keyClick(popup, target->menu() ? Qt::Key_Right : Qt::Key_Return);
                    };
                    choose(menu, preferences->menuAction());
                    choose(preferences, fontMenu->menuAction());
                    choose(fontMenu, action);
                });
                QTest::mouseClick(file, Qt::LeftButton);
                QTRY_COMPARE(selected.count(), 1);
                QTRY_VERIFY(!menu->isVisible());
            }
            else
                action->trigger();
            QApplication::processEvents();
            QCOMPARE(pf::ui::interfaceFontSize(), size);
            if (size != 9)
                QCOMPARE(QSettings().value(fontKey).toInt(), size);
            for (const auto* option : fontMenu->actions())
                QCOMPARE(option->isChecked(), option == action);
            QCOMPARE(panel->editor(), pane);
            QCOMPARE(pane->nominal->text(), QString("-"));
            // Clicking the File menu dismisses the tolerance flyout. Reopen it
            // to verify that the newly selected font also fits that panel.
            showGrades(pane);
            // The compact sidebar replaces group headings with section icons.
            auto* toggle = w.findChild<QToolButton*>("sidebarToggle");
            QVERIFY(toggle);
            QWidget* navigation = toggle->isChecked() ? w.findChild<QToolButton*>("section_0_0") : w.pageButtons[0];
            const QList<QWidget*> controls{navigation, pane->toleranceToggle, pane->nominal,
                                          pane->standards, w.part->findChild<QToolButton*>("view2D")};
            for (const auto* widget : controls)
            {
                QVERIFY(widget);
                QVERIFY2(widget->isVisible(), qPrintable(widget->objectName()));
                QCOMPARE(widget->font().pointSizeF(), qreal(size + int(widget->property("navHeading").toBool())));
                QTRY_VERIFY2(widget->visibleRegion().contains(widget->rect().center()), qPrintable(widget->objectName()));
            }
            QCOMPARE(w.part->canvas->font().pointSizeF(), 10.);
            w.inspection->trajectory->ensurePolished();
            QCOMPARE(w.inspection->trajectory->font().pointSizeF(), 10.);
            QVERIFY(pane->standards->rowHeight(0) >= pane->standards->fontMetrics().height());
            const auto* card = panel->findChild<QFrame*>("dimensionEditorCard");
            QVERIFY(card);
            if (size <= 10)
                QVERIFY2(card->width() < 264, qPrintable(QString("Editor width at %1 pt: %2").arg(size).arg(card->width())));
            const auto* list = panel->findChild<QWidget*>("partParameters");
            QCOMPARE(panel->width(), list->width());
            auto* grades = pane->standards;
            auto gradeFont = grades->font();
            gradeFont.setWeight(QFont::DemiBold);
            const QFontMetrics gradeMetrics(gradeFont, grades);
            for (int col = 0; col < grades->columnCount(); ++col)
            {
                for (int i = 0; i < grades->rowCount(); ++i)
                {
                    auto* item = grades->item(i, col);
                    const int text = gradeMetrics.horizontalAdvance(item->text()) +
                                     grades->fontMetrics().horizontalAdvance(item->data(Qt::UserRole + 3).toString());
                    QVERIFY(grades->columnWidth(col) >= text + 13);
                }
            }
            const QRect edit(pane->mapTo(&w, QPoint()), pane->size());
            const QRect drawing(w.part->canvas->mapTo(&w, QPoint()), w.part->canvas->size());
            QVERIFY(w.rect().contains(edit) && edit.right() < drawing.left() && drawing.width() > 0);
            if (size == 11)
            {
                typeValue(initialValue);
                QTRY_VERIFY(w.isReady());
                screenshot(w, "interface-font-11");
                pf::ui::applyTheme("dark");
                QCOMPARE(pane->nominal->font().pointSizeF(), 11.);
                screenshot(w, "interface-font-11-dark");
                typeValue("-");
                pf::ui::Window reopened;
                auto* saved = reopened.findChild<QAction*>(name);
                QVERIFY(saved && saved->isChecked());
            }
        }
        QCOMPARE(QSettings().value(fontKey, 9).toInt(), 9);
    }
    void desktopScaleGeometry()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        const auto example = qEnvironmentVariable("PARAMFORGE_NAV_PART");
        if (!example.isEmpty())
            QVERIFY(w.openProject(example));
        QTRY_VERIFY(w.isReady());
        showDimensions(w);
        auto* profile = w.findChild<pf::ui::ProfileView*>("profilePart");
        const bool imported = profile && profile->isVisible();
        auto* panel = imported ? profile->dimensionPanel() : w.part->dimensionPanel();
        auto* section = imported ? profile->findChild<pf::ui::ProfileSection*>() : nullptr;
        const auto* drawing = imported ? static_cast<QWidget*>(section) : w.part->canvas;
        auto* row = imported ? panel->row(pf::profileOf(w.parameters()).outer.first().id + "/diameter")
                             : panel->row("flangeDiameter");
        QVERIFY(drawing && row);
        row->dimensionValue->click();
        auto* card = panel->findChild<QFrame*>("dimensionEditorCard");
        auto* sidebar = w.findChild<QWidget*>("navigationSidebar");
        QVERIFY(card && sidebar && panel->editor());
        const auto bounds = [&w](const QWidget* item) { return QRect(item->mapTo(&w, QPoint()), item->size()); };
        const auto screen = w.screen()->size() * w.devicePixelRatioF();
        qInfo("Display %dx%d %.2fx", screen.width(), screen.height(), w.devicePixelRatioF());
        const auto available = w.screen()->availableGeometry().size() - QSize(40, 60);
        for (auto size : {QSize(1200, 760).boundedTo(available), available, w.minimumSize()})
        {
            size = size.expandedTo(w.minimumSize());
            w.resize(size);
            QApplication::processEvents();
            QCOMPARE(w.size(), size);
            QCOMPARE(bounds(panel).left(), bounds(sidebar).right() + 1);
            QCOMPARE(bounds(panel).right() + 1, bounds(drawing).left());
            auto* pane = panel->editor();
            showGrades(pane);
            QVERIFY(bounds(card).contains(bounds(pane->nominal)));
            QVERIFY(bounds(card).contains(bounds(pane->toleranceToggle)));
            auto* flyout = pane->standards->parentWidget();
            QVERIFY(w.rect().contains(bounds(flyout)));
            QVERIFY(bounds(flyout).contains(bounds(pane->upper)));
            QVERIFY(bounds(flyout).contains(bounds(pane->lower)));
            QVERIFY(bounds(flyout).contains(bounds(pane->standards)));
            QCOMPARE(pane->standards->horizontalScrollBar()->maximum(), 0);
            QVERIFY(w.rect().contains(bounds(drawing)));
            if (section)
            {
                section->grab();
                const auto pr = pf::profileOf(w.parameters());
                for (const auto* chain : {&pr.outer, &pr.inner})
                    for (const auto& land : *chain)
                        QVERIFY(section->rect().contains(section->dimensionBounds(land.id, true).toAlignedRect()));
            }
            screenshot(w, QString("display-%1x%2").arg(w.width()).arg(w.height()));
        }
        if (imported)
        {
            auto* rows = panel->findChild<QScrollArea*>();
            QVERIFY(rows && !panel->rows().isEmpty());
            auto* last = panel->rows().last();
            rows->verticalScrollBar()->setValue(rows->verticalScrollBar()->maximum());
            QTRY_VERIFY(bounds(rows->viewport()).contains(bounds(last->dimensionValue)));
            auto* grades = panel->editor()->standards;
            auto* grade = grades->item(grades->rowCount() - 1, grades->columnCount() - 1);
            QVERIFY(grade);
            grades->scrollToItem(grade);
            QVERIFY(grades->viewport()->rect().contains(grades->visualItemRect(grade)));
            screenshot(w, "minimum-dimensions-scrolled");
            w.selectMachiningSection(3);
            auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
            QVERIFY(tech && tech->isVisible());
            auto* route = tech->findChild<QListWidget*>("profileSurfaces");
            QVERIFY(route && route->count());
            auto* end = route->item(route->count() - 1);
            route->setCurrentItem(end);
            route->scrollToItem(end);
            const auto viewRect = route->viewport()->rect();
            const auto endRect = route->visualItemRect(end);
            QVERIFY2(viewRect.contains(endRect),
                     qPrintable(QString("Last row at (%1,%2) %3x%4 in viewport %5x%6, scrollbar %7/%8")
                                    .arg(endRect.x()).arg(endRect.y()).arg(endRect.width()).arg(endRect.height())
                                    .arg(viewRect.width()).arg(viewRect.height()).arg(route->verticalScrollBar()->value())
                                    .arg(route->verticalScrollBar()->maximum())));
            auto* form = route->parentWidget()->findChild<QScrollArea*>();
            auto* speed = tech->findChild<QDoubleSpinBox*>("profileSpeed");
            auto* rpm = tech->findChild<QDoubleSpinBox*>("profileFixedRpm");
            auto* passes = tech->findChild<QTableWidget*>("cutPreviewPass");
            QVERIFY(form && speed && rpm && passes && speed->isVisible());
            // A long pass list puts the speed editor well above the end of the form.
            QTRY_VERIFY(passes->isVisible() && passes->rowCount() > 0);
            const auto scrollToPasses = [&]
            {
                auto* bar = form->verticalScrollBar();
                bar->setValue(bar->maximum());
                return bounds(form->viewport()).contains(bounds(passes).bottomLeft());
            };
            QTRY_VERIFY(scrollToPasses());
            passes->scrollToBottom();
            const int lastRow = passes->rowCount() - 1;
            QTRY_VERIFY(passes->rowViewportPosition(lastRow) >= 0 &&
                        passes->rowViewportPosition(lastRow) + passes->rowHeight(lastRow) <= passes->viewport()->height());
            QTest::mouseClick(route->viewport(), Qt::LeftButton, Qt::NoModifier,
                              {endRect.width() - 126, endRect.center().y()});
            QTRY_VERIFY(rpm->hasFocus() && bounds(form->viewport()).contains(bounds(rpm)));
            if (speed->isEnabled())
            {
                QTest::keyClick(rpm, Qt::Key_Backtab, Qt::ShiftModifier);
                QTRY_VERIFY(speed->hasFocus() && bounds(form->viewport()).contains(bounds(speed)));
            }
            QCOMPARE(form->horizontalScrollBar()->maximum(), 0);
            screenshot(w, "minimum-transitions-scrolled");
        }
    }
    void fileMenuOpensByClick_data()
    {
        QTest::addColumn<QString>("theme");
        QTest::newRow("light") << QStringLiteral("light");
        QTest::newRow("dark") << QStringLiteral("dark");
    }
    void fileMenuOpensByClick()
    {
        QFETCH(QString, theme);
        const auto initialTheme = QSettings().value("appearance/theme", "system").toString();
        const auto restoreTheme = qScopeGuard([&] { pf::ui::applyTheme(initialTheme); });
        pf::ui::applyTheme(theme);
        pf::ui::Window w;
        QVERIFY(showWithSidebar(w));
        resizeFixture(w, {1040, 660});
        auto* file = w.findChild<QToolButton*>("fileMenuButton");
        auto* collapse = w.findChild<QToolButton*>("sidebarToggle");
        auto* sidebar = w.findChild<QWidget*>("navigationSidebar");
        auto* divider = w.findChild<QWidget*>("navigationSeparator");
        QVERIFY(collapse && file && file->menu() && sidebar && divider);
        const auto bounds = [sidebar](QWidget* item) { return QRect(item->mapTo(sidebar, QPoint()), item->size()); };
        const auto full = bounds(collapse);
        QCOMPARE(full.left(), pf::ui::SidebarIconInset);
        const auto headerControls = full.united(bounds(file));
        QCOMPARE(headerControls.top(), 4);
        QCOMPARE(bounds(divider).top() - headerControls.bottom() - 1, 4);
        const int fileGap = bounds(file).left() - full.right() - 1;
        const int rightGap = sidebar->width() - 2 - bounds(file).right();
        QVERIFY(fileGap >= 4);
        QCOMPARE(fileGap, rightGap);
        QVERIFY(bounds(file).width() > file->sizeHint().width());
        QVERIFY(std::abs(full.center().y() - bounds(file).center().y()) <= 1);
        const int headerHeight = bounds(divider).top() + 1;
        const auto saveHeader = [&](const QString& name)
        {
            QTest::mouseMove(w.windowHandle(), QPoint(w.width() - 12, 12));
            if (!output.isEmpty())
                QVERIFY(sidebar->grab(QRect(0, 0, sidebar->width(), headerHeight)).save(
                    QDir(output).filePath("sidebar-header-" + name + "-" + theme + ".png")));
        };
        const auto inkBounds = [](const QImage& image)
        {
            const auto background = qGray(image.pixel(1, 1));
            QRect ink;
            for (int y = 1; y < image.height() - 1; ++y)
                for (int x = 1; x < image.width() - 1; ++x)
                    if (std::abs(qGray(image.pixel(x, y)) - background) > 40)
                        ink |= QRect(x, y, 1, 1);
            return ink;
        };
        saveHeader("open");
        const auto toggleIcon = [&] { return sidebar->grab(bounds(collapse)).toImage(); };
        const auto openIcon = toggleIcon();
        const auto openInk = inkBounds(openIcon);
        const auto scale = openIcon.devicePixelRatio();
        QVERIFY(openInk.width() >= 16 * scale && openInk.height() >= 12 * scale);
        QVERIFY(std::abs(openInk.center().x() - openIcon.rect().center().x()) <= scale);
        QVERIFY(std::abs(openInk.center().y() - openIcon.rect().center().y()) <= scale);
        QVERIFY(collapse->toolTip().isEmpty());
        QCOMPARE(collapse->accessibleName(), QString("Свернуть панель"));
        QTest::mouseClick(collapse, Qt::LeftButton);
        QVERIFY(file->isVisible());
        QCOMPARE(bounds(collapse), full);
        QCOMPARE(bounds(file).top() - bounds(collapse).bottom() - 1, fileGap);
        QVERIFY(std::abs(bounds(file).center().x() - bounds(collapse).center().x()) <= 1);
        QVERIFY(bounds(file).width() >= file->sizeHint().width());
        QSignalSpy compactOpen(file->menu(), &QMenu::aboutToShow);
        connect(file->menu(), &QMenu::aboutToShow, file->menu(), [file]
        { QTimer::singleShot(0, file->menu(), &QMenu::close); }, Qt::SingleShotConnection);
        QTest::mouseClick(file, Qt::LeftButton);
        QCOMPARE(compactOpen.count(), 1);
        saveHeader("folded");
        const auto foldedIcon = toggleIcon();
        QCOMPARE(inkBounds(foldedIcon), openInk);
        QVERIFY(foldedIcon.copy(openInk) != openIcon.copy(openInk));
        QVERIFY(collapse->toolTip().isEmpty());
        QCOMPARE(collapse->accessibleName(), QString("Развернуть панель"));
        QTest::mouseClick(collapse, Qt::LeftButton);
        QVERIFY(file->isVisible());
        QCOMPARE(bounds(collapse), full);
        auto* menu = file->menu();
        const auto actions = menu->actions();
        QVERIFY(!actions.isEmpty());
        auto* quit = actions.constLast();
        QCOMPARE(quit->text(), QStringLiteral("Выход"));
        for (const auto* keys : {"Ctrl+N", "Ctrl+O", "Ctrl+S", "Ctrl+Shift+S"})
        {
            const QKeySequence shortcut(QString::fromLatin1(keys), QKeySequence::PortableText);
            QVERIFY2(std::any_of(actions.cbegin(), actions.cend(),
                                 [&shortcut](const QAction* a) { return a->shortcuts().contains(shortcut); }), keys);
        }
        QSignalSpy opened(menu, &QMenu::aboutToShow);
        QSignalSpy triggered(menu, &QMenu::triggered);
        connect(menu, &QMenu::aboutToShow, menu, [&]
        {
            QTimer::singleShot(0, menu, [&]
            {
                const auto dismiss = qScopeGuard([menu] { menu->close(); });
                QTRY_VERIFY(menu->windowHandle() && menu->windowHandle()->isExposed());
                const auto frame = menu->frameGeometry();
                const auto anchor = file->mapToGlobal(QPoint(0, file->height()));
                QVERIFY(std::abs(frame.left() - anchor.x()) <= 2);
                QVERIFY(std::abs(frame.top() - anchor.y()) <= 2);
                QVERIFY(file->screen()->availableGeometry().contains(frame));
                QVERIFY(!menu->font().bold());
                if (opened.count() == 1)
                {
                    const QImage header = file->grab().toImage();
                    const QColor surface = pf::ui::selection();
                    const QRect inside = header.rect().adjusted(1, 1, -1, -1);
                    for (const QPoint corner : {inside.topLeft(), inside.topRight(),
                                                inside.bottomLeft(), inside.bottomRight()})
                        QCOMPARE(header.pixelColor(corner), surface);
                    const qreal scale = header.devicePixelRatio();
                    QRect letters;
                    for (int y = inside.top(); y <= inside.bottom(); ++y)
                        for (int x = inside.left(); x <= inside.right(); ++x)
                            if (std::abs(qGray(header.pixel(x, y)) - qGray(surface.rgb())) > 20)
                                letters |= QRect(x, y, 1, 1);
                    QVERIFY(!letters.isEmpty());
                    QVERIFY(std::abs(letters.center().x() - header.rect().center().x()) <= 3 * scale);
                    QVERIFY(letters.width() <= (file->fontMetrics().horizontalAdvance(file->text()) + 2) * scale);
                    if (!output.isEmpty())
                    {
                        const QRect popup(w.mapFromGlobal(menu->mapToGlobal(QPoint())), menu->size());
                        const QRect button(file->mapTo(&w, QPoint()), file->size());
                        const auto crop = button.united(popup).adjusted(-6, -4, 8, 6).intersected(w.rect());
                        auto context = w.grab(crop);
                        {
                            QPainter painter(&context);
                            painter.drawPixmap(popup.topLeft() - crop.topLeft(), menu->grab());
                        }
                        QDir().mkpath(output);
                        QVERIFY(context.save(QDir(output).filePath("file-menu-" + theme + ".png")));
                    }
                    QTest::keyClick(menu, Qt::Key_Escape);
                }
                else
                {
                    for (qsizetype i = 0; i < actions.size() && menu->activeAction() != quit; ++i)
                        QTest::keyClick(menu, Qt::Key_Down);
                    QCOMPARE(menu->activeAction(), quit);
                    QTest::keyClick(menu, Qt::Key_Return);
                }
                QTRY_VERIFY(!menu->isVisible());
            });
        });
        QTest::mouseMove(w.windowHandle(), file->mapTo(&w, file->rect().center()));
        QTest::mouseClick(file, Qt::LeftButton, Qt::NoModifier, QPoint(2, file->height() / 2));
        QTRY_COMPARE(opened.count(), 1);
        QTRY_VERIFY(!menu->isVisible());
        QCOMPARE(triggered.count(), 0);
        QVERIFY(w.isVisible());
        QTest::mouseClick(file, Qt::LeftButton, Qt::NoModifier, QPoint(file->width() - 3, file->height() / 2));
        QTRY_COMPARE(opened.count(), 2);
        QTRY_COMPARE(triggered.count(), 1);
        QCOMPARE(triggered.first().first().value<QAction*>(), quit);
        QTRY_VERIFY(!w.isVisible());
    }
    void groupedTechnologyParameters()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(1);
        const auto row = [&w](const QString& key) { return w.findChild<pf::ui::ParameterRow*>("row_" + key); };
        const auto editorVisible = [&w, row](const QString& key)
        {
            auto pages = w.process->findChild<QStackedWidget*>("processParameters");
            auto scroll = qobject_cast<QScrollArea*>(pages->currentWidget());
            if (!scroll)
                scroll = pages->currentWidget()->findChild<QScrollArea*>();
            auto editor = row(key)->input;
            return scroll->viewport()->rect().contains(
                QRect(editor->mapTo(scroll->viewport(), QPoint()), editor->size()));
        };
        for (const auto& theme : {QString("light"), QString("dark")})
        {
            pf::ui::applyTheme(theme);
            w.selectMachiningSection(1);
            for (const auto& key : {"stockDiameter", "stockBore", "blankLength", "blankOverhang", "trimAllowance",
                                    "frontFacingAllowance"})
                QVERIFY(row(key)->isVisible());
            QVERIFY(!row("cutoffWidth")->isVisible());
            QVERIFY(!row("gripLength"));
            QVERIFY(!row("chuckClearance"));
            row("blankLength")->setFocus();
            QTest::keyClicks(row("blankLength")->input, "180");
            QTest::keyClick(w.windowHandle(), Qt::Key_Return);
            QTRY_VERIFY(w.isReady());
            QCOMPARE(w.parameters().n("blankLength"), 180.);
            QTest::mouseClick(row("blankOverhang")->input, Qt::LeftButton);
            QVERIFY(editorVisible("blankOverhang"));
            auto fixture = w.process->findChild<QWidget*>("fixtureParameters");
            QVERIFY(fixture && !fixture->isVisible());
            screenshot(w, "preparation-groups-" + theme);

            w.selectMachiningSection(3);
            QVERIFY(row("rpmMax")->isVisible());
            QVERIFY(row("clearanceX")->isVisible());
            QVERIFY(row("clearanceZ")->isVisible());
            QTest::mouseClick(row("clearanceX")->input, Qt::LeftButton);
            QVERIFY(editorVisible("clearanceX"));
            screenshot(w, "regime-groups-" + theme);
        }
        pf::ui::applyTheme("light");
    }
    void dimensionEditorsFollowMouseSelection()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        auto* panel = w.part->dimensionPanel();
        showDimensions(w);
        QVERIFY(panel && panel->rows().size() > 1);
        for (auto* row : {panel->rows().first(), panel->rows().last()})
        {
            panel->focusRow(row);
            QTest::mouseClick(row->dimensionValue, Qt::LeftButton);
            auto* pane = panel->editor();
            QVERIFY(pane && pane->isVisible());
            QCOMPARE(panel->editingRow(), row);
            QTest::mouseClick(pane->nominal, Qt::LeftButton);
            QTest::keyClick(pane->nominal, Qt::Key_Up);
            QTest::keyClick(pane->nominal, Qt::Key_Left);
            QCOMPARE(QApplication::focusWidget(), pane->nominal);
            QTest::mouseClick(pane->toleranceToggle, Qt::LeftButton);
            QTest::mouseClick(pane->upper, Qt::LeftButton);
            QCOMPARE(QApplication::focusWidget(), pane->upper);
            QTest::keyClick(pane->upper, Qt::Key_Escape);
            QVERIFY(panel->editor() && !pane->upper->isVisible());
        }
    }
    void windowLayout()
    {
        pf::ui::Window w;
        QVERIFY(showWithSidebar(w));
        QVERIFY2(w.screen()->availableGeometry().contains(w.frameGeometry()),
                 qPrintable(QDebug::toString(w.frameGeometry()) + " on " +
                            QDebug::toString(w.screen()->availableGeometry())));
        const auto available = w.screen()->availableGeometry().size();
        const QSize minimum = w.minimumSize();
        w.resize(420, 300);
        QCOMPARE(w.size(), minimum);
        const auto frame = w.frameGeometry().size();
        if (available.width() >= 1280)
            QVERIFY(frame.width() < available.width() / 2);
        QVERIFY(frame.height() <= available.height());
        QCOMPARE(frame.height(), std::min(available.height(), std::max(522, frame.width() * 9 / 16)));
        QVERIFY(frame.width() >= std::min(1280, available.width() / 2) - 40 || frame.height() + 9 > available.height());
        QVERIFY(w.part->canvas->width() >= minimum.width() / 2);
        QTRY_VERIFY(w.isReady());
        screenshot(w, "minimum-window-sleeve");
#ifdef Q_OS_WIN
        QVERIFY(!w.windowFlags().testFlag(Qt::ExpandedClientAreaHint));
        QVERIFY(!w.windowFlags().testFlag(Qt::FramelessWindowHint));
        QVERIFY(w.frameGeometry().height() > w.geometry().height());
        const auto hwnd = reinterpret_cast<HWND>(w.winId());
        MINMAXINFO limits{};
        SendMessageW(hwnd, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&limits));
        if (available.width() >= 1280)
            QVERIFY(limits.ptMinTrackSize.x <= qRound(available.width() * w.devicePixelRatioF() / 2));
        for (const int edge : {WMSZ_TOP, WMSZ_BOTTOM, WMSZ_BOTTOMRIGHT})
        {
            RECT r{0, 0, 1280, 504};
            SendMessageW(hwnd, WM_SIZING, edge, reinterpret_cast<LPARAM>(&r));
            QCOMPARE(r.bottom - r.top, qRound(std::min(720., std::min(720, available.height()) * w.devicePixelRatioF())));
            QCOMPARE(edge == WMSZ_TOP ? r.bottom : r.top, edge == WMSZ_TOP ? 504 : 0);
        }
        const auto footer = w.exportButton->mapTo(&w, QPoint());
        QVERIFY(footer.x() > w.width() / 2);
        QCOMPARE(w.part->height() + pf::ui::SidebarBandHeight, w.centralWidget()->height());
#endif
        for (int page = 0; page < 3; ++page)
        {
            if (page == 1)
                w.selectMachiningSection(1);
            else
                w.selectPage(page == 2 ? 1 : 0);
            w.showNormal();
            w.resize(w.minimumSize());
            QTest::qWait(60);
            QVector<QWidget*> controls = {w.pageButtons[0], w.pageButtons[1], w.pageButtons[2], w.pageButtons[3],
                                          w.controller, w.exportButton, w.findChild<QToolButton*>("fileMenuButton")};
            auto* valueButton = w.part->rows().front()->dimensionValue;
            auto* flat = w.part->findChild<QToolButton*>("view2D");
            auto* solid = w.part->findChild<QToolButton*>("view3D");
            auto* listPanel = w.part->dimensionPanel();
            QVERIFY(listPanel);
            if (page == 0)
                controls += {valueButton, flat, solid};
            else if (page == 1)
                controls += {w.process->resetStock, w.findChild<pf::ui::NumericEdit*>("parameter_stockDiameter")};
            else
                controls.append(w.inspection->findChild<QToolButton*>("fitTrajectory"));
            QVector<QSize> sizes;
            QVector<QFont> fonts;
            const auto checkSeparation = [&]
            {
                QVector<QRect> occupied;
                for (const auto* widget : controls)
                {
                    if (!widget->isVisible())
                        continue;
                    const QRect bounds(widget->mapTo(&w, QPoint()), widget->size());
                    for (const auto& other : occupied)
                        QVERIFY2(!bounds.intersects(other), qPrintable(widget->objectName()));
                    occupied.append(bounds);
                }
            };
            for (auto widget : controls)
            {
                QVERIFY(widget);
                sizes.append(widget->size());
                fonts.append(widget->font());
            }
            checkSeparation();
            const int normalListWidth = listPanel->width();
            const auto normalCanvas = w.part->canvas->size();
            auto* toggle = w.findChild<QToolButton*>("sidebarToggle");
            QVERIFY(toggle);
            const bool narrow = toggle->isChecked();
            screenshot(w, QString("layout-%1-normal").arg(page));
            w.showMaximized();
            QTRY_VERIFY(w.isMaximized());
            QTRY_VERIFY(!toggle->isChecked());
            QTest::qWait(80);
            for (qsizetype i = 0; i < controls.size(); ++i)
            {
                auto* widget = controls[i];
                const bool compactValue = widget == valueButton && sizes[i].width() < widget->sizeHint().width() &&
                                          normalListWidth < pf::ui::DimensionPanel::ListWidth &&
                                          listPanel->width() > normalListWidth;
                const bool compactMode =
                    (widget == flat || widget == solid) && sizes[i].width() < widget->sizeHint().width();
                if (compactValue || compactMode)
                {
                    QCOMPARE(widget->height(), sizes[i].height());
                    QVERIFY(widget->width() >= sizes[i].width());
                    if (compactValue)
                        QCOMPARE(widget->width(), widget->sizeHint().width());
                    else
                        QVERIFY(widget->width() <= widget->sizeHint().width());
                }
                else if (narrow && (w.pageButtons.contains(qobject_cast<QToolButton*>(widget)) ||
                                    widget->objectName() == "fileMenuButton"))
                    QVERIFY(widget->width() >= pf::ui::SidebarControlSize);
                else if (widget->property("navHeading").toBool())
                {
                    QCOMPARE(widget->width(), sizes[i].width());
                    QVERIFY(widget->height() >= sizes[i].height());
                }
                else
                    QVERIFY2(widget->size() == sizes[i], qPrintable(widget->objectName()));
                QCOMPARE(widget->font(), fonts[i]);
            }
            checkSeparation();
            if (page == 0)
            {
                auto canvas = w.part->canvas;
                QVERIFY(canvas->width() >= normalCanvas.width());
                const int withParameters = canvas->width();
                auto collapse = w.findChild<QToolButton*>("sidebarToggle");
                QVERIFY(collapse);
                QTest::mouseClick(collapse, Qt::LeftButton);
                QTRY_VERIFY(canvas->width() > withParameters);
                QTest::mouseClick(collapse, Qt::LeftButton);
                QTRY_COMPARE(canvas->width(), withParameters);
            }
            screenshot(w, QString("layout-%1-maximized").arg(page));
        }
    }
    void panelResizing()
    {
        QTemporaryDir dir;
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/three-land-shaft.step")));
        prepareImported(w, dir.filePath("Вал.pfpart"));
        for (const auto& theme : {QString("light"), QString("dark")})
        {
            pf::ui::applyTheme(theme);
            int checked = 0;
            for (int page = 0; page < 4; ++page)
            {
                if (page == 1)
                    w.selectMachiningSection(1);
                else if (page == 3)
                    w.selectDocumentationSection(0);
                else if (page == 2)
                    w.selectPage(1);
                else
                    w.selectPage(0);
                QApplication::processEvents();
                for (auto split : w.findChildren<QSplitter*>())
                {
                    if (!split->isVisible())
                        continue;
                    if (split->objectName() == "cardWorkspace")
                    {
                        QCOMPARE(page, 3);
                        QVERIFY(!split->widget(1)->isVisible() && !split->handle(1)->isVisible());
                        continue; // Only the card is open. A drawing adds the second pane.
                    }
                    auto handle = split->handle(1);
                    QVERIFY(!split->widget(0)->isHidden());
                    QVERIFY(handle && handle->isVisible());
                    const bool verticalLine = split->orientation() == Qt::Horizontal;
                    const auto center = handle->contentsRect().center();
                    const auto edge = verticalLine ? QPoint(4, 0) : QPoint(0, 4);
                    const auto start = handle->mapTo(&w, center + edge);
                    QVERIFY(split->handleWidth() >= 9);
                    QVERIFY(handle->rect().contains(handle->mapFrom(&w, start)));
                    QVERIFY(handle->rect().contains(center - edge));
                    const auto capture = QRect(handle->mapTo(&w, center) - QPoint(32, 32), QSize(64, 64));
                    QTest::mouseMove(w.windowHandle(), QPoint(30, 20));
                    if (!output.isEmpty())
                        QVERIFY(w.grab(capture).save(
                            QDir(output).filePath(QString("resize-%1-%2-rest.png").arg(theme).arg(checked))));
                    QTest::mouseMove(w.windowHandle(), start);
                    if (!output.isEmpty())
                        QVERIFY(w.grab(capture).save(
                            QDir(output).filePath(QString("resize-%1-%2-hover.png").arg(theme).arg(checked))));
                    const auto before = split->sizes();
                    int minimum = 0, maximum = 0;
                    split->getRange(1, &minimum, &maximum);
                    const int home = qBound(minimum, static_cast<pf::ui::Splitter*>(split)->initialHandlePosition(), maximum);
                    const int offset = maximum - home >= home - minimum ? std::min(16, maximum - home)
                                                                        : -std::min(16, home - minimum);
                    QVERIFY2(offset != 0, "The splitter needs room to resize at this window size.");
                    const auto axis = verticalLine ? QPoint(1, 0) : QPoint(0, 1);
                    const auto snap = start + axis * (home - before[0]);
                    const auto away = snap + axis * offset;
                    QTest::mousePress(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, start);
                    QTest::mouseMove(w.windowHandle(), away);
                    QTest::mouseRelease(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, away);
                    QTRY_VERIFY(split->sizes()[0] != home);
                    const auto moved = handle->mapTo(&w, center + edge);
                    const auto nearHome = snap + axis * (offset / 4);
                    QTest::mousePress(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, moved);
                    QTest::mouseMove(w.windowHandle(), nearHome);
                    QTRY_COMPARE(split->sizes()[0], home);
                    QTest::mouseMove(w.windowHandle(), away);
                    QTRY_VERIFY(split->sizes()[0] != home);
                    QTest::mouseMove(w.windowHandle(), nearHome);
                    QTest::mouseRelease(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, nearHome);
                    QCOMPARE(split->sizes()[0], home);
                    ++checked;
                }
            }
            QCOMPARE(checked, 3); // Tool panel and the two edges of the trajectory drawing.
            auto grip = w.findChild<pf::ui::ResizeGrip*>();
            QVERIFY(grip && grip->isVisible());
            auto* statusRow = w.findChild<QWidget*>("statusRow");
            QVERIFY(statusRow && statusRow->isVisible());
            const auto checkCorner = [&]
            {
                const auto buttonEnd = w.exportButton->mapTo(&w, w.exportButton->rect().bottomRight());
            const int gap = statusRow->mapTo(&w, statusRow->rect().bottomRight()).y() - buttonEnd.y();
            QVERIFY(buttonEnd.x() > w.width() / 2);
            QVERIFY(gap > 0 && gap < 8);
            QVERIFY(buttonEnd.x() < grip->mapTo(&w, QPoint()).x());
                QCOMPARE(statusRow->mapTo(&w, statusRow->rect().bottomRight()).y(), w.rect().bottom());
                if (grip->isVisible())
                    QTRY_COMPARE(grip->mapTo(&w, grip->rect().bottomRight()), w.rect().bottomRight());
            };
            checkCorner();
            if (!output.isEmpty())
            {
                QVERIFY(grip->grab().save(QDir(output).filePath("resize-corner-" + theme + ".png")));
                QVERIFY(w.grab(QRect(w.width() - 160, w.height() - 64, 160, 64))
                            .save(QDir(output).filePath("resize-corner-context-" + theme + ".png")));
            }
            const auto originalSize = w.size();
            w.resize(originalSize + QSize(-40, -30));
            QApplication::processEvents();
            checkCorner();
            w.showMaximized();
            QTRY_VERIFY(!grip->isVisible());
            checkCorner();
            w.showNormal();
            QTRY_VERIFY(grip->isVisible());
            checkCorner();
            w.showFullScreen();
            QTRY_VERIFY(!grip->isVisible());
            checkCorner();
            w.showNormal();
            QTRY_VERIFY(grip->isVisible());
            checkCorner();
            if (!output.isEmpty())
                QVERIFY(w.grab(QRect(w.width() - 305, w.height() - 68, 305, 68))
                            .save(QDir(output).filePath("restored-footer-" + theme + ".png")));
        }
        pf::ui::applyTheme("light");
    }
    void centeredPartAndSectionReset()
    {
        pf::ui::Window w;
        QVERIFY(showWithSidebar(w));
        QTRY_VERIFY(w.isReady());
        const auto center = [&]
        {
            auto canvas = w.part->canvas;
            canvas->repaint();
            return std::abs(canvas->projectPoint(-w.parameters().n("length") / 2, 0).x() - canvas->width() / 2.) < .01;
        };
        QVERIFY(center());
        auto collapse = w.findChild<QToolButton*>("sidebarToggle");
        QVERIFY(collapse);
        const int expanded = w.part->canvas->width();
        QTest::mouseClick(collapse, Qt::LeftButton);
        QTRY_VERIFY(w.part->canvas->width() > expanded);
        QVERIFY(center());
        auto* hide = w.part->dimensionPanel()->findChild<QToolButton*>("hideDimensions");
        QVERIFY(hide && hide->isVisible());
        hide->click();
        QTRY_VERIFY(!w.part->dimensionPanel()->isVisible());
        QApplication::processEvents();
        const int beforeEditing = w.part->canvas->width();
        w.part->openDimension("length");
        QVERIFY(w.part->dimensionPane());
        QVERIFY(w.part->dimensionPanel()->isVisible());
        QTRY_VERIFY(w.part->canvas->width() < beforeEditing);
        const int editingWidth = w.part->canvas->width();
        QTRY_VERIFY(center());
        w.part->closeDimension();
        QTRY_COMPARE(w.part->canvas->width(), editingWidth);
        w.editValue("length", "200");
        QVERIFY(!w.isReady());
        QVERIFY2(center(), qPrintable(QString("length=%1 width=%2 front=%3 center=%4 edge=%5")
                                          .arg(w.parameters().n("length"))
                                          .arg(w.part->canvas->width())
                                          .arg(w.part->canvas->projectPoint(0, 0).x())
                                          .arg(w.part->canvas->projectPoint(-w.parameters().n("length") / 2, 0).x())
                                          .arg(w.part->canvas->edgePoint("length").x())));
        w.selectMachiningSection(2);
        auto tools = w.findChild<pf::ui::ChoiceList*>("boringTools");
        QVERIFY(tools);
        chooseFromList(tools, tools->findData("custom"));
        w.editValue("boringOverhang", "210");
        QTRY_VERIFY(w.isReady());
        w.process->setupChoice->setCurrentIndex(1);
        w.process->focusField("boringOverhang");
        QCOMPARE(w.process->setupChoice->currentIndex(), 0);
        QVERIFY(w.findChild<pf::ui::NumericEdit*>("parameter_boringOverhang")->hasFocus());
        screenshot(w, "tool-selection-custom");
        for (auto area : w.process->findChildren<QScrollArea*>())
            if (area->isVisible())
                QVERIFY(area->horizontalScrollBar()->maximum() == 0);
        pf::ui::applyTheme("dark");
        screenshot(w, "tool-selection-custom-dark");
        pf::ui::applyTheme("light");
        w.editValue("trimAllowance", "4");
        w.editValue("frontFacingAllowance", "5");
        w.editValue("gripLength", "30");
        w.editValue("feedRough", "0.25");
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(1);
        QTest::mouseClick(w.process->resetStock, Qt::LeftButton);
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().n("trimAllowance"), 2.);
        QCOMPARE(w.parameters().n("frontFacingAllowance"), 2.);
        QCOMPARE(w.parameters().n("gripLength"), 30.);
        QCOMPARE(w.parameters().n("feedRough"), .25);
        QVERIFY(w.parameters().b("autoStock"));
        w.selectDocumentationSection(2);
        auto material = w.findChild<pf::ui::ParameterRow*>("row_material");
        material->choices->showPopup();
        QTRY_VERIFY(material->choices->view()->isVisible());
        QTest::keyClick(material->choices->view(), Qt::Key_Escape);
        auto value = w.findChild<pf::ui::NumericEdit*>("parameter_partName");
        value->setFocus();
        QVERIFY(value->replacementArmed());
        QTest::keyClick(value, Qt::Key_Left);
        QCOMPARE(QApplication::focusWidget(), value);
        QVERIFY(!value->hasSelectedText());
    }
    void toleranceRecalculation()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        QTest::mouseClick(w.process->resetStock, Qt::LeftButton);
        QTRY_VERIFY(w.isReady());
        w.part->openDimension("flangeDiameter");
        QApplication::processEvents();
        const auto before = w.part->canvas->geometry();
        auto pane = w.part->dimensionPane();
        QVERIFY(pane);
        QVERIFY(pane->nominal->width() <= 100 && pane->upper->width() <= 100);
        chooseStandard(pane, "h7");
        w.editValue("flangeDiameter", "130");
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().n("flangeLowerDeviation"), -.040);
        w.editValue("flangeDiameter", "200");
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().n("flangeLowerDeviation"), -.046);
        QCOMPARE(w.parameters().s("flangeTolerance"), QString("h7"));
        QCOMPARE(w.part->canvas->geometry(), before);
        screenshot(w, "03-tolerance-light");
        w.editValue("flangeLowerDeviation", "0");
        w.editValue("flangeUpperDeviation", "0");
        QTRY_VERIFY(w.isReady());
        QVERIFY(w.parameters().s("flangeTolerance").isEmpty());
        w.part->canvas->repaint();
        const auto plainWidth = w.part->canvas->dimensionBounds("flangeDiameter").width();
        auto* tolerances = w.part->findChild<QAction*>("drawingTolerances");
        tolerances->setChecked(false);
        w.part->canvas->repaint();
        QCOMPARE(w.part->canvas->dimensionBounds("flangeDiameter").width(), plainWidth);
    }
    void ncManagerSizing()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w, true, TestLayout::Wide));
        QTRY_VERIFY(w.isReady());
        w.resize(w.minimumSize());
        QTest::mouseClick(w.pageButtons[2], Qt::LeftButton);
        auto* view = w.inspection;
        auto* tree = view->manager;
        const auto original = *w.currentProject();
        QTRY_VERIFY(tree->isVisible() && view->code->isVisible());
        QString phase = QStringLiteral("initial minimum");
        const auto verifyAutomatic = [&]
        {
            QTRY_COMPARE(tree->height(), view->code->height());
            QTRY_COMPARE(view->trajectory->height(), view->code->height());
            QCOMPARE(tree->horizontalScrollBar()->maximum(), 0);
            QVERIFY(tree->width() >= tree->minimumWidth());
            QVERIFY(view->code->width() >= view->code->minimumWidth());
            QTRY_VERIFY(tree->width() <= tree->overviewWidth());
            QVERIFY(tree->overviewWidth() <= tree->fontMetrics().horizontalAdvance("010.03   Передний торец — черновая") +
                                             74 + 4 * tree->fontMetrics().height());
            QVERIFY(view->code->width() <= view->code->fontMetrics().horizontalAdvance("N12345 G1 X123.456 Z-123.456 F0.1234") + 38);
            QTRY_VERIFY2(view->trajectory->width() >= (view->width() >= 770 ? .37 * view->width() : 180),
                         qPrintable(QString("Inspection %1: workspace %2; path %3, tree %4, code %5")
                             .arg(phase).arg(view->width()).arg(view->trajectory->width()).arg(tree->width()).arg(view->code->width())));
            const auto paneBounds = [view](QWidget* pane) { return QRect(pane->mapTo(view, QPoint()), pane->size()); };
            QVERIFY(paneBounds(tree).right() < paneBounds(view->trajectory).left());
            QVERIFY(paneBounds(view->trajectory).right() < paneBounds(view->code).left());
            QVERIFY(view->rect().contains(paneBounds(view->code)));
            QVERIFY(view->trajectory->height() >= 180);
            QVERIFY(view->code->height() >= 220);
            auto canvas = view->trajectory;
            canvas->grab();
            const auto& program = original.programs[view->setupIndex()];
            const auto visible = QRectF(canvas->rect()).adjusted(1, 1, -1, -1);
            for (const auto& move : program.verification.moves)
            {
                const auto point = canvas->projectPoint(move.z, move.x / 2);
                QVERIFY2(visible.contains(point), qPrintable(QString("%1 N%2 X%3 Z%4 -> (%5,%6) on %7x%8, manager %9")
                    .arg(program.setupId).arg(move.line).arg(move.x).arg(move.z).arg(point.x()).arg(point.y())
                    .arg(canvas->width()).arg(canvas->height()).arg(tree->height())));
            }
            QVERIFY(visible.contains(canvas->projectPoint(program.setup.jawsFrontZ, program.setup.gripDiameter / 2 + 15)));
        };
        QApplication::processEvents();
        const int small = view->trajectory->width();
        const int available = view->width();
        verifyAutomatic();
        w.showMaximized();
        QTRY_VERIFY(w.isMaximized());
        QTRY_VERIFY(view->width() > available);
        // The wide layout gives extra width predominantly to the canvas
        // after the code and tree have reached their intended widths.
        // A smaller effective desktop must still open all three panes,
        // keep the full path onscreen and never shrink the drawing on growth.
        if (view->width() >= 1080)
            QTRY_VERIFY(view->trajectory->width() >= small + (view->width() - available) * .55);
        else
            QTRY_VERIFY(view->trajectory->width() >= small);
        phase = QStringLiteral("maximized");
        verifyAutomatic();
        screenshot(w, "nc-manager-maximized");
        w.showNormal();
        QTRY_VERIFY(!w.isMaximized());
        QTRY_COMPARE(view->trajectory->width(), small);
        phase = QStringLiteral("restored");
        verifyAutomatic();
        auto longRoute = original;
        auto& rows = longRoute.programs[0].transitions;
        while (rows.size() < 45)
        {
            auto step = rows.first();
            step.id = "010." + QString::number(rows.size() + 1);
            step.title += " — контроль длины поверхности после переворота";
            rows.append(step);
        }
        view->setProject(longRoute);
        QTRY_VERIFY(tree->verticalScrollBar()->maximum() > 0);
        const int last = int(rows.size()) - 1;
        clickBranch(view, 0, last);
        QCOMPARE(view->selectedTransitions(), QSet<QString>{rows.last().id});
        auto* selectedItem = tree->topLevelItem(0)->child(last);
        const auto room = w.screen()->availableGeometry().size() - QSize(50, 90);
        const auto wide = QSize(1500, 780).boundedTo(room).expandedTo(w.minimumSize());
        QVERIFY(wide.width() > w.minimumWidth());
        for (auto size : {wide, w.minimumSize()})
        {
            w.resize(size);
            QApplication::processEvents();
            QTRY_VERIFY(tree->viewport()->rect().contains(tree->visualItemRect(selectedItem).center()));
            QCOMPARE(tree->currentItem(), selectedItem);
            QCOMPARE(tree->horizontalScrollBar()->maximum(), 0);
        }
        view->setProject(original);
        clickBranch(view, 1);
        phase = QStringLiteral("second setup");
        verifyAutomatic();
        QVERIFY(view->selectedTransitions().isEmpty());
        QVERIFY(view->code->extraSelections().isEmpty());
    }
    void multiSelection()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        w.selectPage(1);
        auto view = w.inspection;
        const auto steps = w.currentProject()->programs.first().transitions;
        clickBranch(view, 0, 0);
        clickBranch(view, 0, 2, Qt::ControlModifier);
        QCOMPARE(view->selectedTransitions().size(), 2);
        QVERIFY(view->selectedTransitions().contains("010.01"));
        QVERIFY(view->selectedTransitions().contains("010.03"));
        const int expected = steps[0].blocks.size() + steps[2].blocks.size();
        QCOMPARE(view->code->extraSelections().size(), expected);
        const auto selected = view->selectedTransitions();
        w.setController("sinumerik840dsl");
        QTRY_VERIFY(w.isReady());
        QCOMPARE(view->selectedTransitions(), selected);
        view->code->setFocus();
        QTest::keyClick(view->code, Qt::Key_A, Qt::ControlModifier);
        QCOMPARE(view->code->textCursor().selectedText().size(), view->code->toPlainText().size());
        view->code->moveCursor(QTextCursor::Start);
        screenshot(w, "04-multiselection-light");
        view->setSetup(1);
        QCOMPARE(view->manager->topLevelItem(1)->childCount(), 2);
        QApplication::processEvents();
        QVERIFY(view->trajectory->isVisible());
        QVERIFY(view->trajectory->height() >= 180);
        QVERIFY(view->code->height() >= 220);
        QCOMPARE(view->manager->height(), view->trajectory->height());
        QCOMPARE(view->code->height(), view->trajectory->height());
        screenshot(w, "05-second-setup-light");
    }
    void ncCodeRangeAndFrame()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto result = pf::generate(pf::importStep(root.filePath("Модели/Расточка/Полый вал 118 с внутренней дугой R25.step")));
        QVERIFY(result.ok());
        const auto previous = QSettings().value("appearance/theme", "system").toString();
        const auto restore = qScopeGuard([&] { pf::ui::applyTheme(previous); });
        for (const auto* theme : {"dark", "light"})
        {
            pf::ui::applyTheme(theme);
            pf::ui::InspectionView view;
            view.resize(1050, 620);
            view.setProject(*result.project);
            view.show();
            auto* code = view.code;
            auto* bar = code->verticalScrollBar();
            QTRY_VERIFY(bar->isVisible() && bar->maximum() > 0);
            const auto& program = result.project->programs.first();
            const auto& steps = program.transitions;
            QVERIFY(!steps.isEmpty());
            const auto& step = *std::ranges::max_element(steps, {}, [](const auto& t) { return t.blocks.size(); });
            QVERIFY(step.blocks.size() > 8);
            const int frame = step.blocks.at(step.blocks.size() / 2);
            view.selectSurface(program.setupId, step.surface, frame);
            const auto row = code->textCursor().blockNumber();
            QCOMPARE(view.selectedTransitions(), QSet<QString>{step.id});
            const auto pixels = [&] { return bar->grab().toImage(); };
            const auto dpr = bar->devicePixelRatioF();
            const int rows = code->document()->findBlock(code->document()->characterCount() - 2).blockNumber() + 1;
            const auto accent = pf::ui::accentColor();
            QCOMPARE(bar->width(), 12);
            QCOMPARE(code->width() - code->viewport()->width(), bar->width());
            const int editorWidth = code->viewport()->width();
            const int position = bar->value();
            const auto visible = pixels();
            screenshot(*code, QString("code-marks-") + theme);
            bar->setValue(0);
            const auto below = pixels();
            screenshot(*code, QString("code-frame-below-") + theme);
            bar->setValue(bar->maximum());
            const auto above = pixels();
            view.clearSelection();
            bar->setValue(position);
            QCOMPARE(pixels(), visible);
            bar->setValue(0);
            const auto top = pixels();
            bar->setValue(bar->maximum());
            const auto bottom = pixels();
            QVERIFY(top != bottom);

            // A hidden selection adds only one solid square in the free
            // part of the track. Every pixel of the thumb must stay intact.
            const auto checkSquare = [&](const QImage& marked, const QImage& clear, int line, bool active) {
                QCOMPARE(marked.size(), clear.size());
                const auto background = clear.pixelColor(0, 0);
                QRect square;
                int count = 0;
                for (int y = 0; y < marked.height(); ++y)
                    for (int x = 0; x < marked.width(); ++x)
                        if (marked.pixel(x, y) != clear.pixel(x, y))
                        {
                            QCOMPARE(clear.pixelColor(x, y), background);
                            square |= QRect(x, y, 1, 1);
                            ++count;
                        }
                QCOMPARE(count, square.width() * square.height());
                QVERIFY(std::abs(square.width() - 6 * dpr) <= 1 && std::abs(square.height() - 6 * dpr) <= 1);
                const int y = int((line + .5) * marked.height() / rows);
                QVERIFY(square.contains(marked.width() / 2, y));
                const auto color = marked.pixelColor(square.center());
                if (active)
                    QCOMPARE(color, accent);
                else
                {
                    QVERIFY(color.red() == color.green() && color.red() == color.blue());
                    QVERIFY(std::abs(color.lightness() - background.lightness()) >= 50);
                }
                for (int j = square.top(); j <= square.bottom(); ++j)
                    for (int i = square.left(); i <= square.right(); ++i)
                        QCOMPARE(marked.pixelColor(i, j), color);
            };
            checkSquare(below, top, row, true);
            checkSquare(above, bottom, row, true);

            const auto select = [&](int from, int to) {
                auto cursor = code->textCursor();
                cursor.setPosition(code->document()->findBlockByNumber(from).position());
                cursor.setPosition(code->document()->findBlockByNumber(to).position(), QTextCursor::KeepAnchor);
                code->setTextCursor(cursor);
            };
            select(5, 20);
            QVERIFY(code->textCursor().hasSelection());
            bar->setValue(0);
            QCOMPARE(pixels(), top);
            screenshot(*code, QString("code-selection-") + theme);
            bar->setValue(bar->maximum());
            const auto manual = pixels();
            checkSquare(manual, bottom, 12, false);
            screenshot(*code, QString("code-selection-above-") + theme);
            select(20, 5);
            bar->setValue(bar->maximum());
            QCOMPARE(pixels(), manual);

            // A partial selection has a separate navigation target for
            // each invisible fragment, independent of selection direction.
            view.clearSelection();
            const int start = rows / 2, end = start + bar->pageStep();
            QVERIFY(end < rows - 10);
            bar->setValue(start);
            const auto middle = pixels();
            const auto partial = [&](int from, int to) {
                select(from, to);
                bar->setValue(start);
                return pixels();
            };
            const int first = 5, last = rows - 10;
            const auto upperPart = partial(first, start + 2);
            const auto lowerPart = partial(end - 2, last);
            checkSquare(upperPart, middle, first + (start - first) / 2, false);
            checkSquare(lowerPart, middle, end + (last - end) / 2, false);
            QVERIFY(partial(start - 1, start + 2) != middle);
            QVERIFY(partial(end - 2, end + 1) != middle);
            QCOMPARE(partial(start, end), middle);
            const auto bothParts = partial(first, last);
            QCOMPARE(partial(last, first), bothParts);
            for (int y = 0; y < middle.height(); ++y)
                for (int x = 0; x < middle.width(); ++x)
                    QCOMPARE(bothParts.pixel(x, y), (upperPart.pixel(x, y) != middle.pixel(x, y)
                                                      ? upperPart : lowerPart).pixel(x, y));
            screenshot(*code, QString("code-selection-across-") + theme);
            code->selectAll();
            bar->setValue(0);
            QCOMPARE(pixels(), top);
            bar->setValue(bar->maximum());
            QCOMPARE(pixels(), bottom);
            for (const int line : {0, rows - 1})
            {
                auto cursor = QTextCursor(code->document()->findBlockByNumber(line));
                cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
                code->setTextCursor(cursor);
                bar->setValue(line ? 0 : bar->maximum());
                checkSquare(pixels(), line ? top : bottom, line, false);
            }
            view.clearSelection();
            bar->setValue(bar->maximum());
            QCOMPARE(pixels(), bottom);
            QCOMPARE(code->viewport()->width(), editorWidth);
        }
    }
    void ncMarkNavigation()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto result = pf::generate(pf::importStep(root.filePath("Модели/Расточка/Полый вал 118 с внутренней дугой R25.step")));
        QVERIFY(result.ok());
        pf::ui::InspectionView view;
        view.resize(1050, 620);
        view.setProject(*result.project);
        view.show();
        auto* code = view.code;
        auto* bar = code->verticalScrollBar();
        auto* across = code->horizontalScrollBar();
        QTRY_VERIFY(bar->isVisible() && bar->maximum() > 0 && across->maximum() > 0);
        const auto& program = result.project->programs.first();
        const auto& steps = program.transitions;
        QVERIFY(!steps.isEmpty());
        const auto& step = *std::ranges::max_element(steps, {}, [](const auto& t) { return t.blocks.size(); });
        QVERIFY(step.blocks.size() > 10);
        const int frame = step.blocks.at(step.blocks.size() / 2);
        view.selectSurface(program.setupId, step.surface, frame);
        const auto address = code->textCursor().position();
        const auto row = code->textCursor().blockNumber();
        const int rows = code->toPlainText().trimmed().count('\n') + 1;
        const auto point = [&](int line) { return QPoint(bar->width() / 2, int((line + .5) * bar->height() / rows)); };
        const auto hint = [&](int line) {
            const auto pos = point(line);
            QHelpEvent help(QEvent::ToolTip, pos, bar->mapToGlobal(pos));
            QCoreApplication::sendEvent(bar, &help);
            const auto text = QToolTip::text();
            QToolTip::hideText();
            return text;
        };
        bar->setValue(0);
        QVERIFY(bar->pageStep() < row);
        QCOMPARE(hint(row), QString("Текущий кадр N%1").arg(frame));
        const auto next = view.trajectory->adjacentBlock(true);
        QVERIFY(next > 0);
        across->setValue(across->maximum() / 2);
        const int left = across->value();
        QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, point(row));
        QVERIFY(std::abs(bar->value() + bar->pageStep() / 2 - row) <= 1);
        QCOMPARE(across->value(), left);
        QCOMPARE(code->textCursor().position(), address);
        QCOMPARE(view.selectedTransitions(), QSet<QString>{step.id});
        QCOMPARE(view.trajectory->adjacentBlock(true), next);
        QVERIFY(!hasAccent(bar->grab().toImage()));

        view.clearSelection();
        clickBranch(&view, 0, int(&step - steps.constData()));
        bar->setValue(0);
        QCOMPARE(hint(row), QString("Выбраны кадры N%1–N%2").arg(step.blocks.first()).arg(step.blocks.last()));
        const auto selection = code->textCursor().position();
        QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, point(row));
        QVERIFY(std::abs(bar->value() + bar->pageStep() / 2 - row) <= 1);
        QCOMPARE(view.selectedTransitions(), QSet<QString>{step.id});
        QCOMPARE(code->textCursor().position(), selection);

        auto cursor = code->textCursor();
        cursor.setPosition(code->document()->findBlockByNumber(5).position());
        cursor.setPosition(code->document()->findBlockByNumber(20).position(), QTextCursor::KeepAnchor);
        code->setTextCursor(cursor);
        bar->setValue(bar->maximum());
        QCOMPARE(hint(12), QString("Выделены строки 6–20"));
        QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, point(12));
        QVERIFY(bar->value() <= 9);
        QCOMPARE(code->textCursor().anchor(), cursor.anchor());
        QCOMPARE(code->textCursor().position(), cursor.position());

        // The text selection survives navigating to either clipped fragment.
        const int start = rows / 2, end = start + bar->pageStep();
        cursor.setPosition(code->document()->findBlockByNumber(rows - 10).position());
        cursor.setPosition(code->document()->findBlockByNumber(5).position(), QTextCursor::KeepAnchor);
        code->setTextCursor(cursor);
        for (const bool above : {false, true})
        {
            bar->setValue(start);
            const int first = above ? 5 : end, limit = above ? start : rows - 10;
            const int target = first + (limit - first) / 2;
            QCOMPARE(hint(target), QString("Выделены строки %1–%2").arg(first + 1).arg(limit));
            QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, point(target));
            QCOMPARE(bar->value(), target - bar->pageStep() / 2);
            QCOMPARE(code->textCursor().anchor(), cursor.anchor());
            QCOMPARE(code->textCursor().position(), cursor.position());
        }

        // The last command has no tool movement. Its frame still gets one
        // complete square, with no trailing gray mark for the final newline.
        view.clearSelection();
        const auto last = code->document()->findBlockByNumber(rows - 1);
        QVERIFY(last.text().endsWith(" M30"));
        code->setTextCursor(QTextCursor(last));
        QVERIFY(!hasAccent(bar->grab().toImage()));
        screenshot(*code, "code-last-command");
        bar->setValue(0);
        QCOMPARE(hint(rows - 1), QString("Текущий кадр ") + last.text().section(' ', 0, 0));
        const auto bottom = bar->grab().toImage();
        QCOMPARE(bottom.pixelColor(bottom.width() / 2, bottom.height() - 1), pf::ui::accentColor());
        QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, point(rows - 1));
        QCOMPARE(bar->value(), bar->maximum());
        QVERIFY(!hasAccent(bar->grab().toImage()));
    }
    void ncSelectionScrollMarks_data()
    {
        QTest::addColumn<QString>("setupId");
        QTest::newRow("010") << QString("010");
        QTest::newRow("020") << QString("020");
    }
    void ncSelectionScrollMarks()
    {
        QFETCH(QString, setupId);
        pf::ui::Window w;
        QVERIFY(showActive(w));
        if (setupId == "020")
        {
            const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
            const auto fixture = qEnvironmentVariable("PARAMFORGE_NAV_PART",
                                                       root.filePath("Модели/Расточка/Полый вал 118 с внутренней дугой R25.step"));
            QVERIFY(w.openProject(fixture));
        }
        QTRY_VERIFY(w.isReady());
        w.selectPage(1);
        auto* view = w.inspection;
        const int setup = view->setupIds().indexOf(setupId);
        QVERIFY(setup >= 0);
        view->setSetup(setup);
        auto* bar = view->code->verticalScrollBar();
        auto* across = view->code->horizontalScrollBar();
        QTRY_VERIFY(bar->isVisible() && bar->maximum() > 0);
        const auto& program = w.currentProject()->programs[view->setupIndex()];
        QCOMPARE(program.setupId, setupId);
        const int lastRow = setupId == "020" ? 3 : 2;
        QVERIFY(program.transitions.size() > lastRow);
        QCOMPARE(program.transitions[lastRow].id, setupId + (lastRow == 3 ? ".04" : ".03"));
        const auto midLine = [&](int row)
        {
            const auto& blocks = program.transitions[row].blocks;
            const int frame = blocks.value(blocks.size() / 2);
            for (const auto& move : program.verification.moves)
                if (move.line == frame)
                    return move.physicalLine - 1;
            return -1;
        };
        const int rows = view->code->toPlainText().trimmed().count('\n') + 1;
        const auto markedAt = [&](int block)
        {
            const auto image = bar->grab().toImage();
            const int y = int((block + .5) * image.height() / rows);
            const auto mark = image.pixelColor(image.width() / 2, y);
            return mark == (pf::ui::dark() ? QColor("#606060") : QColor("#b3b3b3"));
        };
        const int first = midLine(0), between = midLine(1), third = midLine(lastRow);
        QVERIFY(first >= 0 && between > first && third > between);
        view->clearSelection();
        QVERIFY(!markedAt(first));
        clickBranch(view, setup, 0);
        QCOMPARE(view->setupIndex(), setup);
        bar->setValue(bar->maximum());
        across->setValue(across->maximum() / 2);
        const int top = bar->value(), left = across->value(), cursor = view->code->textCursor().position();
        clickBranch(view, setup, lastRow, Qt::ControlModifier);
        QCOMPARE(view->setupIndex(), setup);
        QCOMPARE(view->selectedTransitions(), (QSet<QString>{program.transitions[0].id, program.transitions[lastRow].id}));
        QCOMPARE(bar->value(), top);
        QCOMPARE(across->value(), left);
        QCOMPARE(view->code->textCursor().position(), cursor);
        const auto count = view->code->extraSelections().size();
        QVERIFY(count > 0 && markedAt(first) && !markedAt(between));
        bar->setValue(third - bar->pageStep() / 2);
        QVERIFY(markedAt(first) && !markedAt(third) && !markedAt(between));

        view->code->setFocus();
        auto* fit = view->findChild<QToolButton*>("fitTrajectory");
        QVERIFY(fit);
        QTest::mouseClick(fit, Qt::LeftButton);
        w.resize(w.minimumSize());
        QApplication::processEvents();
        bar->setValue(first);
        QCOMPARE(view->manager->selectedItems().size(), 2);
        QCOMPARE(view->code->extraSelections().size(), count);
        QVERIFY(!markedAt(first) && markedAt(third) && !markedAt(between));
        bar->setValue(bar->minimum());
        QTest::mousePress(bar, Qt::LeftButton, Qt::NoModifier, {bar->width() / 2, 4});
        QVERIFY(bar->isSliderDown());
        QTest::mouseMove(bar, {bar->width() / 2, bar->height() / 2});
        QTest::mouseRelease(bar, Qt::LeftButton, Qt::NoModifier, {bar->width() / 2, bar->height() / 2});
        QVERIFY(!bar->isSliderDown() && bar->value() > bar->minimum());
        QCOMPARE(view->code->extraSelections().size(), count);
        // Keep both selected fragments off screen, one on either side of the thumb.
        bar->setValue((first + third - bar->pageStep()) / 2);
        QVERIFY(markedAt(first) && markedAt(third) && !markedAt(between));
        screenshot(w, setupId == "020" ? "nc-scroll-marks-020" : "nc-scroll-marks");
        QTest::keyClick(fit, Qt::Key_Escape);
        QVERIFY(view->code->extraSelections().isEmpty() && !markedAt(first) && !markedAt(third));
    }
    void gradeUpdatesAutomaticStockReadout()
    {
        pf::ui::Window w;
        auto p = pf::Parameters();
        p.set("autoStock", true);
        p.set("boreLowerDeviation", -2);
        p.set("boreUpperDeviation", -2);
        w.setParameters(p);
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        auto bore = w.process->findChild<pf::ui::NumericEdit*>("parameter_stockBore");
        QVERIFY(bore);
        QCOMPARE(bore->text(), QString("44"));
        w.part->openDimension("boreDiameter");
        chooseStandard(w.part->dimensionPane(), "H7");
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.currentProject()->parameters.n("stockBore"), 45.);
        w.selectMachiningSection(1);
        QCOMPARE(bore->text(), QString("45"));
    }
    void machiningNumbersReplaceOnClickAndIgnoreScrolling()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/stepped-sleeve.step")));
        w.resize(w.minimumSize());
        w.selectMachiningSection(1);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* stock = tech->findChild<QDoubleSpinBox*>("profile_stockDiameter");
        auto* allowance = tech->findChild<QToolButton*>("allowanceGroup");
        auto* motion = tech->findChild<QToolButton*>("motionGroup");
        auto* rpm = tech->findChild<QDoubleSpinBox*>("profile_rpmMax");
        QVERIFY(stock && allowance && motion && rpm);
        const auto center = [&](QWidget* a) { return a->mapTo(&w, a->rect().center()); };
        const auto wheel = [&](QWidget* a)
        {
            // Inject a spontaneous wheel event so it bubbles from the editor to the form.
            // The window system expects native pixels relative to this monitor's origin.
            const auto point = center(a);
            const auto scale = w.devicePixelRatioF();
            const auto origin = w.screen()->geometry().topLeft();
            qt_handleWheelEvent(w.windowHandle(), point * scale, origin + (w.mapToGlobal(point) - origin) * scale,
                                {}, {0, 120}, Qt::NoModifier, Qt::NoScrollPhase);
            QApplication::processEvents();
        };
        const auto click = [&](QWidget* a)
        {
            QTest::mouseMove(w.windowHandle(), center(a));
            QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, center(a));
        };
        QTRY_VERIFY(!stock->visibleRegion().isEmpty());
        const auto before = w.parameters();
        const auto originalDiameter = stock->value();
        auto* input = stock->findChild<QLineEdit*>();
        QTest::mousePress(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, center(stock));
        QCOMPARE(input->selectedText(), input->text());
        QTest::mouseRelease(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, center(stock));
        QTest::keyClicks(stock, "125");
        QCOMPARE(stock->text(), "125");
        QTest::keyClick(stock, Qt::Key_Escape);
        QCOMPARE(stock->value(), originalDiameter);
        wheel(stock);
        QCOMPARE(w.parameters(), before);
        QVERIFY(allowance->isChecked() && !motion->isVisible());
        w.selectMachiningSection(3);
        QVERIFY(!motion->isChecked());
        QScrollArea* area = nullptr;
        for (auto* p = motion->parentWidget(); p && !area; p = p->parentWidget())
            area = qobject_cast<QScrollArea*>(p);
        QVERIFY(area);
        const auto fullyVisible = [&](QWidget* a)
        {
            return a->isVisible() && area->viewport()->rect().contains(QRect(a->mapTo(area->viewport(), QPoint()), a->size()));
        };
        // Finish switching from stock to the machining form before expanding the group.
        QTRY_VERIFY(w.isReady());
        QApplication::processEvents();
        area->ensureWidgetVisible(motion);
        QTRY_VERIFY(fullyVisible(motion));
        click(motion);
        QTRY_VERIFY(fullyVisible(rpm) && area->verticalScrollBar()->value() > 0 &&
                    w.rect().contains(center(rpm)) && w.childAt(center(rpm)) && rpm->isAncestorOf(w.childAt(center(rpm))));
        QVERIFY(fullyVisible(motion));
        const auto limitPosition = center(rpm);
        QTest::mouseMove(w.windowHandle(), limitPosition);
        QTRY_VERIFY(w.isReady());
        QApplication::processEvents();
        QVERIFY(fullyVisible(rpm));
        QCOMPARE(center(rpm), limitPosition);
        QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, limitPosition);
        QTRY_VERIFY(rpm->hasFocus());
        const auto offset = area->verticalScrollBar()->value();
        wheel(rpm);
        QTRY_VERIFY(area->verticalScrollBar()->value() < offset);
        QCOMPARE(w.parameters(), before);

        motion->click();
        area->verticalScrollBar()->setValue(0);
        auto* feed = tech->findChild<QDoubleSpinBox*>("profileFeed");
        QVERIFY(feed);
        QTRY_VERIFY(!feed->visibleRegion().isEmpty());
        click(feed);
        auto* number = feed->findChild<QLineEdit*>();
        QCOMPARE(number->selectedText(), number->text());
        QTest::keyClicks(feed, "0.24");
        QTest::keyClick(feed, Qt::Key_Return);
        QCOMPARE(feed->value(), .24);
        wheel(feed);
        QCOMPARE(feed->value(), .24);
        QTest::keyClick(feed, Qt::Key_Up);
        QCOMPARE(feed->value(), .25);
        QTest::keyClick(feed, Qt::Key_Down);
        QCOMPARE(feed->value(), .24);
        click(feed);
        QVERIFY(!number->hasSelectedText());
        QTest::keyClick(feed, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClicks(feed, "0,27");
        QTest::keyClick(feed, Qt::Key_Tab);
        QCOMPARE(feed->value(), .27);
        QVERIFY(tech->findChild<QDoubleSpinBox*>("profileSpeed")->hasFocus());
    }
    void saveShortcutWithPendingStockValue()
    {
        QTemporaryDir tmp;
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/stepped-sleeve.step")));
        const auto file = tmp.filePath("stock.pfpart");
        prepareImported(w, file);
        w.selectMachiningSection(1);
        auto* stock = w.findChild<QDoubleSpinBox*>("profile_stockDiameter");
        auto* save = w.findChild<QAction*>("saveProject");
        QVERIFY(stock && stock->isVisible() && save && !save->isEnabled());
        const auto diameter = stock->value() + 2.;
        stock->setFocus();
        QTRY_VERIFY(stock->hasFocus());
        stock->selectAll();
        QTest::keyClicks(stock, QString::number(diameter));
        QTest::keyClick(stock, Qt::Key_S, Qt::ControlModifier);
        const auto saved = pf::readPartFile(file).parameters;
        QCOMPARE(saved.n("stockDiameter"), diameter);
        QVERIFY(!saved.b("autoStockDiameter"));
        QVERIFY(!save->isEnabled());
    }

    void saveFocusedMachiningValue_data()
    {
        QTest::addColumn<QString>("field");
        QTest::addColumn<QString>("value");
        QTest::newRow("tool") << QString("profileNose") << QString("0,35");
        QTest::newRow("cut") << QString("profileFeed") << QString("0.213");
    }
    void saveFocusedMachiningValue()
    {
        QFETCH(QString, field);
        QFETCH(QString, value);
        QTemporaryDir tmp;
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/stepped-sleeve.step")));
        const auto saved = tmp.filePath("focused.pfpart");
        prepareImported(w, saved);
        const bool tool = field == "profileNose";
        w.selectMachiningSection(tool ? 2 : 3);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        const auto id = pf::profileOf(w.parameters()).outer.first().id;
        if (!tool)
            tech->selectCut(id);
        auto* input = tech->findChild<QDoubleSpinBox*>(field);
        QVERIFY(input && input->isVisible());
        input->setFocus();
        QTRY_VERIFY(input->hasFocus());
        input->selectAll();
        QTest::keyClicks(input, value);
        QVERIFY(w.saveProject(saved));
        QVERIFY(w.openProject(saved));
        const auto restored = pf::profileOf(w.parameters());
        if (tool)
        {
            QVERIFY(restored.tool("outside"));
            QCOMPARE(restored.tool("outside")->noseRadius, .35);
        }
        else
        {
            const auto cut = std::find_if(restored.cuts.cbegin(), restored.cuts.cend(),
                                          [&](const auto& c) { return c.surface == id; });
            QVERIFY(cut != restored.cuts.cend());
            QCOMPARE(cut->feed, .213);
        }
    }
    void incompatibleToolSurvivesEditingFeed()
    {
        auto params = pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"));
        auto shape = pf::profileOf(params);
        const auto id = shape.outer.first().id;
        for (auto& step : shape.cuts)
            if (step.surface == id)
                step.tool = "boring";
        params.set("turning", shape.json());
        pf::ui::ProfileView tech(true);
        tech.setParameters(params);
        tech.selectCut(id);
        connect(&tech, &pf::ui::ProfileView::changed, this, [&](const pf::Parameters& p) { shape = pf::profileOf(p); });
        auto* feed = tech.findChild<QDoubleSpinBox*>("profileFeed");
        QVERIFY(feed);
        feed->setValue(.238);
        const auto cut = std::find_if(shape.cuts.cbegin(), shape.cuts.cend(), [&](const auto& c) { return c.surface == id; });
        QVERIFY(cut != shape.cuts.cend());
        QCOMPARE(cut->feed, .238);
        QCOMPARE(cut->tool, QString("boring"));
    }
    void hiddenFinishFeedExport()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QByteArray source;
        auto p = pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"), &source);
        auto profile = pf::profileOf(p);
        auto& cut = profile.cuts.front();
        cut.finishPass = false;
        cut.finishFeed = 0;
        p.set("turning", profile.json());
        const auto original = tmp.filePath("disabled.pfpart");
        pf::writePartFile(original, {p, source});

        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(original));
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(3);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        QVERIFY(tech);
        tech->selectCut(cut.surface);
        auto* finish = tech->findChild<QToolButton*>("profileFinishPass");
        auto* plain = tech->findChild<QToolButton*>("profileNoFinish");
        auto* feed = tech->findChild<QDoubleSpinBox*>("profileFinishFeed");
        QVERIFY(plain && finish && feed);
        QTRY_VERIFY(plain->isVisible() && plain->isChecked() && !feed->isVisible());
        QVERIFY(w.exportTo(tmp.filePath("rough-only")));
        QCOMPARE(pf::profileOf(w.parameters()).cuts.first().finishFeed, 0.);

        QTest::mouseClick(finish, Qt::LeftButton);
        QTRY_VERIFY(feed->isVisible() && !w.currentProject());
        QCOMPARE(feed->value(), 0.);
        QVERIFY(!w.exportTo(tmp.filePath("invalid")));
        QVERIFY(!QFileInfo::exists(tmp.filePath("invalid")));
        QTest::mouseClick(plain, Qt::LeftButton);
        QTRY_VERIFY(w.isReady() && !feed->isVisible());
        QTest::mouseClick(finish, Qt::LeftButton);
        QTRY_VERIFY(feed->isVisible());
        feed->setValue(.117);
        QTRY_VERIFY(w.isReady());
        QVERIFY(w.exportTo(tmp.filePath("finished")));
        const auto corrected = tmp.filePath("corrected.pfpart");
        QVERIFY(w.saveProject(corrected));
        const auto saved = pf::profileOf(pf::readPartFile(corrected).parameters);
        QVERIFY(saved.cuts.front().finishPass);
        QCOMPARE(saved.cuts.front().finishFeed, .117);
    }

    void machiningGroupsAndFinishPass()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/stepped-sleeve.step")));
        w.selectMachiningSection(1);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* limits = tech->findChild<QToolButton*>("allowanceGroup");
        auto* motion = tech->findChild<QToolButton*>("motionGroup");
        auto* allowance = tech->findChild<QDoubleSpinBox*>("profile_finishAllowance");
        auto* x = tech->findChild<QDoubleSpinBox*>("profile_clearanceX");
        auto* z = tech->findChild<QDoubleSpinBox*>("profile_clearanceZ");
        auto* stock = tech->findChild<QDoubleSpinBox*>("profile_stockDiameter");
        QVERIFY(allowance && x && z && limits && motion && stock);
        QTRY_VERIFY(stock->isVisible());
        const auto anchor = stock->mapTo(tech, QPoint());
        QVERIFY(!allowance->isVisible() && !motion->isVisible() && !x->isVisible() && !z->isVisible());
        auto* cutoff = tech->findChild<QDoubleSpinBox*>("profile_cutoffWidth");
        QVERIFY(cutoff && cutoff->isVisible());
        limits->click();
        QVERIFY(!cutoff->isVisible());
        limits->click();
        QTRY_COMPARE(stock->mapTo(tech, QPoint()), anchor);
        QVERIFY(cutoff->isVisible());
        w.selectMachiningSection(3);
        QVERIFY(motion->isVisible() && !motion->isChecked() && !allowance->isVisible());
        tech->focusStockField("clearanceX");
        QTRY_VERIFY(x->isVisible() && x->hasFocus() && z->isVisible());
        QVERIFY(!x->visibleRegion().isEmpty());
        for (auto* field : {allowance, z})
            QCOMPARE(field->mapTo(tech, QPoint()).x(), x->mapTo(tech, QPoint()).x());
        motion->click();
        QVERIFY(!x->isVisible() && !allowance->isVisible());
        tech->focusStockField("finishAllowance");
        QTRY_VERIFY(allowance->hasFocus() && x->isVisible() && !allowance->visibleRegion().isEmpty());
        motion->click();
        const auto p = pf::profileOf(w.parameters());
        const auto id = p.cuts.first().surface;
        tech->selectCut(id);
        auto* finish = tech->findChild<QToolButton*>("profileFinishPass");
        auto* plain = tech->findChild<QToolButton*>("profileNoFinish");
        auto* feed = tech->findChild<QDoubleSpinBox*>("profileFinishFeed");
        auto* speed = tech->findChild<QDoubleSpinBox*>("profileSpeed");
        QTRY_VERIFY(finish && finish->isVisible() && feed && speed);
        QVERIFY(plain && !plain->isChecked() && finish->isChecked());
        feed->setValue(.13);
        const auto before = w.parameters().json();
        const auto pos = speed->mapTo(tech, QPoint());
        QTest::mouseClick(plain, Qt::LeftButton);
        QVERIFY(!finish->isChecked() && plain->isChecked());
        QTRY_VERIFY(!feed->isVisible() && !pf::profileOf(w.parameters()).cuts.first().finishPass);
        QCOMPARE(speed->mapTo(tech, QPoint()), pos);
        finish->setFocus();
        QTest::keyClick(finish, Qt::Key_Space);
        QTRY_VERIFY(feed->isVisible());
        QCOMPARE(feed->value(), .13);
        QCOMPARE(w.parameters().json(), before);
    }

    void importedStockDefaultsAndSavedChoices()
    {
        QTemporaryDir tmp;
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto file = tmp.filePath("prepared.pfpart");
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(root.filePath("Модели/Втулка с расточкой 28 мм.step")));
        w.selectMachiningSection(1);
        auto* stock = w.findChild<QComboBox*>("profileStockType");
        auto* blank = w.findChild<QCheckBox*>("profile_simulationBlank");
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().s("controller"), QString("sinumerik840dsl"));
        QVERIFY(stock && stock->isVisible() && stock->currentIndex() == 1);
        QVERIFY(blank && blank->isVisible() && !blank->isChecked());
        QCOMPARE(w.parameters().n("stockBore"), 0.);
        const auto hasDrill = [&] {
            const auto& steps = w.currentProject()->programs.first().transitions;
            return std::ranges::count(steps, QString("drill"), &pf::Transition::kind);
        };
        QCOMPARE(hasDrill(), 1);
        QVERIFY(!w.currentProject()->programs.first().text.contains("WORKPIECE"));
        screenshot(w, "default-solid-stock");
        auto* group = w.findChild<QToolButton*>("allowanceGroup");
        QVERIFY(group && group->isVisible());
        QTest::mouseMove(w.windowHandle(), w.rect().center());
        QTest::mouseMove(w.windowHandle(), group->mapTo(&w, group->rect().center()));
        QTRY_VERIFY(hasAccent(group->grab(QRect(0, 0, 16, group->height())).toImage()));
        QTest::mouseMove(w.windowHandle(), stock->mapTo(&w, stock->rect().center()));
        QTRY_VERIFY(hasAccent(stock->grab(QRect(stock->width() - 20, 0, 19, stock->height())).toImage()));
        QTRY_VERIFY(!hasAccent(group->grab(QRect(0, 0, 16, group->height())).toImage()));
        QTest::mouseClick(blank, Qt::LeftButton);
        QTRY_VERIFY(w.isReady() && w.currentProject()->programs.first().text.contains("\"CYLINDER\""));
        stock->setCurrentIndex(0);
        QTRY_VERIFY(w.isReady() && w.currentProject()->programs.first().text.contains("\"PIPE\""));
        QCOMPARE(w.parameters().n("stockBore"), 45.);
        QCOMPARE(hasDrill(), 0);
        QVERIFY(w.saveProject(file));

        QVERIFY(w.openProject(root.filePath("Модели/Наружное точение/Приводной вал 148 с двумя фасками.step")));
        w.selectMachiningSection(1);
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().n("stockBore"), 0.);
        QVERIFY(!stock->isVisible() && !blank->isChecked());
        QCOMPARE(hasDrill(), 0);
        QVERIFY(!w.currentProject()->programs.first().text.contains("WORKPIECE"));
        QVERIFY(w.openProject(file));
        w.selectMachiningSection(1);
        QTRY_VERIFY(w.isReady());
        QVERIFY(stock->isVisible() && stock->currentIndex() == 0 && blank->isChecked());
        QCOMPARE(w.parameters().n("stockBore"), 45.);
        QCOMPARE(hasDrill(), 0);
        QVERIFY(w.currentProject()->programs.first().text.contains("\"PIPE\""));
    }

    void drillAndToolTable()
    {
        QTemporaryDir tmp;
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto path = tmp.filePath("drilled.pfpart");
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(root.filePath("Модели/Втулка с расточкой 28 мм.step")));
        useHollowStockWithoutDrill(w);
        prepareImported(w, path);
        w.selectMachiningSection(1);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* stock = tech->findChild<QComboBox*>("profileStockType");
        auto* table = tech->findChild<QTableWidget*>("profileToolLibrary");
        auto* cuts = tech->findChild<QListWidget*>("profileSurfaces");
        auto* feed = tech->findChild<QDoubleSpinBox*>("profileFeed");
        auto* rpm = tech->findChild<QDoubleSpinBox*>("profileFixedRpm");
        auto* speed = tech->findChild<QDoubleSpinBox*>("profileSpeed");
        auto* tool = tech->findChild<QComboBox*>("profileCutTool");
        QVERIFY(stock && table && cuts && feed && rpm && speed && tool);
        QVERIFY(stock->isVisible() && !tool->isVisible());
        const int before = cuts->count();
        stock->setCurrentIndex(1);
        QCOMPARE(w.parameters().n("stockBore"), 0.);
        auto* startDrilling = tech->findChild<QPushButton*>("stockDrilling");
        QVERIFY(startDrilling && startDrilling->isVisible());
        auto* status = w.findChild<QPushButton*>("validationStatus");
        QTRY_VERIFY(status && status->isVisible());
        QVERIFY(!tool->isVisible() && !feed->isVisible() && !rpm->isVisible());
        screenshot(w, "drill-stock");
        QTest::mouseClick(startDrilling, Qt::LeftButton);
        QTRY_VERIFY(tool->isVisible() && tool->isEnabled() && tool->currentData().toString().isEmpty());
        QVERIFY(feed->isVisible() && rpm->isVisible());
        QCOMPARE(rpm->text(), QString("Авто"));
        for (auto* field : {feed, speed})
        {
            const auto* edit = field->findChild<QLineEdit*>();
            QVERIFY(edit && edit->text().isEmpty() && !edit->placeholderText().isEmpty());
        }
        auto* part = tech->findChild<pf::ui::ProfileSection*>();
        auto* notice = tech->findChild<QLabel*>("cutPreviewNotice");
        QTRY_VERIFY(part && part->isVisible() && notice && notice->isVisible());
        QVERIFY(part->height() > notice->height());
        QVERIFY(!status->isVisible());
        QVERIFY(!tech->findChild<pf::ui::TrajectoryCanvas*>("cutPreviewPath")->isVisible());
        w.selectMachiningSection(0);
        auto* blocked = w.inspection->findChild<QLabel*>("ncProgramNotice");
        QTRY_VERIFY(blocked && blocked->isVisible() && blocked->text().contains("сверл", Qt::CaseInsensitive));
        auto* play = w.inspection->findChild<QToolButton*>("ncPlay");
        QVERIFY(!status->isVisible());
        QVERIFY(!w.isReady() && play && !play->isEnabled());
        Q_EMIT blocked->linkActivated("fix");
        QTRY_VERIFY(tool->isVisible() && tool->isEnabled());
        QCOMPARE(cuts->currentItem()->data(Qt::UserRole).toString(), QString("drill"));
        w.selectMachiningSection(1);
        QVERIFY(status->isVisible());
        auto* issues = w.findChild<QTableWidget*>("statusDetailsTable");
        auto* toggle = w.findChild<QToolButton*>("statusDetailsToggle");
        QVERIFY(issues && toggle);
        toggle->click();
        const auto followIssue = [&](const QString& text, QWidget* expected)
        {
            QTRY_VERIFY(!issues->findItems(text, Qt::MatchContains).isEmpty());
            const auto* item = issues->findItems(text, Qt::MatchContains).first();
            issues->scrollToItem(item);
            QTest::mouseClick(issues->viewport(), Qt::LeftButton, Qt::NoModifier, issues->visualItemRect(item).center());
            QTRY_VERIFY(cuts->isVisible() && expected->hasFocus());
        };
        followIssue("выберите сверло", tool);
        QCOMPARE(cuts->count(), before + 1);
        QVERIFY(rpm->isVisible() && speed->isVisible() && speed->isEnabled());
        createForCut(tool);
        QVERIFY(!stock->isVisible() && tool->isVisible() && cuts->isVisible());
        auto* diameter = tech->findChild<QDoubleSpinBox*>("profileDrillDiameter");
        QVERIFY(!table->isVisible() && !diameter->isVisible());
        const auto id = tool->currentData().toString();
        w.selectMachiningSection(2);
        table->setCurrentCell(toolRow(table, id), 0);
        QVERIFY(table->isVisible() && diameter->isVisible() && !tech->findChild<QDoubleSpinBox*>("profileNose")->isVisible());
        QVERIFY(!id.isEmpty());
        QVERIFY(!tech->findChild<QPushButton*>("profileRemoveTool")->isEnabled());
        w.selectMachiningSection(1);
        followIssue("подачу сверла", feed);
        followIssue("скорость резания при сверлении", speed);
        w.selectMachiningSection(2);
        diameter->setValue(50.);
        w.selectMachiningSection(1);
        QVERIFY(!diameter->isVisible());
        auto* item = issues->findItems("не останется припуска", Qt::MatchContains).value(0);
        QVERIFY(item);
        issues->scrollToItem(item);
        QTest::mouseClick(issues->viewport(), Qt::LeftButton, Qt::NoModifier, issues->visualItemRect(item).center());
        QTRY_VERIFY(table->isVisible() && diameter->hasFocus());
        toggle->click();
        diameter->setValue(43.);
        QCOMPARE(pf::profileOf(w.parameters()).tool(id)->drill->diameter, 43.);
        QVERIFY(!table->isAncestorOf(diameter) && diameter->accessibleName().contains("Диаметр"));
        diameter->setValue(45.);
        w.selectMachiningSection(3);
        tech->selectCut("drill");
        const int drillRow = cuts->currentRow();
        QCOMPARE(drillRow, 3); // The front face and both ODs precede drilling.
        QCOMPARE(cuts->currentItem()->data(Qt::UserRole).toString(), QString("drill"));
        QVERIFY(cuts->item(4)->text().contains("Отверстие"));
        QVERIFY(!diameter->isVisible() && cuts->isVisible());
        w.selectMachiningSection(2);
        QVERIFY(diameter->isVisible() && !cuts->isVisible());
        QCOMPARE(diameter->value(), 45.);
        for (const auto& cell : {"profileToolNo", "profileCorrector", "profileDrillDiameter"})
        {
            auto* field = tech->findChild<QDoubleSpinBox*>(cell);
            auto* text = field->findChild<QLineEdit*>();
            QTRY_VERIFY(text->width() >= text->fontMetrics().horizontalAdvance(text->text()));
        }
        w.selectMachiningSection(2);
        screenshot(w, "drill-tools");
        QVERIFY(!feed->isVisible() && !rpm->isVisible() && !tool->isVisible());
        QVERIFY(!tech->findChild<QPushButton*>("cutToolDetails"));
        QVERIFY(!tech->findChild<QWidget*>("profileToolSketch"));
        QCOMPARE(pf::profileOf(w.parameters()).tool(id)->name, QString("Сверло Ø45"));
        QVERIFY(tech->findChild<QDoubleSpinBox*>("profileDrillAngle")->isVisible());
        QVERIFY(tech->findChild<QDoubleSpinBox*>("profileReach")->isVisible());
        table->setFocus();
        QTest::keyClick(table, Qt::Key_Up);
        QVERIFY(!diameter->isVisible());
        QTest::keyClick(table, Qt::Key_Down);
        QCOMPARE(selectedToolId(table), id);
        QVERIFY(diameter->isVisible());
        auto* drillSettings = tech->findChild<QPushButton*>("toolDrillSettings");
        QVERIFY(drillSettings && drillSettings->isVisible());
        QTest::mouseClick(drillSettings, Qt::LeftButton);
        QTRY_VERIFY(feed->isVisible() && rpm->isVisible() && !table->isVisible());
        feed->setValue(.14);
        QCOMPARE(pf::profileOf(w.parameters()).drilling.feed, .14);
        QCOMPARE(tool->count(), 1);
        QCOMPARE(feed->value(), .14);
        QCOMPARE(tool->currentData().toString(), id);
        tech->selectCut("drillFeed");
        QTRY_VERIFY(feed->hasFocus());
        feed->setValue(.12);
        tech->selectCut("drillRpm");
        QTRY_VERIFY(rpm->hasFocus());
        rpm->setValue(340);
        QTRY_VERIFY(w.currentProject());
        screenshot(w, "drill-cut");
        w.selectMachiningSection(2);
        screenshot(w, "drill-tools-ready");
        w.selectMachiningSection(3);
        cuts->setCurrentRow(0);
        QVERIFY(rpm->isVisible() && tool->findData(id) < 0);
        cuts->setCurrentRow(drillRow);
        QCOMPARE(feed->value(), .12);
        QCOMPARE(rpm->value(), 340.);
        QVERIFY(w.saveProject(path) && w.openProject(path));
        const auto saved = pf::profileOf(w.parameters());
        QCOMPARE(saved.drilling.tool, id);
        QCOMPARE(saved.drilling.rpm, 340);
        QCOMPARE(saved.tool(id)->drill->diameter, 45.);
        w.selectMachiningSection(1);
        stock->setCurrentIndex(0);
        QCOMPARE(cuts->count(), before);
        QCOMPARE(w.parameters().n("stockBore"), 45.);
        QVERIFY(!tool->isVisible());
        auto* bore = tech->findChild<QDoubleSpinBox*>("profile_stockBore");
        QVERIFY(bore && bore->isVisible());
        bore->setValue(44.);
        stock->setCurrentIndex(1);
        QCOMPARE(w.parameters().n("stockBore"), 0.);
        stock->setCurrentIndex(0);
        QCOMPARE(w.parameters().n("stockBore"), 44.);
        QVERIFY(!w.parameters().b("autoStockBore"));
        stock->setCurrentIndex(1);
        QVERIFY(!tool->isVisible() && !cuts->isVisible() && !feed->isVisible());
        QTest::mouseClick(startDrilling, Qt::LeftButton);
        QTRY_VERIFY(tool->isVisible() && cuts->isVisible() && feed->isVisible());
        QCOMPARE(feed->value(), .12);
        QCOMPARE(rpm->value(), 340.);
        QCOMPARE(tool->currentData().toString(), id);
    }
    void toolLibraryAndSingleClick()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/stepped-sleeve.step")));
        w.selectMachiningSection(1);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* stock = tech->findChild<QComboBox*>("profileStockType");
        QVERIFY(stock && stock->isVisible());
        stock->setCurrentIndex(1);
        w.selectMachiningSection(2);
        auto* catalog = tech->findChild<QTableWidget*>("standardToolLibrary");
        auto* filter = tech->findChild<QComboBox*>("standardToolFilter");
        auto* add = tech->findChild<QPushButton*>("addStandardTool");
        auto* list = tech->findChild<QTableWidget*>("profileToolLibrary");
        auto* name = tech->findChild<QLineEdit*>("profileToolName");
        auto* assign = tech->findChild<QPushButton*>("assignDrill");
        QVERIFY(catalog && filter && add && list && name && assign);
        const auto initial = pf::profileOf(w.parameters());
        openToolCatalog(tech);
        QVERIFY(catalog->isVisible() && !list->isVisible());
        QCOMPARE(filter->count(), 5);
        auto* query = tech->findChild<QLineEdit*>("standardToolSearch");
        QVERIFY(query);
        QVERIFY(!tech->findChild<QLabel*>("standardHolder"));
        query->setText("a32t");
        QVERIFY(catalog->item(catalog->currentRow(), 0)->toolTip().contains("48–128"));
        query->setText("a32t404");
        QVERIFY(!add->isEnabled() && catalog->currentRow() < 0);
        query->clear();
        QVERIFY(add->isEnabled());
        for (int type = 1; type < filter->count(); ++type)
        {
            filter->setCurrentIndex(type);
            QVERIFY(!filter->itemIcon(type).isNull());
            QVERIFY(catalog->currentRow() >= 0 && !catalog->isRowHidden(catalog->currentRow()));
            QVERIFY(!catalog->item(catalog->currentRow(), 0)->icon().isNull());
        }
        query->setText("Ø20");
        QVERIFY(catalog->currentRow() >= 0);
        QCOMPARE(catalog->item(catalog->currentRow(), 1)->text(), "20");
        query->clear();
        QCOMPARE(catalog->item(catalog->currentRow(), 3)->text(), QString("118°"));
        QCOMPARE(catalog->item(catalog->currentRow(), 2)->text(), QString("150"));
        add->click();
        QTRY_VERIFY(list->isVisible() && !catalog->isVisible());
        const auto id = selectedToolId(list);
        const auto copied = pf::profileOf(w.parameters());
        QCOMPARE(copied.tools.size(), initial.tools.size() + 1);
        QVERIFY(copied.tool(id) && copied.tool(id)->drill);
        QCOMPARE(copied.tool(id)->drill->diameter, 20.);
        QCOMPARE(copied.drilling.tool, initial.drilling.tool);
        for (const auto& t : initial.tools)
            QVERIFY(t.number != copied.tool(id)->number);
        QVERIFY(assign->isVisible());
        assign->click();
        QCOMPARE(pf::profileOf(w.parameters()).drilling.tool, id);
        QVERIFY(!assign->isVisible());
        const int row = list->currentRow();
        QVERIFY(row > 0 && !list->item(row, 2)->icon().isNull());
        const auto select = [list](int index)
        {
            auto* item = list->item(index, 2);
            list->scrollToItem(item);
            QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, list->visualItemRect(item).center());
            QTRY_VERIFY(list->hasFocus());
            QCOMPARE(list->currentRow(), index);
        };
        select(0);
        select(row);
        select(row);
        QVERIFY(!name->hasFocus());
        QTest::mouseDClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, list->visualItemRect(list->item(row, 2)).center());
        QTRY_VERIFY(name->hasFocus());
        select(0);
        QTest::keyClick(list, Qt::Key_F2);
        QTRY_VERIFY(name->hasFocus());
        w.selectMachiningSection(1);
        auto* pick = tech->findChild<QComboBox*>("profileCutTool");
        QVERIFY(pick && !pick->isVisible());
        auto* link = tech->findChild<QPushButton*>("stockDrilling");
        QVERIFY(link && link->isVisible());
        QTest::mouseClick(link, Qt::LeftButton);
        QTRY_VERIFY(pick->isVisible());
        QTest::keyClick(pick, Qt::Key_Return);
        auto* choices = pick->findChild<QMenu*>("cutToolMenu");
        QTRY_VERIFY(choices && choices->isVisible());
        auto* action = choices->findChild<QAction*>("catalogForCut");
        QVERIFY(action && choices->actions().contains(action));
        // A popup clamped at the bottom of the screen can overlap the field that opened it.
        const auto center = choices->actionGeometry(action).center();
        choices->move(pick->mapToGlobal(pick->rect().center()) - center);
        QTRY_VERIFY(pick->rect().contains(pick->mapFromGlobal(choices->mapToGlobal(center))));
        QTest::mouseClick(choices, Qt::LeftButton, Qt::NoModifier, choices->actionGeometry(action).center());
        QTRY_VERIFY(catalog->isVisible() && !pick->isVisible() && !filter->isVisible());
        QCOMPARE(filter->currentIndex(), 4);
        for (int candidate = 0; candidate < catalog->rowCount(); ++candidate)
            if (!catalog->isRowHidden(candidate))
                QVERIFY(catalog->item(candidate, 0)->text().startsWith("Сверло") && !catalog->item(candidate, 0)->icon().isNull());
        query->setText("Ø6");
        QVERIFY(!add->isEnabled());
        auto* constraint = tech->findChild<QLabel*>("catalogConstraint");
        QVERIFY(constraint && constraint->isVisible() && !constraint->text().isEmpty());
        query->clear();
        for (int i = 0; i < catalog->rowCount(); ++i)
        {
            if (catalog->isRowHidden(i))
                continue;
            catalog->setCurrentCell(i, 0);
            if (add->isEnabled())
                break;
        }
        QVERIFY(add->isEnabled());
        const auto chosen = catalog->item(catalog->currentRow(), 1)->text();
        QTest::mouseClick(add, Qt::LeftButton);
        const auto assigned = pf::profileOf(w.parameters());
        QVERIFY(pick->isVisible() && !catalog->isVisible());
        QVERIFY(assigned.drilling.tool != id && assigned.tool(assigned.drilling.tool));
        QCOMPARE(pf::localized(assigned.tool(assigned.drilling.tool)->drill->diameter), chosen);
        QCOMPARE(assigned.tool(id)->drill->diameter, 20.);
        w.selectMachiningSection(2);
        QTRY_VERIFY(list->isVisible());
        QCOMPARE(selectedToolId(list), assigned.drilling.tool);
    }

    void projectToolPickerAndAssignment()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        pf::ui::Window w;
        QVERIFY(showActive(w));
        w.setParameters(pf::importStep(root.filePath("tests/fixtures/turning/Шкив 90 с двумя канавками.step")), false);
        w.selectMachiningSection(3);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* table = tech->findChild<QTableWidget*>("profileToolLibrary");
        auto* cuts = tech->findChild<QListWidget*>("profileSurfaces");
        auto* details = tech->findChild<QPushButton*>("cutToolDetails");
        auto* picker = tech->findChild<QComboBox*>("profileCutTool");
        QVERIFY(table && cuts && !details && picker);
        const auto part = pf::profileOf(w.parameters());
        QSet<QString> kinds;
        for (const auto& cut : part.cuts)
        {
            if (kinds.contains(cut.tool))
                continue;
            kinds.insert(cut.tool);
            tech->selectCut(cut.surface);
            QVERIFY(cuts->isVisible() && picker->isVisible());
            const auto before = pf::profileOf(w.parameters());
            for (const bool arrow : {false, true})
            {
                // A vertical scroll bar can appear while the first menu is open.
                const auto pos = arrow ? QPoint(picker->width() - 9, picker->height() / 2) : picker->rect().center();
                const auto point = picker->mapToGlobal(pos);
                const auto* target = w.childAt(w.mapFromGlobal(point));
                QVERIFY(target == picker || picker->isAncestorOf(target));
                QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, w.mapFromGlobal(point));
                auto* menu = picker->findChild<QMenu*>("cutToolMenu");
                QTRY_VERIFY(menu && menu->isVisible());
            QVERIFY(menu->findChild<QAction*>("catalogForCut"));
                QTest::mouseClick(menu->windowHandle(), Qt::LeftButton, Qt::NoModifier, menu->mapFromGlobal(point));
                QTRY_VERIFY(!menu->isVisible());
            }
            pickForSurface(w, cut.tool, cut.surface);
            auto* apply = tech->findChild<QPushButton*>("addStandardTool");
            auto* rows = tech->findChild<QTableWidget*>("standardToolLibrary");
            for (int i = 0; i < rows->rowCount() && !apply->isEnabled(); ++i)
                if (!rows->isRowHidden(i))
                    rows->setCurrentCell(i, 0);
            QVERIFY(apply->isEnabled());
            apply->click();
            const auto after = pf::profileOf(w.parameters());
            QCOMPARE(after.tools.size(), before.tools.size() + 1);
            QCOMPARE(table->rowCount(), after.tools.size());
            QVERIFY(!cuts->isVisible() && table->isVisible());
            const auto id = selectedToolId(table);
            w.selectMachiningSection(3);
            tech->selectCut(cut.surface);
            QCOMPARE(picker->currentData().toString(), id);
            QVERIFY(after.tool(id) && after.matchesToolType(cut.surface, *after.tool(id)));
            QCOMPARE(after.cuts.size(), before.cuts.size());
            for (int i = 0; i < before.cuts.size(); ++i)
                QCOMPARE(after.cuts[i].tool, before.cuts[i].surface == cut.surface ? id : before.cuts[i].tool);
            QVERIFY(!table->isVisible() && cuts->isVisible());
        }
        QVERIFY(kinds.contains("outside") && kinds.contains("boring") && kinds.contains("grooving"));
    }
    void shaftToolSurfacesAndFrames()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w, false));
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        QVERIFY(w.openProject(root.filePath("Модели/Наружное точение/Приводной вал 148 с двумя фасками.step")));
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(2);
        auto* tech = w.findChild<QWidget*>("profileTechnology");
        QVERIFY(tech);
        auto* uses = tech->findChild<QTableWidget*>("toolSurfaces");
        QTRY_VERIFY(uses && uses->isVisible());
        QCOMPARE(uses->rowCount(), 6);
        const auto tall = w.size();
        QTRY_COMPARE(uses->viewport()->height(), uses->verticalHeader()->length());
        // A narrow window stacks the stage links. Returning to the original
        // width must restore the row heights without a lingering scrollbar.
        // The 501 px trial height is not a layout requirement for the wide
        // window: the available row area varies with actual font metrics and
        // screen DPR. Keep the real narrow minimum as an independent check.
        const auto minimum = w.minimumSize();
        const QSize compact(608, 501), wideTrial(960, 501);
        w.setMinimumSize(compact);
        w.resize(wideTrial);
        QTRY_COMPARE(w.size(), wideTrial);
        QApplication::processEvents();
        const int deficit = std::max(0, uses->verticalHeader()->length() - uses->viewport()->height());
        const int headroom = deficit ? uses->fontMetrics().lineSpacing() : 0;
        const QSize wide(wideTrial.width(), wideTrial.height() + deficit + headroom);
        qInfo().noquote() << "Tool table DPR:" << w.devicePixelRatioF() << "wide trial rows/viewport:"
                          << uses->verticalHeader()->length() << uses->viewport()->height()
                          << "wide viewport test height:" << wide.height();
        w.resize(wide);
        QTRY_COMPARE(uses->verticalScrollBar()->maximum(), 0);
        QTRY_COMPARE(uses->horizontalScrollBar()->maximum(), 0);
        const int rows = uses->verticalHeader()->length();
        w.resize(compact);
        QTRY_VERIFY(uses->verticalScrollBar()->maximum() > 0);
        QTRY_COMPARE(uses->horizontalScrollBar()->maximum(), 0);
        const auto allLinksFit = [&]
        {
            for (int i = 0; i < uses->rowCount(); ++i)
            {
                auto* cell = uses->cellWidget(i, 4);
                if (!cell)
                    return false;
                for (auto* button : cell->findChildren<QToolButton*>("toolProgramFrame"))
                    if (!cell->rect().contains(button->geometry()) || button->width() < button->sizeHint().width())
                        return false;
            }
            return true;
        };
        QTRY_VERIFY(allLinksFit());
        w.resize(QSize(compact.width(), wide.height()));
        QTRY_VERIFY(uses->verticalHeader()->length() > rows);
        QTRY_VERIFY(allLinksFit());
        w.resize(wide);
        QTRY_COMPARE(uses->verticalScrollBar()->maximum(), 0);
        QTRY_COMPARE(uses->verticalHeader()->length(), rows);
        w.setMinimumSize(minimum);
        w.resize(tall);
        QTRY_COMPARE(uses->verticalScrollBar()->maximum(), 0);
        QTRY_COMPARE(uses->viewport()->height(), uses->verticalHeader()->length());
        QTRY_VERIFY(allLinksFit());
        auto* all = tech->findChild<QPushButton*>("showAssignedSurfaces");
        auto* sheet = tech->findChild<pf::ui::ProfileSection*>("profileSection");
        QVERIFY(all && sheet && !all->isVisible());
        const auto tableTop = uses->mapTo(&w, QPoint()).y();
        const auto checkEnds = [&](bool front, bool back)
        {
            const auto image = sheet->grab().toImage();
            const auto marked = [&](double z, double r)
            {
                const auto p = (sheet->projectPoint(z, r) * image.devicePixelRatio()).toPoint();
                return hasAccent(image.copy(QRect(p - QPoint(1, 1), QSize(3, 3))));
            };
            for (int side : {-1, 1})
            {
                QCOMPARE(marked(-1, side * 14.), front);
                QCOMPARE(marked(-147.5, side * 17.5), back);
            }
        };
        checkEnds(true, true);
        const auto profile = pf::profileOf(w.parameters());
        for (bool front : {true, false})
        {
            const int row = toolRow(uses, front ? profile.outer.first().id : profile.outer.last().id);
            QVERIFY(row >= 0);
            const auto at = uses->visualItemRect(uses->item(row, 1)).center();
            QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, uses->viewport()->mapTo(&w, at));
            QTRY_VERIFY(all->isVisible());
            QVERIFY(all->text().isEmpty() && !all->icon().isNull() && !all->accessibleName().isEmpty());
            QVERIFY(all->geometry().right() >= uses->geometry().right() - 1);
            QCOMPARE(uses->mapTo(&w, QPoint()).y(), tableTop);
            checkEnds(front, !front);
            if (front)
                QTest::mouseClick(all, Qt::LeftButton);
            else
                QTest::keyClick(uses, Qt::Key_Escape);
            QTRY_VERIFY(!all->isVisible());
            checkEnds(true, true);
        }
        const int row = toolRow(uses, profile.outer.first().id);
        auto* cell = uses->cellWidget(row, 4);
        QVERIFY(cell);
        const auto stages = cell->findChildren<QToolButton*>("toolProgramFrame");
        QCOMPARE(stages.size(), 2);
        QCOMPARE(stages.first()->text(), QString("Черновой"));
        QCOMPARE(stages.last()->text(), QString("Чистовой"));
        QCOMPARE(stages.first()->geometry().center().y(), stages.last()->geometry().center().y());
        auto* link = stages.last();
        auto* menu = link->menu();
        QVERIFY(menu && menu->actions().size() == 2);
        const auto& steps = w.currentProject()->programs.first().transitions;
        QVERIFY(steps.size() > 6 && steps[6].endChamfer && !steps[6].blocks.isEmpty());
        const auto frame = "N" + QString::number(steps[6].blocks.first()) + " ";
        auto* chamfer = menu->actions().last();
        QVERIFY(chamfer->text().startsWith("010.07 ") && chamfer->text().contains("фаска"));
        QVERIFY(chamfer->text().endsWith(frame.trimmed()));
        screenshot(w, "shaft-grouped-stages");
        bool opened = false;
        QTimer::singleShot(0, menu, [&]
        {
            opened = menu->isVisible();
            QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(chamfer).center());
        });
        QTest::mouseClick(w.windowHandle(), Qt::LeftButton, {}, link->mapTo(&w, link->rect().center()));
        QTRY_VERIFY(opened);
        auto* code = w.inspection->code;
        QTRY_VERIFY(code->isVisible());
        QTRY_VERIFY(code->textCursor().block().text().startsWith(frame));
        QCOMPARE(w.inspection->selectedTransitions(), QSet<QString>{"010.07"});

        // Short NC blocks can fit without horizontal scrolling on a large display.
        // Show both bars to exercise their intersection at any window size.
        code->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
        code->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
        auto* h = code->horizontalScrollBar();
        auto* v = code->verticalScrollBar();
        QTRY_VERIFY(h->isVisible() && v->isVisible());
        const QRect corner(v->mapTo(code, QPoint()).x(), h->mapTo(code, QPoint()).y(), v->width(), h->height());
        const auto image = code->grab(corner).toImage();
        QVERIFY(!image.isNull());
        const auto bg = qApp->palette().color(QPalette::Window).rgb();
        QCOMPARE(image.pixelColor(0, image.height() / 2).rgb(), bg);
        QCOMPARE(image.pixelColor(image.width() / 2, 0).rgb(), bg);
    }

    void toolAndPassRowFocus()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w, false));
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        QVERIFY(w.openProject(root.filePath("Модели/Наружное точение/Приводной вал 148 с двумя фасками.step")));
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(2);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        QVERIFY(tech);
        const auto checkCell = [&](QTableWidget* table, int row, int column)
        {
            QVERIFY(table && table->isVisible() && table->item(row, column));
            table->scrollToItem(table->item(row, column));
            auto* viewport = table->viewport();
            const auto rect = [&] { return table->visualItemRect(table->item(row, column)); };
            const auto pos = [&] { return viewport->mapTo(&w, rect().center()); };
            // The passes table itself can be below the fold of the machining form.
            for (auto* parent = table->parentWidget(); parent; parent = parent->parentWidget())
                if (auto* scroll = qobject_cast<QScrollArea*>(parent))
                {
                    const auto point = viewport->mapTo(scroll->widget(), rect().center());
                    scroll->ensureVisible(point.x(), point.y(), rect().width() / 2 + 1, rect().height() / 2 + 1);
                }
            QTRY_VERIFY(!rect().isEmpty() && w.childAt(pos()) == viewport);
            const auto click = [&]
            {
                QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, pos());
            };
            click();
            QTRY_COMPARE(table->currentRow(), row);
            QCOMPARE(table->currentColumn(), column);
            QTRY_VERIFY(table->hasFocus());
            const auto cell = rect();
            const auto mouse = viewport->grab(cell).toImage();
            // Moving within a selected row should leave the old cell looking exactly the same.
            table->setCurrentCell(row, column ? 0 : 1);
            QVERIFY(table->currentColumn() != column);
            QCOMPARE(viewport->grab(cell).toImage(), mouse);
            table->setCurrentCell(row, column);
            QTest::keyClick(w.windowHandle(), Qt::Key_Tab);
            QTest::keyClick(w.windowHandle(), Qt::Key_Backtab);
            QTRY_VERIFY(table->hasFocus() && table->currentItem() == table->item(row, column));
            QTRY_VERIFY(viewport->visibleRegion().boundingRect().contains(rect()));
            const auto keys = renderedArea(viewport, rect());
            QVERIFY(markedPixelsIn(keys, QRect(2, cell.height() - 2, cell.width() - 4, 2)) > cell.width() / 2);
            click();
            QCOMPARE(viewport->grab(rect()).toImage(), mouse);
        };
        checkCell(tech->findChild<QTableWidget*>("toolSurfaces"), 0, 1);
        if (QTest::currentTestFailed())
            return;
        auto* catalog = tech->findChild<QTableWidget*>("standardToolLibrary");
        QVERIFY(catalog);
        openToolCatalog(tech);
        QTRY_VERIFY(catalog->isVisible());
        const auto rows = catalog->findItems("A32T-SCLCR 12", Qt::MatchStartsWith);
        QVERIFY(!rows.isEmpty());
        checkCell(catalog, rows.first()->row(), 0);
        w.selectMachiningSection(3);
        tech->selectCut(pf::profileOf(w.parameters()).outer.first().id);
        auto* pass = tech->findChild<QTableWidget*>("cutPreviewPass");
        QTRY_VERIFY(pass && pass->isVisible());
        checkCell(pass, 1, 0);
        auto* surfaces = tech->findChild<QListWidget*>("profileSurfaces");
        QVERIFY(surfaces);
        w.resize(960, w.height());
        surfaces->selectAll();
        QTRY_COMPARE(pass->rowCount(), 17);
        QTRY_COMPARE(pass->horizontalScrollBar()->maximum(), 0);
        QTRY_VERIFY(pass->rowHeight(1) <= pass->fontMetrics().height() + 8);
    }

    void usedToolsAndProgramLinks()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        for (const bool imported : {false, true})
        {
            if (imported)
                w.setParameters(pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step")), false);
            QTRY_VERIFY(w.isReady());
            w.selectMachiningSection(2);
            auto* tech = imported ? w.findChild<QWidget*>("profileTechnology") : w.process;
            QVERIFY(tech && !tech->findChild<QToolButton*>("usedTools"));
            const auto before = w.parameters();
            QHash<QString, QString> expected;
            QSet<QString> numbers;
            for (const auto& program : w.currentProject()->programs)
                for (const auto& step : program.transitions)
                {
                    expected.insert(step.id, "N" + QString::number(step.blocks.first()));
                    numbers.insert(step.tool);
                }
            if (!imported)
            {
                auto* tree = tech->findChild<QTreeWidget*>("projectTools");
                QTRY_VERIFY(tree && tree->isVisible());
                QCOMPARE(tree->topLevelItemCount(), numbers.size());
                for (auto* parent = tree->parentWidget(); parent; parent = parent->parentWidget())
                    if (auto* scroll = qobject_cast<QScrollArea*>(parent))
                        scroll->ensureWidgetVisible(tree);
                QTreeWidgetItem* target = nullptr;
                for (int i = 0; i < tree->topLevelItemCount(); ++i)
                {
                    auto* group = tree->topLevelItem(i);
                    QVERIFY(numbers.remove(group->text(0).section(' ', 0, 0)));
                    QVERIFY(!group->text(1).isEmpty());
                    for (int j = 0; j < group->childCount(); ++j)
                    {
                        auto* step = group->child(j);
                        QCOMPARE(step->text(2), QString("К УП"));
                        QCOMPARE("N" + QString::number(step->data(2, Qt::UserRole).toInt()), expected.take(step->text(0)));
                        QVERIFY(group->text(2).contains(step->text(0).left(3)));
                        if (step->text(0).startsWith("020."))
                            target = step;
                    }
                }
                QVERIFY(target && expected.isEmpty());
                auto* parent = target->parent();
                QVERIFY(!parent->isExpanded());
                const auto groupCell = tree->indexFromItem(parent, 1);
                QTRY_VERIFY(tree->viewport()->rect().contains(tree->visualRect(groupCell).center()));
                QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, tree->visualRect(groupCell).center());
                QTRY_VERIFY(parent->isExpanded());
                tree->setCurrentItem(target);
                tree->scrollToItem(target);
                const auto id = target->text(0);
                const auto frame = "N" + QString::number(target->data(2, Qt::UserRole).toInt());
                const auto cell = tree->indexFromItem(target, 2);
                QApplication::processEvents();
                QTRY_VERIFY(tree->viewport()->visibleRegion().contains(tree->visualRect(cell).center()));
                screenshot(w, "applied-sleeve");
                QVERIFY(tree->itemAt(tree->visualRect(cell).center()) == target);
                QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, tree->visualRect(cell).center());
                QTRY_VERIFY(w.inspection->isVisible());
                QCOMPARE(w.inspection->setupIndex(), 1);
                QCOMPARE(w.inspection->selectedTransitions(), QSet<QString>{id});
                QVERIFY(w.inspection->code->textCursor().block().text().startsWith(frame + " "));
                auto* back = w.findChild<QToolButton*>("returnToSection");
                QVERIFY(back && back->isVisible());
                back->click();
                QVERIFY(tree->currentItem());
                QCOMPARE(tree->currentItem()->text(0), id);
                QCOMPARE("N" + QString::number(tree->currentItem()->data(2, Qt::UserRole).toInt()), frame);
                QCOMPARE(w.parameters().json(), before.json());
                continue;
            }

            auto* table = tech->findChild<QTableWidget*>("profileToolLibrary");
            auto* uses = tech->findChild<QTableWidget*>("toolSurfaces");
            QVERIFY(table && uses && table->isVisible());
            QCOMPARE(numbers.size(), pf::profileOf(before).tools.size());
            const auto links = [&]
            {
                QList<QToolButton*> result;
                for (int i = 0; i < uses->rowCount(); ++i)
                    if (auto* cell = uses->cellWidget(i, 4))
                        result.append(cell->findChildren<QToolButton*>("toolProgramFrame"));
                return result;
            };
            QString frame, id;
            int row = -1;
            for (int i = 0; i < table->rowCount(); ++i)
            {
                table->setCurrentCell(i, 0);
                const auto inUse = numbers.remove("T" + table->item(i, 0)->text());
                QCOMPARE(!links().isEmpty(), inUse);
                QCOMPARE(table->columnCount(), 4);
                const auto programs = table->item(i, 3)->text();
                if (!inUse)
                    QCOMPARE(programs, QString("—"));
                for (auto* button : links())
                {
                    const auto step = button->accessibleName().section(' ', 0, 0);
                    const auto block = expected.take(step);
                    QVERIFY(!block.isEmpty() && button->accessibleName().endsWith(" " + block));
                    const QStringList stages{"Черновой", "Чистовой", "Сверление"};
                    QVERIFY(stages.contains(button->text()));
                    QVERIFY(programs.contains(step.left(3)));
                    if (step.startsWith("020."))
                    {
                        row = i;
                        id = step;
                        frame = block;
                    }
                }
            }
            QVERIFY(expected.isEmpty() && numbers.isEmpty() && row >= 0);
            table->setCurrentCell(row, 0);
            QToolButton* target = nullptr;
            for (auto* button : links())
                if (button->accessibleName().startsWith(id + " "))
                    target = button;
            QTRY_VERIFY(target && target->isVisible());
            screenshot(w, "applied-profile");
            QTest::mouseClick(target, Qt::LeftButton);
            QTRY_VERIFY(w.inspection->isVisible());
            QCOMPARE(w.inspection->setupIndex(), 1);
            QCOMPARE(w.inspection->selectedTransitions(), QSet<QString>{id});
            QVERIFY(w.inspection->code->textCursor().block().text().startsWith(frame + " "));
            auto* manager = w.inspection->findChild<QTreeWidget*>("machiningTree");
            QVERIFY(manager && manager->currentItem() && manager->currentItem()->parent());
            auto* pass = manager->currentItem();
            auto* step = pass->parent()->parent();
            QVERIFY(step && step->text(0).startsWith(id + " "));
            QTRY_VERIFY(manager->viewport()->rect().contains(manager->visualItemRect(pass).center()));
            if (manager->visualItemRect(pass).bottom() - manager->visualItemRect(step).top() < manager->viewport()->height())
                QTRY_VERIFY(manager->visualItemRect(step).top() >= 0);
            w.selectMachiningSection(2);
            QCOMPARE(table->currentRow(), row);
            QVERIFY(uses->currentRow() >= 0);
            QCOMPARE(uses->item(uses->currentRow(), 0)->text(), QString("020"));
            QCOMPARE(w.parameters().json(), before.json());
            // A failed recalculation must never leave the old NC entries clickable.
            table->setCurrentCell(1, 0);
            tech->findChild<QDoubleSpinBox*>("profileToolNo")->setValue(table->item(0, 0)->text().toInt());
            QTRY_VERIFY(links().isEmpty());
            QTRY_VERIFY(!w.isReady());
        }
    }

    void toolShoulders()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(root.filePath("Модели/Втулка с расточкой 28 мм.step")));
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(2);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* tools = tech->findChild<QTableWidget*>("profileToolLibrary");
        auto* sheet = tech->findChild<pf::ui::ProfileSection*>("profileSection");
        auto* model = tech->findChild<pf::ui::Part3D*>("profile3D");
        QVERIFY(tools && sheet && model);
        const auto profile = pf::profileOf(w.parameters());
        for (const bool inside : {false, true})
        {
            tech->findChild<QToolButton*>("processProfileview2D")->click();
            const auto& chain = inside ? profile.inner : profile.outer;
            QStringList cylinders;
            for (const auto& land : chain)
                cylinders << land.id;
            if (!inside)
                cylinders << "front" << "back";
            tools->setCurrentCell(inside ? 1 : 0, 0);
            QTRY_VERIFY(sheet->isVisible());
            const auto image = sheet->grab().toImage();
            const auto tinted = [&](double z, double r) {
                const auto p = (sheet->projectPoint(z, r) * image.devicePixelRatio()).toPoint();
                for (int dx = -3; dx <= 3; ++dx)
                    if (hasAccentTint(image.pixelColor(p.x() + dx, p.y()), pf::ui::accentColor()))
                        return true;
                return false;
            };
            for (int side : {-1, 1})
            {
                QCOMPARE(tinted(-104, side * 55), !inside);
                QCOMPARE(tinted(-88, side * 30), inside);
            }
            tech->findChild<QToolButton*>("processProfileview3D")->click();
            QTRY_VERIFY(model->isVisible() && model->isValid());
            model->alignToPlane(Qt::ZAxis, inside);
            QTRY_VERIFY(std::abs(model->viewRotation().rotatedVector({1, 0, 0}).z() - (inside ? -1 : 1)) < 1.e-5);
            const int withShoulder = highlightedSurfacePixels(model);
            model->setHighlightedSurfaces(cylinders);
            QVERIFY(withShoulder > highlightedSurfacePixels(model) + 100);
        }
    }

    void saveAsUsesPendingSurfaceDimension()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto base = tmp.filePath("Base.pfpart");
        const auto copy = tmp.filePath("Copy.pfpart");
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(root.filePath("Модели/Втулка с расточкой 28 мм.step")));
        QTRY_VERIFY(w.isReady());
        QVERIFY(w.saveProject(base));
        const auto before = pf::profileOf(w.parameters());
        const auto id = before.inner.first().id;
        QCOMPARE(before.land(id)->diameter.nominal, 47.3);

        w.selectMachiningSection(2);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        QVERIFY(tech);
        auto* tools = tech->findChild<QTableWidget*>("profileToolLibrary");
        auto* uses = tech->findChild<QTableWidget*>("toolSurfaces");
        auto* saveAs = w.findChild<QAction*>("saveProjectAs");
        auto* save = w.findChild<QAction*>("saveProject");
        QVERIFY(tools && uses && saveAs && save && saveAs->isEnabled() && !save->isEnabled());
        tools->setCurrentCell(toolRow(tools, "boring"), 0);
        QTRY_COMPARE(uses->rowCount(), 2);
        const int row = toolRow(uses, id);
        QVERIFY(row >= 0);
        auto* item = uses->item(row, 2);
        QVERIFY(item);
        uses->scrollToItem(item);
        const auto center = uses->visualItemRect(item).center();
        QTest::mouseClick(uses->viewport(), Qt::LeftButton, Qt::NoModifier, center);
        QTest::mouseDClick(uses->viewport(), Qt::LeftButton, Qt::NoModifier, center);
        auto* field = qobject_cast<QLineEdit*>(QApplication::focusWidget());
        QVERIFY(field && field->objectName() == "toolSurfaceEdit");
        QTest::keyClicks(field, "48,5");
        QCOMPARE(field->text(), QString("48,5"));
        QCOMPARE(pf::profileOf(w.parameters()).land(id)->diameter.nominal, 47.3);

        const bool previous = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        const auto restore = qScopeGuard([&] { QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, previous); });
        QString title, selectedFile;
        QTimer::singleShot(0, &w, [&]
        {
            if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
            {
                title = dialog->windowTitle();
                selectedFile = QFileInfo(dialog->selectedFiles().value(0)).fileName();
                dialog->selectFile(copy);
                QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
            }
        });
        QTest::keyClick(field, Qt::Key_S, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY2(QFile::exists(copy), qPrintable("Save As did not write the copy; dialog title: " + title));
        QCOMPARE(pf::profileOf(pf::readPartFile(copy).parameters).land(id)->diameter.nominal, 48.5);
        QCOMPARE(pf::profileOf(pf::readPartFile(base).parameters).land(id)->diameter.nominal, 47.3);
        QCOMPARE(title, QString("Сохранить исполнение"));
        QVERIFY2(selectedFile.endsWith(" 116 мм.pfpart"), qPrintable(selectedFile));
    }

    void toolSurfaceEditing()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto file = tmp.filePath("Изменение из инструментов.pfpart");
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        pf::ui::Window w;
        QVERIFY(showActive(w));
        w.setParameters(pf::importStep(root.filePath("Модели/Втулка с расточкой 28 мм.step")), false);
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(2);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* tools = tech->findChild<QTableWidget*>("profileToolLibrary");
        auto* uses = tech->findChild<QTableWidget*>("toolSurfaces");
        auto* all = tech->findChild<QPushButton*>("showAssignedSurfaces");
        QVERIFY(uses && tools && all);
        tools->setCurrentCell(toolRow(tools, "boring"), 0);
        QTRY_COMPARE(uses->rowCount(), 2);
        QVERIFY(!all->isVisible());
        const auto before = pf::profileOf(w.parameters());
        const auto dependent = before.inner.first().id, other = before.inner.last().id;
        QVERIFY(before.derivedBoreLength(dependent));
        const int bore = toolRow(uses, dependent), counterbore = toolRow(uses, other);
        QVERIFY(bore >= 0 && counterbore >= 0);
        const auto select = [uses](int row, int column, bool edit = false)
        {
            auto* item = uses->item(row, column);
            uses->scrollToItem(item);
            const auto pt = uses->visualItemRect(item).center();
            QTest::mouseClick(uses->viewport(), Qt::LeftButton, {}, pt);
            if (edit)
                QTest::mouseDClick(uses->viewport(), Qt::LeftButton, {}, pt);
        };
        const auto field = [] { return qobject_cast<QLineEdit*>(QApplication::focusWidget()); };
        select(bore, 1);
        QVERIFY(all->isVisible() && !field());
        QTest::keyClick(uses, Qt::Key_F2);
        QVERIFY(field() && field()->objectName() == "toolSurfaceEdit");
        field()->insert("Сквозное");
        QTest::keyClick(field(), Qt::Key_Return);
        QTRY_VERIFY(w.isReady());
        QCOMPARE(pf::profileOf(w.parameters()).label(dependent), QString("Сквозное"));
        QCOMPARE(uses->item(bore, 1)->text(), QString("Сквозное"));
        select(bore, 2, true);
        QVERIFY(field());
        field()->insert("30");
        QTest::keyClick(field(), Qt::Key_Escape);
        QCOMPARE(pf::profileOf(w.parameters()).land(dependent)->diameter.nominal, 47.3);
        select(bore, 2, true);
        QVERIFY(field());
        field()->insert("48,1234");
        QVERIFY(!w.saveProject(file));
        QVERIFY(!QFile::exists(file) && !w.isReady());
        QCOMPARE(uses->item(bore, 2)->text(), QString("48,1234"));
        QCOMPARE(pf::profileOf(w.parameters()).land(dependent)->diameter.nominal, 47.3);
        select(bore, 2, true);
        QVERIFY(field());
        field()->insert("48,5");
        QVERIFY(w.saveProject(file));
        QCOMPARE(pf::profileOf(pf::readPartFile(file).parameters).land(dependent)->diameter.nominal, 48.5);
        QTRY_VERIFY(w.isReady());
        select(counterbore, 3, true);
        QVERIFY(field());
        field()->insert("29");
        tools->setFocus();
        QTRY_VERIFY(w.isReady());
        QCOMPARE(pf::profileOf(w.parameters()).land(dependent)->length.nominal, 87.);
        select(bore, 3, true);
        QVERIFY(field() && field()->objectName() == "newTotalLength");
        field()->selectAll();
        field()->insert("86");
        QTest::keyClick(field(), Qt::Key_Return);
        QTRY_VERIFY(w.isReady());
        QCOMPARE(uses->item(bore, 3)->text(), QString("86"));
        QCOMPARE(uses->item(counterbore, 3)->text(), QString("30"));
        QCOMPARE(selectedToolId(tools), QString("boring"));
        QCOMPARE(uses->currentRow(), bore);
        QTest::mouseClick(all, Qt::LeftButton);
        QVERIFY(uses->currentRow() < 0 && !all->isVisible());

        w.selectPage(0);
        auto* pane = profileEditor(w, dependent + "/diameter");
        QVERIFY(pane && pane->nominal->text() == "48,5");
        pane->nominal->selectAll();
        QTest::keyClicks(pane->nominal, "49");
        QTest::keyClick(pane->nominal, Qt::Key_Return);
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(2);
        QCOMPARE(uses->item(bore, 2)->text(), QString("49"));
        QCOMPARE(uses->item(bore, 1)->text(), QString("Сквозное"));
    }
    void toolCatalogPreview()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        pf::ui::Window w;
        QVERIFY(showActive(w));
        w.setParameters(pf::importStep(root.filePath("Модели/Втулка с расточкой 28 мм.step")), false);
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(2);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* tools = tech->findChild<QTableWidget*>("profileToolLibrary");
        auto* uses = tech->findChild<QTableWidget*>("toolSurfaces");
        auto* title = tech->findChild<QLabel*>("toolAssignmentsTitle");
        auto* opening = tech->findChild<QLabel*>("toolWidthCheck");
        auto* depth = tech->findChild<QLabel*>("toolDepthCheck");
        auto* reach = tech->findChild<QDoubleSpinBox*>("profileReach");
        auto* add = tech->findChild<QPushButton*>("addStandardTool");
        auto* query = tech->findChild<QLineEdit*>("standardToolSearch");
        auto* apply = tech->findChild<QPushButton*>("applyToolAssignment");
        auto* stock = tech->findChild<QComboBox*>("profileStockType");
        auto* section = tech->findChild<QAction*>("processProfilemodelSection");
        QVERIFY(tools && uses && title && opening && depth && reach && add && query && apply && stock && section);
        tools->setCurrentCell(toolRow(tools, "boring"), 0);
        QVERIFY(opening->isVisible() && depth->isVisible());
        QCOMPARE(opening->text(), "С отводом Ø41");
        QCOMPARE(depth->text(), "Нужно 88,4 мм");
        reach->setValue(50);
        QTRY_COMPARE(depth->text(), "Не хватает 38,4 мм");
        reach->setValue(125);
        QTRY_VERIFY(w.isReady());

        const auto before = w.parameters();
        openToolCatalog(tech);
        query->setText("Ø45");
        auto* preview = tech->findChild<QWidget*>("catalogPreview");
        auto* drawing = tech->findChild<QWidget*>("catalogToolDrawing");
        auto* catalog = tech->findChild<QTableWidget*>("standardToolLibrary");
        QVERIFY(preview && preview->isVisible() && drawing && drawing->isVisible() && catalog);
        QVERIFY(!tech->findChild<QLabel*>("catalogDimensions"));
        const auto size = [&] {
            auto* cell = catalog->item(catalog->currentRow(), 1);
            return cell ? cell->text() : QString();
        };
        QVERIFY(!uses->isVisible() && !title->isVisible() && !apply->isVisible());
        QVERIFY(!tech->findChild<pf::ui::ProfileSection*>()->isVisible());
        QCOMPARE(size(), "45");
        query->setText("A40T");
        QCOMPARE(size(), "50");
        query->setText("A32T");
        QCOMPARE(size(), "40");
        QVERIFY(!tech->findChild<QLabel*>("catalogConstraint")->isVisible());
        QCOMPARE(w.parameters().json(), before.json());
        add->click();
        QTRY_VERIFY(tools->isVisible() && uses->isVisible() && apply->isVisible());
        QVERIFY(!preview->isVisible() && !apply->isEnabled());
        QCOMPARE(uses->currentRow(), -1);
        QVERIFY(uses->mapTo(tech, QPoint()).x() == tools->mapTo(tech, QPoint()).x());
        uses->setCurrentCell(1, 1);
        QVERIFY(apply->isEnabled());
        QCOMPARE(title->text(), "Черновой и чистовой");
        QCOMPARE(depth->text(), "Нужно 28 мм");
        const auto fontSize = pf::ui::interfaceFontSize();
        const auto restoreFont = qScopeGuard([&] { pf::ui::setInterfaceFontSize(fontSize); });
        auto* splitter = tech->findChild<QSplitter*>();
        QVERIFY(splitter);
        pf::ui::setInterfaceFontSize(11);
        w.resize(960, 510);
        QApplication::processEvents();
        splitter->setSizes({1, tech->width()});
        QApplication::processEvents();
        QCOMPARE(uses->currentRow(), 1);
        QVERIFY(apply->isEnabled());
        for (auto* area : tech->findChildren<QScrollArea*>())
            if (area->isVisible() && area->isAncestorOf(tools))
                QTRY_COMPARE(area->horizontalScrollBar()->maximum(), 0);
        QTRY_VERIFY(uses->columnWidth(1) >= uses->fontMetrics().horizontalAdvance("Отверстие"));
        QTRY_VERIFY(tools->columnWidth(3) >= tools->fontMetrics().horizontalAdvance("010") + 20);
        for (auto* check : {opening, depth})
            if (check->isVisible())
                QTRY_VERIFY(check->height() >= check->heightForWidth(check->width()));
        pf::ui::setInterfaceFontSize(fontSize);
        const auto source = pf::profileOf(before);
        const auto copied = pf::profileOf(w.parameters());
        QCOMPARE(copied.tools.size(), source.tools.size() + 1);
        QCOMPARE(copied.cuts.size(), source.cuts.size());
        for (int i = 0; i < source.cuts.size(); ++i)
            QCOMPARE(copied.cuts[i].tool, source.cuts[i].tool);

        w.selectMachiningSection(1);
        stock->setCurrentIndex(1);
        w.selectMachiningSection(2);
        const auto solid = w.parameters().json();
        openToolCatalog(tech);
        query->setText("Ø45");
        QVERIFY(!uses->isVisible() && !title->isVisible());
        QCOMPARE(size(), "45");
        const bool sectionBefore = section->isChecked();
        query->setText("Ø25");
        QCOMPARE(size(), "25");
        QCOMPARE(section->isChecked(), sectionBefore);
        query->setText("Ø25-no-match");
        QVERIFY(!drawing->isVisible() && catalog->currentRow() < 0 && !add->isEnabled());
        QCOMPARE(w.parameters().json(), solid);
    }

    void narrowCatalogShowsDrillDimensions()
    {
        const auto fontSize = pf::ui::interfaceFontSize();
        const auto restore = qScopeGuard([&] { pf::ui::setInterfaceFontSize(fontSize); });
        pf::ui::setInterfaceFontSize(11);
        pf::ui::ToolCatalog catalog(nullptr);
        catalog.reload();
        catalog.resize(426, 456);
        catalog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&catalog));
        auto* rows = catalog.findChild<QTableWidget*>("standardToolLibrary");
        QVERIFY(rows);
        auto font = rows->font();
        font.setBold(true);
        const QFontMetrics bold(font);
        for (const int filter : {0, int(pf::ui::ToolKind::Drill) + 1})
        {
            catalog.browse(filter);
            QTRY_COMPARE(rows->horizontalScrollBar()->maximum(), 0);
            const auto drills = rows->findItems("Свёрла", Qt::MatchExactly);
            QVERIFY(!drills.isEmpty());
            const int group = drills.first()->row();
            const auto* length = filter ? rows->horizontalHeaderItem(2) : rows->item(group, 2);
            QCOMPARE(length->text().simplified(), QString("Рабочая длина, мм"));
            const auto label = bold.size(0, length->text());
            QVERIFY(label.width() <= rows->columnWidth(2));
            QVERIFY(label.height() <= (filter ? rows->horizontalHeader()->height() : rows->rowHeight(group)));
            const auto* angle = rows->item(group + 1, 3);
            QVERIFY(angle && angle->text().endsWith("°"));
            QVERIFY(rows->columnWidth(3) >= rows->fontMetrics().horizontalAdvance(angle->text()) + 16);
        }
    }

    void newToolKeepsDimensionsPerKind()
    {
        using pf::ui::ToolCatalog;
        using pf::ui::ToolKind;
        ToolCatalog catalog(nullptr);
        std::optional<pf::ProfileTool> added;
        connect(&catalog, &ToolCatalog::copyRequested, &catalog, [&](const auto& t) { added = t; });
        const auto start = int(ToolKind::Drill) + 1; // The filter starts with "All".
        QTimer::singleShot(0, &catalog, [&] {
            auto* dialog = catalog.findChild<QDialog*>("catalogEditor");
            QVERIFY(dialog);
            const auto close = qScopeGuard([dialog] { if (dialog->isVisible()) dialog->reject(); });
            auto* type = dialog->findChild<QComboBox*>("catalogKind");
            auto* depth = dialog->findChild<QDoubleSpinBox*>("catalogReach");
            auto* radius = dialog->findChild<QDoubleSpinBox*>("catalogRadius");
            auto* save = dialog->findChild<QPushButton*>("saveCatalogTool");
            QVERIFY(type && depth && radius && save);
            QCOMPARE(type->currentIndex(), int(ToolKind::Drill));
            depth->setValue(85.);
            type->setCurrentIndex(int(ToolKind::Boring));
            depth->setValue(95.);
            radius->setValue(.8);
            type->setCurrentIndex(int(ToolKind::Grooving));
            depth->setValue(7.5);
            radius->setValue(.4);
            type->setCurrentIndex(int(ToolKind::Outside));
            QVERIFY(depth->isHidden());
            radius->setValue(.2);
            type->setCurrentIndex(int(ToolKind::Drill));
            QCOMPARE(depth->value(), 85.);
            QCOMPARE(depth->accessibleName(), QString("Рабочая длина, мм"));
            QVERIFY(depth->toolTip().contains("от торца до острия"));
            type->setCurrentIndex(int(ToolKind::Boring));
            QCOMPARE(depth->value(), 95.);
            QCOMPARE(radius->value(), .8);
            type->setCurrentIndex(int(ToolKind::Grooving));
            QCOMPARE(depth->value(), 7.5);
            QCOMPARE(radius->value(), .4);
            type->setCurrentIndex(int(ToolKind::Outside));
            QCOMPARE(radius->value(), .2);
            type->setCurrentIndex(int(ToolKind::Drill));
            QVERIFY(save->isEnabled());
            save->click();
        });
        catalog.createForProject(start);
        QVERIFY(added && added->drill);
        QCOMPARE(added->reach, 85.);

        // A new entry starts from the catalog defaults.
        QTimer::singleShot(0, &catalog, [&] {
            auto* dialog = catalog.findChild<QDialog*>("catalogEditor");
            QVERIFY(dialog);
            dialog->reject();
            auto* depth = dialog->findChild<QDoubleSpinBox*>("catalogReach");
            QVERIFY(depth);
            QCOMPARE(depth->value(), pf::StandardDrillReach);
        });
        catalog.createForProject(start);
    }

    void projectToolsAndUserLibrary()
    {
        QSettings settings;
        settings.beginGroup("tools/templates");
        const auto initial = settings.childKeys();
        const auto clean = qScopeGuard([&] {
            for (const auto& key : settings.childKeys())
                if (!initial.contains(key))
                    settings.remove(key);
        });
        auto p = pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"));
        auto profile = pf::profileOf(p);
        auto spare = profile.tools.first();
        spare.id = "spare";
        spare.name = "Резец для проверки библиотеки";
        spare.number = 49;
        spare.corrector = 7;
        spare.noseRadius = .7;
        profile.tools.append(spare);
        p.set("turning", profile.json());
        pf::ui::Window w;
        QVERIFY(showActive(w));
        w.setParameters(p, false);
        w.selectMachiningSection(2);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* list = tech->findChild<QTableWidget*>("profileToolLibrary");
        auto* catalog = tech->findChild<QTableWidget*>("standardToolLibrary");
        auto* add = tech->findChild<QPushButton*>("addStandardTool");
        QVERIFY(list && list->isVisible() && catalog && add);
        const auto context = [](QTableWidget* t, int row)
        {
            t->scrollToItem(t->item(row, 0));
            const auto pos = t->visualItemRect(t->item(row, 0)).center();
            QContextMenuEvent event(QContextMenuEvent::Mouse, pos, t->viewport()->mapToGlobal(pos));
            QApplication::sendEvent(t->viewport(), &event);
            return qobject_cast<QMenu*>(QApplication::activePopupWidget());
        };
        const auto choose = [](QMenu* menu, const char* name)
        {
            auto* action = menu->findChild<QAction*>(name);
            QVERIFY(action && action->isEnabled());
            QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(action).center());
        };
        bool confirmed = false;
        const auto respond = [&](bool accept)
        {
            confirmed = false;
            QTimer::singleShot(0, &w, [&, accept] {
                auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                if (box)
                {
                    if (accept)
                        for (auto* b : box->buttons())
                            if (box->buttonRole(b) == QMessageBox::AcceptRole)
                            {
                                confirmed = true;
                                b->click();
                                return;
                            }
                    box->reject();
                }
            });
        };
        const auto before = w.parameters().json();
        auto* menu = context(list, toolRow(list, profile.cuts.first().tool));
        QVERIFY(menu && menu->findChild<QAction*>("deleteProjectTool"));
        QVERIFY(!menu->findChild<QAction*>("deleteProjectTool")->isEnabled());
        menu->close();
        menu = context(list, toolRow(list, spare.id));
        QVERIFY(menu && menu->isVisible());
        QCOMPARE(selectedToolId(list), spare.id);
        QCOMPARE(settings.childKeys(), initial);
        auto* save = menu->findChild<QAction*>("saveToolTemplate");
        QVERIFY(save && save->isEnabled());
        menu->close();
        QVERIFY(!tech->findChild<QPushButton*>("saveProjectToolToCatalog"));
        openToolCatalog(tech);
        auto* search = tech->findChild<QLineEdit*>("standardToolSearch");
        search->setText(spare.name);
        QCOMPARE(catalog->currentRow(), -1);
        QVERIFY(!add->isEnabled() && catalog->findItems(spare.name, Qt::MatchStartsWith).isEmpty());
        QCOMPARE(catalog->selectionMode(), QAbstractItemView::SingleSelection);
        QTest::keyClick(catalog, Qt::Key_Delete);
        QTest::mouseClick(tech->findChild<QPushButton*>("cancelCatalogPicker"), Qt::LeftButton);
        QTRY_VERIFY(list->isVisible());
        QCOMPARE(selectedToolId(list), spare.id);
        QCOMPARE(w.parameters().json(), before);
        QCOMPARE(settings.childKeys(), initial);
        for (const bool accept : {false, true})
        {
            menu = context(list, toolRow(list, spare.id));
            QVERIFY(menu);
            QTimer::singleShot(0, &w, [&, accept] {
                auto* editor = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(editor);
                const auto close = qScopeGuard([editor] { if (editor->isVisible()) editor->reject(); });
                QCOMPARE(editor->findChild<QLineEdit*>("catalogName")->text(), spare.name);
                QCOMPARE(editor->findChild<QDoubleSpinBox*>("catalogRadius")->value(), spare.noseRadius);
                auto* button = editor->findChild<QPushButton*>("saveCatalogTool");
                QVERIFY(button && button->isEnabled() && button->text() == "Сохранить в каталог");
                if (accept)
                    button->click();
            });
            choose(menu, "saveToolTemplate");
            QCOMPARE(settings.childKeys().size(), initial.size() + int(accept));
            QCOMPARE(w.parameters().json(), before);
        }
        menu = context(list, toolRow(list, spare.id));
        QVERIFY(menu && !menu->findChild<QAction*>("saveToolTemplate")->isEnabled());
        menu->close();
        openToolCatalog(tech);
        search->setText(spare.name);
        QTRY_VERIFY(catalog->currentRow() >= 0);
        QCOMPARE(catalog->item(catalog->currentRow(), 0)->text(), spare.name);
        auto* matches = tech->findChild<QLabel*>("catalogProjectMatches");
        QVERIFY(matches && matches->isVisible() && matches->text().contains("T49"));
        QCOMPARE(add->text(), "Добавить копию");
        add->click();
        QTRY_VERIFY(list->isVisible());
        const auto copied = pf::profileOf(w.parameters());
        const auto id = selectedToolId(list);
        QVERIFY(copied.tool(id) && id != spare.id);
        QCOMPARE(copied.tool(id)->name, spare.name);
        QCOMPARE(copied.tool(id)->noseRadius, spare.noseRadius);
        QVERIFY(copied.tool(id)->number != spare.number);
        QCOMPARE(copied.tool(id)->corrector, 1);
        QCOMPARE(copied.tools.size(), profile.tools.size() + 1);
        for (int i = 0; i < copied.cuts.size(); ++i)
            QCOMPARE(copied.cuts[i].tool, profile.cuts[i].tool);

        // A copy must be independent from the moment it appears, even
        // while it matches the template and the original project tool.
        auto* radius = tech->findChild<QDoubleSpinBox*>("profileNose");
        QVERIFY(radius);
        list->setCurrentCell(toolRow(list, id), 0);
        list->setFocus();
        QTest::keyClick(list, Qt::Key_F2);
        QTest::keyClick(w.windowHandle(), Qt::Key_Tab);
        QTRY_VERIFY(radius->hasFocus());
        QTest::keyClicks(radius, "0.35");
        QTest::keyClick(radius, Qt::Key_Return);
        QTRY_COMPARE(pf::profileOf(w.parameters()).tool(id)->noseRadius, .35);
        QCOMPARE(pf::profileOf(w.parameters()).tool(spare.id)->noseRadius, .7);
        openToolCatalog(tech);
        QVERIFY(search->text().isEmpty());
        search->setText(spare.name);
        QTRY_VERIFY(catalog->currentRow() >= 0);
        QCOMPARE(catalog->item(catalog->currentRow(), 3)->text(), pf::localized(.7));
        QCOMPARE(matches->text(), "В проекте · T49");
        QCOMPARE(catalog->findItems(spare.name, Qt::MatchExactly).size(), 1);
        QTest::keyClick(search, Qt::Key_Escape);
        QTRY_VERIFY(list->isVisible());
        QCOMPARE(selectedToolId(list), id);
        list->setFocus();
        QTest::keyClick(w.windowHandle(), Qt::Key_Z, Qt::ControlModifier);
        QTRY_COMPARE(pf::profileOf(w.parameters()).json(), copied.json());
        list->setFocus();
        respond(false);
        QTest::keyClick(list, Qt::Key_Delete);
        QVERIFY(toolRow(list, id) >= 0);
        menu = context(list, toolRow(list, id));
        QVERIFY(menu);
        respond(true);
        choose(menu, "deleteProjectTool");
        QVERIFY(confirmed && toolRow(list, id) == -1 && toolRow(list, spare.id) >= 0);
        QTest::keyClick(w.windowHandle(), Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(pf::profileOf(w.parameters()).json(), copied.json());
        QTest::keyClick(w.windowHandle(), Qt::Key_Y, Qt::ControlModifier);
        withLibrarySettings(w, [&](QDialog* dialog)
        {
            auto* entries = dialog->findChild<QTableWidget*>("standardToolLibrary");
            dialog->findChild<QLineEdit*>("standardToolSearch")->setText(spare.name);
            QVERIFY(entries->currentRow() >= 0);
            menu = context(entries, entries->currentRow());
            QVERIFY(menu);
            respond(true);
            choose(menu, "deleteToolTemplate");
        });
        QVERIFY(confirmed && toolRow(list, spare.id) >= 0);
        QCOMPARE(settings.childKeys(), initial);
        QCOMPARE(w.parameters().json(), before);

        // A project-only draft must not appear in another document or in the persistent library.
        QVERIFY(list->isVisible());
        const auto create = [&](const QString& name)
        {
            auto* plus = tech->findChild<QPushButton*>("profileAddTool");
            QTest::mouseClick(plus, Qt::LeftButton);
            auto* menu = plus->findChild<QMenu*>("addProjectToolMenu");
            QTRY_VERIFY(menu && menu->isVisible());
            auto* createHere = menu->findChild<QAction*>("createProjectTool");
            QVERIFY(createHere);
            QTimer::singleShot(0, &w, [name] {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                const auto close = qScopeGuard([dialog] { if (dialog->isVisible()) dialog->reject(); });
                auto* button = dialog->findChild<QPushButton*>("saveCatalogTool");
                QVERIFY(button && button->text() == "Добавить в проект");
                dialog->findChild<QLineEdit*>("catalogName")->setText(name);
                QVERIFY(button->isEnabled());
                button->click();
            });
            QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(createHere).center());
            QCOMPARE(pf::profileOf(w.parameters()).tools.last().name, name);
        };
        create("Локальная копия A");
        const auto first = selectedToolId(list);
        create("Локальная копия B");
        const auto second = selectedToolId(list);
        QCOMPARE(settings.childKeys(), initial);
        QVERIFY(first != second);
        const auto selectMany = [](QTableWidget* table, const QList<int>& indexes) {
            table->clearSelection();
            for (const int index : indexes)
            {
                QVERIFY(index >= 0);
                table->selectionModel()->select(table->model()->index(index, 0),
                                                QItemSelectionModel::Select | QItemSelectionModel::Rows);
            }
            QCOMPARE(table->selectionModel()->selectedRows().size(), indexes.size());
            table->setFocus();
        };
        openToolCatalog(tech);
        search->setText("Локальная копия");
        QVERIFY(catalog->findItems("Локальная копия", Qt::MatchStartsWith).isEmpty());
        QVERIFY(!add->isEnabled() && !matches->isVisible());
        QCOMPARE(settings.childKeys(), initial);
        withLibrarySettings(w, [&](QDialog* dialog)
        {
            importLibraryTool(dialog, "Локальная копия A");
            importLibraryTool(dialog, "Локальная копия B");
            QCOMPARE(settings.childKeys().size(), initial.size() + 2);
            auto* entries = dialog->findChild<QTableWidget*>("standardToolLibrary");
            dialog->findChild<QComboBox*>("standardToolFilter")->setCurrentIndex(1);
            QList<int> selected;
            for (const auto* item : entries->findItems("Локальная копия", Qt::MatchStartsWith))
                selected.append(item->row());
            QCOMPARE(selected.size(), 2);
            auto samples = entries->findItems("Наружный чистовой резец", Qt::MatchExactly);
            QVERIFY(!samples.isEmpty());
            selected.append(samples.first()->row());
            selectMany(entries, selected);
            respond(true);
            QTest::keyClick(entries, Qt::Key_Delete);
            QVERIFY(confirmed);
            QCOMPARE(settings.childKeys(), initial);
            QVERIFY(!entries->findItems("Наружный чистовой резец", Qt::MatchExactly).isEmpty());
        });
        QTest::keyClick(search, Qt::Key_Escape);
        QTRY_VERIFY(list->isVisible());
        selectMany(list, {toolRow(list, first), toolRow(list, second), toolRow(list, profile.cuts.first().tool)});
        auto* heading = tech->findChild<QLabel*>("toolHeading");
        QVERIFY(heading && heading->text().contains("Выбрано 3") && heading->text().contains("Свободно 2"));
        QVERIFY(!tech->findChild<QTableWidget*>("toolSurfaces")->isVisible());
        respond(true);
        QTest::keyClick(list, Qt::Key_Delete);
        QVERIFY(confirmed);
        QCOMPARE(w.parameters().json(), before);
        QTest::keyClick(w.windowHandle(), Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(pf::profileOf(w.parameters()).tools.size(), profile.tools.size() + 2);
        QTRY_VERIFY(w.isReady());
        w.setParameters(p, false);
        w.selectMachiningSection(2);
        openToolCatalog(tech);
        QVERIFY(catalog->findItems("Локальная копия", Qt::MatchStartsWith).isEmpty());
    }

    void librarySampleEditAndReset()
    {
        QSettings settings;
        settings.beginGroup("tools/exampleOverrides");
        const auto initial = settings.childKeys();
        const auto clean = qScopeGuard([&] {
            for (const auto& key : settings.childKeys())
                if (!initial.contains(key))
                    settings.remove(key);
        });
        const QString original = "Наружный чистовой резец", changed = "Чистовой резец R0,35";
        pf::ui::Window w;
        QVERIFY(showActive(w));
        withLibrarySettings(w, [&](QDialog* dialog)
        {
            QVERIFY(!dialog->findChild<QPushButton*>("importProjectTool"));
            auto* table = dialog->findChild<QTableWidget*>("standardToolLibrary");
            auto* edit = dialog->findChild<QPushButton*>("editCatalogTool");
            QVERIFY(table && edit);
            const auto items = table->findItems(original, Qt::MatchExactly);
            QCOMPARE(items.size(), 1);
            QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, table->visualItemRect(items.first()).center());
            QVERIFY(edit->isEnabled());
            QTimer::singleShot(0, dialog, [&]
            {
                auto* editor = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(editor && editor != dialog);
                const auto close = qScopeGuard([editor] { if (editor->isVisible()) editor->reject(); });
                auto* name = editor->findChild<QLineEdit*>("catalogName");
                auto* radius = editor->findChild<QDoubleSpinBox*>("catalogRadius");
                auto* save = editor->findChild<QPushButton*>("saveCatalogTool");
                QVERIFY(name && radius && save && !save->isEnabled());
                name->setText(changed);
                radius->setValue(.35);
                QVERIFY(save->isEnabled());
                save->click();
            });
            edit->click();
            QCOMPARE(table->findItems(changed, Qt::MatchExactly).size(), 1);
            QVERIFY(table->findItems(original, Qt::MatchExactly).isEmpty());
        });
        QCOMPARE(settings.childKeys().size(), initial.size() + 1);
        pf::ui::Window next;
        QVERIFY(showActive(next));
        QVERIFY(next.openProject(QFINDTESTDATA("data/step/flanged-shaft.step")));
        next.selectMachiningSection(2);
        auto* tech = next.findChild<pf::ui::ProfileView*>("profileTechnology");
        openToolCatalog(tech);
        auto* catalog = tech->findChild<QTableWidget*>("standardToolLibrary");
        tech->findChild<QLineEdit*>("standardToolSearch")->setText(changed);
        QTRY_VERIFY(catalog->isVisible() && catalog->currentRow() >= 0);
        QCOMPARE(catalog->item(catalog->currentRow(), 3)->text(), "0,35");
        tech->findChild<QPushButton*>("addStandardTool")->click();
        const auto saved = next.parameters();
        const auto project = pf::profileOf(saved);
        QCOMPARE(project.tools.last().name, changed);
        QCOMPARE(project.tools.last().noseRadius, .35);
        withLibrarySettings(next, [&](QDialog* dialog)
        {
            auto* table = dialog->findChild<QTableWidget*>("standardToolLibrary");
            dialog->findChild<QLineEdit*>("standardToolSearch")->setText(changed);
            auto* reset = dialog->findChild<QPushButton*>("removeLibraryTool");
            QVERIFY(reset && reset->isVisible() && reset->text().contains("Вернуть"));
            reset->click();
            QVERIFY(table->findItems(changed, Qt::MatchExactly).isEmpty());
            QCOMPARE(table->findItems(original, Qt::MatchExactly).size(), 1);
        });
        QCOMPARE(settings.childKeys(), initial);
        QCOMPARE(next.parameters(), saved);
        QTest::keyClick(next.windowHandle(), Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(pf::profileOf(next.parameters()).tools.size(), project.tools.size() - 1);
        QCOMPARE(settings.childKeys(), initial);
    }

    void catalogCreationEditingAndCancel()
    {
        QSettings settings;
        settings.beginGroup("tools/templates");
        const auto initial = settings.childKeys();
        const auto clean = qScopeGuard([&] {
            for (const auto& key : settings.childKeys())
                if (!initial.contains(key))
                    settings.remove(key);
        });
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(root.filePath("Модели/Втулка с расточкой 28 мм.step")));
        w.selectMachiningSection(2);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* plus = tech->findChild<QPushButton*>("profileAddTool");
        auto* filter = tech->findChild<QComboBox*>("toolFilter");
        auto* create = tech->findChild<QPushButton*>("newCatalogTool");
        auto* edit = tech->findChild<QPushButton*>("editCatalogTool");
        auto* type = tech->findChild<QComboBox*>("standardToolFilter");
        auto* catalog = tech->findChild<QTableWidget*>("standardToolLibrary");
        auto* copy = tech->findChild<QPushButton*>("addStandardTool");
        auto* search = tech->findChild<QLineEdit*>("standardToolSearch");
        auto* list = tech->findChild<QTableWidget*>("profileToolLibrary");
        auto* picker = tech->findChild<QComboBox*>("profileCutTool");
        auto* cuts = tech->findChild<QListWidget*>("profileSurfaces");
        auto* feed = tech->findChild<QDoubleSpinBox*>("profileFeed");
        QVERIFY(plus && filter && !create && !edit && type && catalog && copy && search && list && picker && cuts && feed);
        const auto before = w.parameters().json();
        filter->setCurrentIndex(2);
        QTest::mouseClick(plus, Qt::LeftButton);
        auto* menu = plus->findChild<QMenu*>("addProjectToolMenu");
        QTRY_VERIFY(menu && menu->isVisible());
        auto* browse = menu->findChild<QAction*>("addFromCatalog");
        QVERIFY(browse && menu->actions().size() == 2);
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(browse).center());
        QTRY_VERIFY(catalog->isVisible());
        QCOMPARE(type->currentIndex(), 0);
        QCOMPARE(filter->currentIndex(), 2);
        type->setCurrentIndex(2);
        QCOMPARE(type->currentIndex(), 2);
        QVERIFY(!list->isVisible());
        const auto modify = [&](QPushButton* action, const QString& text, double depth, bool accept)
        {
            bool submitted = false;
            QTimer::singleShot(0, &w, [&]
            {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                const auto close = qScopeGuard([dialog] { if (dialog->isVisible()) dialog->reject(); });
                auto* name = dialog->findChild<QLineEdit*>("catalogName");
                auto* reach = dialog->findChild<QDoubleSpinBox*>("catalogReach");
                auto* min = dialog->findChild<QDoubleSpinBox*>("catalogOpening");
                auto* radius = dialog->findChild<QDoubleSpinBox*>("catalogRadius");
                auto* save = dialog->findChild<QPushButton*>("saveCatalogTool");
                auto* drawing = dialog->findChild<QWidget*>("catalogEditorSketch");
                QVERIFY(name && reach && min && radius && save && drawing && reach->isVisible());
                name->setText(text);
                min->setValue(32.);
                reach->setValue(depth);
                const auto shape = drawing->grab().toImage();
                radius->setValue(.6);
                if (action->objectName() == "newCatalogTool")
                    QVERIFY(shape != drawing->grab().toImage());
                if (accept)
                {
                    QVERIFY(save->isEnabled());
                    QTest::mouseClick(save, Qt::LeftButton);
                    submitted = dialog->result() == QDialog::Accepted;
                }
            });
            QTest::mouseClick(action, Qt::LeftButton);
            QCOMPARE(submitted, accept);
        };
        const auto title = QStringLiteral("Своя оправка № 812");
        withLibrarySettings(w, [&](QDialog* dialog)
        {
            auto* newEntry = dialog->findChild<QPushButton*>("newCatalogTool");
            QVERIFY(newEntry && newEntry->isVisible());
            dialog->findChild<QComboBox*>("standardToolFilter")->setCurrentIndex(2);
            modify(newEntry, title, 119., false);
            QCOMPARE(settings.childKeys(), initial);
            modify(newEntry, title, 119., true);
        });
        search->setText("812");
        QCOMPARE(settings.childKeys().size(), initial.size() + 1);
        QCOMPARE(w.parameters().json(), before);
        QVERIFY(catalog->currentRow() >= 0);
        QVERIFY(catalog->item(catalog->currentRow(), 0)->text().startsWith(title));
        QCOMPARE(catalog->item(catalog->currentRow(), 2)->text(), "119");
        QTest::mouseClick(copy, Qt::LeftButton);
        QTRY_VERIFY(list->isVisible());
        const auto id = selectedToolId(list);
        const auto snapshot = pf::profileOf(w.parameters());
        QVERIFY(snapshot.tool(id) && snapshot.tool(id)->internal);
        QCOMPARE(snapshot.tool(id)->reach, 119.);
        QCOMPARE(snapshot.tool(id)->noseRadius, .6);
        QCOMPARE(snapshot.tool(id)->corrector, 1);
        openToolCatalog(tech);
        withLibrarySettings(w, [&](QDialog* dialog)
        {
            dialog->findChild<QLineEdit*>("standardToolSearch")->setText("812");
            auto* update = dialog->findChild<QPushButton*>("editCatalogTool");
            QVERIFY(update && update->isEnabled());
            modify(update, title, 132., true);
        });
        QCOMPARE(settings.childKeys().size(), initial.size() + 1);
        search->setText("812");
        QVERIFY(catalog->currentRow() >= 0);
        QCOMPARE(catalog->item(catalog->currentRow(), 2)->text(), "132");
        QCOMPARE(pf::profileOf(w.parameters()).json(), snapshot.json());
        w.selectMachiningSection(3);
        const auto surface = snapshot.inner.first().id;
        tech->selectCut(surface);
        QTRY_VERIFY(picker->isVisible());
        const int row = cuts->currentRow();
        const auto value = feed->value();
        const auto dropdown = [&]
        {
            pickForSurface(w, picker->currentData().toString(), surface);
            QTRY_VERIFY(catalog->isVisible() && search->isVisible() && !type->isVisible());
            QCOMPARE(type->currentIndex(), 2);
        };
        dropdown();
        search->setText("A40T");
        QVERIFY(!copy->isEnabled());
        auto* reason = tech->findChild<QLabel*>("catalogConstraint");
        QVERIFY(reason && reason->isVisible() && reason->text().contains("9 мм"));
        const auto* caption = tech->findChild<QLabel*>("catalogSelectionInfo");
        QVERIFY(caption);
        QTRY_COMPARE(caption->text(), "Сейчас T2");
        QVERIFY(!tech->findChild<QTableWidget*>("toolSurfaces")->isVisible());
        auto* drawing = tech->findChild<pf::ui::ProfileSection*>();
        QVERIFY(drawing && drawing->isVisible());
        const auto area = drawing->geometry();
        search->setText("A40T-нет-совпадений");
        QCoreApplication::processEvents();
        QVERIFY(!copy->isEnabled() && !caption->isVisible());
        QCOMPARE(drawing->geometry(), area);
        search->setText("A40T");
        QTRY_VERIFY(caption->isVisible() && reason->isVisible());
        QCOMPARE(drawing->geometry(), area);
        QCOMPARE(catalog->horizontalHeaderItem(3)->text().simplified(), "Радиус, мм");
        QCOMPARE(catalog->item(catalog->currentRow(), 3)->text(), "0,4");
        QTest::keyClick(search, Qt::Key_Escape);
        QTRY_VERIFY(list->isVisible() && !catalog->isVisible());
        w.selectMachiningSection(3);
        tech->selectCut(surface);
        QTRY_VERIFY(cuts->isVisible() && picker->isVisible());
        QCOMPARE(cuts->currentRow(), row);
        QCOMPARE(pf::profileOf(w.parameters()).json(), snapshot.json());
        QCOMPARE(feed->value(), value);
        w.selectMachiningSection(2);
        openToolCatalog(tech);
        QTRY_VERIFY(catalog->isVisible() && type->isVisible());
        QVERIFY(search->text().isEmpty());
        QCOMPARE(pf::profileOf(w.parameters()).json(), snapshot.json());
        w.selectMachiningSection(3);
        dropdown();
        search->setText("812");
        QVERIFY(copy->isEnabled());
        QTest::mouseClick(copy, Qt::LeftButton);
        QTRY_VERIFY(list->isVisible());
        w.selectMachiningSection(3);
        tech->selectCut(surface);
        QTRY_VERIFY(cuts->isVisible() && picker->isVisible());
        QCOMPARE(cuts->currentRow(), row);
        QCOMPARE(feed->value(), value);
        const auto result = pf::profileOf(w.parameters());
        QCOMPARE(result.tools.size(), snapshot.tools.size() + 1);
        QCOMPARE(result.tool(id)->reach, 119.);
        const auto* placed = result.tool(picker->currentData().toString());
        QVERIFY(placed && placed->name == title && placed->reach == 132. && placed->id != id);
        for (int i = 0; i < snapshot.cuts.size(); ++i)
            QCOMPARE(result.cuts[i].tool, snapshot.cuts[i].surface == surface ? placed->id : snapshot.cuts[i].tool);
        QTRY_VERIFY(w.isReady());

        pf::ui::Window another;
        QVERIFY(showActive(another));
        QVERIFY(another.openProject(QFINDTESTDATA("data/step/stepped-sleeve.step")));
        another.selectMachiningSection(2);
        auto* other = another.findChild<pf::ui::ProfileView*>("profileTechnology");
        openToolCatalog(other);
        other->findChild<QLineEdit*>("standardToolSearch")->setText(title);
        auto* rows = other->findChild<QTableWidget*>("standardToolLibrary");
        QTRY_VERIFY(rows->isVisible() && rows->currentRow() >= 0);
        QCOMPARE(rows->item(rows->currentRow(), 2)->text(), "132");
        for (const auto& tool : pf::profileOf(another.parameters()).tools)
            QVERIFY(tool.name != title);
    }

    void toolTableKeyboardEditing()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/stepped-sleeve.step")));
        w.selectMachiningSection(2);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* table = tech->findChild<QTableWidget*>("profileToolLibrary");
        auto* number = tech->findChild<QDoubleSpinBox*>("profileToolNo");
        auto* offset = tech->findChild<QDoubleSpinBox*>("profileCorrector");
        auto* name = tech->findChild<QLineEdit*>("profileToolName");
        auto* radius = tech->findChild<QDoubleSpinBox*>("profileNose");
        QVERIFY(table && number && offset && name && radius && table->rowCount() > 1);
        const auto key = [&](Qt::Key k) { QTest::keyClick(w.windowHandle(), k); };
        const auto verifyNameAndRadius = [&]
        {
            const auto before = w.parameters();
            const auto title = name->text();
            const auto size = radius->text();
            table->setFocus();
            key(Qt::Key_F2);
            QTRY_VERIFY(name->hasFocus());
            QTest::keyClicks(name, "Temporary");
            QCOMPARE(name->text(), "Temporary");
            key(Qt::Key_Escape);
            QTRY_VERIFY(table->hasFocus());
            QCOMPARE(name->text(), title);
            QCOMPARE(w.parameters(), before);
            key(Qt::Key_F2);
            key(Qt::Key_Tab);
            QTRY_VERIFY(radius->hasFocus());
            QTest::keyClick(w.windowHandle(), Qt::Key_Backtab, Qt::ShiftModifier);
            QTRY_VERIFY(name->hasFocus());
            key(Qt::Key_Tab);
            QTest::keyClicks(radius, "0.35");
            QVERIFY(radius->text() != size);
            key(Qt::Key_Escape);
            QTRY_VERIFY(table->hasFocus());
            QCOMPARE(radius->text(), size);
            QCOMPARE(w.parameters(), before);
        };
        table->setCurrentCell(0, 0);
        table->setFocus();
        const auto id = selectedToolId(table);
        key(Qt::Key_Return);
        QTRY_VERIFY(number->hasFocus());
        QTest::keyClicks(number, "77");
        key(Qt::Key_Tab);
        QTRY_VERIFY(offset->hasFocus());
        QCOMPARE(table->currentRow(), table->rowCount() - 1);
        QCOMPARE(table->currentColumn(), 1);
        QCOMPARE(selectedToolId(table), id);
        QCOMPARE(pf::profileOf(w.parameters()).tool(id)->number, 77);
        key(Qt::Key_Tab);
        QTRY_VERIFY(name->hasFocus());
        key(Qt::Key_Escape);
        verifyNameAndRadius();
        w.selectMachiningSection(3);
        tech->selectCut(pf::profileOf(w.parameters()).outer.first().id);
        QVERIFY(!table->isVisible());
        w.selectMachiningSection(2);
        QTRY_VERIFY(table->isVisible());
        QCOMPARE(selectedToolId(table), id);
        verifyNameAndRadius();
    }

    void largeToolTableAndAssignment()
    {
        QTemporaryDir tmp;
        const auto file = tmp.filePath("many.pfpart");
        pf::ui::Window w;
        QVERIFY(showActive(w));
        auto params = pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"));
        auto part = pf::profileOf(params);
        for (int i = 5; i <= 58; ++i)
        {
            auto tool = *part.tool(i % 2 ? "boring" : "outside");
            tool.id = "t" + QString::number(i);
            tool.number = i;
            part.tools.append(tool);
        }
        params.set("turning", part.json());
        w.setParameters(params, false);
        w.selectMachiningSection(2);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* table = tech->findChild<QTableWidget*>("profileToolLibrary");
        auto* search = tech->findChild<QLineEdit*>("toolSearch");
        auto* type = tech->findChild<QComboBox*>("toolFilter");
        auto* uses = tech->findChild<QTableWidget*>("toolSurfaces");
        auto* name = tech->findChild<QLineEdit*>("profileToolName");
        auto* number = tech->findChild<QDoubleSpinBox*>("profileToolNo");
        auto* offset = tech->findChild<QDoubleSpinBox*>("profileCorrector");
        QVERIFY(table && search && type && uses && name && number && offset);
        QTRY_VERIFY(table->verticalScrollBar()->maximum() > 0);
        table->setCurrentCell(toolRow(table, "t51"), 0);
        screenshot(w, "tools-many");
        for (int col : {0, 1})
            QVERIFY(table->columnWidth(col) >= table->fontMetrics().horizontalAdvance("99") + 18);
        QTRY_VERIFY(table->viewport()->rect().contains(table->visualItemRect(table->currentItem())));
        QVERIFY(tech->rect().contains(uses->mapTo(tech, uses->rect().bottomRight())));
        for (const auto* area : tech->findChildren<QScrollArea*>())
            if (area->isVisible())
                QCOMPARE(area->verticalScrollBar()->maximum(), 0);
        search->setText("т42");
        QCOMPARE(table->rowCount(), 1);
        QCOMPARE(selectedToolId(table), QString("t42"));
        number->setFocus();
        number->selectAll();
        QTest::keyClicks(number, "73");
        QTest::keyClick(number, Qt::Key_Return);
        QCOMPARE(search->text(), QString("T73"));
        QCOMPARE(selectedToolId(table), QString("t42"));
        QCOMPARE(table->item(0, 0)->text(), QString("73"));
        number->setValue(42.);
        QCOMPARE(search->text(), QString("T42"));
        type->setCurrentIndex(2);
        QVERIFY(!table->isVisible() && !uses->isVisible());
        type->setCurrentIndex(1);
        search->clear();
        table->setFocus();
        QTest::keyClick(table, Qt::Key_F2);
        QTRY_VERIFY(name->hasFocus());
        QTest::keyClicks(name, "Finish");
        QTest::keyClick(name, Qt::Key_Down);
        QCOMPARE(selectedToolId(table), QString("t44"));
        QTest::keyClick(table, Qt::Key_Up);
        QCOMPARE(name->text(), QString("Finish"));
        number->setFocus();
        number->selectAll();
        QTest::keyClicks(number, "76");
        QTest::keyClick(number, Qt::Key_Return);
        QCOMPARE(selectedToolId(table), QString("t42"));
        QCOMPARE(table->currentRow(), table->rowCount() - 1);
        auto* change = tech->findChild<QPushButton*>("assignTool");
        auto* apply = tech->findChild<QPushButton*>("applyToolAssignment");
        QVERIFY(change && apply && !change->isVisible());
        const auto previous = pf::profileOf(w.parameters()).cuts.first().tool;
        // A spare tool immediately offers targets. Clicking a row previews the
        // change, including the two stages that share a single assignment.
        QVERIFY(uses->isVisible() && uses->rowCount() > 0 && apply->isVisible() && !apply->isEnabled());
        QTest::mouseClick(uses->viewport(), Qt::LeftButton, {}, uses->visualItemRect(uses->item(0, 1)).center());
        QVERIFY(apply->isEnabled());
        QCOMPARE(pf::profileOf(w.parameters()).cuts.first().tool, previous);
        QVERIFY(apply->text().endsWith("T76"));
        apply->click();
        QCOMPARE(pf::profileOf(w.parameters()).cuts.first().tool, QString("t42"));
        QVERIFY(!tech->findChild<QPushButton*>("profileRemoveTool")->isEnabled());
        QVERIFY(change->isVisible());
        change->click();
        QVERIFY(!apply->isEnabled());
        uses->setCurrentCell(0, 1);
        QVERIFY(apply->isEnabled());
        const auto unchanged = w.parameters().json();
        change->click();
        QCOMPARE(w.parameters().json(), unchanged);
        QVERIFY(!apply->isVisible());
        w.selectMachiningSection(3);
        QVERIFY(!table->isVisible() && !search->isVisible());
        w.selectMachiningSection(2);
        table->setCurrentCell(toolRow(table, "t42"), 1);
        QCOMPARE(selectedToolId(table), QString("t42"));
        offset->setFocus();
        offset->selectAll();
        QTest::keyClicks(offset, "3");
        QVERIFY(w.saveProject(file) && w.openProject(file));
        const auto saved = pf::profileOf(w.parameters());
        QCOMPARE(saved.tool("t42")->number, 76);
        QCOMPARE(saved.tool("t42")->corrector, 3);
        QCOMPARE(saved.cuts.first().tool, QString("t42"));
        w.selectMachiningSection(2);
        QCOMPARE(table->rowCount(), part.tools.size());
        QCOMPARE(type->currentIndex(), 0);
        QVERIFY(search->text().isEmpty());
    }
    void toolLimitsAndUnusedToolRemoval()
    {
        const auto folder = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto params = pf::importStep(folder.filePath("tests/fixtures/turning/Шкив 90 с двумя канавками.step"));
        pf::ui::ProfileView tech(true);
        tech.resize(940, 690);
        tech.setParameters(params);
        tech.setSection(1);
        tech.show();
        auto* tools = tech.findChild<QTableWidget*>("profileToolLibrary");
        auto* fit = tech.findChild<QDoubleSpinBox*>("profileReach");
        auto* choose = tech.findChild<QPushButton*>("pickProfileHolder");
        auto* remove = tech.findChild<QPushButton*>("profileRemoveTool");
        auto* add = tech.findChild<QPushButton*>("profileAddTool");
        QVERIFY(tools && fit && choose && remove && add);
        tools->setCurrentCell(toolRow(tools, "boring"), 0);
        QVERIFY(choose->isVisible() && !remove->isEnabled());
        QVERIFY(fit->toolTip().contains("Ø24") && fit->toolTip().contains("Не хватает 16 мм"));
        QVERIFY(fit->toolTip().contains("Ø28") && fit->toolTip().contains("020"));
        tech.findChild<QDoubleSpinBox*>("profileMinBore")->setValue(20);
        QVERIFY(fit->toolTip().contains("Запас 4 мм") && !choose->isVisible());
        tech.findChild<QDoubleSpinBox*>("profileReach")->setValue(12);
        QVERIFY(fit->toolTip().contains("Не хватает") && choose->isVisible());
        auto* section = tech.findChild<pf::ui::ProfileSection*>();
        QVERIFY(section && section->isVisible());
        section->fitDimensions();
        section->grab();
        const auto shape = pf::profileOf(params);
        double z = 0;
        int grooves = 0;
        for (const auto& step : shape.outer)
        {
            if (shape.externalGroove(step.id))
            {
                tools->setCurrentCell(toolRow(tools, "boring"), 0);
                const auto point = section->projectPoint(z - step.length.nominal / 2, step.diameter.nominal / 2);
                QTest::mouseClick(section, Qt::LeftButton, Qt::NoModifier, point.toPoint());
                QCOMPARE(selectedToolId(tools), QString("grooving"));
                ++grooves;
            }
            z -= step.length.nominal;
        }
        QCOMPARE(grooves, 2);
        tech.findChild<QDoubleSpinBox*>("profileGrooveWidth")->setValue(9);
        QVERIFY(fit->toolTip().contains("Канавка 6 мм") && fit->toolTip().contains("Не хватает 3 мм"));
        QVERIFY(!choose->isVisible() && remove->isVisible() && !remove->isEnabled());
        const auto before = tools->rowCount();
        copyCatalogType(&tech, 1);
        QCOMPARE(tools->rowCount(), before + 1);
        QVERIFY(remove->isVisible() && remove->isEnabled() && !fit->toolTip().contains("Не хватает"));
        const auto id = selectedToolId(tools);
        for (const bool cancel : {true, false})
        {
            QTimer::singleShot(0, &tech, [cancel]
            {
                if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                {
                    for (auto* b : box->buttons())
                        if (box->buttonRole(b) == (cancel ? QMessageBox::RejectRole : QMessageBox::AcceptRole))
                        {
                            b->click();
                            return;
                        }
                    box->reject();
                }
            });
            remove->click();
            QCOMPARE(tools->rowCount(), before + int(cancel));
            QCOMPARE(toolRow(tools, id) >= 0, cancel);
            QVERIFY(toolRow(tools, "boring") >= 0 && toolRow(tools, "grooving") >= 0);
        }
    }
    void profileToolCards_data()
    {
        QTest::addColumn<QString>("theme");
        QTest::newRow("light") << QString("light");
        QTest::newRow("dark") << QString("dark");
    }
    void profileToolCards()
    {
        QFETCH(QString, theme);
        const auto initialTheme = QSettings().value("appearance/theme", "system").toString();
        const auto restoreTheme = qScopeGuard([&] { pf::ui::applyTheme(initialTheme); });
        pf::ui::applyTheme(theme);
        QTemporaryDir tmp;
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/stepped-sleeve.step")));
        const auto saved = tmp.filePath("tools.pfpart");
        prepareImported(w, saved);
        const auto original = pf::profileOf(w.parameters());
        w.selectMachiningSection(2);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        QVERIFY(tech && tech->isVisible());
        auto* library = tech->findChild<QTableWidget*>("profileToolLibrary");
        auto* add = tech->findChild<QPushButton*>("profileAddTool");
        auto* sketch = tech->findChild<QWidget*>("profileToolSketch");
        auto* nose = tech->findChild<QDoubleSpinBox*>("profileNose");
        auto* diameter = tech->findChild<QDoubleSpinBox*>("profileMinBore");
        auto* reach = tech->findChild<QDoubleSpinBox*>("profileReach");
        auto* width = tech->findChild<QDoubleSpinBox*>("profileGrooveWidth");
        auto* menu = add ? add->findChild<QMenu*>("addProjectToolMenu") : nullptr;
        QVERIFY(library && menu && !sketch && nose && diameter && reach && width);
        QVERIFY(menu->findChild<QAction*>("addFromCatalog") && menu->findChild<QAction*>("createProjectTool"));
        auto* corrector = tech->findChild<QDoubleSpinBox*>("profileCorrector");
        auto* templateCorrector = w.process->findChild<pf::ui::NumericEdit*>("parameter_outerCorrector");
        QVERIFY(corrector && templateCorrector);
        QCOMPARE(nose->singleStep(), .1);
        QCOMPARE(corrector->toolTip(), pf::ui::toolCorrectorHint());
        QCOMPARE(templateCorrector->parentWidget()->toolTip(), corrector->toolTip());
        const auto changesInsert = [&](QDoubleSpinBox* field, double value)
        {
            const auto before = w.parameters().json();
            field->setValue(value);
            QVERIFY2(w.parameters().json() != before, qPrintable(field->objectName()));
            QCOMPARE(field->value(), value);
        };
        QCOMPARE(tech->findChild<QComboBox*>("standardToolFilter")->count(), 5);
        QCOMPARE(library->columnCount(), 4);
        QCOMPARE(library->horizontalHeaderItem(3)->text(), "УП");
        library->setCurrentCell(toolRow(library, "outside"), 0);
        QVERIFY(nose->isVisible() && !diameter->isVisible() && !reach->isVisible() && !width->isVisible());
        QCOMPARE(library->item(library->currentRow(), 0)->text(), QString("1"));
        QCOMPARE(library->item(library->currentRow(), 1)->text(), QString("1"));
        changesInsert(nose, 2.);
        changesInsert(nose, original.tool("outside")->noseRadius);
        screenshot(w, "tools-outside-" + theme);
        copyCatalogType(tech, 1);
        const auto addedId = selectedToolId(library);
        QVERIFY(!addedId.isEmpty() && !original.tool(addedId));
        QVERIFY(diameter->isVisible() && reach->isVisible() && !width->isVisible());
        const auto layoutBefore = library->geometry();
        changesInsert(reach, 140);
        changesInsert(diameter, diameter->value() + 8.);
        changesInsert(nose, .6);
        const auto afterBoring = pf::profileOf(w.parameters());
        const auto* boring = afterBoring.tool(addedId);
        QVERIFY(boring && boring->internal);
        QCOMPARE(boring->reach, 140.);
        QCOMPARE(boring->noseRadius, .6);
        nose->setFocus();
        QCOMPARE(library->geometry(), layoutBefore);
        screenshot(w, "tools-boring-" + theme);
        copyCatalogType(tech, 2);
        QVERIFY(!diameter->isVisible() && reach->isVisible() && width->isVisible());
        width->setFocus();
        changesInsert(width, width->value() + 2.);
        changesInsert(reach, reach->value() + 8.);
        changesInsert(nose, .5);
        screenshot(w, "tools-grooving-" + theme);
        if (theme == "light")
        {
            auto* toolbar = tech->findChild<QWidget*>("drawingViewToolbar");
            auto* solid = tech->findChild<QToolButton*>("processProfileview3D");
            auto* flat = tech->findChild<QToolButton*>("processProfileview2D");
            auto* model = tech->findChild<pf::ui::Part3D*>("profile3D");
            QVERIFY(toolbar && solid && flat && model);
            auto* preview = toolbar->parentWidget();
            QCOMPARE(preview->grab().toImage().pixelColor(12, 0), pf::ui::border());
            solid->click();
            QTRY_VERIFY(model->isVisible() && model->isValid());
            QCOMPARE(preview->grab().toImage().pixelColor(12, 0), pf::ui::border());
            flat->click();
        }
        auto* splitter = tech->findChild<QSplitter*>();
        QVERIFY(splitter);
        const auto initialWidths = splitter->sizes();
        splitter->setSizes({1, tech->width()});
        QApplication::processEvents();
        QVERIFY(library->width() >= 240);
        QVERIFY(!library->viewport()->isAncestorOf(nose) && library->viewport()->isAncestorOf(corrector));
        QVERIFY(!library->viewport()->isAncestorOf(width));
        QScrollArea* area = nullptr;
        for (auto* candidate : splitter->widget(0)->findChildren<QScrollArea*>())
            if (candidate->widget()->isAncestorOf(library))
                area = candidate;
        QVERIFY(area);
        QCOMPARE(area->horizontalScrollBar()->maximum(), 0);
        for (auto* field : {nose, reach, width})
        {
            const auto labels = field->parentWidget()->findChildren<QLabel*>();
            const auto label = std::find_if(labels.begin(), labels.end(), [field](auto* l) { return l->buddy() == field; });
            QVERIFY(label != labels.end() && (*label)->isVisible());
            QVERIFY(!(*label)->geometry().intersects(field->geometry()));
            area->ensureWidgetVisible(field);
            const QRect visibleField(field->mapTo(area->viewport(), QPoint()), field->size());
            QVERIFY(area->viewport()->rect().contains(visibleField));
            auto* edit = field->findChild<QLineEdit*>();
            QVERIFY(edit);
            QTest::mouseClick(edit, Qt::LeftButton);
            QVERIFY(field->hasFocus());
        }
        screenshot(w, "tools-grooving-narrow-" + theme);
        splitter->setSizes({tech->width(), 1});
        auto* drawingToolbar = tech->findChild<QWidget*>("drawingViewToolbar");
        QVERIFY(drawingToolbar && splitter->widget(1)->rect().contains(
            QRect(drawingToolbar->mapTo(splitter->widget(1), QPoint()), drawingToolbar->size())));
        const auto windowSize = w.size();
        w.resize(w.minimumSize());
        for (const int section : {1, 3, 2})
        {
            w.selectMachiningSection(section);
            splitter->setSizes({1, tech->width()});
            QApplication::processEvents();
            for (const auto* scroll : tech->findChildren<QScrollArea*>())
                if (scroll->isVisible())
                    QVERIFY2(scroll->horizontalScrollBar()->maximum() == 0,
                             qPrintable(QString("Horizontal overflow in section %1 by %2, viewport %3, min %4").arg(section)
                                .arg(scroll->horizontalScrollBar()->maximum()).arg(scroll->viewport()->width())
                                .arg(scroll->widget()->minimumSizeHint().width())));
        }
        w.resize(windowSize);
        splitter->setSizes(initialWidths);
        copyCatalogType(tech, 0);
        QVERIFY(!diameter->isVisible() && !reach->isVisible() && !width->isVisible());

        const auto surface = original.inner.first().id;
        tech->selectCut(surface);
        auto* cutTool = tech->findChild<QComboBox*>("profileCutTool");
        QVERIFY(cutTool && cutTool->findData(addedId) >= 0);
        cutTool->setCurrentIndex(cutTool->findData(addedId));
        QCOMPARE(cutTool->currentText(), QString("T%1 D%2 — %3").arg(boring->number).arg(boring->corrector).arg(boring->name));
        QTRY_VERIFY(w.isReady());
        const auto assigned = pf::profileOf(w.parameters());
        const auto cut = std::find_if(assigned.cuts.cbegin(), assigned.cuts.cend(),
                                      [&](const auto& step) { return step.surface == surface; });
        QVERIFY(cut != assigned.cuts.cend() && cut->tool == addedId);
        QVERIFY(w.saveProject(saved));
        QVERIFY(w.openProject(saved));
        const auto restored = pf::profileOf(w.parameters());
        QCOMPARE(restored.tools.size(), original.tools.size() + 3);
        QCOMPARE(restored.json(), assigned.json());
    }
    void rotatingLatheAxes()
    {
        pf::ui::applyTheme("light");
        const auto side = pf::ui::ViewAxes().image(1);
        const auto end = pf::ui::ViewAxes(QQuaternion::fromAxisAndAngle(0, 1, 0, -90)).image(1);
        const auto center = side.rect().center();
        const auto colorAt = [&](const QImage& image, QPoint offset, QColor expected)
        {
            for (int x = -3; x <= 3; ++x)
                for (int y = -3; y <= 3; ++y)
                {
                    auto color = image.pixelColor(center + offset + QPoint(x, y));
                    if (color.alpha() > 150 && std::abs(color.red() - expected.red()) < 8 &&
                        std::abs(color.green() - expected.green()) < 8 && std::abs(color.blue() - expected.blue()) < 8)
                        return true;
                }
            return false;
        };
        // Side view: radial X points up, Z points right and Y towards us. At the end, Z faces us.
        QVERIFY(colorAt(side, {0, -21}, pf::ui::rapidColor()));
        QVERIFY(colorAt(side, {21, 0}, pf::ui::contourColor()));
        QVERIFY(colorAt(side, {0, 0}, pf::ui::feedColor()));
        QVERIFY(colorAt(end, {0, 0}, pf::ui::contourColor()));
        QVERIFY(colorAt(end, {-21, 0}, pf::ui::feedColor()));
        for (const int angle : {0, 5, 45, 80, 90, 135, 180, 270})
        {
            const auto view = QQuaternion::fromAxisAndAngle(0, 1, 0, angle);
            const auto image = pf::ui::ViewAxes(view).image(1.5, pf::ui::ViewAxes::Target{Qt::ZAxis, false, false});
            QCOMPARE(image.deviceIndependentSize(), side.deviceIndependentSize());
            const int last = image.width() - 1;
            for (int k = 0; k <= last; ++k)
                QVERIFY(!qAlpha(image.pixel(k, 0)) && !qAlpha(image.pixel(k, last)) &&
                        !qAlpha(image.pixel(0, k)) && !qAlpha(image.pixel(last, k)));
        }
    }

    void projectedAxesFollowModel()
    {
        pf::ui::ViewAxes axes;
        const QVector3D mesh[] = {{0, 1, 0}, {0, 0, 1}, {1, 0, 0}};
        QPointF previous[3];
        for (int step = 0; step <= 1440; ++step)
        {
            const auto pose = QQuaternion::fromAxisAndAngle(0, 1, 0, .25f * step);
            axes.turn(pose);
            QMatrix4x4 model;
            model.rotate(pose);
            for (auto axis : {Qt::XAxis, Qt::YAxis, Qt::ZAxis})
            {
                const auto projected = model.mapVector(mesh[axis]);
                const QPointF expected(projected.x() * 44., -projected.y() * 44.);
                const auto tip = axes.tip(axis);
                QVERIFY(QLineF(tip, expected).length() < .0001);
                if (step)
                    QVERIFY(QLineF(tip, previous[axis]).length() < .2);
                previous[axis] = tip;
            }
        }
        // Opposite views have the same overlap but a different front disc.
        for (const auto angle : {45.f, 225.f})
        {
            axes.turn(QQuaternion::fromAxisAndAngle(0, 1, 0, angle));
            const auto center = axes.tip(Qt::YAxis);
            QVERIFY(QLineF(center, axes.tip(Qt::ZAxis)).length() < .0001);
            const auto hit = axes.hit(center);
            QVERIFY(hit && !hit->face);
            QCOMPARE(hit->axis, angle == 45.f ? Qt::YAxis : Qt::ZAxis);
        }
    }

    void solidEndCenters()
    {
        pf::ui::Part3D model;
        model.setParameters(pf::importStep(QFINDTESTDATA("data/step/three-land-shaft.step")));
        placeOnPrimary(model);
        model.resize(640, 480);
        model.show();
        QTRY_VERIFY(model.isVisible() && model.isValid());
        for (bool reverse : {false, true})
        {
            model.alignToPlane(Qt::ZAxis, reverse);
            QTRY_VERIFY(std::abs(model.viewRotation().rotatedVector({1, 0, 0}).z() - (reverse ? -1 : 1)) < .00001);
            const auto frame = model.grabFramebuffer();
            QVERIFY(!frame.isNull());
            const auto center = frame.rect().center();
            const int expected = qGray(frame.pixel(center + QPoint(8, 0)));
            QVERIFY(std::abs(expected - qGray(frame.pixel(0, 0))) > 25);
            for (int dy = -5; dy <= 5; ++dy)
                for (int dx = -5; dx <= 5; ++dx)
                    QVERIFY(std::abs(qGray(frame.pixel(center + QPoint(dx, dy))) - expected) <= 1);
        }
    }

    void upperQuarterSection3D()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        QVERIFY(w.openProject(root.filePath("Модели/Расточка/Втулка с двумя внутренними уступами и канавкой.step")));
        QTRY_VERIFY(w.isReady());
        const auto profile = pf::profileOf(w.parameters());
        QCOMPARE(profile.inner.size(), 3);
        QCOMPARE(profile.outer.size(), 4);
        auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
        QVERIFY(part);
        auto* button = part->findChild<QToolButton*>("profileview3D");
        auto* model = part->findChild<pf::ui::Part3D*>("profile3D");
        auto* section = part->findChild<QAction*>("profilemodelSection");
        QVERIFY(button && model && section);
        button->click();
        QTRY_VERIFY(model->isVisible() && model->isValid());
        section->setChecked(true);
        QVERIFY(!model->grabFramebuffer().isNull());
        // Mid-length crosses the second bore and the third outer land.
        const auto center = model->rect().center();
        const QPoint offset(0, std::min(model->width(), model->height()) / 10);
        QCOMPARE(model->surfaceAt(center - offset), profile.inner[1].id);
        QCOMPARE(model->surfaceAt(center + offset), profile.outer[2].id);
        screenshot(w, "upper-quarter-sleeve-3d");
        section->setChecked(false);
        QVERIFY(!model->grabFramebuffer().isNull());
        QCOMPARE(model->surfaceAt(center - offset), profile.outer[2].id);
        QCOMPARE(model->surfaceAt(center + offset), profile.outer[2].id);
    }

    void principalViews3D()
    {
        using namespace pf::ui;
        Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/stepped-sleeve.step")));
        auto* part = w.findChild<ProfileView*>("profilePart");
        auto* model = part->findChild<Part3D*>("profile3D");
        auto* solid = part->findChild<QToolButton*>("profileview3D");
        auto* snap = part->findChild<QAction*>("profilemodelSnap");
        QVERIFY(solid && model && snap && snap->isChecked());
        solid->click();
        QTRY_VERIFY(model->isVisible() && model->isValid());
        const auto arrow = QPoint(solid->width() - 7, solid->height() / 2);
        QTest::mouseClick(solid, Qt::LeftButton, Qt::NoModifier, arrow);
        auto* menu = solid->menu();
        QTRY_VERIFY(menu && menu->isVisible());
        auto* section = part->findChild<QAction*>("profilemodelSection");
        QVERIFY(section && snap->toolTip().contains("Отпустите"));
        for (auto* item : {snap, section, snap, section})
        {
            const auto checked = item->isChecked();
            QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(item).center());
            QVERIFY(item->isChecked() != checked && menu->isVisible());
        }
        QTest::mouseClick(solid, Qt::LeftButton, Qt::NoModifier, arrow);
        QTRY_VERIFY(!menu->isVisible());
        QTest::mouseClick(solid, Qt::LeftButton);
        QTRY_VERIFY(menu->isVisible());
        QTest::keyClick(menu, Qt::Key_Escape);
        QTRY_VERIFY(!menu->isVisible());
        QTest::keyClick(solid, Qt::Key_Down, Qt::AltModifier);
        QTRY_VERIFY(menu->isVisible());
        menu->close();
        const auto pos = model->rect().center();
        QContextMenuEvent ctx(QContextMenuEvent::Mouse, pos, model->mapToGlobal(pos));
        QApplication::sendEvent(model, &ctx);
        QTRY_VERIFY(menu->isVisible());
        menu->close();
        model->grabFramebuffer();
        const auto initial = model->viewRotation();
        QVERIFY(initial.isIdentity());
        QVERIFY(!part->findChild<QAction*>("profilemodelReset"));
        const QPoint origin(ViewAxes::extent / 2, model->height() - ViewAxes::extent / 2);
        const auto eye = [model] { return model->viewRotation().conjugated().rotatedVector({0, 0, 1}); };
        const auto z = [model] { return model->viewRotation().rotatedVector({1, 0, 0}); };
        QSignalSpy picked(model, &Part3D::surfacePicked);
        const auto xButton = origin + QPoint(0, -44);
        QMouseEvent hover(QEvent::MouseMove, xButton, model->mapToGlobal(xButton),
                          Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(model, &hover);
        QVERIFY(model->toolTip().contains("YZ"));
        QTest::mouseClick(model, Qt::LeftButton, Qt::NoModifier, xButton);
        QTRY_VERIFY((eye() - QVector3D(0, 1, 0)).length() < 1.e-5f);
        QVERIFY((z() - QVector3D(1, 0, 0)).length() < 1.e-5f);
        screenshot(w, "plane-yz");
        const auto sideView = model->viewRotation();
        part->findChild<QToolButton*>("profileview2D")->click();
        QTRY_VERIFY(!model->isVisible());
        solid->click();
        QTRY_VERIFY(model->isVisible());
        QCOMPARE(model->viewRotation(), sideView);
        QTest::mouseClick(model, Qt::LeftButton, Qt::NoModifier, origin);
        QTRY_VERIFY((eye() - QVector3D(0, -1, 0)).length() < 1.e-5f);

        const auto center = model->rect().center();
        QWheelEvent wheel(center, model->mapToGlobal(center), {}, {0, 120}, Qt::NoButton,
                          Qt::ControlModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(model, &wheel);
        const auto diameter = [model]
        {
            const auto frame = model->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
            const int corner = model->axisImage().width();
            int first = frame.height(), last = -1;
            for (int y = 0; y < frame.height(); ++y)
                for (int x = corner; x < frame.width(); x += 2)
                    if (std::abs(qGray(frame.pixel(x, y)) - qGray(frame.pixel(0, 0))) > 25)
                    {
                        first = std::min(first, y);
                        last = y;
                        break;
                    }
            return last - first + 1;
        };
        const int side = diameter();
        QVERIFY(side > 50);
        QTest::mouseClick(model, Qt::LeftButton, Qt::NoModifier, origin + QPoint(39, 0));
        QTRY_VERIFY((eye() - QVector3D(1, 0, 0)).length() < 1.e-5f);
        // No perspective enlargement of the near end, and no loss of the wheel zoom.
        QVERIFY(std::abs(diameter() - side) <= 2);
        QTest::mouseClick(model, Qt::LeftButton, Qt::NoModifier, origin);
        QTRY_VERIFY((eye() - QVector3D(-1, 0, 0)).length() < 1.e-5f);
        QTest::mouseClick(model, Qt::LeftButton, Qt::NoModifier, origin + QPoint(39, 0));
        QTRY_VERIFY((eye() - QVector3D(0, 0, 1)).length() < 1.e-5f);
        QCOMPARE(picked.size(), 0);
        const auto surface = model->surfaceAt(center);
        QVERIFY(!surface.isEmpty());
        const int shift = std::max(5, std::min(model->width(), model->height()) / 24);
        const auto drag = [&]
        {
            QTest::mousePress(model, Qt::LeftButton, Qt::NoModifier, center);
            QTest::mouseMove(model, center + QPoint(shift, 0));
            QTest::mouseRelease(model, Qt::LeftButton, Qt::NoModifier, center + QPoint(shift, 0));
        };
        drag();
        QTRY_VERIFY(std::abs(z().z()) < 1.e-5f);
        snap->trigger();
        drag();
        QVERIFY(std::abs(z().z()) > .01f);
        QCOMPARE(picked.size(), 0);
        part->findChild<QAction*>("profilemodelViewXZ")->trigger();
        QTRY_VERIFY(std::abs(z().z()) < 1.e-5f);
        QTest::mouseClick(model, Qt::LeftButton, Qt::NoModifier, center);
        QCOMPARE(picked.size(), 1);
        QCOMPARE(picked.front().front().toString(), surface);
        const auto shifted = center + QPoint(33, -21);
        QTest::mousePress(model, Qt::MiddleButton, Qt::NoModifier, center);
        QTest::mouseMove(model, shifted);
        QTest::mouseRelease(model, Qt::MiddleButton, Qt::NoModifier, shifted);
        QCOMPARE(picked.size(), 1);
        QCOMPARE(model->surfaceAt(shifted), surface);
        QCOMPARE(model->viewRotation(), initial);
    }

    void interruptViewAlignment()
    {
        pf::ui::Part3D model;
        model.setParameters(pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step")));
        placeOnPrimary(model);
        model.resize(640, 480);
        model.show();
        QTRY_VERIFY(model.isVisible() && model.isValid());
        model.grabFramebuffer();
        const auto x = [&] { return model.viewRotation().rotatedVector({0, 1, 0}); };
        const auto z = [&] { return model.viewRotation().rotatedVector({1, 0, 0}); };
        model.alignToPlane(Qt::XAxis);
        // Even a full animation duration without a painted frame must
        // leave visible intermediate poses when painting resumes.
        QTest::qSleep(260);
        model.grabFramebuffer();
        QVERIFY(x().z() < .15f);
        QTRY_VERIFY(x().z() > .15f);
        const auto intermediate = model.viewRotation();
        model.alignToPlane(Qt::ZAxis);
        QCOMPARE(model.viewRotation(), intermediate);
        QTRY_VERIFY((z() - QVector3D(0, 0, 1)).length() < 1.e-5f);
        model.alignToPlane(Qt::ZAxis, true);
        QTRY_VERIFY(z().z() < .8f);
        QVERIFY(z().z() > -.99f);
        QTRY_VERIFY((z() - QVector3D(0, 0, -1)).length() < 1.e-5f);
    }

    void profileTechnology3DNavigation()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/stepped-sleeve.step")));
        w.selectMachiningSection(1);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        QVERIFY(tech);
        auto* button = tech->findChild<QToolButton*>("processProfileview3D");
        auto* model = tech->findChild<pf::ui::Part3D*>("profile3D");
        QVERIFY(button && model);
        button->click();
        QTRY_VERIFY(model->isVisible() && model->isValid());
        auto* yz = tech->findChild<QAction*>("processProfilemodelViewYZ");
        QVERIFY(yz && button->menu()->actions().contains(yz));
        yz->trigger();
        QTRY_VERIFY((model->viewRotation().rotatedVector({0, 1, 0}) - QVector3D(0, 0, 1)).length() < 1.e-5f);
        model->resetView();
        const auto initialRotation = model->viewRotation();
        const auto before = model->grabFramebuffer();
        QVERIFY(!before.isNull());
        const auto corner = [model](const QImage& frame)
        {
            const auto axes = model->axisImage();
            const int edge = axes.width();
            auto result = frame.copy(0, frame.height() - edge, edge, edge);
            // Zoom may bring the part behind the overlay on a narrow display.
            // Compare the actual rendered axes without those background pixels.
            for (int y = 0; y < edge; ++y)
                for (int x = 0; x < edge; ++x)
                    if (qAlpha(axes.pixel(x, y)) != 255)
                        result.setPixel(x, y, qRgb(0, 0, 0));
            return result;
        };
        const auto initialAxes = corner(before);
        auto edited = w.parameters();
        auto shape = pf::profileOf(edited);
        shape.cuts.first().feed += .01;
        edited.set("turning", shape.json());
        model->setParameters(edited);
        QCOMPARE(model->grabFramebuffer(), before);
        shape.outer.first().diameter.nominal += 8;
        edited.set("turning", shape.json());
        model->setParameters(edited);
        QVERIFY(model->grabFramebuffer() != before);
        model->setParameters(w.parameters());
        QCOMPARE(model->grabFramebuffer(), before);
        const auto center = model->rect().center();
        const auto wheel = [&](QPoint pixels, QPoint angle, Qt::KeyboardModifiers keys = Qt::ControlModifier) {
            QWheelEvent input(center, model->mapToGlobal(center), pixels, angle, Qt::NoButton, keys,
                              Qt::NoScrollPhase, false);
            QApplication::sendEvent(model, &input);
        };
        wheel({0, 40}, {}, Qt::NoModifier);
        QCOMPARE(model->grabFramebuffer(), before);
        wheel({}, {0, -120}, Qt::NoModifier);
        QCOMPARE(model->grabFramebuffer(), before);
        wheel({0, 40}, {});
        const auto zoomed = model->grabFramebuffer();
        QVERIFY(zoomed != before);
        QCOMPARE(corner(zoomed), initialAxes);
        model->resetView();
        wheel({}, {0, 120});
        QCOMPARE(model->grabFramebuffer(), zoomed);
        wheel({40, 0}, {});
        QCOMPARE(model->grabFramebuffer(), zoomed);
        model->resetView();
        QCOMPARE(model->grabFramebuffer(), before);
        QTest::mousePress(model, Qt::LeftButton, Qt::NoModifier, center);
        QTest::mouseMove(model, center + QPoint(1, 1));
        QTest::mouseRelease(model, Qt::LeftButton, Qt::NoModifier, center + QPoint(1, 1));
        QCOMPARE(model->grabFramebuffer(), before);
        const auto drag = [&](QPoint start, QList<QPoint> moves) {
            QTest::mousePress(model, Qt::LeftButton, Qt::NoModifier, start);
            for (const auto point : moves)
                QTest::mouseMove(model, point);
            QTest::mouseRelease(model, Qt::LeftButton, Qt::NoModifier, moves.last());
        };
        const int span = std::min(model->width(), model->height());
        const QPoint sideways(span / 5, 0), upward(0, -span / 3);
        drag(center, {center + sideways});
        const auto turned = model->grabFramebuffer();
        QVERIFY(turned != before);
        QVERIFY(corner(turned) != initialAxes);
        const auto whole = w.grab().toImage();
        const auto panel = whole.copy(QRect(model->mapTo(&w, QPoint()) * w.devicePixelRatioF(), turned.size()));
        const auto legend = corner(panel);
        int coloured = 0;
        for (int y = 0; y < legend.height(); ++y)
            for (int x = 0; x < legend.width(); ++x)
                coloured += legend.pixelColor(x, y).saturation() > 60;
        QVERIFY(coloured > 60);
        model->setSection(true);
        QCOMPARE(corner(model->grabFramebuffer()), corner(turned));
        model->setSection(false);
        screenshot(w, "turned-axes-3d");
        model->resetView();
        drag(center, {center + upward, center + upward + sideways, center + sideways});
        QCOMPARE(model->grabFramebuffer(), turned);
        const auto angle = model->viewRotation().scalar();
        model->resetView();
        const QPoint edge(12, center.y());
        drag(edge, {edge + sideways});
        QVERIFY(std::abs(model->viewRotation().scalar() - angle) < 1.e-5f);
        model->resetView();
        drag(center + upward, {center + upward + sideways});
        QVERIFY(model->grabFramebuffer() != turned);
        model->resetView();
        drag(center, {center + upward, center + sideways, center});
        // The drag should return all model axes to their original directions, within float rounding.
        // Comparing raw GPU pixels here makes single triangle-edge samples decide camera equivalence.
        for (const QVector3D axis : {QVector3D(1, 0, 0), QVector3D(0, 1, 0), QVector3D(0, 0, 1)})
        {
            const auto displacement = (model->viewRotation().rotatedVector(axis) - initialRotation.rotatedVector(axis)).length();
            QVERIFY2(displacement < 1.e-6f, qPrintable(QString("Axis displacement %1").arg(displacement)));
        }
        drag(center, {center + sideways});
        auto* flat = tech->findChild<QToolButton*>("processProfileview2D");
        QVERIFY(flat && flat->isVisible());
        QTest::mouseClick(flat, Qt::LeftButton);
        QTRY_VERIFY(!model->isVisible() && flat->isChecked() && !button->isChecked());
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_VERIFY(model->isVisible() && model->isValid() && !flat->isChecked() && button->isChecked());
        model->resetView();
        QCOMPARE(model->grabFramebuffer(), before);
    }
    void accentMenuUpdatesOpenDrawing()
    {
        QSettings settings;
        const auto previousAccent = settings.value("appearance/accent");
        const auto previousTheme = settings.value("appearance/theme", "system").toString();
        const auto restore = qScopeGuard([&]
        {
            if (previousAccent.isValid())
                settings.setValue("appearance/accent", previousAccent);
            else
                settings.remove("appearance/accent");
            pf::ui::applyTheme(previousTheme);
        });
        settings.remove("appearance/accent");
        pf::ui::applyTheme("light");
        pf::ui::Window w;
        QVERIFY(showActive(w));
        auto* menu = w.findChild<QMenu*>("accentMenu");
        QVERIFY(menu);
        QCOMPARE(menu->actions().size(), 2);
        QCOMPARE(menu->actions().front()->text(), QString("Синий"));
        auto* button = w.part->findChild<QToolButton*>("view2D");
        QVERIFY(button && button->isVisible());
        for (const bool dark : {false, true})
        {
            pf::ui::applyTheme(dark ? "dark" : "light");
            for (const int index : {0, 1})
            {
                menu->popup(w.mapToGlobal(QPoint(50, 50)));
                QTRY_VERIFY(menu->isVisible());
                const auto image = menu->grab().toImage();
                if (!output.isEmpty() && index == 1)
                    screenshot(*menu, dark ? "accent-menu-dark" : "accent-menu-light");
                for (int i = 0; i < 2; ++i)
                {
                    auto* action = menu->actions()[i];
                    const auto row = menu->actionGeometry(action);
                    const auto sample = QPointF(row.right() - 13, QRectF(row).center().y()) * image.devicePixelRatio();
                    QCOMPARE(image.pixelColor(sample.toPoint()), pf::ui::accentSwatch(i ? pf::ui::Accent::Orange : pf::ui::Accent::Navi, dark));
                }
                QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(menu->actions()[index]).center());
                const auto expected = index ? (dark ? QColor("#f78166") : QColor("#b95039"))
                                            : (dark ? QColor("#6fa7e6") : QColor("#0063de"));
                QCOMPARE(pf::ui::accentColor(), expected);
                QCOMPARE(pf::ui::inactiveStripeColor(), dark ? QColor("#aaaaaa") : QColor("#cccccc"));
                QCOMPARE(menu->actions()[index]->isChecked(), true);
                QCOMPARE(menu->actions()[1 - index]->isChecked(), false);
                QCOMPARE(settings.value("appearance/accent").toString(), index ? "orange" : "navi");
                QVERIFY(markedPixelsIn(button->grab().toImage(), button->rect()) > 0);
            }
        }
    }
    void editedEqualDiametersKeepQuarterSectionCap()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(root.filePath("Модели/Втулка с расточкой 28 мм.step")));
        const auto original = pf::profileOf(w.parameters());
        QCOMPARE(original.outer.size(), 2);
        QCOMPARE(original.outer.first().diameter.nominal, 100.);
        QCOMPARE(original.outer.last().diameter.nominal, 120.);
        const auto flange = original.outer.last().id;
        auto* input = profileEditor(w, flange + "/diameter");
        QVERIFY(input);
        input->nominal->setFocus();
        input->nominal->selectAll();
        QTest::keyClicks(input->nominal, "100");
        QTest::keyClick(input->nominal, Qt::Key_Return);
        const auto edited = pf::profileOf(w.parameters());
        QCOMPARE(edited.outer.size(), 2);
        QCOMPARE(edited.outer.last().id, flange);
        QCOMPARE(edited.outer.last().diameter.nominal, 100.);
        QCOMPARE(edited.total(), 116.);

        auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
        QVERIFY(part);
        auto* switch3D = part->findChild<QToolButton*>("profileview3D");
        auto* section = part->findChild<QAction*>("profilemodelSection");
        auto* model = part->findChild<pf::ui::Part3D*>();
        QVERIFY(switch3D && section && model);
        QTest::mouseClick(switch3D, Qt::LeftButton);
        QTRY_VERIFY(model->isVisible() && model->isValid());
        model->resetView();
        model->setSurfacePicking(true);
        section->setChecked(true);
        QVERIFY(!model->grabFramebuffer().isNull());

        // The visible cut face must occlude the cylinder behind it. The two
        // equal-diameter lands must nevertheless retain distinct pick IDs.
        const auto proj = model->setupProjection();
        QCOMPARE(model->surfaceAt(proj.map(QPointF(-56, -43))), original.outer.first().id);
        QCOMPARE(model->surfaceAt(proj.map(QPointF(-110, -43))), flange);
        QCOMPARE(model->surfaceAt(proj.map(QPointF(-56, 43))), QString());
    }

    void themeAnd3D()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        pf::ui::applyTheme("dark");
        QVERIFY(pf::ui::dark());
        QTest::mouseClick(w.findChild<QToolButton*>("view3D"), Qt::LeftButton);
        QTest::qWait(400);
        QVERIFY(w.part->model->isValid());
        QVERIFY(!w.part->model->grabFramebuffer().isNull());
        screenshot(w, "06-part-3d-dark");
        w.findChild<QAction*>("modelSection")->setChecked(true);
        QTest::qWait(200);
        screenshot(w, "07-part-3d-section-dark");
        w.selectMachiningSection(1);
        w.process->setupChoice->setCurrentIndex(1);
        QTest::qWait(80);
        screenshot(w, "08-second-fixture-dark");
        w.selectPage(1);
        QTest::qWait(80);
        QVERIFY(w.inspection->trajectory->isVisible());
        QVERIFY(w.inspection->trajectory->height() >= 180);
        QVERIFY(w.inspection->code->height() >= 220);
        QCOMPARE(w.inspection->manager->height(), w.inspection->code->parentWidget()->height());
        const auto canvas = w.inspection->trajectory;
        QVERIFY2(canvas->parentWidget()->rect().contains(canvas->geometry()),
                 qPrintable(QString("Trajectory canvas %1,%2 %3x%4 exceeds its panel %5x%6")
                                .arg(canvas->x())
                                .arg(canvas->y())
                                .arg(canvas->width())
                                .arg(canvas->height())
                                .arg(canvas->parentWidget()->width())
                                .arg(canvas->parentWidget()->height())));
        screenshot(w, "09-nc-dark");
        pf::ui::applyTheme("light");
    }
    void fileWorkflow()
    {
        QTemporaryDir temporary;
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        w.editValue("feedFinish", "0,08");
        QTRY_VERIFY(w.isReady());
        QVERIFY(w.saveProject(temporary.filePath("деталь.json")));
        w.editValue("feedFinish", "0,09");
        QTRY_VERIFY(w.isReady());
        QVERIFY(w.openProject(temporary.filePath("деталь.json")));
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().n("feedFinish"), .08);
        QVERIFY(w.exportTo(temporary.filePath("комплект")));
        QCOMPARE(QDir(temporary.filePath("комплект/Комплект 1")).entryList(QDir::Files).size(), 4);
        w.editValue("length", "-");
        QVERIFY(!w.isReady());
        QVERIFY(w.exportButton->isEnabled());
        QVERIFY(!w.exportTo(temporary.filePath("invalid")));
        w.editValue("gripLength", "30");
        QCOMPARE(nominalEditor(w)->text(), QString("-"));
        w.editValue("length", "110");
        QTRY_VERIFY(w.isReady());
    }
    void secondFixtureContext()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        w.editValue("gripLength", "30");
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(1);
        w.process->setupChoice->setCurrentIndex(1);
        QVERIFY(!w.findChild<pf::ui::ParameterRow*>("row_gripLength"));
        const auto hint = w.process->setupChoice->button(1)->toolTip();
        QVERIFY(hint.contains("117,5 мм") && hint.contains("115,5 мм"));
        QVERIFY(!w.process->findChild<QLabel*>("secondStock"));
        auto facts = w.findChild<QListWidget*>("secondFixtureFacts");
        QVERIFY(facts->isVisible());
        QCOMPARE(facts->count(), 3);
        QCOMPARE(facts->item(0)->text(), QString("Захват за Ø100 × 25 мм"));
        QVERIFY(facts->item(0)->toolTip().contains("14,2…39,2 мм"));
        QTest::mouseClick(facts->viewport(), Qt::LeftButton, Qt::NoModifier, facts->visualItemRect(facts->item(0)).center());
        QCOMPARE(w.process->diagram->highlightedField(), QString("gripLength"));
        screenshot(w, "10-second-fixture-context");
    }
    void dragCancellation()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        const auto original = w.parameters();
        auto canvas = w.part->canvas;
        const auto start = canvas->edgePoint("flangeWidth").toPoint();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(canvas, start - QPoint(25, 0));
        QTRY_VERIFY(w.parameters().n("flangeWidth") != original.n("flangeWidth"));
        QTest::keyClick(canvas, Qt::Key_Escape);
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, start - QPoint(25, 0));
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters(), original);
        bool scaleReduced = false;
        for (const auto size : {w.minimumSize(), w.size()})
            for (const bool diameter : {false, true})
            {
                w.resize(size);
                QApplication::processEvents();
                const auto key = diameter ? QStringLiteral("flangeDiameter") : QStringLiteral("length");
                const auto pos = canvas->edgePoint(key, -1).toPoint();
                const QPoint delta = diameter ? QPoint(0, canvas->height()) : QPoint(-canvas->width(), 0);
                const auto unit = [&] { return QLineF(canvas->projectPoint(0, 0), canvas->projectPoint(1, 0)).length(); };
                const auto oldScale = unit();
                const auto datum = canvas->projectPoint(0, 0);
                QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, pos);
                QTest::mouseMove(canvas, pos + delta);
                QVERIFY(w.parameters().n(key) > original.n(key));
                canvas->repaint();
                QCOMPARE(unit(), oldScale);
                QCOMPARE(canvas->projectPoint(0, 0), datum);
                const auto edge = canvas->edgePoint(key, -1);
                const auto travel = diameter ? edge.y() - pos.y() : pos.x() - edge.x();
                const double change = w.parameters().n(key) - original.n(key);
                QVERIFY(std::abs(travel - change * oldScale / (diameter ? 2 : 1)) <= .51);
                QTest::mouseMove(canvas, pos);
                QCOMPARE(w.parameters().n(key), original.n(key));
                QCOMPARE(unit(), oldScale);
                QTest::mouseMove(canvas, pos + delta);
                QTest::keyClick(canvas, Qt::Key_Escape);
                QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, pos + delta);
                QTRY_VERIFY(w.isReady());
                QCOMPARE(w.parameters(), original);
                QCOMPARE(unit(), oldScale);
                QCOMPARE(canvas->projectPoint(0, 0), datum);
                QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, pos);
                QTest::mouseMove(canvas, pos + delta);
                QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, pos + delta);
                canvas->repaint();
                const double afterRelease = unit();
                const bool keptView = canvas->projectPoint(0, 0) == datum;
                const auto sheet = pf::ui::dimensionSheetArea(canvas->size(), 1, canvas->fontMetrics(), 1,
                                                              canvas->contentsMargins().top());
                for (const auto& dimension : pf::dimensions())
                {
                    const auto bounds = canvas->dimensionBounds(dimension.nominal);
                    QVERIFY(!bounds.isEmpty() && QRectF(canvas->rect()).contains(bounds));
                    if (keptView)
                        QVERIFY(sheet.contains(bounds));
                }
                canvas->resetView();
                const double fitted = unit();
                // An unchanged origin preserves the exact zoom. A fresh fit reserves
                // extra margins, so compare it only when the view was repositioned.
                if (keptView)
                    QCOMPARE(afterRelease, oldScale);
                const double expected = keptView ? oldScale : std::min(oldScale, fitted);
                const auto extent = std::max(w.parameters().n("length"), w.parameters().n("flangeDiameter"));
                QVERIFY(afterRelease <= oldScale + 1.e-9);
                QVERIFY2(std::abs(afterRelease - expected) * extent * canvas->devicePixelRatioF() < 1.,
                         qPrintable(QString("%1 %2×%3, old %4, released %5, fitted %6")
                             .arg(key).arg(size.width()).arg(size.height()).arg(oldScale,0,'g',12)
                             .arg(afterRelease,0,'g',12).arg(fitted,0,'g',12)));
                scaleReduced |= afterRelease < oldScale - .00001;
                w.setParameters(original);
                canvas->resetView();
                QTRY_VERIFY(w.isReady());
            }
        QVERIFY(scaleReduced);
    }
    void directInputAndPopup()
    {
        pf::ui::Window w;
        QVERIFY(showWithSidebar(w));
        QTRY_VERIFY(w.isReady());
        auto input = nominalEditor(w);
        w.pageButtons[0]->setFocus();
        QTest::mousePress(input, Qt::LeftButton);
        QCOMPARE(input->selectedText(), input->text());
        QTest::mouseRelease(input, Qt::LeftButton);
        QTest::keyClicks(input, "110");
        QCOMPARE(input->text(), QString("110"));
        QTest::mouseClick(input, Qt::LeftButton, Qt::NoModifier, QPoint(input->width() - 15, input->height() / 2));
        QVERIFY(!input->hasSelectedText());
        QTRY_VERIFY(w.isReady());
        w.part->openDimension("boreDiameter");
        QVERIFY(w.part->dimensionPane());
        auto upper = w.part->dimensionPane()->upper;
        w.part->dimensionPane()->focusField(upper);
        upper->selectAll();
        QTest::keyClicks(upper, "0,");
        QVERIFY(!w.isReady());
        QTest::mouseClick(w.part->rows()[0]->dimensionValue, Qt::LeftButton);
        QVERIFY(w.part->dimensionPane());
        QCOMPARE(QApplication::focusWidget(), w.part->dimensionPane()->nominal);
        QCOMPARE(w.part->dimensionPane()->nominal->text(), QString("110"));
        QCOMPARE(w.part->dimensionPane()->nominal->selectedText(), QString("110"));
        w.part->openDimension("boreDiameter");
        QCOMPARE(w.part->dimensionPane()->upper->text(), QString("0,"));
        w.part->closeDimension();
        // An unfinished tolerance must survive an attempted drag and Escape elsewhere.
        auto canvas = w.part->canvas;
        const auto p = canvas->edgePoint("flangeWidth").toPoint();
        const auto old = w.parameters();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, p);
        QTest::mouseMove(canvas, p - QPoint(30, 0));
        QTest::keyClick(canvas, Qt::Key_Escape);
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, p - QPoint(30, 0));
        QCOMPARE(w.parameters(), old);
        w.part->openDimension("boreDiameter");
        QCOMPARE(w.part->dimensionPane()->upper->text(), QString("0,"));
    }
    void edgeDraggingAndFixedOrigin()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        auto collapse = w.findChild<QToolButton*>("sidebarToggle");
        QVERIFY(collapse);
        QTest::mouseClick(collapse, Qt::LeftButton);
        QTest::mouseClick(w.process->resetStock, Qt::LeftButton);
        QTRY_VERIFY(w.isReady());
        w.editValue("length", "110");
        QTRY_VERIFY(w.isReady());
        const auto defaults = w.parameters();
        auto canvas = w.part->canvas;
        for (const auto& key : {"length", "flangeWidth", "counterboreDepth", "flangeDiameter", "bodyDiameter",
                                "boreDiameter", "counterboreDiameter"})
            for (int side : {1, -1})
            {
                w.setParameters(defaults);
                QTRY_VERIFY(w.isReady());
                canvas->repaint();
                const auto origin = canvas->projectPoint(0, 0);
                const auto unit = QLineF(origin, canvas->projectPoint(1, 0)).length();
                const bool horizontal = QStringList{"length", "flangeWidth", "counterboreDepth"}.contains(key);
                const auto start = canvas->edgePoint(key, side).toPoint();
                const int direction = QString(key) == "length" ? -1 : 1;
                const auto delta = horizontal ? QPoint(-direction * std::max(4, qRound(unit * 2)), 0)
                                              : QPoint(0, -side * std::max(4, qRound(unit)));
                QTest::mouseMove(w.windowHandle(), canvas->mapTo(&w, start));
                QTRY_COMPARE(canvas->cursor().shape(), horizontal ? Qt::SizeHorCursor : Qt::SizeVerCursor);
                QTest::mousePress(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, canvas->mapTo(&w, start));
                QTest::mouseMove(w.windowHandle(), canvas->mapTo(&w, start + delta));
                const double change =
                    (horizontal ? -delta.x() : -2 * side * delta.y()) / unit;
                QTRY_COMPARE(w.parameters().n(key), defaults.n(key) + std::round(change));
                QCOMPARE(canvas->projectPoint(0, 0), origin);
                QCOMPARE(QLineF(origin, canvas->projectPoint(1, 0)).length(), unit);
                const auto edge = canvas->edgePoint(key, side);
                const auto cursor = start + delta;
                QVERIFY(std::abs(horizontal ? edge.x() - cursor.x() : edge.y() - cursor.y()) <= unit / 2 + .51);
                if (side > 0)
                {
                    QTest::mouseMove(w.windowHandle(), canvas->mapTo(&w, start + delta * 2));
                    QTRY_COMPARE(w.parameters().n(key), defaults.n(key) + std::round(change * 2));
                }
                QTest::mouseRelease(w.windowHandle(), Qt::LeftButton, Qt::NoModifier,
                                    canvas->mapTo(&w, start + delta * 2));
                QTRY_VERIFY(w.isReady());
                QCOMPARE(w.parameters().n(key), defaults.n(key) + std::round(change * 2));
                if (horizontal)
                {
                    QCOMPARE(canvas->projectPoint(0, 0), origin);
                    QVERIFY(std::abs(canvas->edgePoint(key, side).x() - (start.x() + 2 * delta.x())) <= unit / 2 + .51);
                }
                w.editValue(key, pf::number(defaults.n(key) + direction * 3));
                QTRY_VERIFY(w.isReady());
                QVERIFY(std::abs(canvas->projectPoint(-w.parameters().n("length") / 2, 0).x() - canvas->width() / 2.) <
                        .01);
            }
        w.setParameters(defaults);
        QTRY_VERIFY(w.isReady());
        canvas->repaint();
        const auto start = canvas->edgePoint("flangeWidth").toPoint();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(canvas, start - QPoint(2500, 0));
        QVERIFY(pf::validate(w.parameters()).isEmpty());
        QVERIFY(w.parameters().n("flangeWidth") < w.parameters().n("length"));
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, start - QPoint(2500, 0));
        QTRY_VERIFY(w.isReady());
    }
    void visibleSetupSwitchesAndPan()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(1);
        for (int section = 0; section <= pf::ui::ProcessView::Regimes; ++section)
        {
            w.selectMachiningSection(section + 1);
            for (int index : {0, 1})
            {
                QTest::mouseClick(w.process->setupChoice->button(index), Qt::LeftButton);
                QCOMPARE(w.process->setupChoice->currentIndex(), index);
                QCOMPARE(w.inspection->setupIndex(), index);
            }
        }
        w.process->focusField("depthInside");
        QCOMPARE(w.process->setupChoice->currentIndex(), 0);
        QVERIFY(w.findChild<pf::ui::NumericEdit*>("parameter_depthInside")->hasFocus());
        w.selectPage(1);
        QApplication::processEvents();
        clickBranch(w.inspection, 0, 2);
        auto selected = w.inspection->selectedTransitions();
        auto canvas = w.inspection->trajectory;
        canvas->repaint();
        auto origin = canvas->projectPoint(0, 0);
        for (auto button : {Qt::LeftButton, Qt::MiddleButton})
        {
            QPoint start(30, 50), delta(45, 18);
            QTest::mousePress(canvas, button, Qt::NoModifier, start);
            QTest::mouseMove(canvas, start + delta);
            QTest::mouseRelease(canvas, button, Qt::NoModifier, start + delta);
            QCOMPARE(canvas->projectPoint(0, 0), origin + delta);
            origin += delta;
            QCOMPARE(w.inspection->selectedTransitions(), selected);
        }
        const auto before = canvas->projectPoint(-30, 10);
        QWheelEvent wheel(before, canvas->mapToGlobal(before.toPoint()), {}, QPoint(0, 120), Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(canvas, &wheel);
        QVERIFY(QLineF(before, canvas->projectPoint(-30, 10)).length() < .001);
        QVERIFY(QLineF(origin, canvas->projectPoint(0, 0)).length() > 1.);
        origin = canvas->projectPoint(0, 0) - QPointF(canvas->width() / 2., canvas->height() / 2.);
        w.inspection->setSetup(1);
        w.inspection->setSetup(0);
        QCOMPARE(w.inspection->selectedTransitions(), selected);
        QCOMPARE(canvas->projectPoint(0, 0) - QPointF(canvas->width() / 2., canvas->height() / 2.), origin);
        for (int index : {1, 0})
        {
            chooseFromList(w.controller, index);
            QTRY_VERIFY(w.isReady());
            QCOMPARE(w.parameters().s("controller"), index ? QString("sinumerik840dsl") : QString("axioma"));
        }
    }
    void ncRecoversOffscreenPart()
    {
        const auto valid = pf::generate(twoEndedSleeve());
        QVERIFY(valid.ok());
        pf::ui::InspectionView view;
        placeOnPrimary(view);
        // A newly created HWND can start on another monitor. Let the native
        // frame adopt the primary screen's DPI before setting the client size.
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        QCOMPARE(view.screen(), QGuiApplication::primaryScreen());
        const auto available = view.screen()->availableGeometry().size();
        const QSize client(std::min(1260, available.width() - 40), std::min(780, available.height() - 72));
        QVERIFY(client.expandedTo(view.minimumSizeHint()) == client);
        view.resize(client);
        view.setProject(*valid.project);
        auto* path = view.trajectory;
        QTRY_VERIFY(path->isVisible());
        QTRY_COMPARE(view.size(), client);
        const auto center = [&] { return path->projectPoint(-54., 35.); };
        for (const bool solid : {false, true})
        {
            path->showModel(solid);
            QWidget* target = solid ? static_cast<QWidget*>(path->createModel()) : path;
            QTRY_VERIFY(target->isVisible());
            QTRY_COMPARE(view.size(), client);
            QApplication::processEvents();
            target->grab();
            const auto pan = [&](QPoint shift)
            {
                const QPoint start(37, 36);
                QTest::mousePress(target, Qt::MiddleButton, Qt::NoModifier, start);
                QTest::mouseMove(target, start + shift);
                QTest::mouseRelease(target, Qt::MiddleButton, Qt::NoModifier, start + shift);
                QApplication::processEvents();
            };
            const auto original = center();
            pan({27, 24});
            const auto kept = center();
            QVERIFY(QLineF(original, kept).length() > 25.);
            view.hide();
            view.setPending("Диаметр сверла");
            view.setProject(*valid.project);
            view.show();
            QTRY_VERIFY(target->isVisible());
            QTRY_COMPARE(view.size(), client);
            target->grab();
            QVERIFY(QLineF(center(), kept).length() < 1.);
            pan({0, target->height() - 69});
            pan({0, target->height() - 69});
            QVERIFY(center().y() > path->height() * 1.5);
            view.hide();
            view.setPending("Диаметр сверла");
            view.setProject(*valid.project);
            view.show();
            QTRY_COMPARE(view.size(), client);
            QTRY_VERIFY(QLineF(center(), original).length() < 1.);
            screenshot(view, solid ? "recovered-nc-3d" : "recovered-nc-2d");
        }
    }

    void fixedNcPartAcrossSetups()
    {
        for (const auto& controller : {"axioma", "sinumerik840dsl"})
        {
            pf::ui::Window w;
            QVERIFY(showActive(w));
            w.setController(controller);
            QTRY_VERIFY(w.isReady());
            w.selectPage(1);
            QApplication::processEvents();
            auto canvas = w.inspection->trajectory;
            const auto length = w.currentProject()->calculations.targetLength;
            const auto contour = pf::axisContour(w.parameters(), true);
            QCOMPARE(w.inspection->setupIds(), (QStringList{"010", "020"}));
            QVERIFY(w.process->setupChoice->button(0)->text().startsWith("010"));
            QVERIFY(w.process->setupChoice->button(1)->text().startsWith("020"));
            for (int gesture = 0; gesture < 2; ++gesture)
            {
                canvas->repaint();
                if (gesture)
                {
                    const QPoint start(30, 50), shift(37, 17);
                    QTest::mousePress(canvas, Qt::MiddleButton, Qt::NoModifier, start);
                    QTest::mouseMove(canvas, start + shift);
                    QTest::mouseRelease(canvas, Qt::MiddleButton, Qt::NoModifier, start + shift);
                    const auto pivot = canvas->rect().center();
                    QWheelEvent wheel(pivot, canvas->mapToGlobal(pivot), {}, QPoint(0, 120), Qt::NoButton,
                                      Qt::NoModifier, Qt::NoScrollPhase, false);
                    QApplication::sendEvent(canvas, &wheel);
                }
                const auto centerX = canvas->mapTo(&w, canvas->projectPoint(-length / 2, 0)).x();
                QVector<QPointF> points;
                for (auto point : contour)
                    points.append(canvas->mapTo(&w, canvas->projectPoint(point.x(), point.y())));
                screenshot(w, QString("nc-stable-010-%1-%2").arg(controller).arg(gesture));
                w.inspection->setSetup(1);
                QApplication::processEvents();
                canvas->repaint();
                for (int i = 0; i < contour.size(); ++i)
                {
                    const auto current = canvas->mapTo(&w, canvas->projectPoint(-length - contour[i].x(), contour[i].y()));
                    QVERIFY(std::abs(current.x() + points[i].x() - 2 * centerX) < .001);
                    QCOMPARE(current.y(), points[i].y());
                }
                screenshot(w, QString("nc-stable-020-%1-%2").arg(controller).arg(gesture));
                w.inspection->setSetup(0);
                QApplication::processEvents();
                for (int i = 0; i < contour.size(); ++i)
                    QVERIFY(QLineF(canvas->mapTo(&w, canvas->projectPoint(contour[i].x(), contour[i].y())),
                                   points[i]).length() < .001);
            }
            const auto middle = [&] { return canvas->projectPoint(-length / 2, w.parameters().n("stockDiameter") / 4); };
            const auto scale = [&] { return QLineF(canvas->projectPoint(0, 0), canvas->projectPoint(1, 0)).length(); };
            const auto zoom = scale();
            QVERIFY(canvas->rect().contains(middle().toPoint()));
            w.showMaximized();
            QTRY_VERIFY(w.isMaximized() && canvas->rect().contains(middle().toPoint()));
            QVERIFY(std::abs(scale() - zoom) < .001);
            w.showNormal();
            QTRY_VERIFY(!w.isMaximized() && canvas->rect().contains(middle().toPoint()));
            QVERIFY(std::abs(scale() - zoom) < .001);
        }
    }
    void drawingAxesAndOrigin()
    {
        testDrawingAxesAndOrigin();
    }
    void previewShouldersAndUndoDimensions()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w, false));
        resizeFixture(w, {1430, 900});
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        QVERIFY(w.openProject(root.filePath("Модели/Втулка с расточкой 28 мм.step")));
        showDimensions(w);
        auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
        auto* panel = part->dimensionPanel();
        auto* section = part->findChild<pf::ui::ProfileSection*>();
        QTRY_VERIFY(section && section->isVisible() && panel->isVisible() && w.isReady());
        const auto baseline = pf::profileOf(w.parameters());
        const auto first = baseline.outer.first().id, last = baseline.outer.last().id, bore = baseline.inner.last().id;
        const auto gesture = [&](QEvent::Type type, QPointF pos)
        {
            QMouseEvent event(type, pos, section->mapToGlobal(pos),
                              type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                              type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(section, &event);
            section->grab();
        };
        const auto extent = [&](const QString& id, double z1, double z2)
        {
            const auto line = section->dimensionLine(id, false);
            QVERIFY(!line.isNull());
            const double a = section->projectPoint(z1, 0).x(), b = section->projectPoint(z2, 0).x();
            QVERIFY(std::abs(std::min(line.x1(), line.x2()) - std::min(a, b)) < .1);
            QVERIFY(std::abs(std::max(line.x1(), line.x2()) - std::max(a, b)) < .1);
            const auto* row = panel->row(id == "total" ? id : id + "/length");
            QVERIFY(row);
            QCOMPARE(row->dimensionValue->text(), pf::localized(std::abs(z2 - z1)));
        };
        const auto datum = section->projectPoint(0, 0);
        gesture(QEvent::MouseButtonPress, section->projectPoint(-116, 48));
        gesture(QEvent::MouseMove, section->projectPoint(-155, 48));
        QVERIFY(section->movingEdge());
        extent("total", 0, -155);
        extent(first, 0, -104);
        extent(last, -104, -155);
        extent(bore, -88, -155);
        QCOMPARE(section->projectPoint(0, 0), datum);
        QTest::keyClick(section, Qt::Key_Escape);
        gesture(QEvent::MouseButtonRelease, section->projectPoint(-155, 48));
        extent("total", 0, -116);
        extent(bore, -88, -116);
        gesture(QEvent::MouseButtonPress, section->projectPoint(-104, 55));
        gesture(QEvent::MouseMove, section->projectPoint(-82, 55));
        extent("total", 0, -116);
        extent(first, 0, -82);
        extent(last, -82, -116);
        extent(bore, -88, -116);
        gesture(QEvent::MouseButtonRelease, section->projectPoint(-82, 55));
        QCOMPARE(pf::profileOf(w.parameters()).outer.first().length.nominal, 82.);
        auto* pane = profileEditor(w, first + "/diameter");
        QVERIFY(pane);
        pane->nominal->selectAll();
        QTest::keyClicks(pane->nominal, "100.5");
        QTest::keyClick(pane->nominal, Qt::Key_Return);
        QCOMPARE(pf::profileOf(w.parameters()).outer.first().diameter.nominal, 100.5);
        w.selectMachiningSection(3);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        tech->selectCut(first);
        auto* feed = tech->findChild<QDoubleSpinBox*>("profileFeed");
        QTRY_VERIFY(feed && feed->isVisible());
        const auto beforeFeed = w.parameters();
        feed->setFocus();
        feed->selectAll();
        QTest::keyClicks(feed, "0.217");
        QTest::keyClick(feed, Qt::Key_Return);
        QCOMPARE(feed->value(), .217);
        const auto afterFeed = w.parameters();
        QVERIFY(beforeFeed != afterFeed);
        const auto shortcut = [&](Qt::Key key, Qt::KeyboardModifiers keys = Qt::ControlModifier)
        {
            QTest::keyClick(w.windowHandle(), key, keys);
            QApplication::processEvents();
        };
        shortcut(Qt::Key_Z);
        QCOMPARE(w.parameters(), beforeFeed);
        QCOMPARE(feed->value(), .2);
        showDimensions(w);
        shortcut(Qt::Key_Z);
        const auto typed = pf::profileOf(w.parameters());
        QCOMPARE(typed.outer.first().diameter.nominal, 100.);
        QCOMPARE(typed.outer.first().length.nominal, 82.);
        shortcut(Qt::Key_Z);
        const auto restored = pf::profileOf(w.parameters());
        QCOMPARE(restored.outer.first().length.nominal, 104.);
        QCOMPARE(restored.outer.last().length.nominal, 12.);
        QCOMPARE(restored.inner.last().length.nominal, 28.);
        QCOMPARE(restored.cuts.size(), baseline.cuts.size());
        shortcut(Qt::Key_Y);
        QCOMPARE(pf::profileOf(w.parameters()).outer.first().length.nominal, 82.);
        shortcut(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(pf::profileOf(w.parameters()).outer.first().diameter.nominal, 100.5);
        shortcut(Qt::Key_Y);
        QCOMPARE(w.parameters(), afterFeed);
        w.setParameters(pf::importStep(root.filePath("Модели/Трёхступенчатый вал.step")), false);
        const auto shaft = w.parameters();
        shortcut(Qt::Key_Z);
        QCOMPARE(w.parameters(), shaft);
    }
    void profileDragAnchorsEdgeThenFits_data()
    {
        QTest::addColumn<QSize>("size");
        QTest::addColumn<bool>("diameter");
        QTest::addColumn<bool>("left");
        QTest::addColumn<bool>("interactive");
        for (const QSize size : {QSize(540, 390), QSize(1016, 690)})
            for (const bool diameter : {false, true})
                for (const bool left : {false, true})
                    for (const bool controls : {false, true})
                        QTest::newRow(qPrintable(QString("%1-%2-%3%4").arg(size.width()).arg(diameter ? "diameter" : "length")
                            .arg(left ? "left" : "right").arg(controls ? "-toolbar" : "")))
                            << size << diameter << left << controls;
    }
    void profileDragAnchorsEdgeThenFits()
    {
        QFETCH(QSize, size);
        QFETCH(bool, diameter);
        QFETCH(bool, left);
        pf::TurningProfile profile;
        profile.outer = {{"od1", {82.}, {26.}}, {"od2", {94.}, {13.}},
                         {"od3", {78.}, {23.}}, {"od4", {68.}, {20.}}};
        profile.inner = {{"id1", {66.}, {16.}}, {"id2", {52.}, {46.}}, {"id3", {58.}, {20.}}};
        profile.firstEndLeft = left;
        pf::ui::ProfileSection section;
        section.resize(size);
        section.showProfile(profile);
        QFETCH(bool, interactive);
        if (interactive)
            section.setToolbarSize({110, 40});
        const auto before = section.grab().toImage();
        QCOMPARE(section.selectionOnly(), interactive && size.width() == 540);
        const auto axes = QRect(5, size.height() - 92, 83, 84);
        const auto corner = [&](const QImage& image)
        {
            return image.copy(QRectF(axes.topLeft() * image.devicePixelRatio(),
                                     axes.size() * image.devicePixelRatio()).toAlignedRect());
        };
        const auto checkFitted = [&]
        {
            const auto preview = section.grab().toImage();
            QCOMPARE(corner(preview), corner(before));
            const QRectF sheet(section.rect());
            for (const auto* chain : {&profile.outer, &profile.inner})
                for (const auto& land : *chain)
                    for (bool dia : {false, true})
                        if (dia || !profile.derivedBoreLength(land.id))
                        {
                            if (!sheet.contains(section.dimensionBounds(land.id, dia)))
                            {
                                section.setSelection({land.id}, land.id, dia);
                                section.grab();
                            }
                            QVERIFY(sheet.contains(section.dimensionBounds(land.id, dia)));
                        }
            section.setSelection({}, "total", false);
            section.grab();
            QVERIFY(sheet.contains(section.dimensionBounds("total", false)));
        };
        const auto from = diameter ? section.projectPoint(-29, 47) : section.projectPoint(-82, -31.5);
        const QPointF delta = diameter ? QPointF(0, -size.height()) : QPointF(-size.width(), 0);
        auto send = [&](QEvent::Type type, QPointF pos)
        {
            const auto button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
            QMouseEvent event(type, pos, section.mapToGlobal(pos), button,
                              type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                              Qt::NoModifier);
            QApplication::sendEvent(&section, &event);
        };
        const auto datum = section.projectPoint(0, 0);
        const auto unit = QLineF(datum, section.projectPoint(1, 0)).length();
        const auto checkEdge = [&](QPointF at)
        {
            section.grab();
            const auto line = section.dimensionLine(diameter ? "od2" : "od4", diameter);
            QVERIFY(!line.isNull());
            const double error = diameter ? line.y1() - at.y() : line.x2() - at.x();
            QVERIFY(std::abs(error) <= (diameter ? unit / 4 : unit / 2) + .01);
            QCOMPARE(section.projectPoint(0, 0), datum);
            QCOMPARE(QLineF(datum, section.projectPoint(1, 0)).length(), unit);
        };
        QSignalSpy commit(&section, &pf::ui::ProfileSection::sizeCommitted);
        send(QEvent::MouseButtonPress, from);
        const auto neighbouringLabel = section.dimensionBounds("id1", true);
        send(QEvent::MouseMove, from + delta);
        checkEdge(from + delta);
        QCOMPARE(section.dimensionBounds("id1", true), neighbouringLabel);
        send(QEvent::MouseMove, from);
        QCOMPARE(section.grab().toImage(), before);
        send(QEvent::MouseMove, from + delta);
        QTest::keyClick(&section, Qt::Key_Escape);
        send(QEvent::MouseButtonRelease, from + delta);
        QCOMPARE(commit.size(), 0);
        QCOMPARE(section.grab().toImage(), before);
        send(QEvent::MouseButtonPress, from);
        send(QEvent::MouseMove, from + delta);
        QEvent deactivate(QEvent::WindowDeactivate);
        QApplication::sendEvent(&section, &deactivate);
        send(QEvent::MouseButtonRelease, from + delta);
        QCOMPARE(commit.size(), 0);
        QCOMPARE(section.grab().toImage(), before);
        send(QEvent::MouseButtonPress, from);
        const auto inset = diameter ? QPointF(0, 5) : QPointF(5, 0);
        send(QEvent::MouseMove, from + inset);
        checkEdge(from + inset);
        send(QEvent::MouseButtonRelease, from + inset);
        QCOMPARE(commit.size(), 1);
        checkEdge(from + inset);
        commit.clear();
        if (section.selectionOnly())
            QTest::mouseClick(&section, Qt::LeftButton, Qt::NoModifier, QPoint(10, 55));
        section.showProfile(profile);
        section.resetFit();
        QCOMPARE(section.grab().toImage(), before);
        send(QEvent::MouseButtonPress, from);
        send(QEvent::MouseMove, from + delta * .5);
        checkEdge(from + delta * .5);
        send(QEvent::MouseButtonRelease, from + delta);
        QCOMPARE(commit.size(), 1);
        const auto value = commit.takeFirst();
        QCOMPARE(value[0].toString(), diameter ? "od2" : "od4");
        QCOMPARE(value[2].toDouble(), diameter ? 94 + std::round(-2 * delta.y() / unit)
                                               : 20 + std::round(std::abs(delta.x()) / unit));
        checkFitted();
        QVERIFY(QLineF(section.projectPoint(0, 0), section.projectPoint(1, 0)).length() < unit);
    }
    void physicalEndAcrossCardsTrajectoryAndProgram_data()
    {
        QTest::addColumn<bool>("adapter");
        QTest::addColumn<QString>("controller");
        for (const bool adapter : {false, true})
            for (const auto& controller : {QString("sinumerik840dsl"), QString("axioma")})
                QTest::newRow(qPrintable((adapter ? "adapter82-" : "sleeve89-") + controller)) << adapter << controller;
    }

    void physicalEndAcrossCardsTrajectoryAndProgram()
    {
        QFETCH(bool, adapter);
        QFETCH(QString, controller);
        auto p = pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"));
        auto profile = pf::profileOf(p);
        if (adapter)
        {
            profile.outer = {{"od1", {82.}, {26.}}, {"od2", {94.}, {13.}}, {"od3", {78.}, {23.}}, {"od4", {66.}, {20.}}};
            profile.inner = {{"id1", {66.}, {16.}}, {"id2", {52.}, {46.}}, {"id3", {42.}, {20.}}};
            pf::proposeRoute(profile, p);
            // Select a bar that can retract inside the adapter's initial Ø40 opening.
            for (auto& tool : profile.tools)
                if (tool.internal)
                {
                    tool.name = "Оправка для входа от Ø32";
                    tool.minBore = 32.;
                }
        }
        else
        {
            profile.outer[0].length.nominal = 32.;
            profile.outer[1].length.nominal = 57.;
        }
        profile.resolveSizes();
        profile.leftFaceName = "Торец А";
        profile.rightFaceName = "Торец Б";
        p.set("controller", controller);
        p.set("autoStock", true);
        QCOMPARE(profile.total(), adapter ? 82. : 89.);
        const auto rightDiameter = profile.outer.first().diameter.nominal;
        const auto leftDiameter = profile.outer.last().diameter.nominal;
        for (const bool firstLeft : {false, true})
        {
            if (firstLeft)
                profile.changeFirstEnd(p);
            p.set("turning", profile.json());
            const auto generation = pf::generate(p);
            if (adapter && firstLeft)
            {
                QVERIFY(!generation.project);
                QVERIFY(std::any_of(generation.errors.cbegin(), generation.errors.cend(),
                    [](const auto& e) { return e.field == "firstSetupDatum"; }));
                continue;
            }
            QVERIFY2(generation.ok(), generation.errors.isEmpty() ? "No project" : qPrintable(generation.errors.first().message));
            const auto& project = *generation.project;
            const auto cards = pf::cardDocument(project);
            QTemporaryDir directory;
            QVERIFY(directory.isValid());
            const auto files = pf::exportProject(project, directory.path());
            QCOMPARE(files.size(), 4);
            QStringList wordCards;
            for (const auto& cardName : {QString("Маршрутная карта.docx"), QString("Операционная карта.docx")})
            {
                const auto cardPath = QFileInfo(files.first()).dir().filePath(cardName);
                QVERIFY(files.contains(cardPath));
                QFile file(cardPath);
                QVERIFY(file.open(QIODevice::ReadOnly));
                QXmlStreamReader xml(wordXml(file.readAll()));
                QStringList text;
                while (!xml.atEnd())
                    if (xml.readNext() == QXmlStreamReader::StartElement && xml.name() == u"t")
                    {
                        const auto run = xml.readElementText().trimmed();
                        // The form numbers every physical line, including word-wrapped continuations.
                        static const QRegularExpression formLine(QStringLiteral("^[А-Я]?\\d{1,2}$"));
                        if (!formLine.match(run).hasMatch())
                            text.append(run);
                    }
                QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
                wordCards.append(text.join(' ').simplified());
            }
            QCOMPARE(project.programs.size(), 2);
            for (const auto& program : project.programs)
            {
                const bool flipped = program.setupId == "020";
                QCOMPARE(program.setup.flipped, flipped);
                const bool left = firstLeft != flipped;
                const QString name = left ? "Торец А" : "Торец Б";
                const double diameter = left ? leftDiameter : rightDiameter;
                const QString physical = (left ? QString("левый") : QString("правый")) +
                                          " торец чертежа Ø" + pf::localized(diameter);
                for (const auto& key : {"mk/" + program.setupId, "ok/setup/" + program.setupId})
                {
                    const auto row = std::find_if(cards.rows.cbegin(), cards.rows.cend(),
                                                  [&](const auto& r) { return r.key == key; });
                    QVERIFY(row != cards.rows.cend());
                    QVERIFY2(row->text.contains(physical) && row->text.contains(name), qPrintable(row->text));
                }
                const QString heading = QString("Z0 %1 DRAWING END D%2").arg(left ? "LEFT" : "RIGHT", pf::number(diameter));
                const auto ncPath = QFileInfo(files.first()).dir().filePath(program.fileName);
                QVERIFY(files.contains(ncPath));
                QFile ncFile(ncPath);
                QVERIFY(ncFile.open(QIODevice::ReadOnly));
                const auto releasedNc = QString::fromUtf8(ncFile.readAll());
                QCOMPARE(releasedNc, program.text);
                QVERIFY2(releasedNc.contains(heading), qPrintable(heading));
                const auto published = pf::verify(releasedNc, project.parameters, program.setup);
                QVERIFY(published.ok);
                const auto datum = QString("Принять за базу «%1» (%2)").arg(name, physical);
                for (const auto& card : wordCards)
                {
                    const auto position = card.indexOf(datum);
                    QVERIFY2(position >= 0, qPrintable(datum));
                    // Both forms list the initial setup before its turnover.
                    QCOMPARE(position == card.indexOf("Принять за базу"), !flipped);
                }
                QVERIFY(program.verification.ok);
                const auto mapping = pf::ui::fitSetup({0, 0, 850, 600}, project.parameters, program.setup, pf::ui::SetupView::FullPath, true);
                // Each setup is presented in machine coordinates: its working face is to the
                // right of the chuck. Which physical face occupies Z0 changes after turning over.
                QVERIFY(mapping.map(0, 0).x() > mapping.map(-project.calculations.targetLength, 0).x());
                QVERIFY(mapping.map(0, 0).x() > mapping.map(program.setup.jawsFrontZ, 0).x());
                QVERIFY(!program.transitions.isEmpty());
                const auto& first = program.transitions.first();
                QCOMPARE(first.surface, flipped ? QString("back") : QString("front"));
                QCOMPARE(first.diameter, diameter);
                QVERIFY(first.title.contains(name));
                const auto faceMove = std::find_if(program.moves.cbegin(), program.moves.cend(),
                                                   [](const auto& m) { return m.mode == "G1"; });
                QVERIFY(faceMove != program.moves.cend());
                QCOMPARE(faceMove->transition, first.id);
                QCOMPARE(faceMove->x, project.calculations.clearIn);
                QVERIFY(faceMove->z >= 0 && faceMove->z <= program.setup.stockFrontZ);
                // The finishing feed touches the chosen face at the actual Z0 of this setup.
                const auto finish = std::find_if(program.transitions.cbegin(), program.transitions.cend(),
                    [&](const auto& t) { return t.surface == first.surface && t.finishing; });
                QVERIFY(finish != program.transitions.cend());
                const auto faceZero = std::find_if(program.moves.cbegin(), program.moves.cend(),
                    [&](const auto& m) { return m.transition == finish->id && m.mode == "G1" && m.z == 0; });
                QVERIFY(faceZero != program.moves.cend());
                for (const auto* expected : {&*faceMove, &*faceZero})
                {
                    const auto nc = std::find_if(published.moves.cbegin(), published.moves.cend(),
                                                [&](const auto& m) { return m.line == expected->line; });
                    QVERIFY(nc != published.moves.cend());
                    QCOMPARE(nc->mode, expected->mode);
                    QCOMPARE(nc->x, expected->x);
                    QCOMPARE(nc->z, expected->z);
                }
            }
        }
    }

    void boreDepthAndParallelShoulderClearance()
    {
        const auto parameters = pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"));
        auto profile = pf::profileOf(parameters);
        profile.outer[0].length.nominal = 32.;
        profile.outer[1].length.nominal = 57.;
        profile.resolveSizes();
        const auto bore = profile.inner.first();
        const auto outer = profile.outer.first();
        QCOMPARE(bore.length.nominal, 20.);
        QCOMPARE(outer.diameter.nominal, 96.);
        for (const bool mirrored : {false, true})
        {
            if (mirrored)
                profile.changeFirstEnd(parameters);
            for (const auto size : {QSize(1120, 780), QSize(580, 510)})
            {
                pf::ui::ProfileSection sheet;
                sheet.showProfile(profile);
                sheet.resize(size);
                sheet.grab();
                const auto depth = sheet.dimensionLine(bore.id, false);
                const auto [start, end] = profile.span(bore.id);
                const auto shoulder = sheet.projectPoint(mirrored ? -start : -end, -bore.diameter.nominal / 2);
                QVERIFY(!depth.isNull());
                QVERIFY(sheet.dimensionBounds(bore.id, false).top() > sheet.projectPoint(0, -48).y());
                QVERIFY(depth.y1() < sheet.dimensionLine("total", false).y1());
                QCOMPARE(depth.x1(), sheet.projectPoint(-start, 0).x());
                QCOMPARE(depth.x2(), sheet.projectPoint(-end, 0).x());
                const auto diameter = sheet.dimensionLine(outer.id, true);
                const auto caption = sheet.dimensionBounds(outer.id, true);
                QCOMPARE(caption.center().y(), diameter.center().y());
                const double halfDigit = sheet.fontMetrics().capHeight() * sheet.annotationScale() / 2;
                QVERIFY(std::abs(diameter.x1() - shoulder.x()) >= halfDigit);
                if (!mirrored && size.width() == 1120)
                    screenshot(sheet, "sleeve-89-bore-depth-20-diameter-96");
            }
        }
    }

    void narrowGrooveDiameter()
    {
        generatedProfiles::narrowGrooveDiameter();
    }
    void repeatedGrooveCallouts()
    {
        generatedProfiles::repeatedGrooveCallouts();
    }
    void commonLimitsOnlyForIdenticalValues()
    {
        generatedProfiles::commonLimitsOnlyForIdenticalValues();
    }
    void crowdedProfileByLand()
    {
        generatedProfiles::checkIndividualGrooves();
    }
    void denseDimensionsRemainSelectable()
    {
        pf::TurningProfile grooves;
        grooves.outer = {{"right", {32}, {42}}, {"slot1", {27}, {2}}, {"rib", {32}, {4}},
                         {"slot2", {25}, {2}}, {"mid", {35}, {27}}, {"left", {45}, {41}}};
        const auto folder = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto bore = pf::profileOf(pf::importStep(folder.filePath("Модели/Расточка/Втулка с расточками с двух торцов.step")));
        for (auto shape : {grooves, bore})
            for (const bool flip : {false, true})
            {
                if (flip)
                    shape.reverseGeometry();
                auto edited = shape;
                for (auto* lands : {&edited.outer, &edited.inner})
                    for (auto& land : *lands)
                    {
                        land.diameter.lower = -.019;
                        land.length.lower = -.035;
                        land.length.upper = .035;
                    }
                pf::ui::ProfileSection sheet;
                sheet.resize(650, 540);
                sheet.showProfile(shape);
                sheet.grab();
                const auto initial = QLineF(sheet.projectPoint(0, 0), sheet.projectPoint(-shape.total(), 0));
                sheet.showProfile(edited);
                sheet.grab();
                QCOMPARE(QLineF(sheet.projectPoint(0, 0), sheet.projectPoint(-shape.total(), 0)), initial);
                sheet.fitDimensions();
                sheet.grab();
                QSignalSpy edit(&sheet, &pf::ui::ProfileSection::dimensionRequested);
                QList<QRectF> captions, strokes;
                pf::ui::MeasureGroups shared;
                pf::ui::profileMeasures(edited, shared);
                const auto check = [&](const QString& id, bool diameter)
                {
                    const auto box = sheet.dimensionBounds(id, diameter);
                    QVERIFY2(!box.isEmpty() && QRectF(sheet.contentsRect()).contains(box), qPrintable(id));
                    const auto label = shared.displayed(id, diameter);
                    if (label != id)
                    {
                        QCOMPARE(box, sheet.dimensionBounds(label, diameter));
                        sheet.setSelection({id}, id, diameter);
                        QTest::mouseClick(&sheet, Qt::LeftButton, Qt::NoModifier, box.center().toPoint());
                        QCOMPARE(edit.takeFirst(), QVariantList({id, diameter}));
                        sheet.setSelection({});
                        return;
                    }
                    const auto line = sheet.dimensionLine(id, diameter);
                    const auto shaft = diameter ? pf::ui::fullDiameterLine(line, box) : line;
                    const auto ink = QRectF(shaft.p1(), shaft.p2()).normalized().adjusted(-.5, -.5, .5, .5);
                    for (const auto& other : captions)
                        QVERIFY2(!box.intersects(other) && !ink.intersects(other), qPrintable(id));
                    for (const auto& other : strokes)
                        QVERIFY2(!box.intersects(other), qPrintable(id));
                    captions.append(box);
                    strokes.append(ink);
                    QTest::mouseClick(&sheet, Qt::LeftButton, Qt::NoModifier, box.center().toPoint());
                    QCOMPARE(edit.count(), 1);
                    QCOMPARE(edit.takeFirst(), QVariantList({id, diameter}));
                };
                check(edited.outer.size() == 1 ? edited.outer.first().id : QStringLiteral("total"), false);
                for (const auto* chain : {&edited.outer, &edited.inner})
                    for (const auto& land : *chain)
                    {
                        check(land.id, true);
                        if (chain == &edited.outer ? chain->size() > 1 : !edited.derivedBoreLength(land.id))
                            check(land.id, false);
                    }
            }
    }
    void selectedDimensionInSmallWindow()
    {
        const auto folder = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto part = pf::importStep(folder.filePath("Модели/Расточка/Полый вал 118 с внутренней дугой R25.step"));
        auto profile = pf::profileOf(part);
        pf::ui::ProfileSection sheet;
        sheet.resize(470, 445);
        sheet.setToolbarSize({110, 40});
        sheet.showProfile(profile);
        sheet.grab();
        QVERIFY(sheet.selectionOnly());
        const auto origin = sheet.projectPoint(0, 0);
        const auto back = sheet.projectPoint(-profile.total(), 0);
        QVERIFY(origin.x() - back.x() > sheet.width() * .5);
        QList<QPair<QString, bool>> keys;
        keys.append({"total", false});
        for (const auto* chain : {&profile.outer, &profile.inner})
            for (const auto& land : *chain)
            {
                keys.append({land.id, true});
                if (!profile.derivedBoreLength(land.id))
                    keys.append({land.id, false});
                if (land.frontChamfer.present()) keys.append({land.id + "/frontChamfer", false});
                if (land.backChamfer.present()) keys.append({land.id + "/backChamfer", false});
                if (land.shoulderRadius) keys.append({land.id + "/shoulderRadius", false});
                if (land.boreArc.present())
                {
                    keys.append({land.id + "/boreArc", false});
                    keys.append({land.id + "/boreArcAxial", false});
                }
            }
        QSignalSpy opened(&sheet, &pf::ui::ProfileSection::dimensionRequested);
        auto check = [&](const QPair<QString, bool>& selection) {
            sheet.grab();
            QCOMPARE(sheet.projectPoint(0, 0), origin);
            QCOMPARE(sheet.projectPoint(-profile.total(), 0), back);
            for (const auto& key : keys)
            {
                const auto box = sheet.dimensionBounds(key.first, key.second);
                QVERIFY2(key == selection ? !box.isEmpty() && QRectF(sheet.rect()).contains(box) : box.isEmpty(),
                         qUtf8Printable(selection.first + " / " + key.first + (key.second ? " D" : " L")));
            }
        };
        check({});
        screenshot(sheet, "small-clear");
        for (const auto& key : keys)
        {
            sheet.setSelection({key.first}, key.first, key.second);
            check(key);
            if (QTest::currentTestFailed()) return;
            if (key.first.endsWith("/boreArc")) screenshot(sheet, "small-arc");
            if (key.first == "od6" && !key.second) screenshot(sheet, "small-groove");
            if (key.second && (key.first == "od3" || key.first == "od5" || key.first == "od7"))
            {
                screenshot(sheet, "small-diameter-" + key.first);
                const auto x = sheet.dimensionLine(key.first, true).x1();
                if (key.first == "od7")
                    QVERIFY(x < back.x());
                else
                {
                    const auto [first, last] = profile.span(key.first);
                    QVERIFY(x > sheet.projectPoint(-last, 0).x() && x < sheet.projectPoint(-first, 0).x());
                }
            }
            const auto point = sheet.dimensionBounds(key.first, key.second).center().toPoint();
            QTest::mouseClick(&sheet, Qt::LeftButton, Qt::NoModifier, point);
            QCOMPARE(opened.size(), 1);
            QCOMPARE(opened.takeFirst(), QVariantList({key.first, key.second}));
        }
        sheet.setSelection({});
        check({});
        sheet.resize(1120, 780);
        sheet.grab();
        QVERIFY(!sheet.selectionOnly());
        for (const auto& key : keys)
            QVERIFY2(!sheet.dimensionBounds(key.first, key.second).isEmpty(), qPrintable(key.first));
        sheet.resize(470, 445);
        sheet.grab();
        QVERIFY(sheet.selectionOnly());
        check({});
        sheet.fitDimensions();
        sheet.grab();
        QVERIFY(!sheet.selectionOnly());
        for (const auto& key : keys)
            QVERIFY2(!sheet.dimensionBounds(key.first, key.second).isEmpty(), qPrintable(key.first));
        QTest::keyClick(&sheet, Qt::Key_Escape);
        check({});
        QVERIFY(sheet.selectionOnly());
    }
    void sampleModelsHaveReadableDimensions()
    {
        const auto projectFile = QFINDTESTDATA("../CMakeLists.txt");
        QVERIFY(!projectFile.isEmpty());
        const auto files = turningSamples(QFileInfo(projectFile).dir());
        QVERIFY(files.contains("Вал 70 с галтелью R1,5.step"));
        QVERIFY(files.contains("Втулка с расточками с двух торцов.step"));
        QVERIFY(files.contains("Втулка с двумя внутренними уступами и канавкой.step"));
        const QMap<QString, int> bevelCounts{
            {"Проставочное кольцо 110×82×16.step", 4}, {"Приводной вал 148 с двумя фасками.step", 2},
            {"Шкив 90 с двумя канавками.step", 3},
            {"Полый вал 118 с внутренней дугой R25.step", 3},
            {"Вал 118 с глухой расточкой 64 и дугой R25.step", 3}};
        for (const auto& file : bevelCounts.keys())
            QVERIFY2(files.contains(file), qPrintable(file));
        for (const auto& [file, path] : files.asKeyValueRange())
        {
            const auto part = pf::importStep(path);
            auto profile = pf::profileOf(part);
            QVERIFY2(!profile.outer.isEmpty(), qPrintable(file));
            for (const bool flip : {false, true})
            {
                if (flip)
                    profile.changeFirstEnd(part);
                for (const QSize size : {QSize(470, 445), QSize(650, 540), QSize(1120, 780)})
                {
                    pf::ui::ProfileSection sheet;
                    sheet.resize(size);
                    sheet.showProfile(profile);
                    sheet.grab();
                    if (sheet.selectionOnly())
                    {
                        sheet.setSelection({"total"}, "total", false);
                        sheet.grab();
                        QVERIFY(sheet.dimensionBounds(profile.outer.first().id, true).isEmpty());
                        sheet.setSelection({});
                        sheet.fitDimensions();
                        sheet.grab();
                    }
                    if (profile.hasBoreArc())
                        screenshot(sheet, QString("bore-sheet-%1-%2").arg(size.width()).arg(flip));
                    const auto overall = sheet.dimensionLine(profile.outer.size() == 1 ? profile.outer.first().id : "total", false);
                    QVERIFY2(!overall.isNull(), qPrintable(file));
                    const double left = sheet.projectPoint(-profile.total(), 0).x();
                    const double right = sheet.projectPoint(0, 0).x();
                    const bool hollow = std::any_of(profile.inner.cbegin(), profile.inner.cend(),
                                                    [](const auto& l) { return l.diameter.nominal > 0; });
                    int internalArrows = 0;
                    int bevelCount = 0;
                    QList<QRectF> bevelCaptions;
                    for (const auto* chain : {&profile.outer, &profile.inner})
                        for (const auto& land : *chain)
                        {
                            const auto line = sheet.dimensionLine(land.id, true);
                            const auto box = sheet.dimensionBounds(land.id, true);
                            const auto x = line.x1();
                            const auto msg = QString("%1 %2, Ø%3, %4 px, reversed=%5")
                                .arg(file, land.id).arg(land.diameter.nominal).arg(size.width()).arg(flip);
                            if (chain == &profile.outer)
                            {
                                const auto label = sheet.dimensionBounds(land.id, false);
                                QVERIFY2(!label.isEmpty() && QRectF(sheet.rect()).contains(label), qPrintable(msg));
                            }
                            if (land.boreArc.present())
                            {
                                const auto rBox = sheet.dimensionBounds(land.id + "/boreArc", false);
                                const auto axial = sheet.dimensionBounds(land.id + "/boreArcAxial", false);
                                QVERIFY2(!rBox.isEmpty() && QRectF(sheet.rect()).contains(rBox), qUtf8Printable(msg));
                                QVERIFY2(!axial.isEmpty() && QRectF(sheet.rect()).contains(axial), qUtf8Printable(msg));
                                QVERIFY(!rBox.intersects(axial) && !axial.intersects(sheet.dimensionBounds(land.id, false)));
                            }
                            if (land.shoulderRadius > 0)
                            {
                                const auto id = land.id + "/shoulderRadius";
                                const auto radiusBox = sheet.dimensionBounds(id, false);
                                QVERIFY2(!radiusBox.isEmpty() && QRectF(sheet.rect()).contains(radiusBox), qPrintable(msg));
                                QVERIFY2(!radiusBox.intersects(box), qPrintable(msg));
                                for (const auto& other : profile.outer)
                                {
                                    QVERIFY2(!radiusBox.intersects(sheet.dimensionBounds(other.id, false)), qPrintable(msg));
                                    QVERIFY2(!radiusBox.intersects(sheet.dimensionBounds(other.id, true)), qPrintable(msg));
                                }
                                const auto leader = sheet.dimensionLine(id, false);
                                QVERIFY2(!leader.isNull() && (flip ? leader.dx() > 0 : leader.dx() < 0), qPrintable(msg));
                            }
                            QCOMPARE(line.y1(), sheet.projectPoint(0, land.diameter.nominal / 2).y());
                            QCOMPARE(line.y2(), sheet.projectPoint(0, -land.diameter.nominal / 2).y());
                            QVERIFY2(!box.isEmpty() && QRectF(sheet.rect()).contains(box),
                                     qPrintable(msg + QString(" at (%1, %2) size %3 × %4")
                                         .arg(box.x()).arg(box.y()).arg(box.width()).arg(box.height())));
                            if (left < x && x < right)
                                ++internalArrows;
                            if (hollow)
                            {
                                QVERIFY2(x < left || x > right, qPrintable(msg));
                                QVERIFY2(box.right() < left || box.left() > right, qPrintable(msg));
                            }
                            for (const bool front : {true, false})
                            {
                                const auto bevel = front ? land.frontChamfer : land.backChamfer;
                                if (!bevel.present())
                                    continue;
                                ++bevelCount;
                                const auto id = land.id + (front ? "/frontChamfer" : "/backChamfer");
                                const auto caption = sheet.dimensionBounds(id, false);
                                const auto chamferLine = sheet.dimensionLine(id, false);
                                const auto [start, end] = profile.span(land.id);
                                const double face = front ? -start : -end;
                                const double tangent = face + (front ? -bevel.axial : bevel.axial);
                                if (qAbs(bevel.axial - bevel.radial) > 1.e-7)
                                {
                                    // Both legs share the edit target. The radial label is placed first.
                                    const double radius = (chain == &profile.outer ? 1 : -1) * land.diameter.nominal / 2;
                                    QVERIFY2(chamferLine.dx() == 0, qPrintable(msg));
                                    QVERIFY2(qAbs(chamferLine.y1() - sheet.projectPoint(face, radius - bevel.radial).y()) < .02,
                                             qPrintable(msg));
                                    QVERIFY2(qAbs(chamferLine.y2() - sheet.projectPoint(tangent, radius).y()) < .02, qPrintable(msg));
                                }
                                else
                                {
                                    QVERIFY2(chamferLine.dy() == 0, qPrintable(msg));
                                    QVERIFY2(qAbs(chamferLine.x1() - sheet.projectPoint(face, 0).x()) < .02, qPrintable(msg));
                                    QVERIFY2(qAbs(chamferLine.x2() - sheet.projectPoint(tangent, 0).x()) < .02, qPrintable(msg));
                                }
                                if (chain == &profile.inner && size.width() == 1120 &&
                                    file == QStringLiteral("Проставочное кольцо 110×82×16.step"))
                                {
                                    const double boreFloor = sheet.projectPoint(tangent, -land.diameter.nominal / 2).y();
                                    QVERIFY2(chamferLine.y1() < boreFloor && caption.top() > sheet.projectPoint(face, 0).y(),
                                             qPrintable(msg));
                                }
                                QVERIFY2(!caption.isEmpty() && QRectF(sheet.rect()).contains(caption), qPrintable(msg));
                                for (const auto& other : bevelCaptions)
                                    QVERIFY2(!other.intersects(caption), qPrintable(msg));
                                bevelCaptions.append(caption);
                            }
                        }
                    if (bevelCounts.contains(file))
                        QCOMPARE(bevelCount, bevelCounts.value(file));
                    if (!hollow)
                        QVERIFY2(internalArrows > 0, qPrintable(file));
                    QList<double> depths;
                    for (const auto& bore : profile.inner)
                    {
                        if (profile.derivedBoreLength(bore.id))
                            continue;
                        depths.append(bore.length.nominal);
                        const auto depth = sheet.dimensionLine(bore.id, false);
                        const auto endpoints = profile.span(bore.id);
                        const QString context = QString("%1, %2, %3 px, %4").arg(file, bore.id).arg(size.width()).arg(flip);
                        QVERIFY2(!depth.isNull() && depth.y1() == depth.y2() && depth.y1() < overall.y1(), qPrintable(context));
                        QVERIFY2(qAbs(depth.x1() - sheet.projectPoint(-endpoints.first, 0).x()) < .01, qPrintable(context));
                        QVERIFY2(qAbs(depth.x2() - sheet.projectPoint(-endpoints.second, 0).x()) < .01, qPrintable(context));
                        const double bottom = sheet.projectPoint(0, -profile.largestOuterLimit() / 2.).y();
                        QVERIFY2(sheet.dimensionBounds(bore.id, false).top() > bottom, qPrintable(context));
                    }
                    std::sort(depths.begin(), depths.end());
                    if (file == "Втулка с расточкой 28 мм.step")
                        QCOMPARE(depths, QList<double>{28.});
                    if (file == "Втулка с расточками с двух торцов.step")
                        QCOMPARE(depths, (QList<double>{24., 28.}));
                    if (!flip && size.width() == 1120 && !output.isEmpty())
                        screenshot(sheet, "model-" + QFileInfo(file).completeBaseName());
                    if (hollow && size.width() == 470)
                    {
                        auto edited = profile;
                        edited.outer.first().diameter.lower = -.019;
                        sheet.showProfile(edited);
                        sheet.grab();
                        QCOMPARE(sheet.projectPoint(-profile.total(), 0).x(), left);
                        QCOMPARE(sheet.projectPoint(0, 0).x(), right);
                        for (const auto* chain : {&edited.outer, &edited.inner})
                            for (const auto& land : *chain)
                            {
                                const auto caption = sheet.dimensionBounds(land.id, true);
                                QVERIFY2(QRectF(sheet.rect()).contains(caption), qPrintable(file + " " + land.id));
                            }
                    }
                }
            }
        }
    }

    void generatedStepDimensions_data()
    {
        bool ok = false;
        const auto text = qEnvironmentVariable("PARAMFORGE_SHAPE_SEED", "1346784561");
        const auto seed = text.toUInt(&ok, 0);
        QVERIFY2(ok, "PARAMFORGE_SHAPE_SEED must be a 32-bit unsigned integer");
        QTest::addColumn<quint32>("seed");
        QTest::addColumn<int>("variant");
        for (int i = 0; i < 8; ++i)
            QTest::newRow(qPrintable(QString("seed=%1,variant=%2").arg(seed).arg(i))) << seed << i;
    }

    void generatedStepDimensions()
    {
        QFETCH(quint32, seed);
        QFETCH(int, variant);
        generatedProfiles::checkDrawing(seed, variant);
    }

    void nativeChamferSampleViews()
    {
        if (QGuiApplication::platformName() == "offscreen")
            QSKIP("A native OpenGL window is required");
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto files = turningSamples(root);
        pf::ui::applyTheme("light");
        pf::ui::Part3D view;
        placeOnPrimary(view);
        view.resize(740, 560);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        for (const auto& [file, image] : QList<QPair<QString, QString>>{
                 {"Проставочное кольцо 110×82×16.step", "3d-ring.png"},
                 {"Приводной вал 148 с двумя фасками.step", "3d-shaft.png"},
                 {"Шкив 90 с двумя канавками.step", "3d-pulley.png"}})
        {
            view.setParameters(pf::importStep(files.value(file)));
            auto frame = view.grabFramebuffer().convertToFormat(QImage::Format_RGB32);
            QVERIFY(!frame.isNull());
            qsizetype surface = 0;
            const int background = qGray(frame.pixel(0, 0));
            for (int y = 0; y < frame.height(); ++y)
            {
                const auto* row = reinterpret_cast<const QRgb*>(frame.constScanLine(y));
                surface += std::count_if(row, row + frame.width(), [background](QRgb pixel) {
                    return std::abs(qGray(pixel) - background) > 30;
                });
            }
            QVERIFY2(surface > frame.width() * frame.height() / 30, qPrintable(file));
            if (!output.isEmpty())
                QVERIFY(frame.save(QDir(output).filePath(image)));
        }
    }

    void importedCounterboresKeepDepthWhenLengthChanges()
    {
        const QDir root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto initial = pf::importStep(root.filePath(QStringLiteral("Модели/Расточка/Втулка с расточками с двух торцов.step")));
        QTemporaryDir directory;
        const auto path = directory.filePath("counterbores.pfpart");
        const auto original = pf::profileOf(initial);
        QCOMPARE(original.derivedBoreIndex(), 1);
        const auto through = original.inner[1].id;
        for (const bool flip : {false, true})
        {
            auto profile = original;
            if (flip)
                profile.changeFirstEnd(initial);
            auto actual = initial;
            actual.set("turning", profile.json());
            pf::ui::ProfileView view(false);
            view.resize(1050, 670);
            view.setParameters(actual);
            view.show();
            connect(&view, &pf::ui::ProfileView::changed, this, [&](const pf::Parameters& value) { actual = value; });
            view.showDrawingSize("total", false);
            auto* panel = view.dimensionPanel();
            auto* target = panel->findChild<QLineEdit*>("newTotalLength");
            auto* adjust = panel->window()->findChild<QComboBox*>("lengthLand");
            auto* apply = panel->window()->findChild<QPushButton*>("applyTotalLength");
            QVERIFY(target && adjust && apply);
            adjust->setCurrentIndex(adjust->findData(profile.outer.first().id));
            target->setText("110");
            QVERIFY(apply->isEnabled());
            apply->click();
            auto updated = pf::profileOf(actual);
            QCOMPARE(updated.total(), 110.);
            QCOMPARE(updated.land(through)->length.nominal, 58.);
            const auto pocket = profile.inner.first().id;
            const auto opposite = profile.inner.last().id;
            QCOMPARE(updated.land(pocket)->length.nominal, profile.land(pocket)->length.nominal);
            QCOMPARE(updated.land(opposite)->length.nominal, profile.land(opposite)->length.nominal);
            view.showDrawingSize(pocket, false);
            auto* pane = panel->editor();
            QVERIFY(pane && pane->isVisible());
            QTest::keyClick(pane->nominal, Qt::Key_A, Qt::ControlModifier);
            QTest::keyClicks(pane->nominal, "25");
            QTest::keyClick(pane->nominal, Qt::Key_Return);
            updated = pf::profileOf(actual);
            QCOMPARE(updated.land(pocket)->length.nominal, 25.);
            QCOMPARE(updated.land(opposite)->length.nominal, profile.land(opposite)->length.nominal);
            QCOMPARE(updated.land(through)->length.nominal, 110. - 25. - profile.land(opposite)->length.nominal);
            pf::writePartFile(path, {actual, {}});
            const auto saved = pf::profileOf(pf::readPartFile(path).parameters);
            QCOMPARE(saved.derivedBoreId, through);
            QCOMPARE(saved.firstEndLeft, flip);
            auto older = saved.json();
            older.remove("derivedBoreId");
            const auto legacy = pf::TurningProfile::fromJson(older);
            QVERIFY(legacy.derivedBoreLength((flip ? legacy.inner.first() : legacy.inner.last()).id));
        }
    }

    void chamferWitnessesReachVisibleEdges()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const QString shaft = QStringLiteral("Приводной вал 148 с двумя фасками");
        const QString ring = QStringLiteral("Проставочное кольцо 110×82×16");
        const auto files = turningSamples(root);
        for (const auto& model : {shaft, ring})
        {
            const auto part = pf::importStep(files.value(model + ".step"));
            const auto profile = pf::profileOf(part);
            pf::ui::ProfileSection sheet;
            sheet.resize(1120, 780);
            sheet.showProfile(profile);
            const auto image = sheet.grab().toImage();
            const double dpr = image.devicePixelRatio();
            const int background = qGray(image.pixel(0, 0));
            const auto connected = [&](QPointF corner, QPoint direction)
            {
                const QPoint start = (corner * dpr - QPointF(.5, .5)).toPoint();
                const QPoint normal(-direction.y(), direction.x());
                for (int step = 1; step <= qRound(12 * dpr); ++step)
                {
                    bool ink = false;
                    for (int cross = -1; cross <= 1; ++cross)
                    {
                        const QPoint p = start + step * direction + cross * normal;
                        ink |= std::abs(qGray(image.pixel(p)) - background) > 12;
                    }
                    if (!ink)
                        return false;
                }
                return true;
            };
            const auto& outer = profile.outer;
            for (const bool front : {true, false})
            {
                const auto& land = front ? outer.first() : outer.last();
                const auto bevel = front ? land.frontChamfer : land.backChamfer;
                QVERIFY(bevel.present());
                const double z = front ? 0 : -profile.total();
                const double r = land.diameter.nominal / 2;
                // Overall length below, land length and the chamfer above.
                QVERIFY2(connected(sheet.projectPoint(z, -r + bevel.radial), {0, 1}), qPrintable(model));
                QVERIFY2(connected(sheet.projectPoint(z, r - bevel.radial), {0, -1}), qPrintable(model));
                const double tangent = z + (front ? -bevel.axial : bevel.axial);
                QVERIFY2(connected(sheet.projectPoint(tangent, r), {0, -1}), qPrintable(model));
            }
            if (model == ring)
            {
                const auto& land = outer.first();
                const auto line = sheet.dimensionLine(land.id, true);
                const bool right = line.x1() > sheet.projectPoint(0, 0).x();
                const auto bevel = right ? land.frontChamfer : land.backChamfer;
                const double end = right ? -bevel.axial : -profile.total() + bevel.axial;
                QVERIFY(connected(sheet.projectPoint(end, land.diameter.nominal / 2), {right ? 1 : -1, 0}));
            }
            screenshot(sheet, model == shaft ? "witness-shaft" : "witness-ring");
        }
    }

    void chamferAtOtherAnglesShowsBothLegs()
    {
        using namespace pf::ui;
        const QVector<SectionDimension> dims{
            {"length", SectionMeasure::TotalLength, {-40, -20}, {0, -20}, 40, 0, 0},
            {"od", SectionMeasure::OuterDiameter, {-40, 20}, {-2, 20}, 40, 0, 0},
            {"od/frontChamfer", SectionMeasure::Chamfer, {0, 19}, {-2, 20}, 2, 0, 0},
            {"od/backChamfer", SectionMeasure::Chamfer, {-40, 18}, {-38, 20}, 2, 0, 0}};
        const SectionDimensions sheet(dims, QFontMetrics(QApplication::font()), true);
        const QRectF viewport(0, 0, 640, 480);
        const auto frame = sheet.fit(viewport);
        QList<QRectF> labels;
        QStringList values;
        int angleLabels = 0;
        for (const auto& mark : sheet.place(frame))
        {
            if (mark.id == "od/backChamfer")
            {
                ++angleLabels;
                QCOMPARE(mark.text.nominal, QStringLiteral("2×45°"));
                QCOMPARE(mark.line.dy(), 0.);
                QVERIFY(qAbs(mark.line.length() / frame.scale - 2.) < 1.e-7);
                QCOMPARE(mark.extensions.size(), 2);
                QCOMPARE(mark.extensions[0].x1(), mark.line.x1());
                QCOMPARE(mark.extensions[1].x1(), mark.line.x2());
                QVERIFY(mark.caption.bottom() < mark.line.y1());
                QVERIFY(viewport.contains(mark.caption));
            }
            if (mark.id != "od/frontChamfer")
                continue;
            values.append(mark.text.nominal);
            labels.append(mark.caption);
            const double trueLength = mark.line.length() / frame.scale;
            QVERIFY(qAbs(trueLength - (mark.radialLength ? 1. : 2.)) < 1.e-7);
            QVERIFY(mark.radialLength ? mark.line.dx() == 0 : mark.line.dy() == 0);
            QCOMPARE(mark.extensions.size(), 2);
            QCOMPARE(mark.extensions[0].p1(), frame.origin + QPointF(0, -19) * frame.scale);
            QCOMPARE(mark.extensions[1].p1(), frame.origin + QPointF(-2, -20) * frame.scale);
        }
        values.sort();
        QCOMPARE(angleLabels, 1);
        QCOMPARE(values, (QStringList{"1", "2"}));
        QVERIFY(!labels[0].intersects(labels[1]));

        // Both legs of the oblique chamfer disappear with the parent dimension.
        auto filtered = dims;
        for (auto& d : filtered)
            d.visible = d.id == "length";
        const auto selected = SectionDimensions(filtered, QFontMetrics(QApplication::font()), true).place(frame);
        QCOMPARE(selected.size(), 1);
        QCOMPARE(selected.first().id, "length");
        filtered.first().visible = false;
        QVERIFY(SectionDimensions(filtered, QFontMetrics(QApplication::font()), true).place(frame).isEmpty());
    }

    void commonDiameterStartsAtNearestMatchingLand()
    {
        using namespace pf::ui;
        const auto folder = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        for (const auto& file : {QStringLiteral("Полый вал 118 с внутренней дугой R25.step"),
                                 QStringLiteral("Вал 118 с глухой расточкой 64 и дугой R25.step")})
        {
            auto profile = pf::profileOf(pf::importStep(folder.filePath("Модели/Расточка/" + file)));
            for (const bool flip : {false, true})
            {
                if (flip)
                    profile.reverseGeometry();
                MeasureGroups shared;
                const auto dims = profileMeasures(profile, shared);
                QCOMPARE(shared.displayed("od3", true), QString("od5"));
                QCOMPARE(shared.displayed("od7", true), QString("od5"));
                const auto outline = pf::profileOutline(profile);
                const SectionDimensions drawing(dims, QFontMetrics(QApplication::font()), true, outline.points,
                                                pf::sectionProjectionEdges(profile));
                const SectionFrame frame{1., 5., {830, 420}};
                auto marks = drawing.place(frame, nullptr, {1120, 800});
                for (const auto& key : {QStringLiteral("od5"), shared.displayed("od4", true)})
                {
                    const auto index = std::find_if(marks.cbegin(), marks.cend(), [&](const auto& m) {
                        return m.text.diameter && m.id == key;
                    });
                    QVERIFY(index != marks.cend());
                    QCOMPARE(index->extensions.size(), 2);
                    // The common Ø66 starts at the end of C1.5. Ø62 is the
                    // groove bottom 7 mm from the same end, not the far groove.
                    const double inset = key == "od5" ? 1.5 : 7.;
                    const double faceZ = flip ? 0. : -118.;
                    const double anchor = frame.origin.x() + (faceZ + (flip ? -inset : inset)) * frame.scale;
                    for (const auto& witness : index->extensions)
                    {
                        QCOMPARE(witness.x1(), anchor);
                        QVERIFY(flip ? witness.x2() > frame.origin.x() : witness.x2() < frame.origin.x() - 118 * frame.scale);
                    }
                }
                ProfileSection sheet;
                sheet.resize(1120, 800);
                sheet.showProfile(profile);
                QSignalSpy opened(&sheet, &ProfileSection::dimensionRequested);
                for (const auto& key : {QStringLiteral("od3"), QStringLiteral("od5"), QStringLiteral("od7")})
                {
                    sheet.setSelection({key}, key, true);
                    sheet.grab();
                    const auto rect = sheet.dimensionBounds(key, true);
                    QVERIFY(!rect.isEmpty());
                    QCOMPARE(rect, sheet.dimensionBounds("od5", true));
                    QTest::mouseClick(&sheet, Qt::LeftButton, Qt::NoModifier, rect.center().toPoint());
                    QCOMPARE(opened.size(), 1);
                    QCOMPARE(opened.takeFirst(), QVariantList({key, true}));
                }
                auto different = profile;
                for (auto& land : different.outer)
                    if (land.id == "od7")
                        land.diameter.lower = -.03;
                const auto separate = profileMeasures(different, shared);
                QCOMPARE(shared.displayed("od7", true), QString("od7"));
                const auto middle = std::find_if(separate.cbegin(), separate.cend(), [](const auto& d) {
                    return d.kind == SectionMeasure::OuterDiameter && d.id == "od5";
                });
                QVERIFY(middle != separate.cend());
                QCOMPARE(middle->witnessX(flip), flip ? -11. : -107.);
            }
        }
    }

    void exteriorDiameterChoosesFewestCrossingsThenNearestEnd()
    {
        pf::Parameters part;
        for (const bool obstructShortRoute : {false, true})
        {
            // The Ø40 land is 11 mm from the right and 25 mm from the left.
            // Two shoulders cross its short route when the adjacent diameters straddle Ø40.
            pf::TurningProfile profile;
            profile.outer = {{"end", {obstructShortRoute ? 34. : 52.}, {4.}}, {"collar", {50.}, {4.}},
                             {"step", {obstructShortRoute ? 30. : 48.}, {3.}}, {"target", {40.}, {10.}},
                             {"back", {70.}, {25.}}};
            profile.inner = {{"opening", {16.}, {46.}}};
            for (const bool flip : {false, true})
            {
                if (flip)
                    profile.changeFirstEnd(part);
                pf::ui::ProfileSection sheet;
                sheet.resize(650, 540);
                sheet.showProfile(profile);
                sheet.grab();
                const auto x = sheet.dimensionLine("target", true).x1();
                if (obstructShortRoute != flip)
                    QVERIFY(x < sheet.projectPoint(-profile.total(), 0).x());
                else
                    QVERIFY(x > sheet.projectPoint(0, 0).x());
            }
        }
    }

    void chamferPanelCollapsesInPlace()
    {
        pf::ui::Window window;
        QVERIFY(showActive(window));
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        QVERIFY(window.openProject(root.filePath("Модели/Наружное точение/Приводной вал 148 с двумя фасками.step")));
        QTRY_VERIFY(window.isReady());
        auto* main = window.findChild<pf::ui::ProfileView*>("profilePart");
        auto* sizes = window.findChild<QToolButton*>("section_0_0");
        QVERIFY(main && sizes && !window.findChild<QToolButton*>("section_0_1"));
        auto* edges = main->dimensionPanel();
        auto* hide = edges->findChild<QToolButton*>("hideDimensions");
        auto* show = window.findChild<QToolButton*>("showDimensions");
        auto* solid = main->findChild<QToolButton*>("profileview3D");
        auto* section = main->findChild<pf::ui::ProfileSection*>();
        auto* model = main->findChild<pf::ui::Part3D*>("profile3D");
        QVERIFY(edges && hide && show && solid && section && model);
        const auto key = pf::profileOf(window.parameters()).outer.last().id + "/backChamfer";
        main->focusSize(key, false);
        QCOMPARE(edges->editingRow(), edges->row(key));
        const auto click = [&](QToolButton* arrow) {
            QVERIFY(arrow->isVisible());
            const auto point = arrow->mapTo(&window, arrow->rect().center());
            QCOMPARE(window.childAt(point), arrow);
            QTest::mouseClick(window.windowHandle(), Qt::LeftButton, Qt::NoModifier, point);
            QApplication::processEvents();
        };
        for (const bool in3D : {false, true})
        {
            if (in3D)
                solid->click();
            QApplication::processEvents();
            QWidget* drawing = in3D ? static_cast<QWidget*>(model) : static_cast<QWidget*>(section);
            QVERIFY(drawing->isVisible() && edges->isVisible() && !show->isVisible());
            const int width = drawing->width();
            QVERIFY(edges->editor());
            auto* input = edges->editor()->nominal;
            input->setFocus();
            input->selectAll();
            QTest::keyClicks(input, in3D ? "1,5" : "1,25");
            click(hide);
            QTRY_COMPARE(pf::profileOf(window.parameters()).outer.last().backChamfer.axial, in3D ? 1.5 : 1.25);
            QVERIFY(!edges->isVisible() && !main->dimensionPanel()->isVisible());
            QVERIFY(!sizes->isChecked());
            QVERIFY(drawing->width() > width);
            QCOMPARE(show->arrowType(), Qt::RightArrow);
            screenshot(window, in3D ? "chamfers-hidden-3d" : "chamfers-hidden-2d");
            click(show);
            QVERIFY(edges->isVisible() && !show->isVisible());
            QVERIFY(sizes->isChecked());
            main->focusSize(key, false);
            QCOMPARE(edges->editingRow(), edges->row(key));
            QCOMPARE(drawing->width(), width);
        }
        click(hide);
        sizes->click();
        QVERIFY(main->dimensionPanel()->isVisible() && !show->isVisible());
        click(hide);
        main->focusSize(pf::profileOf(window.parameters()).outer.first().id, true);
        QVERIFY(sizes->isChecked() && main->dimensionPanel()->isVisible() && !show->isVisible());
    }

    void importedChamfersInPartAndCard()
    {
        pf::ui::Window window;
        QVERIFY(showActive(window));
        QVERIFY(window.openProject(QFINDTESTDATA("data/step/stepped-sleeve.step")));
        QVERIFY(!window.findChild<QToolButton*>("section_0_1"));
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        QVERIFY(window.openProject(root.filePath("Модели/Наружное точение/Приводной вал 148 с двумя фасками.step")));
        QTRY_VERIFY(window.isReady());
        auto* main = window.findChild<pf::ui::ProfileView*>("profilePart");
        QVERIFY(main);
        auto* edges = main->dimensionPanel();
        QVERIFY(edges && edges->isVisible());
        const auto original = pf::profileOf(window.parameters());
        const auto key = original.outer.last().id + "/backChamfer";
        auto* bevel = edges->row(key);
        auto* first = edges->row(original.outer.first().id + "/frontChamfer");
        QVERIFY(bevel && first);
        QCOMPARE(edges->rows().size(), 11);
        QCOMPARE(edges->rows().at(3), first);
        QCOMPARE(edges->rows().last(), bevel);
        QVERIFY(bevel->toolTip().contains("слева") && first->toolTip().contains("справа"));
        QVERIFY(bevel->dimensionValue->text().contains("45°"));
        const auto sizeCell = QRect(bevel->dimensionValue->mapTo(bevel, QPoint()), bevel->dimensionValue->size());
        const auto firstDigitX = [&] {
            const auto digits = bevel->grab(sizeCell.adjusted(0, 5, 0, -5)).toImage();
            for (int x = 0; x < digits.width(); ++x)
                for (int y = 0; y < digits.height(); ++y)
                    if (qAbs(qGray(digits.pixel(x, y)) - qGray(pf::ui::ink().rgb())) < 40)
                        return x;
            return -1;
        };
        const int beforeEdit = firstDigitX();
        QTest::mouseClick(bevel->dimensionValue, Qt::LeftButton);
        auto* sizeInput = edges->findChild<QLineEdit*>("chamferSizeInput");
        QVERIFY(sizeInput && sizeInput->isVisible());
        QCOMPARE(sizeInput->selectedText(), bevel->dimensionValue->text());
        sizeInput->deselect();
        sizeInput->setCursorPosition(sizeInput->text().size());
        const int duringEdit = firstDigitX();
        QVERIFY2(beforeEdit >= 0 && qAbs(duringEdit - beforeEdit) <= 1,
                 qPrintable(QString("First digit before %1, while editing %2").arg(beforeEdit).arg(duringEdit)));
        sizeInput->selectAll();
        QVERIFY(sizeCell.contains(QRect(sizeInput->mapTo(bevel, QPoint()), sizeInput->size())));
        QVERIFY(sizeInput->height() >= sizeInput->fontMetrics().height() + 6);
        const QString legs("1,125 x 0,875");
        QTest::keyClicks(sizeInput, legs);
        const auto end = sizeInput->inputMethodQuery(Qt::ImCursorRectangle).toRect();
        QVERIFY(sizeInput->rect().adjusted(2, 0, -2, 0).contains(end.center()));
        QVERIFY(sizeInput->cursorPositionAt(QPoint(2, sizeInput->height() / 2)) == 0);
        screenshot(*edges, "chamfer-full-input");
        QTest::keyClick(sizeInput, Qt::Key_Escape);
        QCOMPARE(bevel->dimensionValue->text(), QString("1×45°"));
        const auto editBevel = [](pf::ui::DimensionPanel* tree, pf::ui::ParameterRow* item, const QString& text) {
            if (tree->editingRow() != item)
                QTest::mouseClick(item->dimensionValue, Qt::LeftButton);
            auto* input = tree->editor() ? tree->editor()->nominal : nullptr;
            if (!input || input->objectName() != "chamferSizeInput" || !input->isVisible())
                return false;
            input->selectAll();
            QTest::keyClicks(input, text);
            QTest::keyClick(input, Qt::Key_Return);
            QApplication::processEvents();
            return true;
        };
        QVERIFY(edges->findChild<QLabel*>("chamferSizeProblem"));
        QVERIFY(editBevel(edges, bevel, "400"));
        QVERIFY(edges->findChild<QLabel*>("chamferSizeProblem")->isVisible());
        QCOMPARE(bevel->dimensionValue->text(), QString("1×45°"));
        QVERIFY(editBevel(edges, bevel, "2 x 45"));
        QTRY_COMPARE(bevel->dimensionValue->text(), QString("2×45°"));
        QVERIFY(editBevel(edges, bevel, "2x45 mm"));
        QVERIFY(edges->findChild<QLabel*>("chamferSizeProblem")->isVisible());
        QCOMPARE(bevel->dimensionValue->text(), QString("2×45°"));
        QVERIFY(editBevel(edges, bevel, "1,5"));
        QTRY_COMPARE(bevel->dimensionValue->text(), QString("1,5×45°"));
        QVERIFY(!edges->findChild<QLabel*>("chamferSizeProblem")->isVisible());
        QVERIFY(window.findChild<QToolButton*>("section_0_0")->isChecked());
        QVERIFY(edges->isVisible());
        screenshot(window, "dimensions-with-chamfers");
        QTest::mouseClick(bevel->dimensionValue, Qt::LeftButton);
        QVERIFY(edges->editor());
        auto* direct = edges->editor()->nominal;
        direct->setFocus();
        direct->selectAll();
        QTest::keyClicks(direct, "1,25");
        QTemporaryDir immediate;
        const auto snapshot = immediate.filePath("До Enter.pfpart");
        QVERIFY(immediate.isValid() && window.saveProject(snapshot));
        QCOMPARE(pf::profileOf(pf::readPartFile(snapshot).parameters).outer.last().backChamfer.axial, 1.25);
        direct->selectAll();
        QTest::keyClicks(direct, "1,5");
        QTest::keyClick(direct, Qt::Key_Tab, Qt::ShiftModifier);
        QTRY_COMPARE(pf::profileOf(window.parameters()).outer.last().backChamfer.axial, 1.5);
        QTRY_COMPARE(edges->editingRow(), edges->row(original.outer.last().id + "/length"));
        QTest::keyClick(edges->editor()->nominal, Qt::Key_Escape);
        const auto shape = pf::profileOf(window.parameters());
        const auto& land = shape.outer.first();
        main->focusSize(land.id, true);
        auto* pane = main->dimensionPanel()->editor();
        QVERIFY(pane && pane->nominal);
        QVERIFY(!window.findChild<QToolButton*>("editChamfers"));
        pane->nominal->setFocus();
        pane->nominal->selectAll();
        QTest::keyClicks(pane->nominal, QString::number(land.diameter.nominal + 1));
        QTest::keyClick(pane->nominal, Qt::Key_Return);
        QTRY_COMPARE(pf::profileOf(window.parameters()).outer.first().diameter.nominal, land.diameter.nominal + 1);
        const auto changed = pf::profileOf(window.parameters());
        QCOMPARE(changed.outer.first().frontChamfer.axial, land.frontChamfer.axial);
        QCOMPARE(changed.outer.first().frontChamfer.radial, land.frontChamfer.radial);

        window.selectDocumentationSection(0);
        auto* docs = window.findChild<pf::ui::DocumentationView*>();
        auto* open = docs->findChild<QPushButton*>("openCardDimensions");
        QVERIFY(open);
        open->click();
        auto* detached = window.findChild<QWidget*>("cardDimensionsPane");
        QVERIFY(detached);
        auto* copy = detached->findChild<pf::ui::ProfileView*>();
        QVERIFY(copy);
        copy->showDrawingSize(key, false);
        auto* detachedList = copy->dimensionPanel();
        QVERIFY(detachedList && detachedList->isVisible());
        QCOMPARE(detachedList->editingRow(), detachedList->row(key));
        QVERIFY(editBevel(detachedList, detachedList->row(key), "1,5x1"));
        QTRY_COMPARE(bevel->dimensionValue->text(), QString("1,5 × 1"));
        QCOMPARE(detachedList->row(key)->dimensionValue->text(), bevel->dimensionValue->text());
        QVERIFY(copy->dimensionPanel()->isVisible());
        open->click();

        QTemporaryDir directory;
        const auto file = directory.filePath("Вал.pfpart");
        QVERIFY(window.saveProject(file));
        QVERIFY(window.openProject(file));
        QCOMPARE(pf::profileOf(window.parameters()).outer.first().frontChamfer.axial, land.frontChamfer.axial);
        QCOMPARE(pf::profileOf(window.parameters()).outer.first().frontChamfer.radial, land.frontChamfer.radial);
        const auto persisted = pf::profileOf(window.parameters()).outer.last().backChamfer;
        QCOMPARE(persisted.axial, 1.5);
        QCOMPARE(persisted.radial, 1.);
        QTRY_VERIFY(window.isReady());
        QVERIFY(window.exportTo(directory.path()));
        window.selectPage(0);
        main->focusSize(key, false);
        QVERIFY(edges->isVisible());
        screenshot(window, "shaft-chamfers");
    }

    void standardSleevePocketDepthOutside()
    {
        pf::Parameters p;
        pf::ui::PartCanvas drawing;
        QCOMPARE(p.n("length"), 116.);
        QCOMPARE(p.n("counterboreDepth"), 28.);
        QCOMPARE(p.n("counterboreDepthUpperDeviation"), .18);
        drawing.setParameters(p);
        drawing.setShowTolerances(true);
        drawing.resize(1080, 780);
        drawing.grab();
        const auto depth = drawing.dimensionBounds("counterboreDepth");
        const auto total = drawing.dimensionBounds("length");
        QVERIFY(!depth.isEmpty() && !total.isEmpty());
        QVERIFY(depth.top() > drawing.projectPoint(0, -p.n("flangeDiameter") / 2).y());
        QVERIFY(total.top() > depth.bottom());
        screenshot(drawing, "standard-sleeve-depth-28");
    }

    void lengthCaptionPreservesHighlightedContour()
    {
        using namespace pf::ui;
        for (const auto kind : {SectionMeasure::TotalLength, SectionMeasure::BoreLength})
        {
            const QVector<SectionDimension> dimensions{
                {"body", SectionMeasure::OuterDiameter, {0, 29}, {148, 29}, 58, 0, 0, false},
                {"length", kind, {0, -29}, {148, -29}, 148, 0, 0}};
            const auto marks = SectionDimensions(dimensions, QFontMetrics(QApplication::font()), true)
                                   .place({1., 2., {40, 100}});
            QCOMPARE(marks.size(), 1);
            for (const bool selected : {false, true})
            {
                SectionLinework outline;
                auto& edge = selected ? outline.selected : outline.hovered;
                edge.moveTo(40, 158);
                edge.lineTo(336, 158);
                QImage image(380, 240, QImage::Format_RGB32);
                image.fill(paper());
                QPainter painter(&image);
                painter.setRenderHint(QPainter::Antialiasing);
                paintSectionDimensions(painter, marks, {}, outline, QLineF(20, 100, 360, 100), 2.);
                painter.end();
                // Both halves of the antialiased edge must survive above the number.
                for (int y : {157, 158})
                {
                    QVERIFY(image.pixelColor(90, y) != paper());
                    QCOMPARE(image.pixelColor(qRound(marks.first().caption.center().x()), y), image.pixelColor(90, y));
                }
            }
        }
    }

    void exteriorBoreWitnessConnectsThroughSection()
    {
        using namespace pf::ui;
        const QVector<SectionDimension> dimensions{
            {"body", SectionMeasure::OuterDiameter, {0, -30}, {45, -30}, 60, 0, 0},
            {"bore", SectionMeasure::BoreDiameter, {0, 15}, {2, 15}, 30, 0, 0},
            {"depth", SectionMeasure::BoreLength, {0, -15}, {2, -15}, 2, 0, 0}};
        const auto marks = SectionDimensions(dimensions, QFontMetrics(QApplication::font()), true).place({1., 3., {80, 120}});
        const auto depth = std::find_if(marks.cbegin(), marks.cend(), [](const auto& m) { return m.id == "depth"; });
        QVERIFY(depth != marks.cend() && depth->boreDepth);
        QVERIFY(depth->line.y1() > 210);
        QCOMPARE(depth->extensions.size(), 2);
        QPainterPath material;
        material.addRect(QRectF(80, 165, 135, 45));
        QImage image(480, 340, QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        auto highlighted = *depth;
        highlighted.text.emphasis = DimensionEmphasis::Selected;
        paintSectionDimensions(painter, {highlighted}, material, {}, QLineF(40, 120, 330, 120), 3.);
        painter.end();
        // Even a very short depth has a readable witness beneath its offset caption.
        for (const auto y : {171, 188, 203, 218})
        {
            bool visible = false;
            for (int x = 85; x <= 87; ++x)
                visible |= image.pixelColor(x, y) != Qt::white;
            QVERIFY2(visible, qPrintable(QString("Missing witness at y=%1, caption=%2..%3, arrow y=%4")
                .arg(y).arg(depth->caption.top()).arg(depth->caption.bottom()).arg(depth->line.y1())));
        }
    }

    void boringBarDimensionsSelectTheirOwnFields()
    {
        using Sketch = pf::ui::ToolSketch;
        pf::ui::Window w;
        QVERIFY(showActive(w));
        w.selectMachiningSection(2);
        // Let the tool panel settle before scrolling to its sketch and back to the selector.
        QApplication::processEvents();
        auto* sketch = static_cast<Sketch*>(w.process->findChild<QWidget*>("legacyBoringSketch"));
        QVERIFY(sketch);
        auto* card = sketch->parentWidget();
        QVERIFY(card->toolTip().contains("Ø44 мм"));
        for (auto* label : card->findChildren<QLabel*>())
            QVERIFY(!label->text().contains("Вылет до"));
        auto* tools = w.process->findChild<pf::ui::ChoiceList*>("boringTools");
        QVERIFY(tools);
        auto* area = w.process->findChild<QStackedWidget*>("processParameters");
        QVERIFY(area);
        auto* scroll = qobject_cast<QScrollArea*>(area->currentWidget());
        QVERIFY(scroll);
        const auto check = [&](Sketch::Measure m, const QString& key)
        {
            scroll->ensureWidgetVisible(sketch);
            sketch->grab();
            const auto label = sketch->labelRect(m);
            QVERIFY(!label.isEmpty() && QRectF(sketch->rect()).contains(label));
            const auto* editor = w.process->findChild<pf::ui::NumericEdit*>("parameter_" + key);
            QVERIFY(editor && editor->isVisible());
            QTest::mouseClick(sketch, Qt::LeftButton, Qt::NoModifier, label.center().toPoint());
            QTRY_VERIFY2(editor->hasFocus(), qPrintable(key));
            QVERIFY(editor->hasSelectedText());
        };
        check(Sketch::Overhang, "boringOverhang");
        check(Sketch::Grip, "boringClamp");
        QVERIFY(sketch->labelRect(Sketch::Reach).isEmpty());
        chooseFromList(tools, tools->findData("custom"));
        check(Sketch::Length, "customBoringLength");
        check(Sketch::Diameter, "customBoringDiameter");
        check(Sketch::Offset, "customBoringOffset");
        check(Sketch::Opening, "customBoringMinBore");
        check(Sketch::Overhang, "boringOverhang");
        check(Sketch::Grip, "boringClamp");
        scroll->ensureWidgetVisible(sketch);
        screenshot(*sketch, "tool-mounting");
    }
    void grooveDepthStartsAtActualShoulder()
    {
        QWidget host;
        auto* layout = new QVBoxLayout(&host);
        auto* depth = new QDoubleSpinBox(&host);
        auto* width = new QDoubleSpinBox(&host);
        auto* sketch = new pf::ui::ToolSketch(&host);
        sketch->setFixedSize(300, 172);
        layout->addWidget(depth);
        layout->addWidget(width);
        layout->addWidget(sketch);
        pf::ProfileTool tool;
        tool.id = "groove";
        tool.reach = 12;
        tool.grooveWidth = 3;
        tool.noseRadius = .1;
        sketch->setTool(tool);
        sketch->watchField(depth, pf::ui::ToolSketch::Reach);
        sketch->watchField(width, pf::ui::ToolSketch::Width);
        host.show();
        host.activateWindow();
        QTRY_VERIFY(host.isActiveWindow());
        width->setFocus();
        const auto inactive = sketch->grab().toImage();
        auto* edit = depth->findChild<QLineEdit*>();
        QVERIFY(edit);
        QTest::mouseClick(edit, Qt::LeftButton);
        QTRY_VERIFY(depth->hasFocus() || edit->hasFocus());
        const auto active = sketch->grab().toImage();
        const auto point = [&](double x, double y)
        {
            return (QPointF(x + 4, y + 13) * active.devicePixelRatio()).toPoint();
        };
        const auto differsNear = [&](double x, double y)
        {
            const auto center = point(x, y);
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    if (active.pixel(center + QPoint(dx, dy)) != inactive.pixel(center + QPoint(dx, dy)))
                        return true;
            return false;
        };
        // Radial depth spans the stock face and groove bottom. Its extension changes
        // emphasis while the edge of the insert itself stays visible.
        QVERIFY(differsNear(247, 80));
        QVERIFY(differsNear(226, 44.5));
        QVERIFY(differsNear(226, 96));
        QVERIFY(!differsNear(146, 96));
        const auto select = [&](pf::ui::ToolSketch::Measure measure, QDoubleSpinBox* field)
        {
            const auto label = sketch->labelRect(measure);
            QVERIFY(!label.isEmpty() && QRectF(sketch->rect()).contains(label));
            QTest::mouseClick(sketch, Qt::LeftButton, Qt::NoModifier, label.center().toPoint());
            QTRY_VERIFY(field->hasFocus());
            QVERIFY(field->findChild<QLineEdit*>()->hasSelectedText());
        };
        select(pf::ui::ToolSketch::Width, width);
        select(pf::ui::ToolSketch::Reach, depth);
        auto* radius = new QDoubleSpinBox(&host);
        layout->addWidget(radius);
        sketch->watchField(radius, pf::ui::ToolSketch::Nose);
        QTRY_VERIFY(radius->isVisible());
        select(pf::ui::ToolSketch::Nose, radius);
        tool.internal = true;
        tool.minBore = 24.;
        tool.grooveWidth = 0;
        sketch->setTool(tool);
        sketch->watchField(width, pf::ui::ToolSketch::Opening);
        sketch->grab();
        QVERIFY(sketch->labelRect(pf::ui::ToolSketch::Width).isEmpty());
        select(pf::ui::ToolSketch::Opening, width);
        select(pf::ui::ToolSketch::Nose, radius);
        select(pf::ui::ToolSketch::Reach, depth);

        // At this size the drill spans x=82..232, but the stock face is at x=172.
        // The depth label must be centered between the face and the tip.
        tool.id = "drill";
        tool.internal = false;
        tool.minBore = 0.;
        tool.reach = 100.;
        tool.drill = pf::ProfileTool::DrillPoint{32., 118.};
        sketch->setTool(tool);
        width->setFocus();
        sketch->grab();
        const auto measured = sketch->labelRect(pf::ui::ToolSketch::Reach);
        QVERIFY(std::abs(measured.center().x() - (4. + (82. + 172.) / 2.)) < 1.);
        select(pf::ui::ToolSketch::Reach, depth);
    }

    void sectionFillAndDiameterLabels_data()
    {
        QTest::addColumn<bool>("hollow");
        QTest::newRow("drum") << false;
        QTest::newRow("adapter") << true;
    }
    void sectionFillAndDiameterLabels()
    {
        QFETCH(bool, hollow);
        pf::TurningProfile profile;
        if (hollow)
        {
            profile.outer = {{"od1", {82.}, {26.}}, {"od2", {94.}, {13.}}, {"od3", {78.}, {23.}}, {"od4", {66.}, {20.}}};
            profile.inner = {{"id1", {66.}, {16.}}, {"id2", {52.}, {46.}}, {"id3", {42.}, {20.}}};
        }
        else
            profile.outer = {{"od1", {54.}, {27.}}, {"od2", {70.}, {16.}}, {"od3", {60.}, {6.}},
                             {"od4", {70.}, {17.}}, {"od5", {60.}, {29.}}};
        const auto sample = qEnvironmentVariable(hollow ? "PARAMFORGE_CARD_SAMPLE" : "PARAMFORGE_DRUM_SAMPLE");
        if (!sample.isEmpty())
            profile = pf::profileOf(pf::readPartFile(sample).parameters);
        pf::ui::ProfileSection sheet;
        sheet.resize(hollow ? 1128 : 872, 820);
        sheet.showProfile(profile);
        sheet.show();
        QApplication::processEvents();
        const auto image = sheet.grab().toImage().convertToFormat(QImage::Format_RGB32);
        const double dpr = image.devicePixelRatio();
        if (!output.isEmpty())
            QVERIFY(image.save(QDir(output).filePath(hollow ? "adapter-section.png" : "drum-section.png")));

        // Sample material near the first face, including on saved parts with different bore sizes.
        const auto background = image.pixelColor(0, 0);
        const auto& outer = profile.outer.first();
        const double innerDiameter = profile.inner.isEmpty() ? 0. : profile.inner.first().diameter.nominal;
        const double commonLength = profile.inner.isEmpty() ? outer.length.nominal
            : std::min(outer.length.nominal, profile.inner.first().length.nominal);
        for (const int sign : {-1, 1})
        {
            const double r = sign * (outer.diameter.nominal + innerDiameter) / 4.;
            const auto a = sheet.projectPoint(-commonLength * .7, r) * dpr;
            const auto b = sheet.projectPoint(-commonLength * .05, r) * dpr;
            QVERIFY(image.rect().contains(a.toPoint()) && image.rect().contains(b.toPoint()));
            int runs = 0;
            bool previous = false;
            for (int x = qRound(std::min(a.x(), b.x())); x <= qRound(std::max(a.x(), b.x())); ++x)
            {
                const bool ink = std::abs(qGray(image.pixel(x, qRound(a.y()))) - qGray(background.rgb())) > 10;
                runs += ink && !previous;
                previous = ink;
            }
            QVERIFY2(runs >= 2, "The end of the section should contain diagonal hatch strokes on both halves.");
        }

        // The overall length extension must reach its arrow even below and to the right of the part.
        const auto overall = sheet.dimensionLine("total", false);
        const auto right = (overall.x1() > overall.x2() ? overall.p1() : overall.p2()) * dpr;
        for (int step = 4; step <= 12; ++step)
        {
            bool visible = false;
            for (int dx = -1; dx <= 1; ++dx)
                visible |= std::abs(qGray(image.pixel(qRound(right.x()) + dx, qRound(right.y() - step * dpr))) -
                                    qGray(background.rgb())) > 18;
            QVERIFY2(visible, "The extension line stops before the overall length arrow.");
        }
        for (const auto* chain : {&profile.outer, &profile.inner})
            for (const auto& land : *chain)
            {
                const auto number = sheet.dimensionBounds(land.id, true);
                const auto arrows = sheet.dimensionLine(land.id, true);
                QVERIFY(!number.isEmpty() && !arrows.isNull());
                QCOMPARE(number.center().y(), arrows.center().y());
                const auto face = sheet.projectPoint(0, 0).x();
                const auto back = sheet.projectPoint(-profile.total(), 0).x();
                const int towardPart = arrows.x1() < std::min(face, back) ? 1 :
                                       arrows.x1() > std::max(face, back) ? -1 : 0;
                if (towardPart)
                    for (auto tip : {arrows.p1(), arrows.p2()})
                    {
                        const auto probe = (tip + QPointF(towardPart * 6, 0)) * dpr;
                        bool reached = false;
                        for (int dy = -1; dy <= 1; ++dy)
                            reached |= std::abs(qGray(image.pixel(qRound(probe.x()), qRound(probe.y()) + dy)) -
                                                qGray(background.rgb())) > 18;
                        QVERIFY2(reached, "The diameter extension must reach the arrow at each end.");
                    }
            }
    }
    void adapterDrawingComparison()
    {
        const auto sample = qEnvironmentVariable("PARAMFORGE_CARD_SAMPLE");
        pf::Parameters parameters;
        if (sample.isEmpty())
        {
            const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
            const auto path = root.filePath(QStringLiteral("tests/fixtures/turning/Фланцевый переходник 94×82.step"));
            QVERIFY(QFileInfo::exists(path));
            parameters = pf::importStep(path);
        }
        else
            parameters = pf::readPartFile(sample).parameters;
        auto model = pf::profileOf(parameters);
        QCOMPARE(model.outer.size(), 4);
        QCOMPARE(model.inner.size(), 3);
        model.inner[0].length.nominal = 18;
        model.inner[2].diameter.nominal = 56.001;
        model.resolveSizes();
        if (sample.isEmpty())
        {
            QCOMPARE(model.total(), 82.);
            QCOMPARE(model.inner[1].diameter.nominal, 52.);
            QVERIFY(model.derivedBoreLength(model.inner[1].id));
            QCOMPARE(model.inner[1].length.nominal, model.total() - 18. - model.inner.last().length.nominal);
        }
        pf::ui::ProfileSection sheet;
        sheet.resize(1120, 780);
        sheet.showProfile(model);
        sheet.setShowTolerances(false);
        sheet.move(QGuiApplication::primaryScreen()->availableGeometry().center() - sheet.rect().center());
        sheet.show();
        QVERIFY(QTest::qWaitForWindowExposed(&sheet));
        screenshot(sheet, "adapter");
        const auto innerLine = sheet.dimensionLine(model.inner[0].id, false);
        QVERIFY(!innerLine.isNull());
        const auto firstBore = model.inner.first();
        QVERIFY(innerLine.y1() > sheet.projectPoint(0, -model.largestOuterLimit() / 2).y());
        QCOMPARE(innerLine.x1(), sheet.projectPoint(0, 0).x());
        QCOMPARE(innerLine.x2(), sheet.projectPoint(-firstBore.length.nominal, 0).x());
        for (const auto* chain : {&model.outer, &model.inner})
            for (const auto& land : *chain)
            {
                const auto line = sheet.dimensionLine(land.id, true);
                const auto r = land.diameter.nominal / 2;
                QCOMPARE(line.x1(), line.x2());
                QCOMPARE(line.y1(), sheet.projectPoint(0, r).y());
                QCOMPARE(line.y2(), sheet.projectPoint(0, -r).y());
            }
        QVector<QPair<QLineF, QRectF>> marks;
        for (const auto* chain : {&model.outer, &model.inner})
            for (const auto& land : *chain)
                for (const bool diameter : {false, true})
                    if (diameter || !model.derivedBoreLength(land.id))
                        marks.append({sheet.dimensionLine(land.id, diameter), sheet.dimensionBounds(land.id, diameter)});
        marks.append({sheet.dimensionLine("total", false), sheet.dimensionBounds("total", false)});
        for (qsizetype i = 0; i < marks.size(); ++i)
        {
            const auto& [line, box] = marks[i];
            QPainterPath stroke;
            stroke.moveTo(line.p1());
            stroke.lineTo(line.p2());
            const auto band = QPainterPathStroker().createStroke(stroke);
            for (qsizetype j = 0; j < marks.size(); ++j)
                if (j != i)
                {
                    const auto& [other, text] = marks[j];
                    QVERIFY(!text.intersects(box) && !band.intersects(text));
                    QPointF cross;
                    if (line.intersects(other, &cross) == QLineF::BoundedIntersection)
                        QVERIFY(QLineF(cross, line.p1()).length() < 1 || QLineF(cross, line.p2()).length() < 1);
                }
        }
        const QPoint onArrow = (innerLine.p1() + (innerLine.p2() - innerLine.p1()) * .06).toPoint();
        QTest::mouseMove(sheet.windowHandle(), onArrow);
        QTRY_VERIFY(markedPixelsIn(sheet.grab().toImage(), sheet.dimensionBounds(model.inner[0].id, false)) > 0);
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(&sheet, &leave);
        QCOMPARE(markedPixelsIn(sheet.grab().toImage(), sheet.dimensionBounds(model.inner[0].id, false)), 0);
    }
    void dimensionsOfNewStepModel()
    {
        QTemporaryDir temp;
        pf::Parameters parameters;
        pf::TurningProfile seed;
        seed.outer = {{"a", {48.}, {17.}}, {"b", {64.}, {3.5}}, {"c", {42.}, {26.}},
                      {"d", {64.}, {5.5}}, {"e", {50.}, {28.}}};
        seed.inner = {{"f", {36.}, {15.}}, {"g", {18.}, {55.}}, {"h", {30.}, {10.}}};
        parameters.set("turning", seed.json());
        const auto path = temp.filePath("test-geometry.step");
        pf::exportStep(parameters, path);
        const auto imported = pf::profileOf(pf::importStep(path));
        QCOMPARE(imported.outer.size(), seed.outer.size());
        QCOMPARE(imported.inner.size(), seed.inner.size());
        pf::ui::ProfileSection sheet;
        for (const auto size : {QSize(1120, 780), QSize(457, 430)})
            for (bool left : {false, true})
            {
                auto profile = imported;
                profile.firstEndLeft = left;
                sheet.resize(size);
                sheet.showProfile(profile);
                const auto image = sheet.grab();
                if (!left && !output.isEmpty())
                    QVERIFY(image.save(QDir(output).filePath(QString("new-step-%1.png").arg(size.width()))));
                QVector<QRectF> occupied;
                QSignalSpy picked(&sheet, &pf::ui::ProfileSection::dimensionRequested);
                for (const auto* chain : {&profile.outer, &profile.inner})
                {
                    double z = 0;
                    for (const auto& land : *chain)
                    {
                        const double end = z - land.length.nominal;
                        for (bool diameter : {true, false})
                        {
                            if (!diameter && profile.derivedBoreLength(land.id))
                                continue;
                            const auto line = sheet.dimensionLine(land.id, diameter);
                            const auto box = sheet.dimensionBounds(land.id, diameter);
                            const double r = land.diameter.nominal / 2;
                            if (diameter)
                            {
                                QCOMPARE(line.x1(), line.x2());
                                QCOMPARE(line.y1(), sheet.projectPoint(z, r).y());
                                QCOMPARE(line.y2(), sheet.projectPoint(z, -r).y());
                            }
                            else
                            {
                                QCOMPARE(line.y1(), line.y2());
                                QCOMPARE(line.x1(), sheet.projectPoint(z, 0).x());
                                QCOMPARE(line.x2(), sheet.projectPoint(end, 0).x());
                            }
                            QVERIFY(!box.isEmpty() && QRectF(sheet.rect()).contains(box));
                            for (const auto& other : occupied)
                                QVERIFY2(!other.intersects(box), qPrintable(land.id));
                            occupied.append(box);
                            QTest::mouseClick(&sheet, Qt::LeftButton, Qt::NoModifier, box.center().toPoint());
                            QCOMPARE(picked.count(), 1);
                            QCOMPARE(picked.takeFirst(), QVariantList({land.id, diameter}));
                        }
                        z = end;
                    }
                }
            }
    }

    void derivedBoreLengthFromList()
    {
        pf::Parameters params;
        const auto sample = qEnvironmentVariable("PARAMFORGE_CARD_SAMPLE");
        if (!sample.isEmpty())
            params = pf::readPartFile(sample).parameters;
        else
        {
            pf::TurningProfile adapter;
            adapter.outer = {
                {"od1", {82.}, {26.}}, {"od2", {94.}, {13.}}, {"od3", {78.}, {23.}}, {"od4", {68.}, {20.}}};
            adapter.inner = {{"id1", {66.}, {16.}}, {"id2", {52.}, {46.}}, {"id3", {58.}, {20.}}};
            params.set("autoStock", true);
            pf::proposeRoute(adapter, params);
            params.set("turning", adapter.json());
        }
        auto model = pf::profileOf(params);
        QCOMPARE(model.total(), 82.);
        const auto dependent = model.inner.last().id, other = model.inner[1].id;
        for (const bool flip : {false, true})
        {
            if (flip)
                model.changeFirstEnd(params);
            params.set("turning", model.json());
            pf::ui::Window w;
            QVERIFY(showActive(w, false));
            w.setParameters(params, false);
            w.selectPage(0);
            auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
            auto* panel = part->dimensionPanel();
            part->showDrawingSize("total", false);
            QCOMPARE(panel->editingRow()->key, QString("total"));
            auto* row = panel->row(dependent + "/length");
            QVERIFY(row && row->isEnabled());
            panel->focusRow(row);
            QTest::mouseClick(row->dimensionValue, Qt::LeftButton);
            QCOMPARE(panel->editingRow(), row);
            auto* target = panel->findChild<QLineEdit*>("newTotalLength");
            auto* adjust = panel->window()->findChild<QComboBox*>("lengthLand");
            auto* apply = panel->window()->findChild<QPushButton*>("applyTotalLength");
            QCOMPARE(target->text(), QString("20"));
            adjust->setCurrentIndex(adjust->findData(other));
            target->setText("21");
            QVERIFY(apply->isEnabled());
            QCOMPARE(pf::profileOf(w.parameters()).land(dependent)->length.nominal, 20.);
            if (!flip) screenshot(w, "derived-bore-length-preview");
            apply->click();
            const auto updated = pf::profileOf(w.parameters());
            QCOMPARE(updated.land(dependent)->length.nominal, 21.);
            QCOMPARE(updated.land(other)->length.nominal, 45.);
            QCOMPARE(updated.total(), 82.);
        }
    }

    void canvasOptionIndicators()
    {
        const auto saved = QSettings().value("appearance/theme", "system").toString();
        const auto restore = qScopeGuard([&] { pf::ui::applyTheme(saved); });
        pf::ui::Window w;
        QVERIFY(showActive(w));
        for (const auto theme : {"light", "dark"})
        {
            pf::ui::applyTheme(theme);
            w.selectPage(1);
            for (const auto& name : {"showRapids", "showAllTransitions"})
            {
                const auto key = QString::fromLatin1(name);
                auto* control = w.findChild<QToolButton*>(key);
                QVERIFY(control && control->isVisible());
                for (bool state : {false, true})
                {
                    control->setChecked(!state);
                    QTest::mouseClick(control, Qt::LeftButton, Qt::NoModifier, QPoint(2, control->height() / 2));
                    QCOMPARE(control->isChecked(), state);
                    const auto img = control->grab().toImage();
                    int pixels = 0;
                    for (int x = 0; x < img.width(); ++x)
                        pixels += img.pixelColor(x, 1) == pf::ui::accentColor();
                    QCOMPARE(pixels, state ? img.width() : 0);
                    QVERIFY(control->text().isEmpty() && !control->icon().isNull());
                    QVERIFY(!control->accessibleName().isEmpty());
                    QCOMPARE(control->toolTip(), control->accessibleName());
                    QVERIFY(control->width() >= 20 && control->width() <= pf::ui::SidebarControlSize);
                }
                if (key == "showRapids")
                {
                    const auto icon = control->icon().pixmap(QSize(16, 16), 2.).toImage();
                    QVERIFY(!icon.isNull());
                    QCOMPARE(icon.pixelColor(icon.width() / 4, icon.height() / 2), pf::ui::rapidColor());
                    QCOMPARE(icon.pixelColor(icon.width() / 2, icon.height() / 2).alpha(), 0);
                }
            }
        }
    }

    void dimensionSelectionAndDisclosures()
    {
        const auto previous = QSettings().value("appearance/theme", "system").toString();
        const auto restore = qScopeGuard([&] { pf::ui::applyTheme(previous); });
        pf::ui::Window w;
        QVERIFY(showActive(w));
        const auto sample = qEnvironmentVariable("PARAMFORGE_CARD_SAMPLE");
        QVERIFY(w.openProject(sample.isEmpty() ? QFINDTESTDATA("data/step/flanged-shaft.step") : sample));
        auto* view = w.findChild<pf::ui::ProfileView*>("profilePart");
        auto* panel = view->dimensionPanel();
        const auto profile = pf::profileOf(w.parameters());
        auto* row = panel->row(profile.outer.at(std::min(qsizetype(2), profile.outer.size() - 1)).id + "/diameter");
        auto* nav = w.findChild<QWidget*>("navigationSidebar")->findChild<QScrollArea*>();
        QVERIFY(row && nav);
        for (const auto theme : {"dark", "light"})
        {
            pf::ui::applyTheme(theme);
            w.resize(w.minimumSize());
            w.selectPage(0);
            view->showDrawingSize(profile.outer.first().id, true);
            panel->focusRow(row);
            QTest::mouseClick(row->dimensionValue, Qt::LeftButton);
            QCOMPARE(panel->editingRow(), row);
            auto* marker = panel->findChild<QWidget*>("dimensionSelectionMarker");
            QVERIFY(marker && marker->isVisible());
            QCOMPARE(marker->grab().toImage().pixelColor(1, marker->height() / 2), pf::ui::accentColor());
            QCOMPARE(marker->geometry().left(), pf::ui::StateStripeGap);
            const auto rowCenter = row->mapTo(marker->parentWidget(), row->rect().center()).y();
            QVERIFY(marker->geometry().top() <= rowCenter && rowCenter <= marker->geometry().bottom());
            // Moving from the value button to the name and scrolling with a stationary mouse
            // must leave exactly one hover target in this list.
            auto* scroll = row->parentWidget()->parentWidget();
            auto pointAt = [&](QPoint point) {
                QTest::mouseMove(w.windowHandle(), scroll->mapTo(&w, point));
                QApplication::processEvents();
                QWidget* at = scroll->childAt(point);
                while (at && !qobject_cast<pf::ui::ParameterRow*>(at))
                    at = at->parentWidget();
                for (auto* candidate : panel->rows())
                    QCOMPARE(candidate->property("dimensionHover").toBool(), candidate == at);
            };
            const QPoint anchor(8, scroll->height() / 2);
            pointAt(anchor);
            pointAt(QPoint(scroll->width() - 12, anchor.y()));
            auto* listArea = panel->findChild<QScrollArea*>();
            auto* bar = listArea->verticalScrollBar();
            const int oldScroll = bar->value();
            bar->setValue(std::min(oldScroll + 23, bar->maximum()));
            pointAt(QPoint(scroll->width() - 12, anchor.y()));
            bar->setValue(oldScroll);
            qInfo("Rendered selection at DPR %.2f", panel->devicePixelRatioF());
            const auto selectedPixels = panel->findChild<QWidget*>("partParameters")->grab().toImage();
            const int markerY = qRound(rowCenter * selectedPixels.devicePixelRatio());
            const int start = qRound(pf::ui::StateStripeGap * selectedPixels.devicePixelRatio());
            for (int x = start; x < start + 3; ++x)
                QCOMPARE(selectedPixels.pixelColor(x, markerY), pf::ui::accentColor());
            QVERIFY(selectedPixels.pixelColor(start - 1, markerY) != pf::ui::accentColor());
            QVERIFY(selectedPixels.pixelColor(start + 3, markerY) != pf::ui::accentColor());
            chooseStandard(panel->editor(), "h8");
            QTRY_VERIFY(w.isReady());
            showGrades(panel->editor());
            auto* grades = panel->editor()->standards;
            const QRect grade = grades->visualItemRect(grades->currentItem());
            const auto image = grades->viewport()->grab().toImage();
            const auto gradePixel = grade.topLeft() + QPoint(1, 1);
            QVERIFY(image.pixelColor(gradePixel * image.devicePixelRatio()) != pf::ui::selection());
            QVERIFY(w.pageButtons[2]->isVisible());
            QTRY_VERIFY(!nav->verticalScrollBar()->isVisible() && nav->verticalScrollBar()->maximum() == 0);
            auto* flat = view->findChild<QToolButton*>("profileview2D");
            auto* solid = view->findChild<QToolButton*>("profileview3D");
            const auto line = [](QWidget* button) {
                const auto image = button->grab().toImage();
                return image.pixelColor(image.width() / 2, 0);
            };
            QCOMPARE(flat->geometry().right() + 1, solid->geometry().left());
            for (auto* mode : {solid, flat})
            {
                QTest::mouseClick(mode, Qt::LeftButton);
                QCOMPARE(line(mode), pf::ui::accentColor());
                QCOMPARE(line(mode == solid ? flat : solid), pf::ui::inactiveStripeColor());
            }
            screenshot(w, QString("dimensions-compact-") + theme);
            w.resize(1260, 800);
            QApplication::processEvents();
            screenshot(w, QString("dimensions-") + theme);
            w.selectMachiningSection(3);
            auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
            pf::ui::ChoiceList* choice = nullptr;
            for (auto* candidate : tech->findChildren<pf::ui::ChoiceList*>())
                if (candidate->isVisible() && candidate->isEnabled() && candidate->count() > 0)
                {
                    choice = candidate;
                    break;
                }
            QVERIFY(choice);
            auto arrowImage = [&]
            {
                return choice->grab(QRect(choice->width() - 22, choice->height() / 2 - 5, 20, 10)).toImage();
            };
            const auto closed = arrowImage();
            QTest::mouseClick(choice, Qt::LeftButton);
            QTRY_VERIFY(choice->popupWidget()->isVisible());
            QTRY_VERIFY(arrowImage() != closed);
            screenshot(w, QString("transition-list-open-") + theme);
            QTest::keyClick(choice->popupWidget(), Qt::Key_Escape);
            QTRY_VERIFY(!choice->popupWidget()->isVisible());
            QTRY_COMPARE(arrowImage(), closed);
        }
    }

    void cardPreviewMatchesProgram()
    {
        pf::ui::Window w;
        w.resize(1110, 715);
        QVERIFY(showActive(w));
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        w.setParameters(pf::importStep(root.filePath("Модели/Втулка с расточкой 28 мм.step")), false);
        QTRY_VERIFY(w.isReady());
        w.selectDocumentationSection(1);
        auto* docs = w.findChild<pf::ui::DocumentationView*>();
        auto* rows = docs->findChild<QTableWidget*>("cardRows");
        auto* open = docs->findChild<QPushButton*>("openCardDimensions");
        auto* show = docs->findChild<QPushButton*>("showCardFrames");
        auto* frames = docs->findChild<QPlainTextEdit*>("cardFrames");
        QVERIFY(rows && open && show && frames);
        const auto fullWidth = rows->width();
        open->click();
        QTRY_VERIFY(rows->width() < fullWidth);
        auto* drawing = docs->findChild<QWidget*>("cardDimensionsPane");
        QVERIFY(drawing && drawing->isVisible() && !drawing->isWindow());
        QVERIFY(rows->mapTo(docs, rows->rect().topRight()).x() < drawing->mapTo(docs, QPoint()).x());
        bool several = false;
        for (const auto& program : w.currentProject()->programs)
            for (const auto& step : program.transitions)
            {
                const auto labels = rows->findItems(step.id + " ", Qt::MatchStartsWith);
                QCOMPARE(labels.size(), 1);
                const auto* label = labels.first();
                QVERIFY(label->toolTip().contains("Операция " + program.setupId + " · переход "));
                const auto extra = label->data(Qt::AccessibleDescriptionRole).toString();
                if (step.passCount() > 1)
                {
                    several = true;
                    QVERIFY(extra.contains("Проходов — " + QString::number(step.passCount())));
                }
                else
                    QVERIFY(!extra.contains("Проходов"));
            }
        QVERIFY(several);
        QSignalSpy selection(docs, &pf::ui::DocumentationView::surfacesChanged);
        for (const auto& program : w.currentProject()->programs)
        {
            const auto& step = program.transitions.back();
            int row = 0;
            while (row < rows->rowCount() && !rows->item(row, 0)->text().startsWith(step.id + " "))
                ++row;
            QVERIFY(row < rows->rowCount());
            rows->setCurrentCell(row, 0);
            QVERIFY(!selection.isEmpty() && selection.last().first().toStringList().contains(step.surface));
            QVERIFY(show->isVisible() && show->text().contains(program.setupId));
            if (!frames->isVisible())
                show->click();
            QStringList expected;
            const auto lines = program.text.split('\n');
            for (const auto& move : program.verification.moves)
                if (step.blocks.contains(move.line))
                    expected << lines.at(move.physicalLine - 1).trimmed();
            QVERIFY(!expected.isEmpty() && frames->isVisible());
            QCOMPARE(frames->toPlainText(), expected.join('\n'));
        }
        w.selectDocumentationSection(0);
        rows->setCurrentCell(0, 0);
        QVERIFY(!show->isVisible() && !frames->isVisible() && frames->toPlainText().isEmpty());
        QVERIFY(selection.last().first().toStringList().isEmpty());
        rows->setCurrentCell(1, 0);
        QVERIFY(selection.last().first().toStringList().size() > 1);
        QCOMPARE(frames->toPlainText().trimmed(), w.currentProject()->programs.front().text.trimmed().replace("\r\n", "\n"));
        open->click();
        QTRY_COMPARE(rows->width(), fullWidth);
    }

    void cardDimensionsWindowLifecycle()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        const auto sample = qEnvironmentVariable("PARAMFORGE_CARD_SAMPLE");
        QVERIFY(w.openProject(sample.isEmpty() ? QFINDTESTDATA("data/step/flanged-shaft.step") : sample));
        QTRY_VERIFY(w.isReady());
        auto* main = w.findChild<pf::ui::ProfileView*>("profilePart");
        auto* owner = main->parentWidget();
        auto* panelOwner = main->dimensionPanel()->parentWidget();
        auto* docs = w.findChild<pf::ui::DocumentationView*>();
        auto* button = docs->findChild<QPushButton*>("openCardDimensions");
        const auto line = [](QPushButton* b)
        {
            const auto image = b->grab().toImage();
            return image.pixelColor(image.width()/2, 0);
        };
        for (int card : {0, 1})
        {
            w.selectDocumentationSection(card);
            for (bool byLink : {false, true})
            {
                QVERIFY(!button->isChecked());
                QVERIFY(line(button) != pf::ui::inactiveStripeColor() && line(button) != pf::ui::accentColor());
                auto* rows = docs->findChild<QTableWidget*>("cardRows");
                QString missingSize;
                auto clickSize = [&]
                {
                    const QString key = "geometry.length";
                    for (int i = 0; i < rows->rowCount(); ++i)
                    {
                        if (!rows->item(i, 1)->data(Qt::UserRole + 1).toString().contains("href=\"" + key + "\""))
                            continue;
                        rows->scrollToItem(rows->item(i, 1));
                        QApplication::processEvents();
                        const auto pos = cardLinkPoint(rows, i, key);
                        if (!rows->viewport()->rect().contains(pos))
                        {
                            missingSize = QString("Карта %1, строка %2: ссылка (%3, %4), видимая высота %5")
                                .arg(card).arg(i).arg(pos.x()).arg(pos.y()).arg(rows->viewport()->height());
                            return false;
                        }
                        QTest::mouseClick(rows->viewport(), Qt::LeftButton, {}, pos);
                        return true;
                    }
                    missingSize = QString("Карта %1: среди %2 строк нет ссылки %3, проект готов: %4")
                        .arg(card).arg(rows->rowCount()).arg(key).arg(w.isReady());
                    return false;
                };
                if (byLink)
                {
                    QVERIFY2(clickSize(), qPrintable(missingSize));
                    QTRY_VERIFY(w.findChild<QWidget*>("cardDimensionsPane"));
                }
                else
                    QTest::mouseClick(button, Qt::LeftButton);
                auto* dialog = w.findChild<QWidget*>("cardDimensionsPane");
                QVERIFY(dialog && dialog->isVisible() && dialog->window() == &w);
                QCOMPARE(line(button), pf::ui::accentColor());
                auto* copy = dialog->findChild<pf::ui::ProfileView*>("cardProfile");
            auto* toggleSizes = dialog->findChild<QToolButton*>("cardDimensionsTab");
            QVERIFY(toggleSizes && toggleSizes->width() > toggleSizes->height());
            QCOMPARE(toggleSizes->isChecked(), copy->dimensionPanel()->isVisible());
            const bool wasOpen = toggleSizes->isChecked();
                    QCoreApplication::processEvents();
                    const auto tabPosition = toggleSizes->mapTo(&w, QPoint());
                    QTest::mouseClick(toggleSizes, Qt::LeftButton);
                    QCoreApplication::processEvents();
                    QCOMPARE(toggleSizes->mapTo(&w, QPoint()), tabPosition);
            QCOMPARE(copy->dimensionPanel()->isVisible(), !wasOpen);
            QCOMPARE(toggleSizes->isChecked(), !wasOpen);
                    QTest::mouseClick(toggleSizes, Qt::LeftButton);
                    QCoreApplication::processEvents();
                    QCOMPARE(toggleSizes->mapTo(&w, QPoint()), tabPosition);
            QCOMPARE(copy->dimensionPanel()->isVisible(), wasOpen);
                QVERIFY(copy && copy != main);
                QCOMPARE(owner, main->parentWidget());
                QCOMPARE(panelOwner, main->dimensionPanel()->parentWidget());
                auto* flat = copy->findChild<QToolButton*>("profileview2D");
                auto* solid = copy->findChild<QToolButton*>("profileview3D");
                auto* model = copy->findChild<pf::ui::Part3D*>();
                QVERIFY(flat && solid && model);
                QTest::mouseClick(solid, Qt::LeftButton);
                QTRY_VERIFY(model->isValid() && model->isVisible());
                QVERIFY(!model->grabFramebuffer().isNull());
                QTest::mouseClick(flat, Qt::LeftButton);
                QVERIFY(!model->isVisible());
                QVERIFY2(clickSize(), qPrintable(missingSize));
                QTRY_VERIFY(copy->dimensionPanel()->editingRow());
                QCOMPARE(w.findChild<QWidget*>("cardDimensionsPane"), dialog);
                QCOMPARE(copy->dimensionPanel()->editingRow()->key, QString("total"));
                if (card == 0 && byLink)
                {
                    const auto profile = pf::profileOf(w.parameters());
                    const auto& land = profile.outer.first();
                    copy->showDrawingSize(land.id, false);
                    auto* nominal = copy->dimensionPanel()->editor()->nominal;
                    nominal->selectAll();
                    QTest::keyClicks(nominal, QString::number(land.length.nominal + 1));
                    QTRY_VERIFY(w.isReady());
                    QCOMPARE(pf::profileOf(w.parameters()).total(), profile.total() + 1);
                    QVERIFY(rows->currentItem());
                    QVERIFY(rows->item(rows->currentRow(), 1)->text().contains(pf::localized(profile.total() + 1)));
                }
                QPointer<QWidget> tolerancePanel;
                const bool closeWithTolerance = card == 1 && byLink;
                if (closeWithTolerance)
                {
                    const auto land = pf::profileOf(w.parameters()).outer.first();
                    copy->showDrawingSize(land.id, false);
                    auto* pane = copy->dimensionPanel()->editor();
                    QTest::mouseClick(pane->toleranceToggle, Qt::LeftButton);
                    for (auto* popup : w.findChildren<QFrame*>("dimensionTolerancePanel"))
                        if (popup->isVisible())
                            tolerancePanel = popup;
                    QVERIFY(tolerancePanel && tolerancePanel->isVisible());
                    QCOMPARE(tolerancePanel->window(), &w);
                    QTest::mouseClick(pane->upper, Qt::LeftButton);
                    QTest::keyClick(pane->upper, Qt::Key_A, Qt::ControlModifier);
                    QTest::keyClicks(pane->upper, "0,025");
                    QCOMPARE(pf::profileOf(w.parameters()).outer.first().length.upper, .025);
                    QVERIFY(pane->upper->hasFocus());
                }
                QTest::mouseClick(button, Qt::LeftButton);
                QTRY_VERIFY(!w.findChild<QWidget*>("cardDimensionsPane"));
                if (closeWithTolerance)
                {
                    QTRY_VERIFY(tolerancePanel.isNull());
                    QCOMPARE(pf::profileOf(w.parameters()).outer.first().length.upper, .025);
                }
                QVERIFY(!button->isChecked());
            }
        }
    }

    void cardZoomAndScrolling()
    {
        QSettings prefs;
        const auto original = prefs.value("documentation/zoom");
        const auto theme = prefs.value("appearance/theme", "system").toString();
        const auto restore = qScopeGuard(
            [&]
            {
                if (original.isValid())
                    prefs.setValue("documentation/zoom", original);
                else
                    prefs.remove("documentation/zoom");
                pf::ui::applyTheme(theme);
            });
        auto generated = pf::generate(pf::Parameters{});
        QVERIFY(generated.ok());
        for (const auto& palette : {"light", "dark"})
        {
            pf::ui::applyTheme(palette);
            for (const bool large : {false, true})
            {
                pf::ui::DocumentationView view;
                placeOnPrimary(view);
                view.resize(650, 340);
                if (large)
                    view.showMaximized();
                else
                    view.show();
                view.setProject(*generated.project);
                view.setCard(1);
                auto* rows = view.findChild<QTableWidget*>("cardRows");
                auto* scale = view.findChild<QPushButton*>("cardZoom");
                auto* bar = rows->verticalScrollBar();
                auto roll = [&](int angle, int pixels, Qt::KeyboardModifiers keys = {})
                {
                    auto point = rows->viewport()->rect().center();
                    QWheelEvent e(point, rows->viewport()->mapToGlobal(point), {0, pixels}, {0, angle}, Qt::NoButton,
                                  keys, Qt::NoScrollPhase, false);
                    QApplication::sendEvent(rows->viewport(), &e);
                };
                QTest::qWait(30);
                QVERIFY(!view.findChild<QPushButton*>("resetCardZoom"));
                auto* input = view.findChild<QLineEdit*>("cardZoomInput");
                auto* strip = view.findChild<QWidget*>("cardToolbar");
                QVERIFY(input && strip);
                QCOMPARE(strip->height(), pf::ui::SidebarBandHeight + 1);
                auto* menu = scale->menu();
                QVERIFY(menu && menu->objectName() == "cardZoomMenu");
                const auto openMenu = [&] {
                    const auto previous = scale->text();
                    QTest::mouseClick(scale, Qt::LeftButton);
                    QTRY_VERIFY(menu->isVisible());
                    QTRY_VERIFY(hasAccent(scale->grab(QRect(scale->width() - 21, scale->height() / 2 - 6, 18, 12)).toImage()));
                    QCOMPARE(scale->text(), previous);
                };
                const auto pick = [&](int percent) {
                    openMenu();
                    for (auto* action : menu->actions())
                        if ((percent && action->data().toInt() == percent) ||
                            (!percent && action->objectName() == "cardZoomCustom"))
                        {
                            QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(action).center());
                            QTRY_VERIFY(!menu->isVisible());
                            return;
                        }
                    QFAIL("Нет пункта в меню масштаба");
                };
                const auto standardZoom = [&] {
                    pick(100);
                    QCOMPARE(scale->text(), QString("100 %"));
                    const auto pixels = scale->grab().toImage();
                    const auto stripe = pixels.pixelColor(pixels.width() / 2, 0);
                    QVERIFY(stripe != pf::ui::inactiveStripeColor() && stripe != pf::ui::accentColor());
                    QVERIFY(scale->isVisible() && !input->isVisible());
                };
                standardZoom();
                QCOMPARE(scale->cursor().shape(), Qt::PointingHandCursor);
                const auto zoomSize = scale->size();
                pick(0);
                QTRY_VERIFY(input->isVisible());
                QCOMPARE(input->selectedText(), QString("100"));
                QTest::keyClicks(input, "125 %");
                QTest::keyClick(input, Qt::Key_Return);
                QCOMPARE(scale->text(), QString("125 %"));
                QVERIFY(!scale->isChecked());
                roll(120, 0, Qt::ControlModifier);
                QCOMPARE(scale->text(), QString("135 %"));
                QCOMPARE(scale->size(), zoomSize);
                pick(0);
                QTRY_VERIFY(input->isVisible());
                QCOMPARE(input->selectedText(), QString("135"));
                QTest::keyClicks(input, "87");
                QTest::keyClick(input, Qt::Key_Escape);
                QCOMPARE(scale->text(), QString("135 %"));
                standardZoom();
                QVERIFY(!scale->isChecked());
                pick(110);
                QCOMPARE(scale->text(), QString("110 %"));
                const auto active = scale->grab().toImage();
                QVERIFY(active.pixelColor(active.width() / 2, 0) != pf::ui::accentColor());
                standardZoom();
                openMenu();
                QTest::keyClick(menu, Qt::Key_Escape);
                QCOMPARE(scale->text(), QString("100 %"));
                QTest::keyClick(scale, Qt::Key_F2);
                QVERIFY(input->isVisible());
                QTest::keyClicks(input, "300");
                QTest::keyClick(input, Qt::Key_Return);
                QVERIFY(input->isVisible());
                QTest::keyClick(input, Qt::Key_Escape);
                QCOMPARE(scale->text(), QString("100 %"));
                roll(1200, 0, Qt::ControlModifier);
                QCOMPARE(scale->text(), QString("200 %"));
                pf::ui::DocumentationView reopened;
                QCOMPARE(reopened.findChild<QPushButton*>("cardZoom")->text(), QString("200 %"));
                roll(1200, 0, Qt::ControlModifier);
                QCOMPARE(scale->text(), QString("250 %"));
                roll(-3600, 0, Qt::ControlModifier);
                QCOMPARE(scale->text(), QString("70 %"));
                standardZoom();
                if (large)
                    continue;
                bar->setValue(0);
                roll(-120, 0);
                QTRY_VERIFY_WITH_TIMEOUT(bar->value() > 0, 120);
                const int moving = bar->value();
                roll(-120, 0);
                QTest::qWait(175);
                QVERIFY(bar->value() > moving);
                const int down = bar->value();
                roll(120, 0);
                QTest::qWait(175);
                QVERIFY(bar->value() < down);
                const int initial = bar->value();
                roll(0, -7);
                QCOMPARE(bar->value(), initial + 7);
            }
        }
    }

    void cardsAfterInvalidStock_data()
    {
        QTest::addColumn<QString>("partFile");
        QTest::newRow("step") << QFINDTESTDATA("data/step/flanged-shaft.step");
        const auto sample = qEnvironmentVariable("PARAMFORGE_CARD_SAMPLE");
        if (!sample.isEmpty())
            QTest::newRow("saved") << sample;
    }
    void cardsAfterInvalidStock()
    {
        QFETCH(QString, partFile);
        QTemporaryDir tmp;
        pf::ui::Window w;
        QVERIFY(showActive(w, false));
        QVERIFY(w.openProject(partFile));
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(1);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* mode = tech->findChild<QCheckBox*>("profile_autoBlankLength");
        auto* length = tech->findChild<QDoubleSpinBox*>("profile_blankLength");
        auto* rows = w.findChild<QTableWidget*>("cardRows");
        QVERIFY(mode && mode->isChecked() && length && rows);
        mode->click();
        length->setValue(1.);
        QVERIFY(!w.isReady());
        auto* notice = w.findChild<QLabel*>("cardCalculationState");
        auto* fix = w.findChild<QPushButton*>("cardShowProblems");
        auto* reset = w.findChild<QPushButton*>("resetCardEdits");
        QVERIFY(notice && fix && reset);
        for (int card : {0, 1})
        {
            w.selectDocumentationSection(card);
            QTRY_VERIFY(rows->isVisible() && rows->rowCount() > 0);
            QVERIFY(notice->isVisible() && notice->text().contains("предыдущего расчёта"));
            QVERIFY(fix->isVisible() && rows->isEnabled() && !reset->isEnabled());
            for (int i = 0; i < rows->rowCount(); ++i)
                QVERIFY(!rows->item(i, 1)->data(Qt::UserRole + 1).toString().contains("href="));
            QTest::mouseDClick(rows->viewport(), Qt::LeftButton, {}, rows->visualItemRect(rows->item(0, 1)).center());
            QVERIFY(!rows->cellWidget(0, 1));
            const auto name = card == 0 ? QStringLiteral("previous-route-card") : QStringLiteral("previous-operation-card");
            screenshot(w, QString(QTest::currentDataTag()) == "step" ? name : name + "-saved");
        }
        QVERIFY(!w.exportTo(tmp.path()));
        fix->click();
        QTRY_VERIFY(length->isVisible() && length->hasFocus());
        const auto invalidFile = tmp.filePath("Короткая заготовка.pfpart");
        QVERIFY(w.saveProject(invalidFile));
        QVERIFY(w.openProject(invalidFile));
        w.selectDocumentationSection(1);
        QTRY_VERIFY(notice->isVisible() && notice->text().contains("ещё не сформирована"));
        QCOMPARE(rows->rowCount(), 0);
        fix->click();
        QTRY_VERIFY(length->hasFocus());
        mode->click();
        QTRY_VERIFY(w.isReady());
        w.selectDocumentationSection(1);
        QVERIFY(!notice->isVisible() && rows->rowCount() > 0 && reset->isEnabled());
        QVERIFY(w.exportTo(tmp.path()));
    }

    void documentationBindings()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w, false));
        testDocumentationEditor(w);
    }
    void kitMovePreservesOtherFiles()
    {
        QTemporaryDir tmp;
        QDir root(tmp.path());
        QVERIFY(root.mkpath("a/Комплект 3"));
        QVERIFY(root.mkpath("b"));
        const QDir origin(root.filePath("a/Комплект 3"));
        QStringList files;
        for (const auto& name : {QString("карта.docx"), QString("010.MPF"), QString("заметки.txt")})
        {
            QFile file(origin.filePath(name));
            QVERIFY(file.open(QIODevice::NewOnly | QIODevice::WriteOnly));
            QCOMPARE(file.write(name.toUtf8()), name.toUtf8().size());
            if (!name.endsWith(".txt"))
                files << file.fileName();
        }
        QCOMPARE(pf::moveExportedKit(files, root.filePath("a")), files);
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::moveExportedKit(files, origin.path()));
#ifdef Q_OS_WIN
        const auto lockedPath = files.last().toStdWString();
        HANDLE lock = CreateFileW(lockedPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        QVERIFY(lock != INVALID_HANDLE_VALUE);
        const auto unlock = qScopeGuard([&] { if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock); });
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, pf::moveExportedKit(files, root.filePath("b")));
        QVERIFY(QFileInfo::exists(files.first()) && QFileInfo::exists(files.last()));
        QVERIFY(!root.exists("b/Комплект 3"));
        CloseHandle(lock);
        lock = INVALID_HANDLE_VALUE;
#endif
        const auto moved = pf::moveExportedKit(files, root.filePath("b"));
        QCOMPARE(moved.size(), files.size());
        for (int i = 0; i < files.size(); ++i)
        {
            QVERIFY(!QFileInfo::exists(files[i]));
            QFile outputFile(moved[i]);
            QVERIFY(outputFile.open(QIODevice::ReadOnly));
            QCOMPARE(outputFile.readAll(), QFileInfo(files[i]).fileName().toUtf8());
        }
        QCOMPARE(origin.entryList(QDir::Files), QStringList{"заметки.txt"});
    }
    void insertAndMoveCardRows()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        pf::ui::Window w;
        QVERIFY(showActive(w, false));
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        QVERIFY(w.openProject(root.filePath("Модели/Втулка с расточкой 28 мм.step")));
        QTRY_VERIFY(w.isReady());
        w.selectDocumentationSection(0);
        auto* rows = w.findChild<QTableWidget*>("cardRows");
        auto* add = w.findChild<QPushButton*>("addCardRow");
        auto* up = w.findChild<QPushButton*>("cardMoveUp");
        auto* down = w.findChild<QPushButton*>("cardMoveDown");
        QVERIFY(rows && add && up && down);
        QTRY_VERIFY(rows->isVisible() && add->isVisible() && add->isEnabled());
        const int standard = rows->rowCount();
        const auto source = w.currentProject()->programs.first().text;
        const auto focus = [&](const QString& key)
        {
            for (int i = 0; i < rows->rowCount(); ++i)
                if (rows->item(i, 0)->data(Qt::UserRole).toString() == key)
                {
                    rows->setCurrentCell(i, 0);
                    rows->scrollToItem(rows->item(i, 0));
                    return i;
                }
            return -1;
        };
        QCOMPARE(focus("mk/010"), 1);
        QVERIFY(up->isHidden() && down->isHidden());
        const auto titleText = QStringLiteral("Промежуточный контроль");
        const auto stepText = QStringLiteral("Измерить диаметр отверстия.\nЗаписать результат в журнал.");
        const auto fill = [&](bool okCard, bool editing, bool cancel)
        {
            QTimer::singleShot(40, &w, [&, okCard, editing, cancel]
            {
                auto* dialog = w.findChild<QDialog*>("cardAdditionDialog");
                QVERIFY(dialog);
                const auto cleanup = qScopeGuard([&] { if (dialog->isVisible()) dialog->reject(); });
                auto* title = dialog->findChild<QLineEdit*>("additionTitle");
                auto* place = dialog->findChild<QLineEdit*>("additionWorkplace");
                auto* steps = dialog->findChild<QPlainTextEdit*>("additionSteps");
                auto* box = dialog->findChild<QDialogButtonBox*>();
                auto* route = dialog->findChild<QListWidget*>("additionPosition");
                auto* placement = dialog->findChild<QLabel*>("additionPlacement");
                QVERIFY(title && steps && place && box && route && placement);
                QVERIFY(!placement->text().isEmpty());
                const auto before = route->currentItem()->text();
                if (!okCard)
                {
                    QCOMPARE(route->count(), standard + 1);
                    QCOMPARE(route->currentRow(), 2);
                    QVERIFY(before.startsWith("010"));
                    const QRect second = route->visualItemRect(route->item(2));
                    const QString next = route->item(3)->text();
                    QVERIFY(route->item(1)->text().startsWith("005"));
                    const auto first = route->visualItemRect(route->item(0)).center();
                    QTest::mouseClick(route->viewport(), Qt::LeftButton, Qt::NoModifier, first);
                    QCOMPARE(route->currentRow(), 0);
                    QCOMPARE(route->item(0)->text(), QString());
                    QCOMPARE(placement->text(), QString("Перед 005"));
                    QVERIFY(route->visualItemRect(route->item(0)).height() < route->fontMetrics().height());
                    QVERIFY(route->item(1)->text().startsWith("005"));
                    QCOMPARE(route->item(2)->text(), before);
                    QCOMPARE(route->item(3)->text(), next);
                    QCOMPARE(route->visualItemRect(route->item(2)), second);
                    const auto line = route->viewport()->grab().toImage();
                    const auto y = qRound((route->visualItemRect(route->item(0)).bottom()) * line.devicePixelRatio());
                    QCOMPARE(line.pixelColor(line.width() / 2, y), pf::ui::accentColor());
                    if (!editing)
                    {
                        const auto dest = route->visualItemRect(route->item(2)).center();
                        QTest::mousePress(route->viewport(), Qt::LeftButton, Qt::NoModifier, first);
                        QTest::mouseMove(route->viewport(), dest, 10);
                        QTest::mouseRelease(route->viewport(), Qt::LeftButton, Qt::NoModifier, dest);
                        QCOMPARE(route->currentRow(), 2);
                        QTest::keyClick(route, Qt::Key_Up);
                        QCOMPARE(route->currentRow(), 1);
                        QTest::keyClick(route, Qt::Key_Down);
                        QCOMPARE(route->currentRow(), 2);
                    }
                }
                auto* confirm = box->button(QDialogButtonBox::Ok);
                QCOMPARE(confirm->isEnabled(), editing);
                QCOMPARE(place->isVisible(), !okCard);
                if (editing)
                {
                    QCOMPARE(steps->toPlainText(), stepText);
                    QCOMPARE(title->text(), titleText);
                    QCOMPARE(place->text(), QString("Пост контроля"));
                    place->setText("Измерительный пост");
                }
                else
                {
                    if (okCard)
                        QVERIFY(before.contains("015"));
                    title->setText(okCard ? "Визуальный контроль" : titleText);
                    QCOMPARE(route->currentItem()->text(), before);
                    QVERIFY(!confirm->isEnabled());
                    if (!okCard)
                        place->setText("Пост контроля");
                    steps->setPlainText(okCard ? "Осмотреть поверхность." : stepText);
                    QVERIFY(confirm->isEnabled());
                }
                if (cancel)
                    dialog->reject();
                else
                    QTest::mouseClick(confirm, Qt::LeftButton);
            });
        };
        fill(false, false, true);
        QTest::mouseClick(add, Qt::LeftButton);
        QVERIFY(pf::cardAdditions(w.parameters()).isEmpty());
        QCOMPARE(rows->rowCount(), standard);
        fill(false, false, false);
        QTest::mouseClick(add, Qt::LeftButton);
        QTRY_COMPARE(rows->rowCount(), standard + 1);
        QCOMPARE(rows->currentRow(), 2);
        const auto operationKey = rows->item(2, 0)->data(Qt::UserRole).toString();
        QVERIFY(rows->item(2, 0)->text().startsWith("015"));
        QVERIFY(rows->item(2, 0)->data(Qt::AccessibleDescriptionRole).toString().contains("Добавлено"));
        QVERIFY(rows->item(2, 1)->text().contains("2. Записать"));
        QVERIFY(up->isVisible() && down->isVisible());
        screenshot(w, "inserted-operation");
        QTest::mouseClick(down, Qt::LeftButton);
        QCOMPARE(rows->currentRow(), 3);
        QVERIFY(rows->item(3, 0)->text().startsWith("020"));
        QTest::keyClick(rows, Qt::Key_Up, Qt::AltModifier);
        QCOMPARE(rows->currentRow(), 2);
        fill(false, true, false);
        auto point = rows->visualItemRect(rows->item(2, 1)).center();
        QTest::mouseDClick(rows->viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QCOMPARE(pf::cardAdditions(w.parameters()).first().workplace, QString("Измерительный пост"));
        QCOMPARE(rows->currentRow(), 0);
        QVERIFY(rows->item(0, 0)->text().startsWith("005"));
        QCOMPARE(w.inspection->setupIds(), QStringList({"015", "025"}));
        auto* selector = w.findChild<pf::ui::SetupSelector*>("fixturePreview");
        QVERIFY(selector);
        QCOMPARE(selector->button(0)->text(), "015");
        QCOMPARE(selector->button(1)->text(), "025");
        w.selectDocumentationSection(1);
        rows->setCurrentCell(1, 0);
        fill(true, false, false);
        QTest::keyClick(rows, Qt::Key_Insert);
        QTRY_COMPARE(pf::cardAdditions(w.parameters()).size(), 2);
        QCOMPARE(rows->currentRow(), 2);
        QVERIFY(rows->item(2, 1)->text().contains("Осмотреть поверхность."));
        QVERIFY(w.isReady());
        QCOMPARE(w.currentProject()->programs.first().setupId, "015");
        QCOMPARE(pf::cardAdditions(w.parameters()).last().setup, "010");
        QVERIFY(w.exportTo(tmp.filePath("Карты")));
        w.selectPage(0);
        const auto land = pf::profileOf(w.parameters()).outer.first();
        auto* pane = profileEditor(w, land.id + "/diameter");
        QVERIFY(pane && pane->nominal);
        pane->nominal->setFocus();
        pane->nominal->selectAll();
        QTest::keyClicks(pane->nominal, "99");
        QTest::keyClick(pane->nominal, Qt::Key_Return);
        QTRY_VERIFY(w.isReady() && pf::profileOf(w.parameters()).outer.first().diameter.nominal == 99.);
        QCOMPARE(pf::cardAdditions(w.parameters()).size(), 2);
        const auto path = tmp.filePath("Втулка.pfpart");
        QVERIFY(w.saveProject(path));
        QVERIFY(w.openProject(path));
        QTRY_VERIFY(w.isReady());
        w.selectDocumentationSection(0);
        QCOMPARE(focus(operationKey), 0);
        QCOMPARE(w.inspection->setupIds(), QStringList({"015", "025"}));
        QCOMPARE(rows->rowCount(), standard + 1);
        QTimer::singleShot(30, &w, [] {
            if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
            {
                for (auto* b : message->buttons())
                    if (message->buttonRole(b) == QMessageBox::DestructiveRole)
                    {
                        b->click();
                        return;
                    }
                message->reject();
            }
        });
        QTest::keyClick(rows, Qt::Key_Delete);
        QCOMPARE(rows->rowCount(), standard);
        QCOMPARE(pf::cardAdditions(w.parameters()).size(), 1);
        QVERIFY(!pf::cardAdditions(w.parameters()).first().route());
        QCOMPARE(w.inspection->setupIds(), QStringList({"010", "020"}));
        QVERIFY(w.currentProject()->programs.first().text.contains("TR 010.01"));
        QVERIFY(source.contains("TR 010.01"));
        const auto withoutRoute = w.parameters();
        QTest::keyClick(w.windowHandle(), Qt::Key_Z, Qt::ControlModifier);
        QTRY_VERIFY(w.isReady() && rows->rowCount() == standard + 1);
        QCOMPARE(pf::cardAdditions(w.parameters()).size(), 2);
        QCOMPARE(w.inspection->setupIds(), QStringList({"015", "025"}));
        QTest::keyClick(w.windowHandle(), Qt::Key_Y, Qt::ControlModifier);
        QTRY_VERIFY(w.isReady() && rows->rowCount() == standard);
        QCOMPARE(w.parameters(), withoutRoute);
        QCOMPARE(w.inspection->setupIds(), QStringList({"010", "020"}));

        // Losing a transition must not silently migrate an instruction to a
        // different setup. Reattach the same instruction via the UI.
        auto missing = w.parameters();
        auto notes = pf::cardAdditions(missing);
        const auto key = notes.first().key();
        notes.first().after = "ok/absent";
        missing.set("cardAdditions", pf::encodeCardAdditions(notes));
        w.setParameters(missing, false);
        QTRY_VERIFY(w.isReady());
        w.selectDocumentationSection(1);
        QTRY_VERIFY(focus(key) >= 0);
        QVERIFY(rows->item(rows->currentRow(), 1)->toolTip().contains("отсутствует"));
        QTimer::singleShot(40, &w, [&w]
        {
            auto* dialog = w.findChild<QDialog*>("cardAdditionDialog");
            QVERIFY(dialog);
            const auto cleanup = qScopeGuard([&] { if (dialog->isVisible()) dialog->reject(); });
            auto* position = dialog->findChild<QListWidget*>("additionPosition");
            auto* error = dialog->findChild<QLabel*>("additionPositionError");
            auto* buttons = dialog->findChild<QDialogButtonBox*>();
            QVERIFY(position && error && buttons);
            QVERIFY(position->currentRow() < 0 && error->isVisible());
            QVERIFY(!buttons->button(QDialogButtonBox::Ok)->isEnabled());
            position->setCurrentRow(1);
            QVERIFY(!error->isVisible() && buttons->button(QDialogButtonBox::Ok)->isEnabled());
            QTest::mouseClick(buttons->button(QDialogButtonBox::Ok), Qt::LeftButton);
        });
        QTest::keyClick(rows, Qt::Key_F2);
        QCOMPARE(focus(key), 2);
        QVERIFY(rows->item(2, 1)->toolTip().isEmpty());
        QCOMPARE(rows->item(2, 1)->text(), "Осмотреть поверхность.");
        QVERIFY(w.exportTo(tmp.filePath("После привязки")));
    }
    void missingCardBindingIsNotShownAsApplied()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        pf::Parameters p;
        pf::setCardOverride(p, "ok/setup/010", "Проверить {{missing.value}}.");
        w.setParameters(p, false);
        QTRY_VERIFY(w.isReady());
        w.selectDocumentationSection(1);
        auto* rows = w.findChild<QTableWidget*>("cardRows");
        QVERIFY(rows && rows->isVisible());
        for (int i = 0; i < rows->rowCount(); ++i)
        {
            const auto* label = rows->item(i, 0);
            if (label->data(Qt::UserRole).toString() != "ok/setup/010")
                continue;
            const auto error = rows->item(i, 1)->toolTip();
            QVERIFY(!error.isEmpty());
            QVERIFY(label->toolTip().contains(error));
            QVERIFY(!label->toolTip().contains("Правка применена"));
            QVERIFY(label->data(Qt::AccessibleDescriptionRole).toString().contains(error));
            if (!output.isEmpty())
                QVERIFY(w.grab().save(QDir(output).filePath("card-needs-review.png")));
            return;
        }
        QFAIL("Expected setup row");
    }

    void editedCardSurvivesReopenAndMove()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        pf::ui::Window w;
        QVERIFY(showActive(w, false));
        // A local acceptance run can supply a larger adapter; CI uses its shipped sleeve.
        const auto step = qEnvironmentVariable("PARAMFORGE_CARD_STEP", QFINDTESTDATA("data/step/stepped-sleeve.step"));
        QVERIFY(w.openProject(step));
        QTRY_VERIFY(w.isReady());
        w.selectDocumentationSection(1);
        auto* rows = w.findChild<QTableWidget*>("cardRows");
        QVERIFY(rows && rows->rowCount() > 0);
        const auto surface = pf::profileOf(w.parameters()).outer.first();
        const auto binding = pf::cardDimensionKey(surface.id, true, true) + ".specified";
        const auto cardsBefore = pf::cardDocument(*w.currentProject());
        const auto target = std::find_if(cardsBefore.rows.cbegin(), cardsBefore.rows.cend(), [&](const auto& row)
        {
            return row.card == "ОК" && row.source.contains("{{" + binding + "}}");
        });
        QVERIFY(target != cardsBefore.rows.cend());
        const auto key = target->key;
        for (int i = 0; i < rows->rowCount(); ++i)
            if (rows->item(i, 0)->data(Qt::UserRole) == key)
                rows->selectRow(i);
        const QString note = " После обработки измерить наружную поверхность со стороны первого торца. "
                             "Записать результат измерения в карту контроля и осмотреть переход "
                             "от цилиндрической поверхности к уступу.";
        const auto source = target->source + note;
        auto* cell = rows->item(rows->currentRow(), 1);
        rows->scrollToItem(cell);
        QTest::mouseDClick(rows->viewport(), Qt::LeftButton, {}, rows->visualItemRect(cell).center());
        auto* editor = rows->cellWidget(rows->currentRow(), 1)->findChild<QTextEdit*>("cardText");
        QVERIFY(editor);
        editor->moveCursor(QTextCursor::End);
        editor->insertPlainText(note);
        QTest::keyClick(editor, Qt::Key_Return);
        QCOMPARE(pf::cardOverrides(w.parameters()).value(key).toString(), source);
        const auto partPath = tmp.filePath("adapter.pfpart");
        QVERIFY(w.saveProject(partPath));
        auto* save = w.findChild<QAction*>("saveProject");
        QVERIFY(save && !save->isEnabled() && w.findChild<QAction*>("saveProjectAs")->isEnabled());
        w.selectPage(0);
        auto* pane = profileEditor(w, surface.id + "/diameter");
        QVERIFY(pane);
        pane->nominal->setFocus();
        pane->nominal->selectAll();
        QTest::keyClicks(pane->nominal, QString::number(surface.diameter.nominal + 1));
        QTest::keyClick(pane->nominal, Qt::Key_Return);
        QTRY_VERIFY(w.isReady());
        QVERIFY(save->isEnabled());
        save->trigger();
        QCOMPARE(w.windowFilePath(), partPath);
        QVERIFY(!save->isEnabled());
        QVERIFY(w.openProject(partPath));
        QTRY_VERIFY(w.isReady());
        QCOMPARE(pf::cardOverrides(w.parameters()).value(key).toString(), source);
        const auto cards = pf::cardDocument(*w.currentProject());
        const auto row = std::find_if(cards.rows.cbegin(), cards.rows.cend(), [&](const auto& r) { return r.key == key; });
        QVERIFY(row != cards.rows.cend());
        QVERIFY2(row->error.isEmpty(), qPrintable(row->error));
        QVERIFY2(row->text.contains(pf::localized(surface.diameter.nominal + 1)), qPrintable(row->text));
        const auto issued = tmp.filePath("До переноса");
        const auto destination = tmp.filePath("После переноса/Каталог выполненных заказов с длинным именем");
        QVERIFY(QDir().mkpath(QDir(destination).filePath("Комплект 1")));
        QVERIFY(w.exportTo(issued));
        const bool previousDialogs = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        const auto restore = qScopeGuard([&] { QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, previousDialogs); });
        bool moved = false, cancelled = false, pathUpdated = false, fullPathShown = false;
        QTimer::singleShot(0, &w, [&]
        {
            auto* result = w.findChild<QDialog*>("exportResult");
            if (!result)
                return;
            auto* move = result->findChild<QPushButton*>("moveExportedKit");
            if (move)
            {
                auto* address = result->findChild<QPushButton*>("kitLocation");
                const QString original = address ? address->accessibleDescription() : QString();
                QTimer::singleShot(0, result, [] {
                    if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
                        dialog->reject();
                });
                move->click();
                cancelled = address && !original.isEmpty() && address->accessibleDescription() == original &&
                            move->text().isEmpty() && move->width() == move->height() &&
                            move->height() == address->height() && move->y() == address->y() &&
                            move->accessibleName() == move->toolTip();
                QTimer::singleShot(0, result, [&]
                {
                    if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget()))
                    {
                        dialog->setDirectory(destination);
                        QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
                    }
                });
                move->click();
                auto* files = result->findChild<QListWidget*>("exportedFiles");
                auto* location = result->findChild<QPushButton*>("kitLocation");
                const auto expected = QDir::toNativeSeparators(QDir(destination).filePath("Комплект 2"));
                if (location)
                {
                    pathUpdated = location->accessibleDescription() == expected &&
                                  location->fontMetrics().horizontalAdvance(expected) > location->width();
                    if (!output.isEmpty())
                        screenshot(*result, "short-kit-location");
                    QTimer::singleShot(0, result, [&, expected]
                    {
                        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                        if (!menu)
                            return;
                        auto* address = menu->findChild<QTextEdit*>("fullKitLocation");
                        fullPathShown = address && address->toPlainText() == expected && address->isReadOnly() &&
                                        !address->verticalScrollBar()->isVisible() &&
                                        qAbs(address->height() - qCeil(address->document()->size().height())) <= 12 &&
                                        menu->actions().last()->text() == "Копировать путь";
                        if (!output.isEmpty())
                            screenshot(*menu, "full-kit-location");
                        menu->close();
                    });
                    location->click();
                }
                moved = files && files->count() == 4;
                for (int i = 0; files && i < files->count(); ++i)
                {
                    const QFileInfo file(files->item(i)->data(Qt::UserRole).toString());
                    moved &= file.isFile() && file.absoluteDir() == QDir(QDir(destination).filePath("Комплект 2"));
                }
            }
            result->accept();
        });
        w.showExportResult();
        QVERIFY(cancelled);
        QVERIFY(moved);
        QVERIFY(pathUpdated);
        QVERIFY(fullPathShown);
        QCOMPARE(QSettings().value("files/exportDirectory").toString(), destination);
        QVERIFY(!QDir(issued).exists("Комплект 1"));
        // Keep the tested Office documents for the optional visual review.
        if (!output.isEmpty())
        {
            const QDir movedKit(QDir(destination).filePath("Комплект 2"));
            const QDir report(QDir(output).filePath("edited-card"));
            QVERIFY(QDir().mkpath(report.path()));
            for (const auto& file : movedKit.entryList(QDir::Files))
                QVERIFY(QFile::copy(movedKit.filePath(file), report.filePath(file)));
        }
    }
    void typeKitDestination()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const auto initial = tmp.filePath("Выпуск"), other = tmp.filePath("Приёмка & контроль");
        QVERIFY(QDir().mkpath(other + "/Комплект 1"));
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        QVERIFY(w.exportTo(initial));
        const auto preference = [] { return QSettings().value("files/exportDirectory").toString(); };
        bool moved = false;
        QTimer::singleShot(30, &w, [&]
        {
            auto* dialog = w.findChild<QDialog*>("exportResult");
            QVERIFY(dialog);
            const auto close = qScopeGuard([&] { dialog->reject(); });
            auto* location = dialog->findChild<QPushButton*>("kitLocation");
            auto* target = dialog->findChild<QLineEdit*>("kitDestination");
            auto* transfer = dialog->findChild<QPushButton*>("confirmKitMove");
            auto* files = dialog->findChild<QListWidget*>("exportedFiles");
            QVERIFY(location && target && transfer && files);
            const auto current = location->accessibleDescription();
            const auto pt = location->mapTo(dialog, location->rect().center());
            QTest::mouseClick(dialog->windowHandle(), Qt::LeftButton, Qt::NoModifier, pt);
            QTest::mouseDClick(dialog->windowHandle(), Qt::LeftButton, Qt::NoModifier, pt, 20);
            QVERIFY(target->isVisible() && target->hasSelectedText());
            QCOMPARE(target->selectedText(), QDir::toNativeSeparators(initial));
            target->insert(other);
            QVERIFY(transfer->isVisible() && transfer->isEnabled());
            QTest::keyClick(target, Qt::Key_Escape);
            QCOMPARE(location->accessibleDescription(), current);
            QVERIFY(target->isHidden() && dialog->isVisible() && QDir(current).exists());
            QCOMPARE(preference(), initial);

            QTest::keyClick(files, Qt::Key_F2);
            QVERIFY(target->isVisible());
            target->insert(tmp.filePath("Нет такой папки"));
            bool rejected = false;
            QTimer::singleShot(0, dialog, [&]
            {
                if (auto* warning = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                {
                    rejected = true;
                    warning->accept();
                }
            });
            QTest::mouseClick(transfer, Qt::LeftButton);
            QVERIFY(rejected && target->isVisible());
            QCOMPARE(preference(), initial);
            QVERIFY(QDir(current).exists());
            target->selectAll();
            target->insert('"' + QDir::toNativeSeparators(other) + '"');
            QCOMPARE(preference(), initial);
            QTest::keyClick(target, Qt::Key_Return);
            QVERIFY(location->isVisible() && target->isHidden());
            QCOMPARE(preference(), other);
            const auto expected = other + "/Комплект 2";
            QCOMPARE(location->accessibleDescription(), QDir::toNativeSeparators(expected));
            QVERIFY(!QDir(current).exists() && QDir(other + "/Комплект 1").isEmpty());
            QCOMPARE(files->count(), 4);
            for (int i = 0; i < files->count(); ++i)
            {
                const auto* item = files->item(i);
                const QFileInfo file(item->data(Qt::UserRole).toString());
                QVERIFY(file.isFile() && file.absoluteDir() == QDir(expected));
                QCOMPARE(item->toolTip(), file.filePath());
            }
            moved = true;
        });
        w.showExportResult();
        QVERIFY(moved);
        QTimer::singleShot(20, &w, [&]
        {
            if (auto* dialog = w.findChild<QDialog*>("exportResult"))
                dialog->reject();
        });
        w.exportButton->click();
        QVERIFY(QDir(other + "/Комплект 3").exists());
    }
    void immediateExportAfterDragKeepsStatus()
    {
        QTemporaryDir dir;
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        auto* status = w.findChild<QPushButton*>("validationStatus");
        QVERIFY(status);
        // Releasing a dragged dimension starts a worker immediately. Export before its
        // finished event can arrive, then drain the event queue without a timing race.
        Q_EMIT w.part->dragStarted();
        Q_EMIT w.part->nominalDragged("length", 110.);
        Q_EMIT w.part->dragFinished();
        QVERIFY(!w.isReady());
        QVERIFY(w.exportTo(dir.path()));
        QCOMPARE(status->text(), QString("Комплект сохранён"));
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QCoreApplication::sendPostedEvents();
        QCOMPARE(status->text(), QString("Комплект сохранён"));
        w.editValue("length", "112");
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.currentProject()->parameters.n("length"), 112.);
        QVERIFY(status->text().isEmpty());
    }

    void exportDialogAndImmediateSave()
    {
        QTemporaryDir dir;
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        w.editValue("feedFinish", "0,08");
        QVERIFY(w.saveProject(dir.filePath("деталь.json"))); // no wait for the debounce timer
        QVERIFY(w.exportTo(dir.path()));                     // the JSON already exists in this directory
        QVERIFY(w.exportTo(dir.path()));                     // a second complete set is allocated automatically
        bool inspected = false;
        QTimer::singleShot(50, &w,
                           [&]
                           {
                               auto dialog = w.findChild<QDialog*>("exportResult");
                               if (!dialog)
                                   return;
                               auto files = dialog->findChild<QListWidget*>("exportedFiles");
                               inspected = files && files->count() == 4 &&
                                           files->item(1)->text().contains("010 и 020") &&
                                           files->item(1)->data(Qt::UserRole).toString().endsWith("Операционная карта.docx");
                               if (files)
                                   for (int i = 0; i < files->count(); ++i)
                                       inspected &= QFileInfo::exists(files->item(i)->data(Qt::UserRole).toString());
                               dialog->reject();
                           });
        w.showExportResult();
        QVERIFY(inspected);
        QCOMPARE(QSettings().value("files/exportDirectory").toString(), dir.path());
        inspected = false;
        QTimer::singleShot(
            50, &w,
            [&]
            {
                auto dialog = w.findChild<QDialog*>("exportResult");
                if (!dialog)
                    return;
                auto files = dialog->findChild<QListWidget*>("exportedFiles");
                inspected = files && files->count() == 4;
                if (files)
                    for (int i = 0; i < files->count(); ++i)
                        inspected &= QFileInfo(files->item(i)->data(Qt::UserRole).toString()).absolutePath() ==
                                     dir.filePath("Комплект 3");
                if (!output.isEmpty())
                    QVERIFY(dialog->grab().save(QDir(output).filePath("export-result-parent-folder.png")));
                dialog->reject();
            });
        QTest::mouseClick(w.exportButton, Qt::LeftButton);
        QVERIFY(inspected);
        QCOMPARE(QSettings().value("files/exportDirectory").toString(), dir.path());
        w.editValue("feedFinish", "0,09");
        bool russian = false;
        QTimer::singleShot(50, &w,
                           [&]
                           {
                               auto dialog = w.findChild<QMessageBox*>();
                               if (!dialog)
                                   return;
                               QStringList labels;
                               for (auto button : dialog->buttons())
                                   labels << button->text();
                               russian = labels.contains("Сохранить") && labels.contains("Не сохранять") &&
                                         labels.contains("Отмена");
                               dialog->reject();
                           });
        QVERIFY(!w.close());
        QVERIFY(russian);
    }
    void savePromptPosition()
    {
        for (const auto& theme : {QString("light"), QString("dark")})
        {
            pf::ui::applyTheme(theme);
            pf::ui::Window w;
            QVERIFY(showActive(w));
            QTRY_VERIFY(w.isReady());
            QTemporaryDir fixture;
            QVERIFY(w.saveProject(fixture.filePath("prompt.pfpart")));
            w.editValue("feedFinish", "0,09");
            for (int state = 0; state < 7; ++state)
            {
                if (state == 1 || state == 5)
                    w.showMaximized();
                else if (state == 3 || state == 6)
                    w.showMinimized();
                else
                    w.showNormal();
                QApplication::processEvents();
                for (int trigger = 0; trigger < 2; ++trigger)
                {
                    bool inspected = false;
                    QRect bounds, parentBounds;
                    QScreen* screen = nullptr;
                    QTimer::singleShot(
                        100, &w,
                        [&]
                        {
                            if (const auto dialog = w.findChild<QMessageBox*>())
                            {
                                inspected = dialog->isVisible();
                                bounds = dialog->frameGeometry();
                                parentBounds = w.isMinimized() ? w.normalGeometry() : w.frameGeometry();
                                screen = dialog->screen();
                                if (!output.isEmpty())
                                    dialog->grab().save(QDir(output).filePath(
                                        QString("save-prompt-%1-%2-%3.png").arg(theme).arg(state).arg(trigger)));
                                dialog->reject();
                            }
                        });
                    if (trigger == 0)
                        QVERIFY(!w.close());
                    else
                    {
                        // Switching to a recent project must prompt just as closing does.
                        auto* recent = w.findChild<QMenu*>("recentParts");
                        QMetaObject::invokeMethod(recent, "aboutToShow");
                        recent->actions().first()->trigger();
                    }
                    QVERIFY(inspected);
                    qInfo() << theme << state << trigger << "dialog" << bounds << "parent" << parentBounds;
                    QCOMPARE(screen, w.screen());
                    QVERIFY(screen->availableGeometry().contains(bounds));
                    auto expected = bounds;
                    expected.moveCenter(parentBounds.center());
                    const auto room = screen->availableGeometry();
                    expected.moveLeft(qBound(room.left(), expected.left(), room.right() - expected.width() + 1));
                    expected.moveTop(qBound(room.top(), expected.top(), room.bottom() - expected.height() + 1));
                    QVERIFY(QLineF(bounds.center(), expected.center()).length() <= 3);
                    QVERIFY(w.isVisible());
                    QVERIFY(!w.isMinimized());
                    QCOMPARE(w.isMaximized(), state == 1 || state == 5 || state == 6);
                    QCOMPARE(w.parameters().n("feedFinish"), .09);
                }
            }
        }
        pf::ui::applyTheme("light");
    }
    void exportFailureFeedback()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        w.editValue("boringTool", "a40t");
        bool reported = false;
        QTimer::singleShot(50, &w,
                           [&]
                           {
                               const auto dialog = w.findChild<QMessageBox*>();
                               if (dialog)
                               {
                                   reported = dialog->windowTitle() == "Документы не выпущены" &&
                                              dialog->text().contains("оправк", Qt::CaseInsensitive);
                                   dialog->accept();
                               }
                           });
        w.exportButton->click();
        QVERIFY(reported);
    }
    void popupAndStateBoundaries()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        w.showMaximized();
        QApplication::processEvents();
        w.part->openDimension("bodyDiameter");
        QVERIFY(w.part->dimensionPane());
        w.showNormal();
        w.resize(w.minimumSize());
        QApplication::processEvents();
        auto pane = w.part->dimensionPane();
        QVERIFY(pane);
        auto* panel = w.part->dimensionPanel();
        const auto* sourceRow = panel->editingRow();
        QCOMPARE(sourceRow->key, QString("bodyDiameter"));
        QVERIFY(w.part->dimensionPanel()->findChild<QFrame*>("dimensionEditorCard")->isAncestorOf(pane));
        QVERIFY(sourceRow->isVisible());
        const auto* list = panel->findChild<QWidget*>("partParameters");
        const auto* card = panel->findChild<QFrame*>("dimensionEditorCard");
        QVERIFY(list->isAncestorOf(card) && sourceRow->isAncestorOf(card));
        showGrades(pane);
        QVERIFY(pane->mapTo(&w, pane->rect().topRight()).x() < w.part->canvas->mapTo(&w, QPoint()).x());
        QVERIFY(w.rect().contains(QRect(pane->lower->mapTo(&w, QPoint()), pane->lower->size())));
        chooseStandard(pane, "h7");
        QCOMPARE(w.parameters().s("bodyTolerance"), QString("h7"));
        showGrades(pane);
        pane->standards->setFocus();
        QTest::keyClick(pane->standards, Qt::Key_End, Qt::ControlModifier);
        auto* last = pane->standards->currentItem();
        QCOMPARE(last, pane->standards->item(pane->standards->rowCount() - 1, pane->standards->columnCount() - 1));
        QVERIFY(pane->standards->viewport()->visibleRegion().contains(pane->standards->visualItemRect(last).center()));
        chooseStandard(pane, "h7");
        QVERIFY(pane->standards->findItems("m", Qt::MatchExactly).isEmpty());
        QVERIFY(pane->standards->findItems("Общий", Qt::MatchExactly).isEmpty());
        QTest::mouseClick(pane->upper, Qt::LeftButton);
        QTest::keyClick(pane->upper, Qt::Key_Escape);
        QCOMPARE(w.parameters().s("bodyTolerance"), QString("h7"));
        QVERIFY(w.part->dimensionPane() && !pane->upper->isVisible());
        QTRY_VERIFY(w.isReady());
        w.editValue("length", "-");
        w.selectPage(1);
        w.inspection->setSetup(1);
        QVERIFY(w.inspection->manager->isEnabled());
        QVERIFY(w.inspection->trajectory->isEnabled());
        const auto notice = w.findChild<QLabel*>("ncProgramNotice")->text();
        QVERIFY(notice.contains("Показана предыдущая УП") && notice.contains("Запуск недоступен"));
        QVERIFY(notice.contains("Длина") && notice.contains("Перейти к ошибке"));
        w.selectPage(0);
        auto input = nominalEditor(w);
        input->setFocus();
        pf::Parameters other;
        other.set("length", 110);
        w.setParameters(other, false);
        QVERIFY(!w.part->dimensionPane());
        input = nominalEditor(w);
        QCOMPARE(input->text(), QString("110"));
        QTest::mouseClick(input, Qt::LeftButton);
        QTest::keyClick(input, Qt::Key_Escape);
        QCOMPARE(w.parameters().n("length"), 110.);
        QTRY_VERIFY(w.isReady());
        screenshot(w, "popup-boundary-after-reset");
    }
    void compactToleranceEditing()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        for (auto row : w.part->rows())
            QVERIFY(!row->input && row->dimensionValue);
        QCOMPARE(pf::ui::toleranceText(-11, 0), QString("0\n−11"));
        QCOMPARE(pf::ui::toleranceText(0, .22), QString("+0,22\n0"));
        QCOMPARE(pf::ui::toleranceText(-.22, .22), QString("±0,22"));
        using pf::ui::DeviationLayout;
        QCOMPARE(pf::ui::toleranceText(-.019, 0, DeviationLayout::Drawing), QString("\n−0,019"));
        QCOMPARE(pf::ui::toleranceText(0, .22, DeviationLayout::Drawing), QString("+0,22\n"));
        QCOMPARE(pf::ui::toleranceText(-.22, .22, DeviationLayout::Drawing), QString("±0,22"));
        QCOMPARE(pf::ui::toleranceText(-.125, 1, DeviationLayout::Drawing), QString("+1,000\n−0,125"));
        w.part->openDimension("length");
        auto pane = w.part->dimensionPane();
        QVERIFY(!pane->findChild<QComboBox*>());
        showGrades(pane);
        const auto it6 = pane->standards->visualItemRect(pane->standards->item(0, 0));
        auto* viewport = pane->standards->viewport();
        QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, QPoint(it6.right() - 3, it6.center().y()));
        QCOMPARE(pane->standards->currentItem()->text(), QString("IT6"));
        QCOMPARE(pane->standards->item(0, 0)->data(Qt::UserRole + 3).toString(), QString("±0,011"));
        QCOMPARE(pane->upper->text(), QString("0,011"));
        QCOMPARE(pane->lower->text(), QString("-0,011"));
        showGrades(pane);
        const auto selectedLength = renderedArea(viewport, it6);
        QVERIFY(selectedLength.pixelColor(3, selectedLength.height() / 2) != pf::ui::selection());
        const int left = qRound(pf::ui::StateStripeGap * selectedLength.devicePixelRatio()) + 1;
        QCOMPARE(selectedLength.pixelColor(left, selectedLength.height() / 2), pf::ui::accentColor());
        QTest::mouseClick(pane->nominal, Qt::LeftButton);
        QTest::keyClick(pane->nominal, Qt::Key_Up);
        QCOMPARE(QApplication::focusWidget(), pane->nominal);
        chooseStandard(pane, "IT12");
        QCOMPARE(pane->standards->item(6, 0)->text(), QString("IT12"));
        QCOMPARE(pane->standards->item(6, 0)->data(Qt::UserRole + 2).toDouble(), pf::toleranceWidth(116, 12) / 2);
        QVERIFY(!pane->upper->isReadOnly());
        QVERIFY(!pane->lower->isReadOnly());
        QTest::mouseClick(pane->upper, Qt::LeftButton);
        QCOMPARE(pane->upper->selectedText(), pane->upper->text());
        QTest::keyClicks(pane->upper, "-");
        QCOMPARE(w.parameters().s("lengthTolerance"), QString());
        QVERIFY(!w.isReady());
        QTest::keyClick(pane->upper, Qt::Key_Escape);
        QVERIFY(w.part->dimensionPane() && !pane->upper->isVisible());
        QCOMPARE(w.parameters().s("lengthTolerance"), QString("IT12"));
        QTRY_VERIFY(w.isReady());
        chooseStandard(w.part->dimensionPane(), "IT12");
        QTRY_VERIFY(w.isReady());
        chooseStandard(w.part->dimensionPane(), "IT16");
        QCOMPARE(w.parameters().s("lengthTolerance"), QString("IT16"));
        w.part->closeDimension();
        w.part->openDimension("flangeDiameter");
        pane = w.part->dimensionPane();
        chooseStandard(pane, "h7");
        QTest::mouseClick(pane->lower, Qt::LeftButton);
        QTest::keyClicks(pane->lower, "-0.11");
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().s("flangeTolerance"), QString());
        QCOMPARE(w.parameters().n("flangeLowerDeviation"), -.11);
        QCOMPARE(w.parameters().n("flangeUpperDeviation"), 0.);
        screenshot(w, "12-tolerance-direct-light");
        chooseStandard(pane, "h7");
        QCOMPARE(w.parameters().s("flangeTolerance"), QString("h7"));
        pf::ui::applyTheme("dark");
        screenshot(w, "13-tolerance-direct-dark");
        w.part->closeDimension();
        w.findChild<QAction*>("drawingTolerances")->setChecked(true);
        screenshot(w, "14-drawing-deviations");
        pf::ui::applyTheme("light");
    }
    void unifiedDimensionEditing()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTest::mouseClick(w.process->resetStock, Qt::LeftButton);
        QTRY_VERIFY(w.isReady());
        showDimensions(w);
        auto row = w.part->rows()[1];
        QVERIFY(row->dimensionValue && !row->input);
        auto* canvas = w.part->canvas;
        const auto& base = w.parameters();
        const auto wall = canvas->projectPoint(-base.n("length") / 3, (base.n("bodyDiameter") + base.n("boreDiameter")) / 4);
        for (const auto* theme : {"dark", "light"})
        {
            pf::ui::applyTheme(theme);
            const auto before = canvas->grab().toImage();
            QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, wall.toPoint());
            QVERIFY(!w.part->dimensionPane());
            QCOMPARE(canvas->grab().toImage(), before);
            screenshot(w, QString("sleeve-dimensions-") + theme);
        }
        const int fullWidth = canvas->width();
        QTest::mouseClick(row->dimensionValue, Qt::LeftButton);
        auto pane = w.part->dimensionPane();
        QVERIFY(pane);
        QCOMPARE(QApplication::focusWidget(), pane->nominal);
        auto* card = w.part->dimensionPanel()->findChild<QFrame*>("dimensionEditorCard");
        QVERIFY(card && card->isVisible());
        QTRY_COMPARE(canvas->width(), fullWidth);
        auto fittedDrawing = canvas->grab().toImage();
        QTRY_VERIFY([&]
        {
            auto frame = canvas->grab().toImage();
            const bool settled = frame == fittedDrawing;
            fittedDrawing = std::move(frame);
            return settled;
        }());
        const auto fittedEdge = canvas->edgePoint("flangeDiameter");
        QVERIFY(canvas->rect().contains(fittedEdge.toPoint()));
        const auto unchangedParameters = w.parameters();
        QTest::keyClick(w.windowHandle(), Qt::Key_Tab);
        QCOMPARE(QApplication::focusWidget(), pane->toleranceToggle);
        QTest::keyClick(w.windowHandle(), Qt::Key_Space);
        QVERIFY(pane->upper->isVisible());
        QCOMPARE(QApplication::focusWidget(), pane->upper);
        for (QWidget* target : QList<QWidget*>{pane->lower, pane->standards})
        {
            QTest::keyClick(w.windowHandle(), Qt::Key_Tab);
            QCOMPARE(QApplication::focusWidget(), target);
            QCOMPARE(w.parameters(), unchangedParameters);
            QCOMPARE(canvas->grab().toImage(), fittedDrawing);
            QCOMPARE(canvas->edgePoint("flangeDiameter"), fittedEdge);
        }
        QCOMPARE(QApplication::focusWidget(), pane->standards);
        chooseStandard(pane, "h7");
        w.part->focusField("flangeUpperDeviation");
        QCOMPARE(w.part->dimensionPane(), pane);
        QCOMPARE(QApplication::focusWidget(), pane->upper);
        w.part->focusField("flangeDiameter");
        QCOMPARE(w.part->dimensionPane(), pane);
        QCOMPARE(QApplication::focusWidget(), pane->nominal);
        QTest::mouseClick(pane->nominal, Qt::LeftButton);
        QTest::keyClicks(pane->nominal, "200");
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().n("flangeDiameter"), 200.);
        QCOMPARE(w.parameters().n("flangeLowerDeviation"), -.046);
        QCOMPARE(w.parameters().s("flangeTolerance"), QString("h7"));
        QVERIFY(row->dimensionValue->text().startsWith("200 "));
        if (!output.isEmpty())
            QVERIFY(pane->grab().save(QDir(output).filePath("18-compact-dimension-editor.png")));
        QTest::keyClick(pane->nominal, Qt::Key_Escape);
        QVERIFY(!w.part->dimensionPane());
        QTest::keyClick(w.windowHandle(), Qt::Key_1);
        QTest::keyClick(w.windowHandle(), Qt::Key_3);
        QTest::keyClick(w.windowHandle(), Qt::Key_0);
        QVERIFY(w.part->dimensionPane());
        QCOMPARE(w.part->dimensionPane()->nominal->text(), QString("130"));
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().n("flangeLowerDeviation"), -.040);
        w.editValue("flangeDiameter", "-");
        QCOMPARE(row->dimensionValue->text().section(' ', 0, 0), QString("-"));
        w.part->closeDimension();
        QTest::mouseClick(row->dimensionValue, Qt::LeftButton);
        QCOMPARE(w.part->dimensionPane()->nominal->text(), QString("-"));
        QVERIFY(!w.exportTo(output + "/invalid-unified-dimension"));
        screenshot(w, "17-unified-dimension-editor");
    }
    void replacementInputPaths()
    {
        struct ClipboardRestore
        {
            QMimeData* saved = new QMimeData;
            ClipboardRestore()
            {
                const auto current = QApplication::clipboard()->mimeData();
                for (const auto& format : current->formats())
                    saved->setData(format, current->data(format));
            }
            ~ClipboardRestore()
            {
                QApplication::clipboard()->setMimeData(saved);
            }
        } clipboard;
        const auto prepareClipboard = []
        {
            auto data = new QMimeData;
            data->setText("110");
#ifdef Q_OS_WIN
            // Keep test values out of clipboard-history monitors.
            data->setData("application/x-qt-windows-mime;value=\"Clipboard Viewer Ignore\"", QByteArray(1, '\0'));
            data->setData("application/x-qt-windows-mime;value=\"ExcludeClipboardContentFromMonitorProcessing\"",
                          QByteArray(1, '\0'));
#endif
            QApplication::clipboard()->setMimeData(data);
            return QApplication::clipboard()->text() == "110";
        };
        pf::ui::Window w;
        QVERIFY(showWithSidebar(w));
        QTRY_VERIFY(w.isReady());
        auto input = nominalEditor(w);
        for (const auto& shortcut : {QKeySequence(Qt::CTRL | Qt::Key_V), QKeySequence(Qt::SHIFT | Qt::Key_Insert)})
        {
            w.pageButtons[0]->setFocus();
            QTRY_VERIFY_WITH_TIMEOUT(prepareClipboard(), 3000);
            QTest::mouseClick(input, Qt::LeftButton);
            QCOMPARE(input->selectedText(), input->text());
            QSignalSpy edits(input, &QLineEdit::textEdited);
            QTest::keySequence(input, shortcut);
            QCOMPARE(input->text(), QString("110"));
            QCOMPARE(edits.size(), 1);
            QCOMPARE(edits[0][0].toString(), QString("110"));
            QTest::mouseClick(input, Qt::LeftButton);
            QTest::keyClick(input, Qt::Key_Home);
            QTest::keyClick(input, Qt::Key_Delete);
            QCOMPARE(input->text(), QString("10")); // second click edits one character
        }
        w.pageButtons[0]->setFocus();
        QTest::mouseClick(input, Qt::LeftButton);
        QInputMethodEvent ime;
        ime.setCommitString("110");
        QApplication::sendEvent(input, &ime);
        QCOMPARE(input->text(), QString("110"));
        w.pageButtons[0]->setFocus();
        QTest::mouseClick(input, Qt::LeftButton);
        QApplication::clipboard()->setText("109");
        QTimer::singleShot(20, input,
                           []
                           {
                               auto menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                               if (!menu)
                                   return;
                               for (auto action : menu->actions())
                                   if (action->text() == "Вставить")
                                   {
                                       QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier,
                                                         menu->actionGeometry(action).center());
                                       return;
                                   }
                               menu->close();
                           });
        QContextMenuEvent context(QContextMenuEvent::Mouse, input->rect().center(),
                                  input->mapToGlobal(input->rect().center()));
        QApplication::sendEvent(input, &context);
        QCOMPARE(input->text(), QString("109"));
        QTRY_VERIFY(w.isReady());
    }
    void focusedStockDraftWhenClosingWindow()
    {
        auto window = std::make_unique<pf::ui::Window>();
        QVERIFY(showActive(*window));
        QTRY_VERIFY(window->isReady());
        window->selectMachiningSection(1);
        QTemporaryDir dir;
        QVERIFY(window->saveProject(dir.filePath("closing.pfpart")));
        auto* input = window->findChild<pf::ui::NumericEdit*>("parameter_stockDiameter");
        QVERIFY(input);
        input->setFocus();
        QTRY_VERIFY(input->hasFocus());
        QTest::keyClick(input, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClicks(input, "126");
        QVERIFY(input->isModified());
        QTimer::singleShot(0, [] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                box->reject();
        });
        QVERIFY(!window->close());
        QCOMPARE(window->parameters().n("stockDiameter"), 126.);
        QVERIFY(showActive(*window, false));
        input->setFocus();
        QTRY_VERIFY(input->hasFocus());
        QTest::keyClick(input, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClicks(input, "127");
        QVERIFY(input->isModified());
        // Direct deletion still delivers focus-out before Qt destroys the focused child.
        QSignalSpy finished(input, &QLineEdit::editingFinished);
        QPointer<QWidget> guarded(input);
        window.reset();
        QVERIFY(guarded.isNull());
        QCOMPARE(finished.count(), 1);
    }
    void rapidClicksAndHoverInput()
    {
        pf::ui::Window w;
        QVERIFY(showWithSidebar(w));
        QTRY_VERIFY(w.isReady());
        for (int page : {0, 1})
        {
            if (page == 1)
                w.selectMachiningSection(1);
            else
                w.selectPage(0);
            auto input = page == 0 ? nominalEditor(w) : w.findChild<pf::ui::NumericEdit*>("parameter_stockDiameter");
            w.pageButtons[page]->setFocus();
            auto native = input->window()->windowHandle();
            const auto point = input->mapTo(input->window(), input->rect().center());
            QTest::mouseClick(native, Qt::LeftButton, Qt::NoModifier, point, 1);
            QTest::mouseMove(native, point + QPoint(20, 0), 1);
            QCOMPARE(input->hasSelectedText(), page == 0);
            QTest::keyClicks(input, page == 0 ? "110" : "126");
            QCOMPARE(input->text(), page == 0 ? QString("110") : QString("126"));
            QTest::mouseDClick(native, Qt::LeftButton, Qt::NoModifier, point, 1);
            QVERIFY(!input->hasSelectedText());
            QTest::keyClick(input, Qt::Key_Home);
            QTest::keyClick(input, Qt::Key_Delete);
            QCOMPARE(input->text(), page == 0 ? QString("10") : QString("26"));
            QTest::keyClick(input, Qt::Key_A, Qt::ControlModifier);
            QCOMPARE(input->selectedText(), input->text());
            QTest::keyClicks(input, page == 0 ? "110" : "126");
            QTRY_VERIFY(w.isReady());
        }
    }
    void deviationsSelectOnFirstClick()
    {
        pf::ui::Window w;
        QVERIFY(showWithSidebar(w));
        QTRY_VERIFY(w.isReady());
        w.part->openDimension("length");
        auto* pane = w.part->dimensionPane();
        QTest::mouseClick(pane->toleranceToggle, Qt::LeftButton);
        QVERIFY(pane->standards->isVisible());
        QCOMPARE(QApplication::focusWidget(), pane->upper);
        const QVector<pf::ui::NumericEdit*> inputs = {pane->upper, pane->lower};
        const QStringList values = {"0.22", "-0.22"};
        for (int i = 0; i < inputs.size(); ++i)
        {
            auto* input = inputs[i];
            const auto click = input->mapTo(&w, input->rect().center());
            const auto original = input->text();
            QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, click);
            QCOMPARE(input->selectedText(), original);
            QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, click);
            QVERIFY(!input->hasSelectedText());
            auto expected = original;
            expected.insert(input->cursorPosition(), "7");
            QTest::keyClicks(input, "7");
            QCOMPARE(input->text(), expected);
            QTest::keyClick(input, Qt::Key_Z, Qt::ControlModifier);
            QCOMPARE(input->text(), original);
            w.pageButtons[0]->setFocus();
            QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier, click);
            QCOMPARE(input->selectedText(), original);
            QTest::keyClicks(input, values[i]);
            QCOMPARE(input->text(), values[i]);
            QTRY_VERIFY(w.isReady());
        }
    }
    void replacementAfterDoubleClickFocusReturn()
    {
        pf::ui::Window w;
        QVERIFY(showWithSidebar(w));
        QTRY_VERIFY(w.isReady());
        w.part->openDimension("length");
        auto input = w.part->dimensionPane()->nominal;
        auto native = w.windowHandle();
        QTRY_COMPARE(w.childAt(input->mapTo(&w, input->rect().center())), input);
        const auto point = input->mapTo(&w, input->rect().center());
        QTest::mouseClick(native, Qt::LeftButton, Qt::NoModifier, point); // Clear prior native double-click timing.
        w.pageButtons[0]->setFocus();
        QTest::mouseClick(native, Qt::LeftButton, Qt::NoModifier, point, 1);
        QCOMPARE(input->selectedText(), input->text());
        struct Counter final : QObject
        {
            int doubles = 0;
            bool eventFilter(QObject*, QEvent* e) override
            {
                if (e->type() == QEvent::MouseButtonDblClick)
                    ++doubles;
                return false;
            }
        } counter;
        input->installEventFilter(&counter);
        w.pageButtons[0]->setFocus();
        QTest::mouseClick(native, Qt::LeftButton, Qt::NoModifier, point, 1);
        QCOMPARE(counter.doubles, 1);
        QCOMPARE(input->selectedText(), input->text());
        QTest::keyClicks(input, "110");
        QCOMPARE(input->text(), QString("110"));
        QTRY_VERIFY(w.isReady());
    }
    void stableViewButtonsAndMetadataReadout()
    {
        pf::ui::Window w;
        QVERIFY(showWithSidebar(w));
        QTRY_VERIFY(w.isReady());
        auto two = w.findChild<QToolButton*>("view2D");
        auto three = w.findChild<QToolButton*>("view3D");
        auto section = w.findChild<QAction*>("modelSection");
        const auto twoPosition = two->mapTo(&w, QPoint());
        const auto threePosition = three->mapTo(&w, QPoint());
        for (int repeat = 0; repeat < 3; ++repeat)
        {
            QTest::mouseClick(three, Qt::LeftButton);
            QApplication::processEvents();
            QCOMPARE(two->mapTo(&w, QPoint()), twoPosition);
            QCOMPARE(three->mapTo(&w, QPoint()), threePosition);
            QVERIFY2(three->isChecked() && !two->menu(), qPrintable(QString("Cycle %1, 3D geometry %2 x %3, active %4")
                .arg(repeat).arg(three->width()).arg(three->height()).arg(three->isChecked())));
            QVERIFY(three->menu() && three->menu()->actions().contains(section));
            if (repeat == 0)
            {
                auto* menu = three->menu();
                QTest::mouseClick(three, Qt::LeftButton, {}, {three->width() - 3, three->height() / 2});
                QTRY_VERIFY(menu->isVisible());
                screenshot(*menu, "view-options-3d");
                QTest::mouseClick(menu, Qt::LeftButton, {}, menu->actionGeometry(section).center());
                QTRY_VERIFY(section->isChecked());
                screenshot(w, "section-toolbar-3d");
            }
            QTest::mouseClick(two, Qt::LeftButton);
            QApplication::processEvents();
            QCOMPARE(two->mapTo(&w, QPoint()), twoPosition);
            QCOMPARE(three->mapTo(&w, QPoint()), threePosition);
        }
        w.editValue("partName", "Long part name with a deliberately hidden ending");
        w.selectDocumentationSection(2);
        w.process->focusField("partName");
        auto name = w.findChild<pf::ui::NumericEdit*>("parameter_partName");
        QVERIFY(name->width() >= 200);
        QTest::keyClick(name, Qt::Key_End);
        w.pageButtons[0]->setFocus();
        QCOMPARE(name->cursorPosition(), 0);
        QVERIFY(!name->hasSelectedText());
        screenshot(w, "metadata-prefix-and-width");
    }
    void dimensionOpensOnReleaseAndDefaultMetadata()
    {
        pf::ui::Window w;
        QVERIFY(showWithSidebar(w));
        QTRY_VERIFY(w.isReady());
        QVERIFY(!w.windowIcon().isNull());
        QVERIFY(w.windowIcon().availableSizes().contains(QSize(32, 32)));
        auto button = w.findChild<QToolButton*>("dimension_length");
        QVERIFY(button);
        QTest::mousePress(button, Qt::LeftButton);
        QVERIFY(!w.part->dimensionPane());
        QTest::mouseRelease(button, Qt::LeftButton);
        QVERIFY(w.part->dimensionPane());
        w.part->closeDimension();
        QTest::mousePress(button, Qt::LeftButton);
        QTest::mouseRelease(button, Qt::LeftButton, Qt::NoModifier, QPoint(-5, -5));
        QVERIFY(!w.part->dimensionPane());
        const auto canvas = w.part->canvas;
        const auto hit = canvas->dimensionBounds("length").center().toPoint();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, hit);
        QVERIFY(!w.part->dimensionPane());
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, hit);
        QVERIFY(w.part->dimensionPane());
        w.part->closeDimension();
        const auto outside = QPoint(2, 2);
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, hit);
        QTest::mouseMove(canvas, outside);
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, outside);
        QVERIFY(!w.part->dimensionPane());
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, hit);
        QTest::mouseMove(canvas, outside);
        QTest::mouseMove(canvas, hit);
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, hit);
        QVERIFY(!w.part->dimensionPane());
        QTest::mouseClick(button, Qt::LeftButton);
        QVERIFY(w.part->dimensionPane());
        w.part->closeDimension();
        w.selectDocumentationSection(2);
        w.process->focusField("organization");
        const auto organization = w.findChild<pf::ui::NumericEdit*>("parameter_organization");
        QCOMPARE(organization->text(), QString("МГТУ «СТАНКИН»"));
        QVERIFY(organization->property("preset").toBool());
        w.pageButtons[0]->setFocus();
        screenshot(w, "personal-default-metadata");
        for (auto input : w.findChildren<pf::ui::NumericEdit*>())
            QVERIFY(input->alignment().testFlag(Qt::AlignLeft));
        const auto initialPrograms = w.currentProject()->programs;
        QTest::mouseClick(organization, Qt::LeftButton);
        QTest::keyClicks(organization, "My workshop");
        QTRY_COMPARE(w.parameters().s("organization"), QString("My workshop"));
        QVERIFY(!organization->property("preset").toBool());
        QTemporaryDir folder;
        QVERIFY(w.saveProject(folder.filePath("project.json")));
        pf::ui::Window reopened;
        QVERIFY(reopened.openProject(folder.filePath("project.json")));
        QCOMPARE(reopened.parameters().s("organization"), QString("My workshop"));
        QTRY_VERIFY(reopened.isReady());
        QCOMPARE(reopened.currentProject()->programs, initialPrograms);
        QCOMPARE(reopened.parameters().s("developer"), QString("Худяков Е. Н."));
        QCOMPARE(reopened.parameters().s("checker"), QString("Абросимов М. А."));
    }
    void explicitSelectionKeepsItsAnchor()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        auto input = new pf::ui::NumericEdit(&w);
        input->setText("0123456789");
        input->setAlignment(Qt::AlignLeft);
        input->setGeometry(350, 60, 240, 34);
        input->show();
        input->setFocus();
        QTest::mouseClick(input, Qt::LeftButton);
        QTest::mouseClick(input, Qt::LeftButton);
        QTest::keyClick(input, Qt::Key_Home);
        QTest::keyClick(input, Qt::Key_Right);
        QTest::keyClick(input, Qt::Key_Right);
        input->grab();
        const auto pointFor = [input, &w](int position)
        {
            int first = -1, last = -1;
            for (int x = 0; x < input->width(); ++x)
                if (input->cursorPositionAt(QPoint(x, input->height() / 2)) == position)
                {
                    if (first < 0)
                        first = x;
                    last = x;
                }
            return input->mapTo(&w, QPoint((first + last) / 2, input->height() / 2));
        };
        QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::ShiftModifier, pointFor(6));
        QCOMPARE(input->selectedText(), QString("2345"));
        QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::ShiftModifier, pointFor(8));
        QCOMPARE(input->selectedText(), QString("234567"));
        QTest::mousePress(w.windowHandle(), Qt::LeftButton, Qt::ShiftModifier, pointFor(7));
        QTest::mouseMove(w.windowHandle(), pointFor(9));
        QTest::mouseRelease(w.windowHandle(), Qt::LeftButton, Qt::ShiftModifier, pointFor(9));
        QCOMPARE(input->selectedText(), QString("2345678"));
        QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::ShiftModifier, pointFor(1));
        QCOMPARE(input->selectedText(), QString("1"));
        QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::ShiftModifier, pointFor(0));
        QCOMPARE(input->selectedText(), QString("01"));
    }
    void readableChoicePopups()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        const auto checkPopup = [this](pf::ui::ChoiceList* choice, const QString& name)
        {
            const auto hit = choice->isEditable() ? QPoint(choice->width() - 12, choice->height() / 2)
                                                  : choice->rect().center();
            const auto point = choice->mapTo(choice->window(), hit);
            QTest::mouseClick(choice->window()->windowHandle(), Qt::LeftButton, Qt::NoModifier, point);
            QTRY_VERIFY(choice->view()->isVisible());
            QRect previous;
            for (int row = 0; row < choice->count(); ++row)
            {
                const auto rect = choice->view()->visualRect(choice->model()->index(row, 0));
                QCOMPARE(rect.height(), 30);
                QVERIFY(choice->view()->viewport()->rect().contains(rect));
                QVERIFY(!previous.intersects(rect));
                previous = rect;
            }
            const auto popup = choice->view()->window();
            QVERIFY(popup->geometry().top() >= choice->mapToGlobal(QPoint(0, choice->height())).y() ||
                    popup->geometry().bottom() <= choice->mapToGlobal(QPoint()).y());
            if (!output.isEmpty())
                QVERIFY(popup->grab().save(QDir(output).filePath(name + ".png")));
            QTest::keyClick(popup->windowHandle(), Qt::Key_Escape);
            QTRY_VERIFY(!choice->view()->isVisible());
        };
        checkPopup(w.controller, "choice-controller");
        w.selectMachiningSection(1);
        QVERIFY(w.process->setupChoice->button(0)->isVisible());
        w.selectDocumentationSection(2);
        w.process->focusField("material");
        checkPopup(w.findChild<pf::ui::ChoiceList*>("materialChoices"), "choice-steel");
    }
    void allStandardTolerancesReachable()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        for (const auto& descriptor : pf::dimensions())
        {
            w.part->openDimension(descriptor.key);
            auto pane = w.part->dimensionPane();
            showGrades(pane);
            QVERIFY(w.part->dimensionPanel()->findChild<QFrame*>("dimensionEditorCard")->isAncestorOf(pane));
            QVERIFY(!pane->standards->horizontalScrollBar()->isVisible());
            if (descriptor.key == "boreDiameter")
            {
                QCOMPARE(pane->standards->item(0, 0)->text(), QString("H6"));
                QCOMPARE(pane->standards->item(0, 0)->data(Qt::UserRole + 3).toString(), QString("0…+0,016"));
                chooseStandard(pane, "H6");
                QCOMPARE(pane->upper->text(), QString("0,016"));
                QCOMPARE(pane->lower->text(), QString("0"));
                chooseStandard(pane, "JS6");
                QCOMPARE(pane->standards->item(0, 1)->data(Qt::UserRole + 3).toString(), QString("±0,008"));
                QCOMPARE(pane->upper->text(), QString("0,008"));
                QCOMPARE(pane->lower->text(), QString("-0,008"));
            }
            for (int row = 0; row < pane->standards->rowCount(); ++row)
                for (int col = 0; col < pane->standards->columnCount(); ++col)
                {
                    auto* item = pane->standards->item(row, col);
                    pane->standards->scrollToItem(item);
                    QVERIFY(pane->standards->viewport()->rect().contains(pane->standards->visualItemRect(item)));
                }
            chooseStandard(pane, descriptor.positions.last() + "16");
            QCOMPARE(w.parameters().s(descriptor.designation), descriptor.positions.last() + "16");
            if (!output.isEmpty())
                QVERIFY(pane->grab().save(QDir(output).filePath("all-tolerances-" + descriptor.key + ".png")));
            w.part->closeDimension();
        }
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/three-land-shaft.step")));
        const auto shaft = pf::profileOf(w.parameters());
        auto* diameter = profileEditor(w, shaft.outer.last().id + "/diameter");
        QVERIFY(diameter);
        QCOMPARE(diameter->nominal->text(), QString("64"));
        QCOMPARE(diameter->standards->item(0, 0)->data(Qt::UserRole + 3).toString(), QString("−0,019…0"));
        QCOMPARE(diameter->standards->item(0, 1)->data(Qt::UserRole + 3).toString(), QString("±0,0095"));
        chooseStandard(diameter, "js14");
        QCOMPARE(diameter->upper->text(), QString("0,37"));
        QCOMPARE(diameter->lower->text(), QString("-0,37"));
        if (!output.isEmpty())
            QVERIFY(diameter->parentWidget()->grab().save(QDir(output).filePath("shaft-64-options.png")));
    }
    void editableStockAndReadablePreviousNc()
    {
        pf::ui::Window w;
        QTemporaryDir folder;
        QVERIFY(showWithSidebar(w));
        QTRY_VERIFY(w.isReady());
        QVERIFY(w.parameters().b("autoStock"));
        QVERIFY(w.part->findChild<QAction*>("drawingTolerances")->isChecked());
        w.selectMachiningSection(1);
        auto bore = w.findChild<pf::ui::NumericEdit*>("parameter_stockBore");
        QVERIFY(bore->isEnabled());
        QTest::mouseClick(bore, Qt::LeftButton);
        QTest::keyClicks(bore, "44");
        QVERIFY(w.parameters().b("autoStock"));
        QTest::keyClick(bore, Qt::Key_Return);
        QTRY_VERIFY(w.isReady());
        QVERIFY(!w.parameters().b("autoStock"));
        QCOMPARE(w.parameters().n("stockBore"), 44.);
        w.editValue("stockBore", "-");
        QVERIFY(!w.isReady());
        QVERIFY(!w.parameters().b("autoStock"));
        w.selectPage(1);
        QVERIFY(w.inspection->code->isReadOnly());
        QVERIFY(w.inspection->code->isEnabled());
        QVERIFY(w.inspection->manager->isEnabled());
        QVERIFY(w.inspection->trajectory->isEnabled());
        QCOMPARE(w.inspection->code->palette().color(QPalette::Text), pf::ui::ink());
        for (int setup : {1, 0})
        {
            w.inspection->setSetup(setup);
            QVERIFY(!w.inspection->code->toPlainText().isEmpty());
            QCOMPARE(w.process->setupChoice->currentIndex(), setup);
        }
        const auto origin = w.inspection->trajectory->projectPoint(0, 0);
        QTest::mousePress(w.inspection->trajectory, Qt::MiddleButton, Qt::NoModifier, QPoint(30, 50));
        QTest::mouseMove(w.inspection->trajectory, QPoint(65, 70));
        QTest::mouseRelease(w.inspection->trajectory, Qt::MiddleButton, Qt::NoModifier, QPoint(65, 70));
        QCOMPARE(w.inspection->trajectory->projectPoint(0, 0), origin + QPointF(35, 20));
        QVERIFY(!w.exportTo(folder.path()));
        QVERIFY(QDir(folder.path()).entryList(QDir::Files).isEmpty());
        screenshot(w, "previous-nc-during-invalid-input");
        w.editValue("stockBore", "40");
        QCOMPARE(w.parameters().n("stockBore"), 40.);
        QCOMPARE(bore->text(), QString("40"));
        const auto errors = pf::validate(w.parameters());
        QVERIFY(std::any_of(errors.begin(), errors.end(), [](const auto& error)
                            { return error.field == "clearanceX" && error.message.contains("44"); }));
        w.selectMachiningSection(1);
        const auto before = w.process->diagram->grab().toImage();
        w.pageButtons[0]->setFocus();
        QTest::mouseClick(bore, Qt::LeftButton);
        QTest::keyClicks(bore, "20");
        QTest::keyClick(bore, Qt::Key_Return);
        QCOMPARE(w.parameters().n("stockBore"), 20.);
        QCOMPARE(bore->text(), QString("20"));
        QVERIFY(!w.parameters().b("autoStock"));
        QVERIFY(w.process->diagram->grab().toImage() != before);
        QVERIFY(!w.exportTo(folder.path()));
        QVERIFY(QDir(folder.path()).entryList(QDir::Files).isEmpty());
        screenshot(w, "manual-stock-bore-tool-incompatible");
        QTest::mouseClick(w.process->resetStock, Qt::LeftButton);
        QTRY_VERIFY(w.isReady());
        QVERIFY(w.parameters().b("autoStock"));
        QCOMPARE(w.parameters().n("stockBore"), 45.);
        w.editValue("stockBore", "-");
        QTest::mouseClick(w.process->resetStock, Qt::LeftButton);
        QTRY_VERIFY(w.isReady());
        QVERIFY(bore->text() != "-");
    }
    void steelPresetsAndCustomMaterial()
    {
        pf::ui::Window w;
        QTemporaryDir folder;
        QVERIFY(showWithSidebar(w));
        QTRY_VERIFY(w.isReady());
        w.selectDocumentationSection(2);
        w.process->focusField("material");
        auto choices = w.findChild<pf::ui::ChoiceList*>("materialChoices");
        QVERIFY(choices && choices->isEditable());
        QCOMPARE(choices->count(), 6);
        const auto before = w.parameters();
        chooseFromList(choices, 2);
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().s("material"), QString("Сталь 40Х"));
        auto expected = before;
        expected.set("material", "Сталь 40Х");
        QCOMPARE(w.parameters(), expected); // Selecting a grade does not silently alter cutting modes.
        auto input = choices->lineEdit();
        w.pageButtons[0]->setFocus();
        QTest::mouseClick(input, Qt::LeftButton);
        QTest::keyClicks(input, "Custom steel 17");
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().s("material"), QString("Custom steel 17"));
        QVERIFY(w.saveProject(folder.filePath("material.json")));
        QVERIFY(w.openProject(folder.filePath("material.json")));
        QTRY_VERIFY(w.isReady());
        QVERIFY(atNavigationSection(w, 0, 0));
        w.selectDocumentationSection(2);
        w.process->focusField("material");
        QCOMPARE(choices->currentText(), QString("Custom steel 17"));
        chooseFromList(choices, 5);
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().s("material"), QString("Сталь 12Х18Н10Т"));
        QVERIFY(w.exportTo(folder.path()));
        screenshot(w, "steel-material-choice");
    }
    void automaticPartFitAndStableExport()
    {
        QTemporaryDir folder;
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        QTest::mouseClick(w.process->resetStock, Qt::LeftButton);
        QTRY_VERIFY(w.isReady());
        QVERIFY(!w.findChild<QToolButton*>("fitPart"));
        auto canvas = w.part->canvas;
        auto* closeList = w.part->dimensionPanel()->findChild<QToolButton*>("hideDimensions");
        QVERIFY(closeList && closeList->isVisible());
        QTest::mouseClick(closeList, Qt::LeftButton);
        QApplication::processEvents();
        canvas->repaint();
        const auto pixelsPerMm = [&] { return QLineF(canvas->projectPoint(0, 0), canvas->projectPoint(1, 0)).length(); };
        const auto originalScale = pixelsPerMm();
        const auto originalWidth = canvas->width();
        showDimensions(w);
        QTRY_VERIFY(canvas->width() < originalWidth);
        const auto widthWithList = canvas->width();
        w.part->openDimension("length");
        QTRY_VERIFY(w.part->dimensionPane()->isVisible() && canvas->width() <= widthWithList);
        // Render the resized canvas even if another window covers it during the suite.
        QVERIFY(!canvas->grab().isNull());
        QVERIFY(pixelsPerMm() > 0 && pixelsPerMm() <= originalScale + 1e-9);
        QVERIFY(canvas->rect().contains(canvas->edgePoint("length").toPoint()));
        QVERIFY2(canvas->rect().contains(canvas->edgePoint("flangeDiameter").toPoint()),
                 qPrintable(QString("Canvas %1, flange %2")
                                .arg(QDebug::toString(canvas->rect()), QDebug::toString(canvas->edgePoint("flangeDiameter")))));
        w.part->closeDimension();
        QTRY_COMPARE(canvas->width(), widthWithList);
        QVERIFY(w.part->dimensionPanel()->findChild<QLabel*>("dimensionListTitle"));
        QVERIFY(closeList && closeList->isVisible());
        QTest::mouseClick(closeList, Qt::LeftButton);
        QTRY_COMPARE(canvas->width(), originalWidth);
        canvas->repaint();
        QCOMPARE(pixelsPerMm(), originalScale);
        w.editValue("flangeDiameter", "200");
        QVERIFY(w.exportButton->isEnabled());
        QVERIFY(!w.isReady());
        QVERIFY(w.exportTo(folder.path())); // capture the current dimensions before debounce finishes
        QCOMPARE(w.currentProject()->parameters.n("flangeDiameter"), 200.);
        for (const auto& program : w.currentProject()->programs)
        {
            QFile file(folder.filePath("Комплект 1/" + program.fileName));
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(QString::fromUtf8(file.readAll()), program.text);
        }
        canvas->repaint();
        QVERIFY(std::abs(canvas->projectPoint(-w.parameters().n("length") / 2, 0).x() - canvas->width() / 2.) < .01);
        QVERIFY(QLineF(canvas->projectPoint(0, 0), canvas->projectPoint(1, 0)).length() < originalScale);
        QVERIFY(canvas->rect().contains(canvas->edgePoint("flangeDiameter").toPoint()));
        w.editValue("flangeDiameter", "-");
        QVERIFY(w.exportButton->isEnabled());
        QVERIFY(!w.exportTo(folder.filePath("invalid")));
        QVERIFY(!QDir(folder.filePath("invalid")).exists());
    }
    void ncBranchClicksToggleOnce()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto result = pf::generate(pf::importStep(root.filePath("Модели/Втулка с расточкой 28 мм.step")));
        QVERIFY(result.ok());
        pf::ui::InspectionView view;
        placeOnPrimary(view);
        view.resize(1120, 600);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        view.setProject(*result.project);
        auto* tree = view.manager;
        auto* setup = tree->topLevelItem(0);
        QVERIFY(setup && setup->isExpanded() && setup->childCount() > 1);
        auto* step = setup->child(1);
        auto* passes = step->child(step->childCount() - 1);
        QVERIFY(passes && passes->text(0).startsWith("Проходы"));
        QSignalSpy opened(tree, &QTreeWidget::itemExpanded);
        QSignalSpy closed(tree, &QTreeWidget::itemCollapsed);
        const auto clicks = [&](QTreeWidgetItem* item, int count)
        {
            const auto row = tree->visualItemRect(item);
            const QPoint arrow(row.left() - tree->indentation() / 2, row.center().y());
            QVERIFY(tree->viewport()->rect().contains(arrow));
            const auto point = tree->viewport()->mapTo(&view, arrow);
            for (int i = 0; i < count; ++i)
            {
                const bool before = item->isExpanded();
                const auto signalsBefore = opened.size() + closed.size();
                // QWindow, unlike a direct viewport click, delivers the double-click event.
                QTest::mouseClick(view.windowHandle(), Qt::LeftButton, Qt::NoModifier, point, 10);
                QCOMPARE(item->isExpanded(), !before);
                QCOMPARE(opened.size() + closed.size(), signalsBefore + 1);
            }
        };
        clicks(setup, 6);
        clicks(step, 5);
        clicks(passes, 6);
        QVERIFY(passes->childCount() > 0);
    }

    void ncAutomaticBranchesStayCompact()
    {
        const auto result = pf::generate(pf::importStep(QFINDTESTDATA("data/step/three-land-shaft.step")));
        QVERIFY(result.ok());
        const auto& steps = result.project->programs.first().transitions;
        pf::ui::MachiningTree tree(nullptr);
        tree.rebuild(*result.project, 0);
        auto* setup = tree.topLevelItem(0);
        QVERIFY(setup && steps.size() >= 3);
        const auto follow = [&](int row)
        {
            const auto& step = steps[row];
            QVERIFY(!step.blocks.isEmpty());
            tree.follow(0, {step.id}, step.blocks.first());
            QVERIFY(setup->child(row)->isExpanded());
            QCOMPARE(tree.currentItem()->parent()->parent(), setup->child(row));
        };
        auto* manual = setup->child(0);
        manual->setExpanded(true);
        auto* passes = manual->child(manual->childCount() - 1);
        QVERIFY(passes && !passes->isExpanded());
        follow(0);
        QVERIFY(passes->isExpanded());
        follow(1);
        QVERIFY(manual->isExpanded() && !passes->isExpanded());
        follow(2);
        QVERIFY(!setup->child(1)->isExpanded() && manual->isExpanded());
        setup->child(2)->setExpanded(false);
        setup->child(2)->setExpanded(true);
        follow(1);
        QVERIFY(setup->child(2)->isExpanded() && manual->isExpanded());
        tree.rebuild(*result.project, 0);
        setup = tree.topLevelItem(0);
        follow(0);
        follow(2);
        QVERIFY(!setup->child(0)->isExpanded() && !setup->child(1)->isExpanded());
    }

    void ncMachiningTreeAndProjection()
    {
        auto parameters = pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"));
        parameters.set("autoStockDiameter", false);
        parameters.set("stockDiameter", pf::profileOf(parameters).largestOuterLimit() + 12.);
        const auto result = pf::generate(parameters);
        QVERIFY(result.ok());
        auto project = *result.project;
        auto& program = project.programs.front();
        int row = -1;
        for (int i = 0; i < program.transitions.size(); ++i)
            if (program.transitions[i].kind == "outer" && program.transitions[i].strokes.size() >= 2)
                row = i;
        QVERIFY(row >= 0);
        auto& step = program.transitions[row];
        // Changing the caption or using identical feed values cannot change a stage.
        step.title = "Наружный диаметр";
        pf::ui::InspectionView view;
        placeOnPrimary(view);
        view.resize(1260, 810);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        view.setProject(project);
        auto* path = view.trajectory;
        auto* tree = view.findChild<QTreeWidget*>("machiningTree");
        QVERIFY(!view.findChild<QCheckBox*>("halfSection"));
        auto* rough = view.findChild<QToolButton*>("showRoughing");
        auto* finish = view.findChild<QToolButton*>("showFinishing");
        auto* summary = view.findChild<QLabel*>("ncProgramTitle");
        auto* solid = view.findChild<pf::ui::Part3D*>("trajectory3D");
        const auto button = [&](const char* id) { return view.findChild<QToolButton*>(id); };
        QVERIFY(tree && rough && finish && summary && solid);
        QTRY_VERIFY2(path->isVisible() && path->width() > 350,
                     qPrintable(QString("View %1, tree %2, trajectory %3, program %4, scale %5")
                                   .arg(view.width()).arg(tree->width()).arg(path->width())
                                   .arg(view.code->width()).arg(view.devicePixelRatioF())));
        const auto zero = [&] { return path->projectPoint(0, 0); };
        const auto radius = parameters.n("stockDiameter") / 2;
        QVERIFY(path->rect().contains(path->projectPoint(0, radius).toPoint()));
        QVERIFY(path->rect().contains(path->projectPoint(0, -radius).toPoint()));
        QVERIFY(!rough->icon().isNull() && !finish->icon().isNull());
        QVERIFY(pf::ui::stageColor(pf::ui::PathStage::Rough) != pf::ui::stageColor(pf::ui::PathStage::Finish));
        QCOMPARE(pf::ui::pathStage(step), pf::ui::PathStage::Rough);
        QVERIFY(std::any_of(program.transitions.cbegin(), program.transitions.cend(),
            [](const auto& t) { return pf::ui::pathStage(t) == pf::ui::PathStage::Finish; }));
        QTRY_VERIFY(tree->isVisible());
        QVERIFY(!button("showMachiningTree") && !button("showTransitionTable"));
        QCOMPARE(tree->topLevelItemCount(), project.programs.size());
        auto* operation = tree->topLevelItem(0);
        QCOMPARE(operation->childCount(), program.transitions.size());
        auto* branch = operation->child(row);
        QVERIFY(branch && branch->childCount() >= 4);
        branch->setExpanded(true);
        QVERIFY(branch->child(0)->text(0).contains(step.tool + " D"));
        auto* passes = branch->child(branch->childCount() - 1);
        passes->setExpanded(true);
        QCOMPARE(passes->childCount(), step.strokes.size());
        auto* pass = passes->child(0);
        tree->scrollToItem(pass);
        QApplication::processEvents();
        const auto click = [&](QTreeWidgetItem* item)
        {
            tree->scrollToItem(item);
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, tree->visualItemRect(item).center());
        };
        const auto point = zero();
        click(pass);
        QCOMPARE(view.selectedTransitions(), QSet<QString>{step.id});
        QCOMPARE(view.code->extraSelections().size(), step.strokes[0].moveCount);
        QCOMPARE(zero(), point);
        {
            const auto saved = QSettings().value("appearance/theme", "system").toString();
            const auto restore = qScopeGuard([&] { pf::ui::applyTheme(saved); });
            const QPersistentModelIndex current(tree->currentIndex());
            pf::ui::applyTheme(pf::ui::dark() ? "light" : "dark");
            QApplication::processEvents();
            QVERIFY(current.isValid() && current == tree->currentIndex());
            QVERIFY(branch->isExpanded() && passes->isExpanded());
            const auto icon = branch->icon(0).pixmap(QSize(16, 16), 2.).toImage();
            QVERIFY(!icon.isNull());
            QCOMPARE(icon.pixelColor(icon.width() / 2, icon.height() / 2), pf::ui::stageColor(pf::ui::pathStage(step)));
            QCOMPARE(view.selectedTransitions(), QSet<QString>{step.id});
            QCOMPARE(view.code->extraSelections().size(), step.strokes[0].moveCount);
        }
        const auto& moves = program.verification.moves;
        const auto it = std::find_if(moves.cbegin(), moves.cend(), [&](const auto& m)
                                     { return m.physicalLine == view.code->textCursor().blockNumber() + 1; });
        QVERIFY(it != moves.cend() && it != moves.cbegin() && it->mode == "G1");
        QVERIFY(step.blocks.contains(it->line));
        const auto frame = it->line;
        const auto middle = QPointF(((it - 1)->z + it->z) * .5, ((it - 1)->x + it->x) * .25);
        const auto active = "N" + QString::number(frame) + " ";
        QVERIFY(summary->toolTip().startsWith(active));
        const auto scale = [&] { return QLineF(zero(), path->projectPoint(-1, 0)).length(); };
        const double originalScale = scale();
        QVERIFY(button("fitSelection")->isEnabled());
        button("fitSelection")->click();
        QVERIFY(scale() > originalScale);
        QVERIFY(path->rect().contains(path->projectPoint(it->z, it->x / 2).toPoint()));
        QVERIFY(path->rect().contains(path->projectPoint((it - 1)->z, (it - 1)->x / 2).toPoint()));
        button("fitTrajectory")->click();
        QCOMPARE(zero(), point);
        QCOMPARE(view.code->textCursor().blockNumber() + 1, it->physicalLine);
        auto* viewButton = button("trajectoryView3D");
        QTest::mouseClick(viewButton, Qt::RightButton);
        QTRY_VERIFY(solid->isVisible() && solid->isValid());
        QTRY_VERIFY(viewButton->menu() && viewButton->menu()->isVisible());
        viewButton->menu()->close();
        auto* section = view.findChild<QAction*>("trajectorymodelSection");
        QVERIFY(section && section->isChecked());
        section->setChecked(false);
        button("trajectoryView2D")->click();
        button("trajectoryView3D")->click();
        QVERIFY(!section->isChecked());
        section->setChecked(true);
        const auto center = solid->rect().center();
        QTest::mousePress(solid, Qt::LeftButton, Qt::NoModifier, center);
        QTest::mouseMove(solid, center + QPoint(-70, 53), 15);
        QTest::mouseRelease(solid, Qt::LeftButton, Qt::NoModifier, center + QPoint(-70, 53));
        const auto image = solid->grabFramebuffer();
        const auto at = solid->setupProjection().map(middle);
        QVERIFY(solid->rect().contains(at.toPoint()));
        const auto target = pf::ui::stageColor(pf::ui::PathStage::Rough);
        bool hasStroke = false;
        for (int dx = -4; dx <= 4; ++dx)
            for (int dy = -4; dy <= 4; ++dy)
            {
                const auto px = (at * solid->devicePixelRatioF()).toPoint() + QPoint(dx, dy);
                if (!image.valid(px))
                    continue;
                const auto sample = image.pixelColor(px);
                hasStroke |= std::abs(sample.red() - target.red()) + std::abs(sample.green() - target.green()) +
                                 std::abs(sample.blue() - target.blue()) < 50;
            }
        QVERIFY(hasStroke);
        button("fitSelection")->click();
        QVERIFY(QLineF(solid->setupProjection().map(middle), QRectF(solid->rect()).center()).length() < .01);
        QCOMPARE(view.code->textCursor().blockNumber() + 1, it->physicalLine);
        button("fitTrajectory")->click();
        QVERIFY(QLineF(solid->setupProjection().map(middle), at).length() < .01);
        QSignalSpy picked(path, &pf::ui::TrajectoryCanvas::blockClicked);
        const QPoint offset(-41, 28);
        const auto pose = solid->viewRotation();
        QTest::mousePress(solid, Qt::MiddleButton, Qt::NoModifier, center);
        QTest::mouseMove(solid, center + offset, 10);
        QTest::mouseRelease(solid, Qt::MiddleButton, Qt::NoModifier, center + offset);
        const auto shifted = solid->setupProjection().map(middle);
        QVERIFY(QLineF(shifted, at + offset).length() < .01);
        const auto priorScale = solid->setupProjection().determinant();
        QWheelEvent wheel(shifted, solid->mapToGlobal(shifted), {}, {0, 240}, Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(solid, &wheel);
        QVERIFY(QLineF(solid->setupProjection().map(middle), shifted).length() < .01);
        QVERIFY(std::abs(solid->setupProjection().determinant()) > std::abs(priorScale));
        QCOMPARE(solid->viewRotation(), pose);
        QCOMPARE(picked.size(), 0);
        solid->grabFramebuffer();
        QTest::mouseClick(solid, Qt::LeftButton, Qt::NoModifier, shifted.toPoint());
        QTest::mouseDClick(solid, Qt::MiddleButton, Qt::NoModifier, center);
        QVERIFY(QLineF(solid->setupProjection().map(middle), at).length() < .01);
        QCOMPARE(picked.size(), 1);
        QCOMPARE(picked.first().at(0).toInt(), frame);
        button("trajectoryView2D")->click();
        QTRY_VERIFY(!solid->isVisible());
        QCOMPARE(zero(), point);
        QVERIFY(summary->toolTip().startsWith(active));
        QCOMPARE(tree->currentItem(), pass);
        rough->click();
        QCOMPARE(view.selectedTransitions(), QSet<QString>{step.id});
        QVERIFY(!path->visibleMove(*it));
        QVERIFY(finish->isChecked());
        view.code->setTextCursor(QTextCursor(view.code->document()->findBlockByNumber(it->physicalLine)));
        view.code->setTextCursor(QTextCursor(view.code->document()->findBlockByNumber(it->physicalLine - 1)));
        QVERIFY(rough->isChecked() && path->visibleMove(*it));
        QCOMPARE(tree->currentItem(), pass);
        click(pass);
        QCOMPARE(view.code->extraSelections().size(), step.strokes[0].moveCount);
        QVERIFY(tree->topLevelItemCount() > 1);
        click(tree->topLevelItem(1));
        QCOMPARE(view.setupIndex(), 1);
        view.setSetup(0);
        QCOMPARE(view.code->extraSelections().size(), step.strokes[0].moveCount);
        QCOMPARE(tree->currentItem(), pass);
        // A paused block near the end should remain visible when the pane
        // gets shorter and the tree labels wrap to multiple lines.
        const auto& last = moves.last();
        view.code->setTextCursor(QTextCursor(view.code->document()->findBlockByNumber(last.physicalLine - 1)));
        auto* current = tree->currentItem();
        QVERIFY(current);
        view.resize(790, 415);
        QTRY_VERIFY(tree->viewport()->rect().contains(tree->visualItemRect(current).center()));
        QTRY_VERIFY(view.code->viewport()->rect().contains(view.code->cursorRect().center()));
        QCOMPARE(view.code->textCursor().blockNumber(), last.physicalLine - 1);
        QCOMPARE(tree->currentItem(), current);
        click(pass);
        QCOMPARE(view.code->extraSelections().size(), step.strokes[0].moveCount);
    }
    void ncCompactPlaybackBar()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        auto p = pf::importStep(root.filePath("Модели/Втулка с расточкой 28 мм.step"));
        const auto result = pf::generate(p);
        QVERIFY(result.ok());
        pf::ui::InspectionView view;
        // A narrow work area with the main navigation expanded.
        placeOnPrimary(view);
        view.resize(807, 475);
        view.show();
        view.setProject(*result.project);
        auto* bar = view.findChild<QWidget*>("inspectionModes");
        auto* playback = view.findChild<QWidget*>("ncPlayback");
        auto* expand = view.findChild<QToolButton*>("ncExpandAll");
        auto* drill = view.findChild<QToolButton*>("showDrilling");
        auto* scope = view.findChild<QWidget*>("trajectoryScope");
        auto* stages = view.findChild<QWidget*>("trajectoryStages");
        auto* dropdown = view.findChild<QPushButton*>("trajectoryFilters");
        auto* actions = view.findChild<QWidget*>("trajectoryToolbar");
        auto* title = view.findChild<QLabel*>("ncProgramTitle");
        QVERIFY(bar && playback && expand && drill && scope && stages && dropdown && dropdown->menu() && actions && title);
        const auto bounds = [bar](QWidget* group) { return QRect(group->mapTo(bar, QPoint()), group->size()); };
        const auto fits = [&]
        {
            QVector<QRect> occupied;
            if (scope->isVisible() != stages->isVisible() || !dropdown->isVisible() ||
                view.code->mapTo(&view, QPoint()).y() != bar->geometry().bottom() + 1 ||
                view.manager->mapTo(&view, QPoint()).y() != bar->geometry().bottom() + 1)
                return false;
            QList<QWidget*> groups{playback, expand, actions, title, dropdown};
            if (stages->isVisible())
                groups << scope << stages;
            for (auto* group : groups)
            {
                const auto box = bounds(group);
                if (!group->isVisible() || box.isEmpty() || !bar->rect().contains(box) ||
                    box.center().y() != bounds(playback).center().y())
                    return false;
                for (const auto& other : occupied)
                    if (other.intersects(box))
                        return false;
                occupied.append(box);
            }
            const auto* tree = view.manager;
            const int treeEnd = tree->mapTo(&view, tree->rect().topRight()).x() - bar->x();
            const int codeStart = view.code->mapTo(&view, QPoint()).x() - bar->x();
            if (bounds(title).left() < codeStart || bounds(title).left() - codeStart > 8 ||
                bounds(expand).left() <= bounds(playback).right() + pf::ui::ToolbarGroupGap ||
                std::abs(bounds(expand).right() - treeEnd) > 5 || bounds(actions).left() <= treeEnd ||
                bounds(actions).right() >= codeStart || bounds(actions).left() - treeEnd > 14 ||
                bounds(dropdown).left() <= bounds(actions).right() || bounds(dropdown).right() >= codeStart)
                return false;
            QVector<QRect> filters;
            for (auto* filter : bar->findChildren<QToolButton*>())
            {
                if (!filter->isVisible() || !filter->objectName().startsWith("show"))
                    continue;
                const auto box = bounds(filter);
                if (!bar->rect().contains(box) || box.left() <= treeEnd || box.right() >= codeStart ||
                    box.width() < 20 || box.width() > pf::ui::SidebarControlSize || !filter->text().isEmpty() ||
                    filter->toolTip() != filter->accessibleName() || filter->toolTip().isEmpty())
                    return false;
                for (const auto& other : filters)
                    if (other.intersects(box))
                        return false;
                filters.append(box);
            }
            return true;
        };
        QTRY_VERIFY(drill->isVisible() && drill->isEnabled() && fits());
        QVERIFY(dropdown->isVisible() && dropdown->icon().isNull());
        QVERIFY(!drill->icon().isNull());
        QCOMPARE(bar->height(), pf::ui::SidebarBandHeight + 1);
        const auto original = bounds(playback);
        QVERIFY(title->text().contains("010"));
        QCOMPARE(title->toolTip(), result.project->programs.front().fileName);
        view.setSetup(1);
        QVERIFY(title->text().contains("020"));
        QTRY_VERIFY(!drill->isEnabled() && drill->isVisible() && fits());
        QCOMPARE(bounds(playback), original);
        view.setSetup(0);
        auto* canvas = view.findChild<QWidget*>("trajectoryPanel");
        auto* manager = view.findChild<QTreeWidget*>("machiningTree");
        QVERIFY(canvas && manager && expand->isVisible());
        const int block = view.code->textCursor().blockNumber();
        QTest::mouseClick(expand, Qt::LeftButton);
        QVERIFY(view.manager->fullyExpanded());
        for (int i = 0; i < manager->topLevelItemCount(); ++i)
        {
            auto* operation = manager->topLevelItem(i);
            const auto& steps = result.project->programs[i].transitions;
            for (int n = 0; n < steps.size(); ++n)
            {
                auto* step = operation->child(n);
                auto* group = step->child(step->childCount() - 1);
                if (group && group->isExpanded())
                    QVERIFY(group->childCount() > 0);
            }
        }
        QTest::mouseClick(expand, Qt::LeftButton);
        for (int i = 0; i < manager->topLevelItemCount(); ++i)
        {
            auto* operation = manager->topLevelItem(i);
            QVERIFY(operation->isExpanded());
            for (int n = 0; n < operation->childCount(); ++n)
            {
                auto* step = operation->child(n);
                QVERIFY(!step->isExpanded());
                auto* group = step->child(step->childCount() - 1);
                QVERIFY(!group || !group->isExpanded());
            }
        }
        QCOMPARE(view.code->textCursor().blockNumber(), block);
        QTRY_VERIFY(canvas->width() > manager->width() && canvas->width() > view.code->width());
        // Opening the 28 mm bushing at 1280 logical pixels used to squeeze
        // its first and last face titles onto two lines to fit the legend.
        view.resize(1135, 650);
        QTRY_COMPARE(bar->height(), pf::ui::SidebarBandHeight + 1);
        QTRY_VERIFY(fits() && stages->isVisible());
        const auto filterBounds = bounds(stages);
        const auto arrowBounds = bounds(dropdown);
        for (int i = 0; i < manager->topLevelItemCount(); ++i)
        {
            auto* operation = manager->topLevelItem(i);
            for (int n = 0; n < operation->childCount(); ++n)
                QVERIFY(manager->visualItemRect(operation->child(n)).height() <= manager->fontMetrics().height() + 10);
        }
        view.resize(1330, 650);
        QTRY_VERIFY(fits() && bounds(stages).center().y() == bounds(scope).center().y());
        QCOMPARE(bounds(stages), filterBounds);
        QCOMPARE(bounds(dropdown), arrowBounds);
        QTRY_VERIFY(canvas->width() >= view.width() / 2);
        QCOMPARE(bounds(playback), original);
        QTRY_COMPARE(bar->height(), pf::ui::SidebarBandHeight + 1);
        const auto sideWidths = QSize(manager->width(), view.code->width());
        view.resize(1820, 690);
        QTRY_VERIFY(canvas->width() > 1120);
        QTRY_COMPARE(bar->height(), pf::ui::SidebarBandHeight + 1);
        QTRY_VERIFY(fits());
        QCOMPARE(QSize(manager->width(), view.code->width()), sideWidths);
        QCOMPARE(bounds(stages), filterBounds);
        QCOMPARE(bounds(dropdown), arrowBounds);
        QCOMPARE(bounds(playback), original);
        // Half Full HD, down to the minimum window with the sidebar expanded.
        for (const int width : {807, 799, 783, 900, 1120, 1700, 807})
        {
            view.resize(width, 475);
            QTRY_VERIFY(fits() && bounds(playback) == original);
            QCOMPARE(bounds(stages), filterBounds);
            QCOMPARE(bounds(dropdown), arrowBounds);
            QCOMPARE(manager->visualItemRect(manager->topLevelItem(0)->child(0)).height(),
                     manager->visualItemRect(manager->topLevelItem(0)->child(1)).height());
        }
        const auto fontSize = pf::ui::interfaceFontSize();
        const auto restoreFont = qScopeGuard([&] { pf::ui::setInterfaceFontSize(fontSize); });
        auto* rate = view.findChild<QSpinBox*>("ncRate");
        auto* play = view.findChild<QToolButton*>("ncPlay");
        QVERIFY(rate && play);
        rate->setValue(rate->maximum());
        const auto* editor = rate->findChild<QLineEdit*>();
        pf::ui::setInterfaceFontSize(11);
        view.resize(753, 475);
        QTRY_VERIFY(editor->width() >= editor->fontMetrics().horizontalAdvance(rate->text()) + 5);
        QTRY_COMPARE(rate->height(), play->height());
        QTRY_VERIFY(fits());
        // Even when the samples no longer fit, the menu stays over the drawing.
        const auto transport = bounds(playback);
        view.resize(632, 475);
        QTRY_VERIFY(fits() && dropdown->isVisible() && !stages->isVisible());
        QVERIFY(!dropdown->icon().isNull());
        QCOMPARE(bar->height(), pf::ui::SidebarBandHeight + 1);
        QCOMPARE(bounds(playback), transport);
        QTRY_COMPARE(view.trajectory->width(), canvas->width());
        view.resize(1330, 650);
        QTRY_VERIFY(fits());
        QCOMPARE(bounds(playback).x(), original.x());
        pf::ui::setInterfaceFontSize(fontSize);
        view.resize(807, 475);
        QTRY_VERIFY(fits() && bounds(playback) == original);
    }
    void ncChamferContourAndFrame()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto result = pf::generate(pf::importStep(root.filePath("Модели/Наружное точение/Приводной вал 148 с двумя фасками.step")));
        QVERIFY(result.ok());
        QCOMPARE(result.project->programs.size(), 2);
        pf::ui::InspectionView view;
        placeOnPrimary(view);
        view.resize(1260, 720);
        view.setProject(*result.project);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        auto* path = view.trajectory;
        auto* tip = view.findChild<QAction*>("showProgrammedTip");
        QVERIFY(tip && !tip->isChecked());
        QSignalSpy hit(path, &pf::ui::TrajectoryCanvas::blockClicked);
        for (int setup = 0; setup < 2; ++setup)
        {
            view.setSetup(setup);
            const auto& program = result.project->programs[setup];
            const auto& moves = program.verification.moves;
            const auto& steps = program.transitions;
            const auto finish = std::find_if(steps.cbegin(), steps.cend(),
                [](const auto& t) { return t.endChamfer && t.finishing; });
            QVERIFY(finish != steps.cend());
            const auto diagonal = std::find_if(moves.cbegin(), moves.cend(), [&](const auto& m)
            {
                return finish->blocks.contains(m.line) && m.mode == "G1" && m.z < 0;
            });
            QVERIFY(diagonal != moves.cend() && diagonal != moves.cbegin());
            const auto source = view.code->toPlainText();
            const double radius = setup ? 18. : 15.;
            const double leg = setup ? 1. : 2.;
            path->showAll(false);
            path->showRapids(false);
            path->selectBlocks({diagonal->line});
            path->fitSelection();
            // The finish used to be drawn inside the hatching, so the adjacent
            // roughing stroke won the click at the nominal middle of the chamfer.
            QSet<int> blocks;
            for (const auto& step : steps)
                if (step.endChamfer || step.kind == "face" || (!step.finishing && step.surface == finish->surface))
                    blocks.unite(QSet<int>(step.blocks.cbegin(), step.blocks.cend()));
            path->selectBlocks(blocks);
            QVERIFY(path->hasContactPath());
            const auto middle = path->projectPoint(-leg / 2., radius - leg / 2.).toPoint();
            const auto land = path->projectPoint(-leg - .4, radius).toPoint();
            QVERIFY(path->rect().contains(middle) && path->rect().contains(land));
            QVERIFY(!hasAccent(path->grab(QRect(land - QPoint(5, 4), QSize(11, 9))).toImage()));
            const auto checkHit = [&](const QPoint& point)
            {
                path->grab();
                QTest::mouseClick(path, Qt::LeftButton, Qt::NoModifier, point);
                QCOMPARE(hit.size(), 1);
                QCOMPARE(hit.takeFirst().first().toInt(), diagonal->line);
                QCOMPARE(view.code->textCursor().blockNumber() + 1, diagonal->physicalLine);
            };
            checkHit(middle);
            tip->trigger();
            QVERIFY(tip->isChecked());
            const auto& entry = *(diagonal - 1);
            const auto raw = path->projectPoint((entry.z + diagonal->z) / 2., (entry.x + diagonal->x) / 4.).toPoint();
            QVERIFY(QLineF(middle, raw).length() > 8.);
            checkHit(raw);
            tip->trigger();
            QCOMPARE(path->projectPoint(-leg / 2., radius - leg / 2.).toPoint(), middle);
            checkHit(middle);
            QCOMPARE(view.code->toPlainText(), source);
        }
        tip->trigger();
        view.resetDocument();
        QVERIFY(!tip->isChecked() && !path->hasContactPath());
    }
    void cutPreviewKeepsChamferPass()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        auto params = pf::importStep(root.filePath("Модели/Наружное точение/Приводной вал 148 с двумя фасками.step"));
        const auto result = pf::generate(params);
        QVERIFY(result.ok());
        pf::ui::CutPreview preview(nullptr);
        placeOnPrimary(preview);
        preview.resize(780, 490);
        preview.show();
        QVERIFY(QTest::qWaitForWindowExposed(&preview));
        preview.setProject(&*result.project, {});
        auto* pass = qobject_cast<QTableWidget*>(preview.passList());
        const auto& program = result.project->programs.first();
        const auto& steps = program.transitions;
        const auto chamfer = std::find_if(steps.cbegin(), steps.cend(),
            [](const auto& t) { return t.endChamfer && !t.finishing; });
        QVERIFY(pass && chamfer != steps.cend() && !chamfer->blocks.isEmpty());
        preview.selectSurfaces({chamfer->surface});
        preview.selectBlock(program.setupId, chamfer->blocks.first());
        const int row = pass->currentRow();
        QVERIFY(row > 0 && pass->item(row, 0)->text().contains("Черн. фаска"));
        QVERIFY(pass->item(pass->rowCount() - 2, 0)->text().contains("Чист. фаска"));
        QVERIFY(pass->item(pass->rowCount() - 1, 0)->text().contains("Чистовой"));
        auto profile = pf::profileOf(params);
        for (auto& cut : profile.cuts)
            if (cut.surface == chamfer->surface)
                cut.depth = 1.5;
        params.set("turning", profile.json());
        const auto edited = pf::generate(params);
        QVERIFY(edited.ok());
        preview.setProject(&*edited.project, {});
        QVERIFY(pass->currentRow() > row);
        const auto& after = edited.project->programs.first().transitions;
        const auto match = std::find_if(after.cbegin(), after.cend(), [&](const auto& t)
        {
            return t.surface == chamfer->surface && t.endChamfer && !t.finishing;
        });
        QVERIFY(match != after.cend() && !match->blocks.isEmpty());
        QCOMPARE(pass->item(pass->currentRow(), 4)->data(Qt::UserRole).toInt(), match->blocks.first());
    }
    void ncShaftTransitionWidths()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto result = pf::generate(pf::importStep(root.filePath("Модели/Наружное точение/Приводной вал 148 с двумя фасками.step")));
        QVERIFY(result.ok());
        pf::ui::InspectionView view;
        view.resize(1239, 750);
        view.setProject(*result.project);
        view.show();
        auto* tree = view.manager;
        const auto fits = [&]
        {
            for (int i = 0; i < tree->topLevelItemCount(); ++i)
            {
                const auto* setup = tree->topLevelItem(i);
                for (int j = 0; j < setup->childCount(); ++j)
                {
                    const auto box = tree->visualItemRect(setup->child(j));
                    if (box.isEmpty() || box.height() > tree->fontMetrics().height() + 10)
                        return false;
                }
            }
            return true;
        };
        QTRY_COMPARE(tree->topLevelItemCount(), 2);
        tree->expandToDepth(0);
        QTRY_VERIFY(fits());
        const int initial = tree->width();
        view.setSetup(1);
        view.resize(903, 495);
        QTRY_VERIFY(view.trajectory->width() < 500 && fits());
        QCOMPARE(tree->width(), initial);
    }

    void cutPreviewMoveFilters()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        pf::ui::Window w;
        w.resize(1280, 780);
        QVERIFY(showActive(w, false));
        QVERIFY(w.openProject(root.filePath("Модели/Втулка с расточкой 28 мм.step")));
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(3);
        auto* tech = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        auto* preview = w.findChild<pf::ui::CutPreview*>();
        auto* pass = w.findChild<QTableWidget*>("cutPreviewPass");
        auto* path = w.findChild<pf::ui::TrajectoryCanvas*>("cutPreviewPath");
        auto* without = w.findChild<QToolButton*>("profileNoFinish");
        auto* with = w.findChild<QToolButton*>("profileFinishPass");
        auto* setups = w.findChild<pf::ui::SetupSelector*>("cutPreviewSetups");
        auto* summary = w.findChild<QLabel*>("cutPreviewSummary");
        QVERIFY(tech && preview && pass && path && without && with && setups && summary);
        const auto neck = pf::profileOf(w.parameters()).outer.first().id;
        tech->selectCut(neck);
        QTRY_VERIFY(with->isChecked() && without->isVisible());
        const QList<QToolButton*> buttons = {w.findChild<QToolButton*>("cutPreviewRoughing"),
            w.findChild<QToolButton*>("cutPreviewFinishing"), w.findChild<QToolButton*>("cutPreviewDrilling"),
            w.findChild<QToolButton*>("cutPreviewRapids")};
        for (auto* button : buttons)
            QVERIFY(button);
        QVERIFY(!w.findChild<QToolButton*>("cutPreviewTurning"));
        const auto checkMoves = [&](const pf::Project& project, bool finish)
        {
            const auto& program = project.programs.first();
            QStringList surfaces;
            for (const auto& setup : project.programs)
                for (const auto& step : setup.transitions)
                    if (!surfaces.contains(step.surface))
                        surfaces.append(step.surface);
            preview->selectSurfaces(surfaces);
            QTRY_VERIFY(setups->isVisible() && buttons[2]->isVisible());
            const auto barY = [&](QWidget* widget) { return widget->mapTo(preview, widget->rect().center()).y(); };
            QTRY_VERIFY(std::abs(barY(buttons[0]) - barY(setups)) <= 1);
            QVERIFY(std::abs(barY(buttons[0]) - barY(summary)) <= 1);
            const auto top = path->mapTo(preview, QPoint()).y();
            pf::ui::TrajectoryCanvas expected(preview);
            expected.resize(path->size());
            expected.showAll(false);
            expected.setProgram(project.parameters, program);
            // Build the reference from actual NC blocks, independently of the filter and its stage lookup.
            QHash<int, int> cutting;
            for (const auto& step : program.transitions)
                for (int line : step.blocks)
                    cutting.insert(line, step.kind == "drill" ? 4 : step.finishing ? 2 : 1);
            for (int mask = 0; mask < 16; ++mask)
            {
                for (int i = 0; i < buttons.size(); ++i)
                    if (buttons[i]->isChecked() != bool(mask & (1 << i)))
                        QTest::mouseClick(buttons[i], Qt::LeftButton);
                QSet<int> visible;
                for (const auto& move : program.verification.moves)
                    if (cutting.contains(move.line))
                    {
                        const bool show = mask & (move.mode == "G0" ? 8 : cutting.value(move.line));
                        QCOMPARE(path->visibleMove(move), show);
                        if (show)
                            visible.insert(move.line);
                    }
                expected.selectBlocks(visible);
                QVERIFY2(path->grab().toImage() == expected.grab().toImage(),
                         qPrintable(QString("Filter mask %1, finish %2").arg(mask).arg(finish)));
            }
            tech->selectCut(neck);
            preview->selectSurfaces({neck});
            QTRY_VERIFY(!setups->isVisible() && !buttons[2]->isVisible());
            QCOMPARE(path->mapTo(preview, QPoint()).y(), top);
            QVERIFY(buttons[0]->isVisible() && buttons[3]->isVisible());
            QCOMPARE(buttons[1]->isVisible(), finish);
            QVERIFY(pass->rowCount() > 2);
            const auto icon = pass->item(1, 0)->icon().pixmap(QSize(16, 16), 2.).toImage();
            QCOMPARE(icon.pixelColor(icon.width() / 2, icon.height() / 2), pf::ui::stageColor(pf::ui::PathStage::Rough));
            if (!finish)
                for (int i = 1; i < pass->rowCount(); ++i)
                    QVERIFY(pass->item(i, 0)->text().contains("Черновой"));
            pass->setCurrentCell(1, 0);
            QTest::mouseClick(buttons[0], Qt::LeftButton);
            QCOMPARE(pass->currentRow(), 1);
            const auto onlyRapid = path->grab().toImage();
            QTest::mouseClick(buttons[3], Qt::LeftButton);
            QVERIFY(onlyRapid != path->grab().toImage());
            expected.selectBlocks({});
            QCOMPARE(path->grab().toImage(), expected.grab().toImage());
            QSignalSpy pick(path, &pf::ui::TrajectoryCanvas::surfacePicked);
            QTest::mouseClick(path, Qt::LeftButton, Qt::NoModifier, path->projectPoint(-50., -50.).toPoint());
            QCOMPARE(pick.size(), 1);
            QCOMPARE(pick.front().first().toString(), neck);
            QTest::mouseClick(buttons[0], Qt::LeftButton);
            QTest::mouseClick(buttons[3], Qt::LeftButton);
            pass->setCurrentCell(0, 0);
        };
        checkMoves(*w.currentProject(), true);
        for (auto* option : {without, with})
        {
            QTest::mouseClick(option, Qt::LeftButton);
            QTRY_VERIFY(w.isReady() && option->isChecked());
            checkMoves(*w.currentProject(), option == with);
        }
    }

    void grooveFeedAndNeckApproachHints()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto g = pf::generate(pf::importStep(root.filePath("Модели/Расточка/Втулка с двумя внутренними уступами и канавкой.step")));
        QVERIFY(g.ok());
        const auto& program = g.project->programs.first();
        pf::ui::InspectionView view;
        view.setProject(*g.project);
        pf::ui::CutPreview preview(nullptr);
        QWidget panel;
        preview.passList()->setParent(&panel);
        preview.setProject(&*g.project, {});
        preview.selectSurfaces({"od2"});
        preview.show();
        auto* summary = preview.findChild<QLabel*>("cutPreviewSummary");
        auto* title = view.findChild<QLabel*>("ncProgramTitle");
        QVERIFY(summary && title);
        int plunges = 0, necks = 0;
        for (const auto& t : program.transitions)
            for (const auto& m : program.verification.moves)
            {
                if (!t.finishing || !t.blocks.contains(m.line) || m.mode != "G1")
                    continue;
                if (t.kind == "groove")
                {
                    view.selectSurface("010", t.surface, m.line);
                    preview.selectBlock("010", m.line);
                    for (auto* label : {summary, title})
                    {
                        const auto hint = label->toolTip();
                        if (label == title && m.z == -39.5)
                            QVERIFY2(hint.contains("Пластина 3 мм, R0,2. По Z от -39,5 до -42,5 мм."), qPrintable(hint));
                        QVERIFY2(hint.contains("Слой по дну 0,2 мм на сторону"), qPrintable(hint));
                        QVERIFY2(m.z == -39.5 ? hint.contains("от X86,4 до X82,4 (2 мм по радиусу)")
                                              : hint.contains("с учётом высоты стенки"), qPrintable(hint));
                    }
                    ++plunges;
                }
                else if (t.surface == "od3" && m.z < -70.3)
                {
                    view.selectSurface("010", t.surface, m.line);
                    QVERIFY(title->toolTip().contains("До начала шейки по Z 3 мм"));
                    ++necks;
                }
            }
        QCOMPARE(plunges, 3);
        QCOMPARE(necks, 1);
    }

    void toolCornerIndicatesFrame()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto g = pf::generate(pf::importStep(
            root.filePath("Модели/Расточка/Вал 118 с глухой расточкой 64 и дугой R25.step")));
        QVERIFY(g.ok());
        const auto& program = g.project->programs.first();
        pf::ui::TrajectoryCanvas canvas;
        placeOnPrimary(canvas);
        canvas.resize(880, 550);
        canvas.setProgram(g.project->parameters, program);
        canvas.showAll(false);
        canvas.showRapids(true);
        canvas.showProgrammedTip(true);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        const auto& moves = program.verification.moves;
        const auto check = [&](const pf::ParsedMove& move, const QString& kind, const QColor& color) {
            canvas.selectBlocks({move.line}, move.line, true);
            canvas.fitSelection();
            const auto image = canvas.grab().toImage();
            const auto tip = canvas.projectPoint(move.z, move.x * .5);
            const auto at = [&](int x, int y) {
                const auto pixel = ((tip + QPointF(x, y)) * image.devicePixelRatio()).toPoint();
                return image.valid(pixel) ? image.pixelColor(pixel) : QColor{};
            };
            const auto side = kind == "inner" ? 1 : -1;
            // Keep the drill flutes / holder visible even on G2, G3 and the first G0.
            const auto steel = at(39, kind == "drill" ? 0 : 10 * side);
            QCOMPARE(steel, QColor("#a9b5c1"));
            if (kind != "drill")
                QCOMPARE(at(6, 6 * side), color);
            // An extra disk over the programmed corner used to cover this side of the tip.
            QVERIFY(at(-2, -2 * side).isValid());
            QVERIFY(at(-2, -2 * side) != color);
        };
        QVERIFY(!moves.isEmpty());
        QCOMPARE(moves.first().mode, "G0");
        check(moves.first(), "outer", pf::ui::rapidColor());
        for (const auto& mode : {QStringLiteral("G0"), QStringLiteral("G1"), QStringLiteral("G2"), QStringLiteral("G3")})
        {
            const auto kind = mode == "G0" ? "face" : mode == "G1" ? "drill" : mode == "G2" ? "outer" : "inner";
            const auto& steps = program.transitions;
            const auto step = std::find_if(steps.cbegin(), steps.cend(), [&](const auto& t) {
                return t.kind == kind && std::ranges::any_of(moves, [&](const auto& m) {
                    return t.blocks.contains(m.line) && m.mode == mode;
                });
            });
            QVERIFY(step != steps.cend());
            const auto move = std::find_if(moves.cbegin(), moves.cend(), [&](const auto& m) {
                return step->blocks.contains(m.line) && m.mode == mode;
            });
            QVERIFY(move != moves.cend());
            check(*move, kind, mode == "G0" ? pf::ui::rapidColor() : pf::ui::stageColor(pf::ui::pathStage(*step)));
        }
    }

    void grooveEdgeFollowsProgrammedCorner()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        auto p = pf::importStep(root.filePath("Модели/Расточка/Втулка с двумя внутренними уступами и канавкой.step"));
        auto profile = pf::profileOf(p);
        QVERIFY(profile.tool("grooving"));
        auto finishTool = *profile.tool("grooving");
        finishTool.id = "slot-finish";
        finishTool.number = 5;
        finishTool.grooveWidth = 2.;
        finishTool.noseRadius = .35;
        profile.tools.append(finishTool);
        for (auto& cut : profile.cuts)
            if (cut.surface == "od2")
                cut.finishTool = finishTool.id;
        p.set("turning", profile.json());
        const auto g = pf::generate(p);
        QVERIFY2(g.ok(), g.errors.isEmpty() ? "No project" : qPrintable(g.errors.first().message));
        const auto& program = g.project->programs.first();
        pf::ui::TrajectoryCanvas canvas;
        auto* solid = canvas.createModel();
        placeOnPrimary(canvas);
        canvas.resize(850, 600);
        canvas.setProgram(g.project->parameters, program);
        canvas.showAll(false);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        int stages = 0;
        for (const auto& step : program.transitions)
        {
            if (step.kind != "groove")
                continue;
            const auto& moves = program.verification.moves;
            const auto m = std::find_if(moves.cbegin(), moves.cend(), [&](const auto& move)
                                        { return step.blocks.contains(move.line) && move.mode == "G1"; });
            QVERIFY(m != moves.cend());
            QCOMPARE(m->z, -38.);
            QCOMPARE(m->tool, step.finishing ? 5 : 4);
            const double w = step.finishing ? 2. : 3.;
            const double nose = step.finishing ? .35 : .2;
            canvas.selectBlocks({m->line}, m->line, true);
            for (const bool rotated : {false, true})
            {
                canvas.showModel(rotated);
                if (rotated)
                {
                    QTRY_VERIFY(solid->isVisible() && solid->isValid());
                    solid->grabFramebuffer();
                    const auto center = solid->rect().center();
                    QTest::mousePress(solid, Qt::LeftButton, Qt::NoModifier, center);
                    QTest::mouseMove(solid, center + QPoint(-45, 28), 15);
                    QTest::mouseRelease(solid, Qt::LeftButton, Qt::NoModifier, center + QPoint(-45, 28));
                }
                canvas.fitSelection();
                const auto grab = [&] { return rotated ? solid->grabFramebuffer() : canvas.grab().toImage(); };
                const auto withEdge = grab();
                canvas.selectBlocks({m->line});
                const auto withoutEdge = grab();
                // Compare marker vs the very same NC segment. A fitted cutting edge
                // occupies [Z-width, Z], including both rounded corners.
                const auto changed = [&](double dz, double dr)
                {
                    const auto pos = canvas.projectPoint(m->z + dz, m->x * .5 + dr);
                    if (!canvas.rect().contains(pos.toPoint()))
                        return false;
                    const auto pixel = (pos * withEdge.devicePixelRatio()).toPoint();
                    for (int dx = -2; dx <= 2; ++dx)
                        for (int dy = -2; dy <= 2; ++dy)
                        {
                            const auto at = pixel + QPoint(dx, dy);
                            if (withEdge.valid(at) && withEdge.pixel(at) != withoutEdge.pixel(at))
                                return true;
                        }
                    return false;
                };
                QVERIFY(changed(-w * .5, 0.));
                QVERIFY(changed(-w, nose + .15));
                const auto inset = nose * (1. - 1. / std::sqrt(2.));
                QVERIFY(changed(-w + inset, inset));
                QVERIFY(!changed(-w - .45, .2));
                QVERIFY(!changed(.45, .2));

                // Sample inside the solid insert and holder, away from the programmed corner.
                const auto toolPixel = [&](double dr) {
                    const auto pos = canvas.projectPoint(m->z - .5 * w, m->x * .5 + dr);
                    const auto pixel = (pos * withEdge.devicePixelRatio()).toPoint();
                    return withEdge.valid(pixel) ? withEdge.pixelColor(pixel) : QColor{};
                };
                const auto plate = toolPixel(nose + .25 * w);
                const auto holder = toolPixel(1.2 * w);
                QVERIFY(plate.isValid() && plate.red() > 170 && plate.green() > 100 && plate.blue() < 90);
                QVERIFY(holder.isValid() && holder.lightness() < 145 && holder.saturation() < 45);
                canvas.selectBlocks({m->line}, m->line, true);
            }
            canvas.showModel(false);
            ++stages;
        }
        QCOMPARE(stages, 2);
    }

    void cutPreviewWheelAndScale()
    {
        const auto job = pf::generate(twoEndedSleeve());
        QVERIFY(job.ok());
        pf::ui::CutPreview preview(nullptr);
        QWidget panel;
        preview.passList()->setParent(&panel);
        preview.setProject(&*job.project, {});
        preview.selectSurfaces({job.project->programs.first().transitions.first().surface});
        placeOnPrimary(preview);
        preview.resize(780, 560);
        preview.show();
        auto* path = preview.findChild<pf::ui::TrajectoryCanvas*>("cutPreviewPath");
        QTRY_VERIFY(path && path->isVisible() && path->width() >= 370);
        path->grab();
        const auto scale = [&] { return QLineF(path->projectPoint(0, 0), path->projectPoint(1, 0)).length(); };
        const auto original = scale();
        QVERIFY(original > 0.);
        const auto pivot = path->projectPoint(-15, 5);
        QVERIFY(!wheelDrawing(*path, pivot, 120, 0, Qt::NoModifier));
        QVERIFY(!wheelDrawing(*path, pivot, 0, -40, Qt::NoModifier));
        QCOMPARE(scale(), original);
        QVERIFY(wheelDrawing(*path, pivot, 0, 40));
        QVERIFY(scale() > original);
        QCOMPARE(path->projectPoint(-15, 5), pivot);

        // At 4 px/mm the bar spans 20 mm in four divisions. At 10 px/mm it spans 10 in five.
        for (const int target : {4, 10})
        {
            const int angle = qRound(120. * std::log(target / scale()) / std::log(1.15));
            if (angle)
                QVERIFY(wheelDrawing(*path, pivot, angle));
            QVERIFY(std::abs(scale() - target) < .02);
            const bool right = path->projectPoint(1, 0).x() > path->projectPoint(0, 0).x();
            const QPoint position(right ? path->width() - 52 : 52, path->height() - 17);
            QHelpEvent help(QEvent::ToolTip, position, path->mapToGlobal(position));
            QApplication::sendEvent(path, &help);
            QVERIFY(QToolTip::text().contains(target == 4 ? "20 мм" : "10 мм"));
            QVERIFY(QToolTip::text().contains(target == 4 ? "5 мм" : "2 мм"));
            QToolTip::hideText();
        }
        // Qt closes the tooltip asynchronously. Let it finish while its window still exists.
        QTRY_VERIFY(!QToolTip::isVisible());
    }

    void cutPreviewCompactSummary()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto result = pf::generate(pf::importStep(root.filePath("Модели/Втулка с расточкой 28 мм.step")));
        QVERIFY(result.ok());
        const auto& project = *result.project;
        QStringList surfaces;
        for (const auto& program : project.programs)
            for (const auto& step : program.transitions)
                if (!surfaces.contains(step.surface))
                    surfaces << step.surface;
        pf::ui::CutPreview preview(nullptr);
        QWidget panel;
        preview.passList()->setParent(&panel);
        preview.setProject(&project, {});
        preview.selectSurfaces(surfaces);
        preview.resize(690, 510);
        preview.show();
        auto* summary = preview.findChild<QLabel*>("cutPreviewSummary");
        auto* setups = preview.findChild<pf::ui::SetupSelector*>("cutPreviewSetups");
        auto* path = preview.findChild<pf::ui::TrajectoryCanvas*>("cutPreviewPath");
        auto* menu = preview.findChild<QPushButton*>("cutPreviewFilters");
        QVERIFY(summary && setups && path && menu);
        QTRY_VERIFY(path->isVisible() && setups->isVisible());
        const auto box = [&](QWidget* item) { return QRect(item->mapTo(&preview, QPoint()), item->size()); };
        const int top = box(path).top();
        for (int width : {690, 458, 354, 458, 690})
        {
            preview.resize(width, 510);
            for (int side : {0, 1})
            {
                setups->button(side)->click();
                QApplication::processEvents();
                QCOMPARE(preview.width(), width);
                QCOMPARE(box(path).top(), top);
                QVERIFY(std::abs(box(menu).center().y() - box(setups).center().y()) <= 1);
                QVERIFY(std::abs(box(menu).center().y() - box(summary).center().y()) <= 1);
                QVERIFY(box(menu).right() < box(setups).left() && box(setups).right() < box(summary).left());
                QVERIFY(summary->sizeHint().width() <= summary->width());
                QVERIFY(summary->text().contains(side ? "2 из 7" : "5 из 7"));
                QVERIFY(summary->toolTip().contains("об/мин") && summary->toolTip().contains("На подаче"));
                if (width == 690)
                    QVERIFY(summary->text().contains("об/мин") && summary->text().contains("На подаче"));
            }
        }
    }

    void cutPreviewFilterMenu()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        pf::ui::Window w;
        QVERIFY(showActive(w, false));
        QVERIFY(w.openProject(root.filePath("Модели/Втулка с расточкой 28 мм.step")));
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(3);
        auto* preview = w.findChild<pf::ui::CutPreview*>();
        QVERIFY(preview && preview->isVisible());
        QStringList surfaces;
        for (const auto& step : w.currentProject()->programs.front().transitions)
            if (!surfaces.contains(step.surface))
                surfaces << step.surface;
        preview->selectSurfaces(surfaces);
        auto* button = preview->findChild<QPushButton*>("cutPreviewFilters");
        auto* rough = preview->findChild<QToolButton*>("cutPreviewRoughing");
        auto* drill = preview->findChild<QToolButton*>("cutPreviewDrilling");
        auto* rapid = preview->findChild<QToolButton*>("cutPreviewRapids");
        QVERIFY(button && button->menu() && rough && drill && rapid);
        QTRY_VERIFY(rough->isVisible() && drill->isVisible() && rapid->isVisible() && button->isVisible());
        for (auto* filter : {rough, drill, rapid})
        {
            QVERIFY(filter->text().isEmpty() && !filter->icon().isNull());
            QCOMPARE(filter->toolTip(), filter->accessibleName());
            QVERIFY(!filter->toolTip().isEmpty());
        }
        const auto stripe = preview->grab(QRect(rough->mapTo(preview, QPoint()),
            QSize(rapid->mapTo(preview, QPoint(rapid->width(), 0)).x() - rough->mapTo(preview, QPoint()).x(), 3))).toImage();
        for (int x = 0; x < stripe.width(); ++x)
            QCOMPARE(stripe.pixelColor(x, 1), pf::ui::accentColor());

        auto* menu = button->menu();
        auto* drillAction = menu->findChild<QAction*>("cutPreviewDrillingAction");
        auto* rapidAction = menu->findChild<QAction*>("cutPreviewRapidsAction");
        QVERIFY(drillAction && rapidAction);
        QTest::mouseClick(drill, Qt::LeftButton);
        QVERIFY(!drillAction->isChecked());
        menu->popup(button->mapToGlobal(QPoint(0, button->height())));
        QTRY_VERIFY(menu->isVisible());
        QStringList visible;
        for (auto* action : menu->actions())
            if (action->isVisible())
                visible << action->text();
        QCOMPARE(visible, QStringList({"Черновой", "Чистовой", "Сверление", "Холостой"}));
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(drillAction).center());
        QVERIFY(drill->isChecked() && menu->isVisible());
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(rapidAction).center());
        QVERIFY(!rapid->isChecked() && menu->isVisible());
        QTest::keyClick(menu, Qt::Key_Escape);
        checkFilterPopup(button);
        preview->selectSurfaces({surfaces.first()});
        QTRY_VERIFY(!drill->isVisible() && rough->isVisible() && !rapid->isChecked());
        menu->popup(button->mapToGlobal(QPoint(0, button->height())));
        QTRY_VERIFY(menu->isVisible());
        QVERIFY(!drillAction->isVisible() && rapidAction->isVisible() && !rapidAction->isChecked());
        QTest::keyClick(menu, Qt::Key_Escape);
    }
    void ncTrajectoryFilterMenu()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto result = pf::generate(pf::importStep(root.filePath("Модели/Втулка с расточкой 28 мм.step")));
        QVERIFY(result.ok());
        pf::ui::InspectionView view;
        placeOnPrimary(view);
        view.resize(960, 600);
        view.setProject(*result.project);
        view.show();
        auto* button = view.findChild<QPushButton*>("trajectoryFilters");
        auto* rough = view.findChild<QToolButton*>("showRoughing");
        auto* rapid = view.findChild<QToolButton*>("showRapids");
        auto* all = view.findChild<QToolButton*>("showAllTransitions");
        QVERIFY(button && button->menu() && rough && rapid && all);
        QTRY_VERIFY(button->isVisible() && all->isVisible() && rough->isVisible());
        const auto scopeEnd = all->mapTo(&view, QPoint(all->width(), 0));
        const auto start = rough->mapTo(&view, QPoint());
        QCOMPARE(start.x() - scopeEnd.x(), pf::ui::ToolbarGroupGap);
        const auto gap = view.grab(QRect(scopeEnd, QSize(pf::ui::ToolbarGroupGap, 3))).toImage();
        QVERIFY(gap.pixelColor(gap.width() / 2, 1) != pf::ui::accentColor());
        const auto symbol = all->icon().pixmap(QSize(16, 16), 2.).toImage();
        for (int y : {4, 8, 12})
            for (int x = 0; x < symbol.width(); ++x)
                QVERIFY(symbol.pixelColor(x, y * 2).alpha() > 0);
        const auto stripe = view.grab(QRect(start,
            QSize(rapid->mapTo(&view, QPoint(rapid->width(), 0)).x() - start.x(), 3))).toImage();
        for (int x = 0; x < stripe.width(); ++x)
            QCOMPARE(stripe.pixelColor(x, 1), pf::ui::accentColor());
        auto* menu = button->menu();
        auto* roughAction = menu->findChild<QAction*>("showRoughingAction");
        auto* rapidAction = menu->findChild<QAction*>("showRapidsAction");
        auto* drillAction = menu->findChild<QAction*>("showDrillingAction");
        auto* allAction = menu->findChild<QAction*>("showAllTransitionsAction");
        QVERIFY(roughAction && rapidAction && drillAction && allAction);
        const auto sample = [](QToolButton* control) { return control->grab().toImage(); };
        const auto enabled = sample(rough);
        QTest::mouseClick(rough, Qt::LeftButton);
        QVERIFY(!roughAction->isChecked());
        const auto disabled = sample(rough);
        QCOMPARE(enabled.pixelColor(enabled.width() / 2, 1), pf::ui::accentColor());
        QVERIFY(disabled.pixelColor(disabled.width() / 2, 1) != pf::ui::accentColor());
        // The colour still identifies the filter even with its stripe off.
        const auto center = enabled.rect().center() + QPoint(0, qRound(rough->devicePixelRatioF()));
        QCOMPARE(enabled.pixelColor(center), pf::ui::stageColor(pf::ui::PathStage::Rough));
        QCOMPARE(disabled.pixelColor(center), enabled.pixelColor(center));
        bool opened = false;
        QTimer::singleShot(50, menu, [&]
        {
            const auto dismiss = qScopeGuard([&] { menu->hide(); });
            QVERIFY(menu->isVisible());
            opened = true;
            QStringList visible;
            for (auto* item : menu->actions())
                if (item->isVisible() && !item->isSeparator())
                    visible << item->text();
            QCOMPARE(visible, QStringList({"Все переходы", "Черновой", "Чистовой", "Сверление", "Холостой"}));
            QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(roughAction).center());
            QVERIFY(rough->isChecked() && menu->isVisible());
            QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(rapidAction).center());
            QVERIFY(!rapid->isChecked() && menu->isVisible());
            menu->setActiveAction(allAction);
            QTest::keyClick(menu, Qt::Key_Space);
            QVERIFY(!all->isChecked() && menu->isVisible());
            QTest::keyClick(menu, Qt::Key_Escape);
            QVERIFY(!menu->isVisible());
        });
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_VERIFY(opened && !menu->isVisible());
        checkFilterPopup(button);
        view.resize(1350, 620);
        QTRY_VERIFY(button->isVisible() && rapid->isVisible() && rapid->text().isEmpty());
        QVERIFY(!rapid->isChecked() && rough->isChecked() && !all->isChecked());
        // A wide tree and code pane should temporarily give the samples room
        // on a half screen, then return to the widths chosen by the user.
        auto* left = qobject_cast<QSplitter*>(view.manager->parentWidget());
        auto* right = qobject_cast<QSplitter*>(view.code->parentWidget());
        QVERIFY(left && right);
        const auto drag = [](QSplitter* pane, int dx)
        {
            auto* handle = pane->handle(1);
            const auto center = handle->rect().center();
            QTest::mousePress(handle, Qt::LeftButton, Qt::NoModifier, center);
            QTest::mouseMove(handle, center + QPoint(dx, 0));
            QTest::mouseRelease(handle, Qt::LeftButton, Qt::NoModifier, center);
        };
        const auto widths = [&] { return QSize(view.manager->width(), view.code->width()); };
        const auto original = widths();
        drag(left, 90);
        drag(right, -80);
        QTRY_VERIFY(widths().width() > original.width() && widths().height() > original.height());
        const auto adjusted = widths();
        view.resize(799, 520);
        QTRY_VERIFY(widths() != adjusted && rapid->isVisible() && button->icon().isNull());
        view.resize(1350, 620);
        QTRY_COMPARE(widths(), adjusted);
        QVERIFY(!rapid->isChecked());
        QTest::mouseClick(rapid, Qt::LeftButton);
        view.setSetup(1);
        view.resize(632, 500);
        QTRY_VERIFY(!rapid->isVisible() && button->isVisible());
        menu->popup(button->mapToGlobal(QPoint(0, button->height())));
        QTRY_VERIFY(menu->isVisible());
        QVERIFY(rapidAction->isChecked() && !allAction->isChecked());
        QVERIFY(drillAction->isVisible() && !drillAction->isEnabled());
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(allAction).center());
        QVERIFY(all->isChecked());
        QTest::keyClick(menu, Qt::Key_Escape);
        view.resize(1350, 620);
        QTRY_VERIFY(!menu->isVisible() && button->isVisible() && all->isVisible());
    }
    void ncPathScope()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto result = pf::generate(pf::importStep(root.filePath("Модели/Втулка с расточкой 28 мм.step")));
        QVERIFY(result.ok());
        pf::ui::InspectionView view;
        view.resize(1050, 665);
        view.show();
        view.setProject(*result.project);
        auto* all = view.findChild<QToolButton*>("showAllTransitions");
        auto* action = view.findChild<QAction*>("showAllTransitionsAction");
        auto* rough = view.findChild<QToolButton*>("showRoughing");
        auto* rapid = view.findChild<QToolButton*>("showRapids");
        QVERIFY(all && action && rough && rapid);
        QTRY_VERIFY(all->isVisible() && all->isChecked() && action->isChecked());
        auto* tree = view.manager;
        const auto& programs = result.project->programs;
        QCOMPARE(programs.size(), 2);
        for (int setup : {0, 1})
        {
            clickBranch(&view, setup);
            QCOMPARE(view.setupIndex(), setup);
            QVERIFY(view.selectedTransitions().isEmpty() && all->isChecked());
            const auto& program = programs[setup];
            const auto& first = program.transitions.first();
            clickBranch(&view, setup, 0);
            QVERIFY(!all->isChecked() && !action->isChecked());
            QCOMPARE(view.selectedTransitions(), QSet<QString>{first.id});
            const auto isolated = view.trajectory->grab().toImage();
            QTest::mouseClick(all, Qt::LeftButton);
            QVERIFY(action->isChecked() && view.trajectory->grab().toImage() != isolated);
            clickBranch(&view, setup, 1);
            QVERIFY(all->isChecked());
            QTest::keyClick(tree, Qt::Key_Escape);
            QVERIFY(view.selectedTransitions().isEmpty() && all->isChecked());
            QTest::mouseClick(all, Qt::LeftButton);
            QVERIFY(!all->isChecked());
            clickBranch(&view, setup, 0);
            QVERIFY(all->isChecked());
            QTest::keyClick(tree, Qt::Key_Escape);
            QVERIFY(!all->isChecked() && !action->isChecked());
            // The same header is already current after Escape. It must still restore the overview.
            QSignalSpy picked(tree, &pf::ui::MachiningTree::branchChosen);
            clickBranch(&view, setup);
            QCOMPARE(picked.size(), 1);
            QVERIFY(view.selectedTransitions().isEmpty() && all->isChecked());
            clickBranch(&view, setup, 0);
            QCOMPARE(picked.size(), 2);
            QVERIFY(all->isChecked());
            QTest::mouseClick(all, Qt::LeftButton);
            QCOMPARE(view.trajectory->grab().toImage(), isolated);
            QTest::mouseClick(rough, Qt::LeftButton);
            QVERIFY(!rough->isChecked() && rapid->isChecked());
            // Reading an approach must not turn its cutting stage back on.
            const auto& moves = program.verification.moves;
            auto approach = std::find_if(moves.cbegin(), moves.cend(), [&](const auto& m)
                { return m.mode == "G0" && first.blocks.contains(m.line); });
            QVERIFY(approach != moves.cend());
            QTest::keyClick(view.trajectory, Qt::Key_Right);
            QCOMPARE(view.code->textCursor().blockNumber() + 1, approach->physicalLine);
            QVERIFY(!rough->isChecked() && !all->isChecked());
            QTest::mouseClick(rapid, Qt::LeftButton);
            view.setSetup(1 - setup);
            view.setSetup(setup);
            QVERIFY(!rapid->isChecked() && !rough->isChecked() && !all->isChecked());
            QTest::mouseClick(rough, Qt::LeftButton);
            QTest::mouseClick(rapid, Qt::LeftButton);
            clickBranch(&view, setup);
            QVERIFY(all->isChecked());
        }
    }

    void ncPlayback()
    {
        auto parameters = pf::importStep(QFINDTESTDATA("data/step/three-land-shaft.step"));
        for (const auto* controller : {"axioma", "sinumerik840dsl"})
        {
            parameters.set("controller", controller);
            const auto result = pf::generate(parameters);
            QVERIFY(result.ok());
            pf::ui::InspectionView view;
            view.resize(1120, 770);
            view.show();
            view.setProject(*result.project);
            QTRY_VERIFY(view.trajectory->isVisible());
            const auto& program = result.project->programs.front();
            const auto& step = program.transitions.at(2);
            const auto button = [&](const char* id) { return view.findChild<QToolButton*>(id); };
            auto* all = button("showAllTransitions");
            QVERIFY(all && all->isChecked());
            auto* next = button("ncNext");
            auto* prev = button("ncPrevious");
            auto* play = button("ncPlay");
            auto* stop = button("ncStop");
            auto* speed = view.findChild<QSpinBox*>("ncRate");
            auto* text = view.code;
            QVERIFY(play && next && prev && stop && speed && text);
            const auto current = [&] { return view.code->textCursor().block().text(); };
            clickBranch(&view, 0, 2);
            auto* setup = view.manager->topLevelItem(0);
            auto* manual = setup->child(0);
            manual->setExpanded(true);
            auto* openGroup = manual->child(manual->childCount() - 1);
            openGroup->setExpanded(true);
            const auto stableTree = [&]
            {
                if (!manual->isExpanded() || !openGroup->isExpanded())
                    return false;
                for (int i = 1; i < setup->childCount(); ++i)
                    if (setup->child(i)->isExpanded())
                        return false;
                return true;
            };
            bool measured = false;
            for (int line : step.blocks)
            {
                next->click();
                QVERIFY(current().startsWith("N" + QString::number(line) + " "));
                QVERIFY(text->accessibleDescription().startsWith("N" + QString::number(line) + " "));
                QCOMPARE(view.manager->currentItem(), setup->child(2));
                QVERIFY(!all->isChecked());
                QVERIFY(stableTree());
                measured |= text->accessibleDescription().contains("Отвод 2 мм на сторону");
            }
            QVERIFY(measured);
            const auto last = current();
            next->click();
            QCOMPARE(current(), last);
            prev->click();
            QVERIFY(current() != last);
            stop->click();
            QCOMPARE(view.selectedTransitions(), QSet<QString>{step.id});
            speed->setValue(12);
            play->click();
            QVERIFY(play->isChecked());
            QTRY_VERIFY_WITH_TIMEOUT(!current().startsWith("N" + QString::number(step.blocks.first()) + " "), 900);
            if (play->isChecked())
                play->click();
            QVERIFY(stableTree());
            const auto paused = current();
            QTest::qWait(160);
            QCOMPARE(current(), paused);
            button("trajectoryView3D")->click();
            QCOMPARE(current(), paused);
            next->click();
            QVERIFY(current() != paused);
            button("trajectoryView2D")->click();
            view.clearSelection();
            // The whole program includes tool calls and spindle settings. A
            // motion selected by a tick must not shrink this playback scope.
            bool tool = false, spindle = false;
            const auto& moves = program.verification.moves;
            auto move = moves.cbegin();
            int previousTool = -1;
            for (const auto& line : program.text.split('\n'))
            {
                if (!line.startsWith('N'))
                    continue;
                auto* lastRow = view.manager->currentItem();
                next->click();
                QCOMPARE(current(), line.trimmed());
                QVERIFY(all->isChecked());
                QVERIFY(stableTree());
                if (view.selectedTransitions().isEmpty())
                    QCOMPARE(view.manager->currentItem(), lastRow);
                else
                {
                    auto* selected = view.manager->currentItem();
                    QCOMPARE(selected->parent(), setup);
                    QVERIFY(selected->text(0).startsWith(*view.selectedTransitions().cbegin()));
                }
                if (move != moves.cend() && move->physicalLine == view.code->textCursor().blockNumber() + 1)
                {
                    if (move->tool != previousTool)
                    {
                        const auto label = text->accessibleDescription().simplified();
                        const auto target = QString("N%1 %2 T%3 X %4 Z %5")
                                                .arg(move->line).arg(move->mode).arg(move->tool)
                                                .arg(pf::localized(move->x, 3), pf::localized(move->z, 3));
                        QVERIFY2(label.startsWith(target), qPrintable(label));
                        QVERIFY(!label.contains("Ход"));
                    }
                    previousTool = move->tool;
                    ++move;
                }
                if (line.contains(" T") || line.contains(" S"))
                {
                    tool |= line.contains(" T") && text->accessibleDescription().contains("Выбор инструмента");
                    spindle |= line.contains(" S") && text->accessibleDescription().contains("Обороты шпинделя");
                    QCOMPARE(view.code->extraSelections().size(), 1);
                    QVERIFY(view.selectedTransitions().isEmpty());
                }
            }
            QVERIFY(tool && spindle);
            QVERIFY(move == moves.cend());
            QVERIFY(current().endsWith(" M30"));
            prev->click();
            QVERIFY(current().endsWith(" M5"));
            stop->click();
            QVERIFY(stableTree());
            QVERIFY(view.code->extraSelections().isEmpty());
            clickBranch(&view, 0, 2);
            view.findChild<QToolButton*>("showRapids")->setChecked(false);
            next->click();
            QVERIFY(current().contains(" G1 "));
            play->click();
            view.setPending();
            QVERIFY(!play->isChecked() && !next->isEnabled());
            view.resetDocument();
            QVERIFY(!play->isEnabled() && view.code->toPlainText().isEmpty());
        }
    }
    void ncFrameKeysStayInTransition()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QVERIFY(w.openProject(QFINDTESTDATA("data/step/three-land-shaft.step")));
        QTRY_VERIFY(w.isReady());
        w.selectPage(1);
        auto* view = w.inspection;
        auto* rapids = view->findChild<QToolButton*>("showRapids");
        QVERIFY(rapids);
        const auto& program = w.currentProject()->programs.front();
        const auto& step = program.transitions.at(2);
        for (const bool show : {true, false})
        {
            rapids->setChecked(show);
            QVector<int> expected;
            for (const auto& m : program.verification.moves)
                if (step.blocks.contains(m.line) && (show || m.mode != "G0"))
                    expected.append(m.physicalLine);
            QVERIFY(expected.size() > 1);
            view->clearSelection();
            clickBranch(view, 0, 2);
            const auto key = [&](QWidget* widget, Qt::Key k, int physicalLine)
            {
                QTest::keyClick(widget, k);
                QCOMPARE(view->selectedTransitions(), QSet<QString>{step.id});
                QCOMPARE(view->code->textCursor().blockNumber() + 1, physicalLine);
                QVERIFY(!view->manager->topLevelItem(0)->child(2)->isExpanded());
            };
            for (int line : expected)
                key(view->trajectory, Qt::Key_Right, line);
            key(view->trajectory, Qt::Key_Down, expected.last());
            key(view->code, Qt::Key_Up, expected.at(expected.size() - 2));
            key(view->code, Qt::Key_Down, expected.last());
            for (int i = int(expected.size()) - 2; i >= 0; --i)
                key(view->trajectory, Qt::Key_Left, expected[i]);
            key(view->trajectory, Qt::Key_Left, expected.first());
            auto* stepItem = view->manager->topLevelItem(0)->child(2);
            stepItem->setExpanded(false);
            clickBranch(view, 0, 2);
            QTest::keyClick(view->manager, Qt::Key_Down);
            QCOMPARE(view->selectedTransitions(), QSet<QString>{program.transitions.at(3).id});
        }
    }

    void ncTrajectoryFrameSelection()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        w.setController("sinumerik840dsl");
        QTRY_VERIFY(w.isReady());
        w.selectPage(1);
        auto view = w.inspection;
        auto canvas = view->trajectory;
        QSignalSpy clicked(canvas, &pf::ui::TrajectoryCanvas::blockClicked);
        auto clickMove = [&](const QVector<pf::ParsedMove>& moves, qsizetype i)
        {
            canvas->grab();
            const auto& a = moves[i - 1];
            const auto& b = moves[i];
            const auto p = canvas->projectPoint((a.z + b.z) / 2., (a.x + b.x) / 4.);
            QVERIFY(canvas->rect().contains(p.toPoint()));
            const auto global = canvas->mapToGlobal(p);
            QMouseEvent press(QEvent::MouseButtonPress, p, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease, p, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(canvas, &press);
            QApplication::sendEvent(canvas, &release);
            QCOMPARE(clicked.size(), 1);
            QCOMPARE(clicked.takeFirst().first().toInt(), b.line);
            QCOMPARE(view->code->textCursor().blockNumber() + 1, b.physicalLine);
            int current = 0;
            for (const auto& mark : view->code->extraSelections())
                if (mark.format.background().color() != pf::ui::selection())
                {
                    ++current;
                    QCOMPARE(mark.cursor.blockNumber() + 1, b.physicalLine);
                }
            QCOMPARE(current, 1);
            QVERIFY(view->code->accessibleDescription().startsWith("N" + QString::number(b.line)));
            if (!view->selectedTransitions().isEmpty())
                QVERIFY(view->manager->viewport()->rect().intersects(view->manager->visualRect(view->manager->currentIndex())));
        };
        for (int setup : {0, 1})
        {
            view->setSetup(setup);
            QApplication::processEvents();
            canvas->resetView();
            const auto& program = w.currentProject()->programs[setup];
            const auto& moves = program.verification.moves;
            const int finishRow = setup == 0 ? 3 : 1;
            const auto& finish = program.transitions[finishRow];
            QVERIFY(finish.finishing);
            clickBranch(view, setup, finishRow);
            QCOMPARE(view->selectedTransitions(), QSet<QString>{finish.id});
            if (setup == 0)
            {
                // Both flange transitions retract along the same X from Z-12 to the clearance plane.
                qsizetype finishRetract = -1;
                for (qsizetype i = 1; i < moves.size(); ++i)
                    if (finish.blocks.contains(moves[i].line) && moves[i].mode == "G0" &&
                        moves[i].x == moves[i - 1].x && moves[i].z > moves[i - 1].z)
                        finishRetract = i;
                QVERIFY(finishRetract > 0);
                qsizetype roughRetract = -1;
                for (qsizetype i = 1; i < finishRetract; ++i)
                    if (program.transitions[0].blocks.contains(moves[i].line) && moves[i].mode == "G0" &&
                        moves[i - 1].z == moves[finishRetract - 1].z && moves[i].z == moves[finishRetract].z &&
                        moves[i - 1].x == moves[finishRetract - 1].x && moves[i].x == moves[finishRetract].x)
                    {
                        roughRetract = i;
                        break;
                    }
                QVERIFY(roughRetract > 0);
                clickMove(moves, finishRetract);
                QCOMPARE(view->selectedTransitions(), QSet<QString>{finish.id});
                view->code->setTextCursor(QTextCursor(view->code->document()->findBlockByNumber(
                    moves[roughRetract].physicalLine - 1)));
                QCOMPARE(view->selectedTransitions(), QSet<QString>{program.transitions[0].id});
                clickBranch(view, setup, finishRow, Qt::ControlModifier);
                view->code->setTextCursor(QTextCursor(view->code->document()->findBlockByNumber(
                    moves[finishRetract].physicalLine - 1)));
                QCOMPARE(view->selectedTransitions().size(), 2);
                view->code->setTextCursor(QTextCursor(view->code->document()->findBlockByNumber(
                    moves[roughRetract].physicalLine - 1)));
                clickMove(moves, roughRetract);
                QCOMPARE(view->selectedTransitions(), QSet<QString>{program.transitions[0].id});
            }
            for (const auto& mode : {QString("G0"), QString("G1")})
            {
                qsizetype index = -1;
                double longest = 0;
                for (qsizetype i = 1; i < moves.size(); ++i)
                {
                    const auto& a = moves[i - 1];
                    const auto& b = moves[i];
                    const double length = std::hypot(b.z - a.z, (b.x - a.x) / 2.);
                    if (finish.blocks.contains(b.line) && a.tool == b.tool && b.mode == mode && length > longest)
                    {
                        index = i;
                        longest = length;
                    }
                }
                QVERIFY(index > 0);
                view->code->setTextCursor(QTextCursor(view->code->document()->findBlockByNumber(
                    moves[index].physicalLine - 1)));
                QCOMPARE(view->selectedTransitions(), QSet<QString>{finish.id});
                clickMove(moves, index);
                QCOMPARE(view->selectedTransitions(), QSet<QString>{finish.id});
            }
        }
    }
    void ncCoincidentRapidAndCut()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto result = pf::generate(pf::importStep(root.filePath("Модели/Наружное точение/Приводной вал 148 с двумя фасками.step")));
        QVERIFY(result.ok());
        const auto& job = *result.project;
        const auto& program = job.programs.first();
        const auto& step = program.transitions.at(3);
        QCOMPARE(step.passes, (QVector<double>{42.4, 38.4, 34.4, 30.4}));
        pf::ui::TrajectoryCanvas canvas;
        canvas.resize(1080, 640);
        canvas.setProgram(job.parameters, program);
        canvas.selectBlocks(QSet<int>(step.blocks.cbegin(), step.blocks.cend()));
        canvas.showAll(false);
        canvas.show();
        QApplication::processEvents();
        canvas.fitSelection();
        const auto pixel = canvas.projectPoint(-18., 21.2).toPoint();
        const QRect sample(pixel.x() - 90, pixel.y() - 2, 180, 5);
        QVERIFY(canvas.rect().contains(sample));
        const auto both = canvas.grab(sample).toImage();
        canvas.showRapids(false);
        const auto cut = canvas.grab(sample).toImage();
        canvas.showRapids(true);
        canvas.showStage(pf::ui::PathStage::Rough, false);
        const auto rapid = canvas.grab(sample).toImage();
        QVERIFY(both != cut && both != rapid && cut != rapid);
        QSignalSpy picked(&canvas, &pf::ui::TrajectoryCanvas::blockClicked);
        QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, pixel);
        QCOMPARE(picked.size(), 1);
        const auto mode = [&](int line)
        {
            for (const auto& m : program.verification.moves)
                if (m.line == line)
                    return m.mode;
            return QString{};
        };
        QCOMPARE(mode(picked.takeFirst().first().toInt()), "G0");
        canvas.showStage(pf::ui::PathStage::Rough, true);
        canvas.grab();
        QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, pixel);
        QCOMPARE(picked.size(), 1);
        QCOMPARE(mode(picked.takeFirst().first().toInt()), "G1");
        screenshot(canvas, "shaft-overlapping-returns");
    }

    void ncRetractCrossingRapid()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        auto params = pf::importStep(root.filePath("tests/fixtures/turning/Шкив 90 с двумя канавками.step"));
        auto profile = pf::profileOf(params);
        for (auto& tool : profile.tools)
            if (tool.internal)
                tool.minBore = 22;
        params.set("turning", profile.json());
        pf::ui::Window w;
        QVERIFY(showActive(w));
        w.setParameters(params, false);
        QTRY_VERIFY(w.isReady());
        w.selectPage(1);
        auto* view = w.inspection;
        auto* canvas = view->trajectory;
        view->findChild<QToolButton*>("showRapids")->setChecked(true);
        canvas->grab();
        // The middle of the short feed retract is crossed by a radial G0 in the next transition.
        const auto& program = w.currentProject()->programs[0];
        const auto& moves = program.verification.moves;
        const auto stroke = std::find_if(moves.cbegin(), moves.cend(), [](const auto& m)
        {
            return m.mode == "G1" && qAbs(m.z + 29.4) < .001;
        });
        QVERIFY(stroke != moves.cend() && stroke != moves.cbegin());
        const auto& start = *(stroke - 1);
        const double z = (stroke->z + start.z) / 2., radius = (stroke->x + start.x) / 4.;
        const auto pivot = canvas->projectPoint(z, radius);
        QWheelEvent wheel(pivot, canvas->mapToGlobal(pivot), {}, QPoint(0, 120 * 15), Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(canvas, &wheel);
        canvas->grab();
        const auto p = canvas->projectPoint(z, radius) + QPointF(0., .45);
        const auto global = canvas->mapToGlobal(p);
        QMouseEvent press(QEvent::MouseButtonPress, p, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, p, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(canvas, &press);
        QApplication::sendEvent(canvas, &release);
        QCOMPARE(view->code->textCursor().blockNumber() + 1, stroke->physicalLine);
    }
    void ncOperationNavigation()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        w.selectPage(1);
        auto* view = w.inspection;
        auto* pending = view->findChild<QLabel*>("ncProgramNotice");
        QVERIFY(pending);
        const auto programLabels = [view]
        {
            QStringList result;
            for (int i = 0; i < view->manager->topLevelItemCount(); ++i)
                result.append(view->manager->topLevelItem(i)->text(0).section(' ', 0, 0));
            return result;
        };
        const QStringList originalLabels{"010", "020"};
        QCOMPARE(programLabels(), originalLabels);
        const auto* modes = view->findChild<QWidget*>("inspectionModes");
        QVERIFY(modes && modes->isVisible());
        QCOMPARE(modes->y(), view->layout()->contentsMargins().top());
        QTRY_COMPARE(view->manager->mapTo(view, QPoint()).y(), modes->geometry().bottom() + 1);
        const auto original = *w.currentProject();
        const auto clickOperation = [&](int index)
        {
            clickBranch(view, index);
            QVERIFY(atNavigationSection(w, 2, index));
            QCOMPARE(view->setupIndex(), index);
            QCOMPARE(programLabels()[index], view->setupIds().value(index));
        };
        const auto firstDrawing = view->trajectory->grab().toImage();
        auto* scroll = view->code->verticalScrollBar();
        QVERIFY(scroll->maximum() > 2);
        const int firstPosition = scroll->maximum() / 2;
        scroll->setValue(firstPosition);
        clickOperation(1);
        QVERIFY(view->trajectory->grab().toImage() != firstDrawing);
        QCOMPARE(w.process->setupChoice->currentIndex(), 1);
        QCOMPARE(view->code->toPlainText(), QString(original.programs[1].text).replace("\r\n", "\n"));
        QVERIFY(view->manager->topLevelItem(1)->child(0)->text(0).startsWith(original.programs[1].transitions.first().id));
        const auto& secondSetup = original.programs[1].transitions;
        QVERIFY(!secondSetup.isEmpty());
        clickBranch(view, 1, int(secondSetup.size()) - 1);
        const QSet<QString> selected{secondSetup.last().id};
        QCOMPARE(view->selectedTransitions(), selected);
        const int position = scroll->maximum() / 2;
        scroll->setValue(position);
        w.selectMachiningSection(1);
        QVERIFY(!view->isVisible() && atNavigationSection(w, 1, 0));
        w.selectMachiningSection(0);
        QVERIFY(view->isVisible() && atNavigationSection(w, 2, 1));
        QCOMPARE(view->selectedTransitions(), selected);
        QCOMPARE(scroll->value(), position);
        view->setPending();
        clickOperation(0);
        QCOMPARE(scroll->value(), firstPosition);
        QVERIFY(pending->text().contains("предыдущая УП"));
        w.process->setupChoice->setCurrentIndex(1);
        QVERIFY(atNavigationSection(w, 2, 1));
        QCOMPARE(view->selectedTransitions(), selected);
        QCOMPARE(scroll->value(), position);
        view->setProject(original);
        QCOMPARE(programLabels(), originalLabels);
        QVERIFY(atNavigationSection(w, 2, 1));
        QCOMPARE(scroll->value(), position);
        QVERIFY(!pending->isVisible());
        auto edited = original;
        auto extra = original.programs.first();
        extra.setupId = "045";
        extra.text = "third program";
        edited.programs.append(extra);
        view->setProject(edited);
        QCOMPARE(programLabels(), QStringList({"010", "020", extra.setupId}));
        clickOperation(2);
        QCOMPARE(view->code->toPlainText(), extra.text);
        QCOMPARE(w.process->setupChoice->currentIndex(), 1);
        clickBranch(view, 2, 1);
        const auto extraSelected = view->selectedTransitions();
        edited.programs.move(2, 0);
        view->setProject(edited);
        QCOMPARE(programLabels(), QStringList({extra.setupId, "010", "020"}));
        QVERIFY(atNavigationSection(w, 2, 0));
        QCOMPARE(view->selectedTransitions(), extraSelected);
        QCOMPARE(view->code->toPlainText(), extra.text);
        edited.programs = {original.programs[1]};
        view->setProject(edited);
        QCOMPARE(programLabels(), QStringList{"020"});
        clickOperation(0);
        view->setSetup(2);
        QVERIFY(atNavigationSection(w, 2, 0));
        edited.programs.clear();
        view->setProject(edited);
        QApplication::processEvents();
        QVERIFY(programLabels().isEmpty());
        QCOMPARE(view->setupIndex(), -1);
        QVERIFY(w.pageButtons[2]->isVisible() && w.pageButtons[2]->property("currentLocation").toBool());
        auto* heading = w.pageButtons[2];
        QCOMPARE(heading->arrowType(), Qt::NoArrow);
        QTest::mouseClick(heading, Qt::LeftButton, {}, {16, heading->height()/2});
        QCOMPARE(heading->arrowType(), Qt::NoArrow);
        QVERIFY(view->code->toPlainText().isEmpty());
        QTRY_COMPARE(view->manager->mapTo(view, QPoint()).y(), modes->geometry().bottom() + 1);
        view->setProject(original);
        QCOMPARE(programLabels(), originalLabels);
        QCOMPARE(heading->arrowType(), Qt::NoArrow);
        QTest::mouseClick(heading, Qt::LeftButton);
        QVERIFY(view->manager->isVisible());
        QVERIFY(atNavigationSection(w, 2, 0));
    }
    void clearNcSelectionAndLocalControls()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        w.selectPage(1);
        QApplication::processEvents();
        auto view = w.inspection;
        const auto toolbar = w.findChild<QWidget*>("trajectoryToolbar");
        QVERIFY(toolbar && w.pageButtons[2]->isVisible());
        const auto* bar = view->findChild<QWidget*>("inspectionModes");
        QVERIFY(bar && bar->isAncestorOf(toolbar));
        QVERIFY(bar->geometry().bottom() < view->trajectory->mapTo(view, QPoint()).y());
        for (auto surface : {static_cast<QWidget*>(view->manager->viewport()), view->code->viewport(),
                             static_cast<QWidget*>(view->trajectory)})
        {
            clickBranch(view, view->setupIndex(), 1);
            QVERIFY(!view->code->extraSelections().isEmpty());
            QTest::mouseClick(surface, Qt::RightButton);
            QVERIFY(view->selectedTransitions().isEmpty());
            QCOMPARE(view->manager->selectedItems(),
                     QList<QTreeWidgetItem*>{view->manager->topLevelItem(view->setupIndex())});
            QVERIFY(view->code->extraSelections().isEmpty());
            for (int index : {1, 0})
            {
            clickBranch(view, index);
                QCOMPARE(view->setupIndex(), index);
            }
            QVERIFY(view->selectedTransitions().isEmpty());
            QVERIFY(view->code->extraSelections().isEmpty());
        }
        clickBranch(view, view->setupIndex(), 2);
        view->code->setFocus();
        QTest::keyClick(view->code, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(view->code, Qt::Key_Escape);
        QVERIFY(!view->code->textCursor().hasSelection());
        QVERIFY(view->selectedTransitions().isEmpty());
        auto fit = w.findChild<QToolButton*>("fitTrajectory");
        const auto allTransitions = bar->findChild<QToolButton*>("showAllTransitions");
        QVERIFY(fit && allTransitions);
        auto* zoom = w.findChild<QToolButton*>("fitSelection");
        QVERIFY(zoom && zoom->isEnabled() && zoom->toolTip().contains("рабочие"));
        QCOMPARE(zoom->height(), fit->height());
        QCOMPARE(fit->height(), w.findChild<QToolButton*>("trajectoryView2D")->height());
        QVERIFY(!fit->accessibleName().isEmpty());
        QCOMPARE(fit->width(), fit->height());
        QVERIFY(!QRect(fit->mapTo(bar, QPoint()), fit->size()).intersects(
            QRect(allTransitions->mapTo(bar, QPoint()), allTransitions->size())));
        const auto solid = toolbar->findChild<QToolButton*>("trajectoryView3D");
        QVERIFY(solid && solid->x() > fit->geometry().right());
        QCOMPARE(toolbar->width() - solid->geometry().right() - 1, toolbar->layout()->contentsMargins().right());
        auto* canvas = view->trajectory;
        const QPointF fitted = canvas->projectPoint(0, 0);
        QTest::mouseClick(zoom, Qt::LeftButton);
        QVERIFY(QLineF(fitted, canvas->projectPoint(0, 0)).length() > 1);
        fit->click();
        QCOMPARE(canvas->projectPoint(0, 0), fitted);
        const QPoint pivot(5, 5);
        QWheelEvent wheel(pivot, canvas->mapToGlobal(pivot), {}, QPoint(0, 120), Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(canvas, &wheel);
        QVERIFY(QLineF(fitted, canvas->projectPoint(0, 0)).length() > 1);
        fit->setFocus();
        QTest::mouseClick(fit, Qt::LeftButton);
        QCOMPARE(canvas->projectPoint(0, 0), fitted);
        view->trajectory->grab(); // flush the reset viewport before deriving screen coordinates
        const auto moves = w.currentProject()->programs[0].verification.moves;
        bool clicked = false;
        for (qsizetype i = 1; i < moves.size(); ++i)
        {
            if (moves[i].mode != "G1" || moves[i].tool != moves[i - 1].tool)
                continue;
            const auto point =
                view->trajectory->projectPoint((moves[i].z + moves[i - 1].z) / 2, (moves[i].x + moves[i - 1].x) / 4)
                    .toPoint();
            if (!view->trajectory->rect().adjusted(10, 10, -10, -10).contains(point))
                continue;
            QSignalSpy block(view->trajectory, &pf::ui::TrajectoryCanvas::blockClicked);
            QTest::mouseClick(view->trajectory, Qt::LeftButton, Qt::NoModifier, point);
            QCOMPARE(block.size(), 1);
            QVERIFY(!view->selectedTransitions().isEmpty());
            QTRY_COMPARE(QApplication::focusWidget(), view->trajectory);
            QTest::keyClick(w.windowHandle(), Qt::Key_Escape);
            QVERIFY(view->selectedTransitions().isEmpty());
            QVERIFY(view->code->extraSelections().isEmpty());
            clicked = true;
            break;
        }
        QVERIFY(clicked);
        w.setController("sinumerik840dsl");
        QTRY_VERIFY(w.isReady());
        QVERIFY(view->selectedTransitions().isEmpty());
        QVERIFY(view->code->extraSelections().isEmpty());
        screenshot(w, "15-nc-colors-and-controls");
    }
    void editableStockDimensions()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(1);
        const auto input = [&](const QString& key) { return w.findChild<pf::ui::NumericEdit*>("parameter_" + key); };
        QCOMPARE(input("blankLength")->text(), QString("157,5"));
        QCOMPARE(input("blankOverhang")->text(), QString("132,5"));
        QTest::mouseClick(input("blankLength"), Qt::LeftButton);
        QCOMPARE(QApplication::focusWidget(), input("blankLength"));
        QTest::keyClicks(input("blankLength"), "180");
        QTest::keyClick(w.windowHandle(), Qt::Key_Return);
        QTRY_VERIFY(w.isReady());
        QVERIFY(!w.parameters().b("autoBlankLength"));
        w.editValue("blankOverhang", "140");
        QTRY_VERIFY(w.isReady());
        QVERIFY(!input("gripLength"));
        QVERIFY(!input("chuckClearance"));
        QCOMPARE(pf::calculate(w.parameters()).gripLength, 40.);
        QCOMPARE(pf::calculate(w.parameters()).chuckClearance, 17.5);
        w.editValue("length", "117");
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().n("blankLength"), 180.);
        QCOMPARE(w.parameters().n("blankOverhang"), 140.);
        for (const auto& theme : {QString("light"), QString("dark")})
        {
            pf::ui::applyTheme(theme);
            w.process->focusField("blankOverhang");
            screenshot(w, "stock-length-overhang-" + theme);
        }
        w.editValue("blankLength", "150");
        QVERIFY(!w.isReady());
        QCOMPARE(w.parameters().n("blankLength"), 150.);
        w.editValue("blankLength", "-");
        QTest::mouseClick(w.process->resetStock, Qt::LeftButton);
        QTRY_VERIFY(w.isReady());
        QVERIFY(w.parameters().b("autoBlankLength"));
        QVERIFY(w.parameters().b("autoBlankOverhang"));
        QCOMPARE(w.parameters().n("blankLength"), 158.5);
        QCOMPARE(w.parameters().n("blankOverhang"), 133.5);
        w.editValue("blankLength", "180");
        w.editValue("blankOverhang", "145");
        QTRY_VERIFY(w.isReady());
        QVERIFY(!w.parameters().b("autoBlankLength"));
        QCOMPARE(w.parameters().n("blankLength"), 180.);
        QCOMPARE(pf::calculate(w.parameters()).gripLength, 35.);
        pf::ui::applyTheme("light");
    }
    void technologyExtensionLines()
    {
        const auto result = pf::generate(pf::Parameters());
        QVERIFY(result.ok());
        const auto& project = *result.project;
        QImage image(900, 650, QImage::Format_ARGB32);
        image.fill(pf::ui::paper());
        QPainter painter(&image);
        const auto& setup = project.programs[0].setup;
        const auto drawing = pf::ui::drawSetup(painter, image.rect(), project.parameters, setup, "gripLength");
        painter.end();
        QCOMPARE(drawing.extensionLines.size(), 2);
        QCOMPARE(drawing.extensionLines[0].p1(),
                 drawing.map(setup.jawsFrontZ - setup.gripLength, -setup.gripDiameter / 2 - 15));
        QCOMPARE(drawing.extensionLines[1].p1(), drawing.map(setup.jawsFrontZ, -setup.gripDiameter / 2 - 15));
        QCOMPARE(drawing.extensionLines[0].p2(), drawing.parameterIndicator.p1());
        QCOMPARE(drawing.extensionLines[1].p2(), drawing.parameterIndicator.p2());
        const auto calculated = pf::calculate(project.parameters);
        {
            QPainter check(&image);
            const auto gap = pf::ui::drawSetup(check, image.rect(), project.parameters, setup, "chuckClearance");
            QCOMPARE(gap.extensionLines[0].p1(),
                     gap.map(calculated.partingBackZ, -project.parameters.n("stockDiameter") / 2));
            QCOMPARE(gap.extensionLines[1].p1(), gap.map(setup.jawsFrontZ, -setup.gripDiameter / 2));
        }
        for (const auto& program : project.programs)
        {
            QPainter check(&image);
            const auto clearance =
                pf::ui::drawSetup(check, image.rect(), project.parameters, program.setup, "clearanceZ");
            QCOMPARE(clearance.extensionLines.size(), 2);
            const auto faceZ = program.setup.flipped ? project.parameters.n("trimAllowance") : 0.;
            const auto faceRadius =
                program.setup.flipped ? calculated.targetBodyDiameter / 2 : project.parameters.n("stockDiameter") / 2;
            QCOMPARE(clearance.extensionLines[0].p1(),
                     clearance.map(faceZ, faceRadius + project.parameters.n("clearanceX")));
            QCOMPARE(clearance.extensionLines[0].p2(), clearance.parameterIndicator.p1());
            QCOMPARE(clearance.extensionLines[1].p1(), clearance.map(faceZ + project.parameters.n("clearanceZ"),
                                                                     faceRadius + project.parameters.n("clearanceX")));
            QCOMPARE(clearance.extensionLines[1].p2(), clearance.parameterIndicator.p2());
            check.end();
            QPainter radialCheck(&image);
            const auto radial =
                pf::ui::drawSetup(radialCheck, image.rect(), project.parameters, program.setup, "clearanceX");
            QCOMPARE(radial.extensionLines.size(), 2);
            QCOMPARE(radial.extensionLines[0].p1(), radial.map(faceZ + project.parameters.n("clearanceZ"), faceRadius));
            QCOMPARE(radial.extensionLines[1].p1(), radial.map(faceZ + project.parameters.n("clearanceZ"),
                                                               faceRadius + project.parameters.n("clearanceX")));
        }
    }
    void jawsStayAtFixtureWidth()
    {
        pf::Parameters p;
        pf::TurningProfile profile;
        profile.outer = {{"od", {32.}, {45.}}};
        pf::proposeRoute(profile, p);
        p.set("turning", profile.json());
        p.set("autoBlankOverhang", false);
        p.set("blankOverhang", 62.);
        p.set("autoBlankLength", false);
        p.set("gripLength", 25.);
        p.set("stockDiameter", 48.);
        pf::ui::SetupMapping view;
        view.origin = {650, 210};
        view.scale = 4;
        for (const double length : {87., 151.})
        {
            p.set("blankLength", length);
            const auto setup = pf::firstSetupFixture(p, pf::calculate(p));
            QImage image(800, 420, QImage::Format_ARGB32);
            image.fill(pf::ui::paper());
            QPainter painter(&image);
            pf::ui::drawSetup(painter, image.rect(), p, setup, {}, pf::ui::SetupView::Fixture, view);
            painter.end();
            for (const int sign : {1, -1})
            {
                const double radius = sign * (setup.gripDiameter / 2 + 6);
                const auto pixel = [&](double behind)
                { return image.pixelColor(view.map(setup.jawsFrontZ - behind, radius).toPoint()); };
                QVERIFY(pixel(24) != pf::ui::paper());
                QCOMPARE(pixel(26), pf::ui::paper());
                QCOMPARE(pixel(60), pf::ui::paper());
            }
        }
    }
    void depthDimensionsStartAtAllowanceEdge()
    {
        const auto generated = pf::generate(pf::Parameters());
        QVERIFY(generated.ok());
        const auto& project = *generated.project;
        const auto& p = project.parameters;
        const auto& c = project.calculations;
        for (const auto& key : {"depthOutside", "depthInside", "finishAllowance"})
        {
            QImage image(900, 650, QImage::Format_ARGB32);
            image.fill(pf::ui::paper());
            QPainter painter(&image);
            const auto drawing = pf::ui::drawSetup(painter, image.rect(), p, project.programs[0].setup, key);
            painter.end();
            const bool inside = QString(key) == "depthInside";
            const auto& transition = project.programs[0].transitions[inside ? 5 : 1];
            const bool rough = QString(key) != "finishAllowance";
            const auto z = inside ? 0 : rough ? transition.zEnd : -c.targetFlangeWidth;
            const auto from = rough ? transition.startDiameter / 2 : c.targetBodyDiameter / 2;
            const auto to = rough ? transition.passes.first() / 2 : from + p.n(key);
            if (rough)
            {
                QCOMPARE(drawing.cuttingPasses.size(), transition.passes.size());
                for (int i = 0; i < transition.passes.size(); ++i)
                {
                    QCOMPARE(drawing.cuttingPasses[i].p1(), drawing.map(transition.zStart, transition.passes[i] / 2));
                    QCOMPARE(drawing.cuttingPasses[i].p2(), drawing.map(transition.zEnd, transition.passes[i] / 2));
                }
            }
            QCOMPARE(drawing.extensionLines.size(), 2);
            QCOMPARE(drawing.extensionLines[0].p1(), drawing.map(z, from));
            QCOMPARE(drawing.extensionLines[1].p1(), drawing.map(z, to));
            QCOMPARE(drawing.extensionLines[0].p2(), drawing.parameterIndicator.p1());
            QCOMPARE(drawing.extensionLines[1].p2(), drawing.parameterIndicator.p2());
            QVERIFY(drawing.parameterIndicator.x1() > drawing.map(0, 0).x());
            QVERIFY(std::abs(drawing.parameterIndicator.length() / drawing.scale - std::abs(to - from)) < 1e-8);
        }
    }
    void clampDimensionCaptionOutsideJaws()
    {
        const auto generated = pf::generate(pf::Parameters());
        QVERIFY(generated.ok());
        const auto& project = *generated.project;
        for (const auto size : {QSize(360, 350), QSize(900, 650), QSize(700, 1000)})
            for (const auto& program : project.programs)
            {
                QImage image(size, QImage::Format_ARGB32);
                image.fill(pf::ui::paper());
                QPainter painter(&image);
                const auto drawing =
                    pf::ui::drawSetup(painter, image.rect(), project.parameters, program.setup, "gripLength");
                painter.end();
                const auto& setup = program.setup;
                const auto jawRadius = setup.gripDiameter / 2;
                const QRectF jaw(drawing.map(setup.jawsFrontZ - setup.gripLength, -jawRadius),
                                 drawing.map(setup.jawsFrontZ, -jawRadius - 15));
                QVERIFY(!drawing.parameterLabel.intersects(jaw.normalized()));
                QVERIFY(drawing.parameterLabel.top() >= jaw.normalized().bottom() + 7);
                QVERIFY(drawing.parameterLabel.bottom() < drawing.parameterIndicator.y1());
                QCOMPARE(drawing.parameterLabel.center().x(), drawing.parameterIndicator.center().x());
                QVERIFY(QRectF(image.rect()).contains(drawing.parameterLabel));
            }
    }
    void facingDiagramMatchesAxialPasses()
    {
        pf::Parameters p;
        p.set("trimAllowance", 1);
        p.set("depthOutside", .31);
        const auto g = pf::generate(p);
        QVERIFY(g.ok());
        const auto& program = g.project->programs[1];
        const auto& levels = program.transitions.first().passes;
        QCOMPARE(levels, QVector<double>({.733, .467, .2}));
        QImage image(900, 650, QImage::Format_ARGB32);
        QPainter painter(&image);
        const auto view =
            pf::ui::drawSetup(painter, image.rect(), g.project->parameters, program.setup, "depthOutside");
        QCOMPARE(view.cuttingPasses.size(), levels.size());
        for (qsizetype i = 0; i < levels.size(); ++i)
            QCOMPARE(view.cuttingPasses[i].x1(), view.map(levels[i], 0).x());
    }
    void workOriginCrosshairs()
    {
        for (const auto& theme : {QString("light"), QString("dark")})
        {
            pf::ui::applyTheme(theme);
            QImage image(64, 64, QImage::Format_ARGB32);
            image.fill(pf::ui::paper());
            QPainter painter(&image);
            painter.setRenderHint(QPainter::Antialiasing);
            pf::ui::drawWorkOrigin(painter, QPointF(32, 32));
            painter.end();
            for (const auto offset : {QPoint(12, 0), QPoint(-12, 0), QPoint(0, 12), QPoint(0, -12), QPoint(4, 0),
                                      QPoint(-4, 0), QPoint(0, 4), QPoint(0, -4)})
            {
                const auto color = image.pixelColor(QPoint(32, 32) + offset);
                QVERIFY(std::abs(color.lightness() - pf::ui::paper().lightness()) > 60);
            }
            for (const auto point : {QPoint(28, 28), QPoint(25, 27)})
            {
                int contrast = 0;
                for (int x = -1; x <= 1; ++x)
                    for (int y = -1; y <= 1; ++y)
                        contrast = std::max(contrast, std::abs(image.pixelColor(point + QPoint(x, y)).lightness() -
                                                               pf::ui::paper().lightness()));
                QVERIFY(contrast > 60);
            }
            image.save(output + "/work-origin-" + theme + ".png");
        }
        pf::ui::applyTheme("light");
    }
    void solidStockAxisHasGaps()
    {
        const auto root = QFileInfo(QFINDTESTDATA("../CMakeLists.txt")).dir();
        const auto model = root.filePath(QStringLiteral("Модели/Наружное точение/Приводной вал 148 с двумя фасками.step"));
        QVERIFY(QFileInfo::exists(model));
        const auto shaft = pf::importStep(model);
        const auto generated = pf::generate(shaft);
        QVERIFY(generated.ok());
        QCOMPARE(shaft.n("stockBore"), 0.);
        const double length = pf::profileOf(shaft).total();
        for (const auto& program : generated.project->programs)
        {
            QImage image(1050, 620, QImage::Format_RGB32);
            image.fill(pf::ui::paper());
            QPainter painter(&image);
            const auto view = pf::ui::drawSetup(painter, image.rect(), shaft, program.setup);
            painter.end();
            const auto left = view.map(-length * .85, 0).toPoint();
            const auto right = view.map(-length * .15, 0).toPoint();
            int clear = 0;
            for (int x = qMin(left.x(), right.x()); x < qMax(left.x(), right.x()); ++x)
                clear += image.pixelColor(x, left.y()) == pf::ui::paper();
            QVERIFY2(clear > qAbs(right.x() - left.x()) / 30, "The half-section contour obscures gaps in the centreline");
            if (!output.isEmpty() && !program.setup.flipped)
                QVERIFY(image.save(QDir(output).filePath("solid-shaft-setup.png")));
        }
    }

    void fitOnlyForHiddenDimensions()
    {
        const auto parameters = pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"));
        const auto profile = pf::profileOf(parameters);
        QWidget host;
        pf::ui::ProfileSection sheet(&host);
        pf::ui::Part3D model;
        pf::ui::DrawingToolbar toolbar("test", &sheet, &model, &host);
        auto* fit = toolbar.findChild<QToolButton*>("testdrawingFitAll");
        auto* two = toolbar.findChild<QToolButton*>("testview2D");
        auto* three = toolbar.findChild<QToolButton*>("testview3D");
        QVERIFY(fit && three && two);
        toolbar.setDimensionOptions(false);
        sheet.setSurfaceTable(true);
        sheet.showProfile(profile);
        placeOnPrimary(host);
        host.resize(900, 600);
        sheet.resize(host.size());
        host.show();
        const auto id = profile.outer.first().id;
        QTRY_VERIFY(!sheet.dimensionBounds(id, true).isEmpty() && !fit->isVisible());
        const auto checkMark = [](QToolButton* b)
        {
            const auto pixels = b->grab().toImage();
            const auto color = b->isChecked() ? pf::ui::accentColor() : pf::ui::inactiveStripeColor();
            QCOMPARE(pixels.pixelColor(1, 1), color);
            QCOMPARE(pixels.pixelColor(pixels.width() - 2, 1), color);
        };
        checkMark(two);
        checkMark(three);
        QCOMPARE(two->geometry().right() + 1, three->x());
        host.resize(348, 300);
        sheet.resize(host.size());
        QTRY_VERIFY(sheet.dimensionBounds(id, true).isEmpty() && fit->isVisible());
        const auto anchor = two->mapTo(&host, QPoint());
        QTest::mouseClick(fit, Qt::LeftButton);
        QTRY_VERIFY(!sheet.dimensionBounds(id, true).isEmpty() && !fit->isVisible());
        QCOMPARE(two->mapTo(&host, QPoint()), anchor);
        QTest::keyClick(&sheet, Qt::Key_Escape);
        QTRY_VERIFY(fit->isVisible());
        host.resize(900, 600);
        sheet.resize(host.size());
        QTRY_VERIFY(!fit->isVisible());
        toolbar.selectMode(1);
        QVERIFY(fit->isVisible());
        toolbar.selectMode(0);
        QVERIFY(!fit->isVisible());
    }
    void fixturePreviewFitsBothSetups()
    {
        auto parameters = pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"));
        auto profile = pf::profileOf(parameters);
        profile.outer.first().diameter.lower = -.01;
        parameters.set("turning", profile.json());
        const auto generated = pf::generate(parameters);
        QVERIFY(generated.ok());
        pf::ui::ProfileView technology(true);
        technology.setParameters(parameters);
        auto* fixture = technology.findChild<pf::ui::SetupSelector*>("fixturePreview");
        auto* tolerances = technology.findChild<QAction*>("processProfiledrawingTolerances");
        auto* cutaway = technology.findChild<QAction*>("processProfilemodelSection");
        auto* toolbar = technology.findChild<pf::ui::DrawingToolbar*>();
        auto* flat = technology.findChild<QToolButton*>("processProfileview2D");
        auto* solid = technology.findChild<QToolButton*>("processProfileview3D");
        QVERIFY(fixture && tolerances && cutaway && toolbar && flat && solid);
        fixture->resize(fixture->sizeHint());
        fixture->layout()->activate();
        QCOMPARE(fixture->button(0)->geometry().right() + 1, fixture->button(1)->x());
        technology.setSection(2);
        auto* fit = technology.findChild<QToolButton*>("processProfiledrawingFitAll");
        auto* deviations = technology.findChild<QToolButton*>("processProfiletoggleTolerances");
        auto* dimensionMenu = flat->menu();
        QVERIFY(dimensionMenu && dimensionMenu->isEnabled() && !solid->menu());
        QVERIFY(fit && fit->isHidden() && deviations && !deviations->isHidden());
        deviations->click();
        QVERIFY(!tolerances->isChecked());
        technology.setSection(0);

        pf::ui::ProfileSection sheet;
        sheet.setContentsMargins(0, toolbar->sizeHint().height(), 0, 0);
        for (int side : {0, 1})
        {
            fixture->setCurrentIndex(side);
            QVERIFY(!flat->menu() && !solid->menu());
            QVERIFY(!dimensionMenu->isEnabled());
            QTest::keyClick(flat, Qt::Key_Down, Qt::AltModifier);
            QVERIFY(!dimensionMenu->isVisible());
            toolbar->selectMode(1);
            QVERIFY(solid->menu() && solid->menu()->actions().contains(cutaway));
            toolbar->selectMode(0);
            QVERIFY(!flat->menu() && !solid->menu());
            sheet.showFixture(parameters, side);
            const auto& setup = generated.project->programs[side].setup;
            for (const QSize size : {QSize(480, 340), QSize(1016, 690), QSize(2800, 1580)})
            {
                sheet.resize(size);
                const QRectF bounds = sheet.contentsRect().adjusted(8, 8, -8, -8);
                const auto viewport = pf::ui::fitSetup(bounds, parameters, setup, pf::ui::SetupView::Fixture, true);
                QImage rendered(size, QImage::Format_RGB32);
                QPainter painter(&rendered);
                painter.setFont(sheet.font());
                const auto mapping = pf::ui::drawSetup(painter, bounds, parameters, setup, {}, pf::ui::SetupView::Fixture, viewport);
                painter.end();
                const double margin = .04 * std::min(bounds.width(), bounds.height());
                const auto padded = bounds.adjusted(margin, margin, -margin, -margin);
                sheet.render(&rendered);
                const auto radius = setup.gripDiameter / 2;
                for (const int sign : {-1, 1})
                {
                    const auto jaw = QRectF(mapping.map(setup.jawsFrontZ - setup.gripLength, sign * (radius + 15)),
                                            mapping.map(setup.jawsFrontZ, sign * radius)).normalized();
                    QVERIFY(padded.contains(jaw));
                    const auto color = rendered.pixelColor(jaw.center().toPoint());
                    QVERIFY(color.saturation() < 40);
                    QVERIFY(std::abs(color.lightness() - pf::ui::paper().lightness()) > 60);
                }
            }
        }
        technology.setSection(2);
        QCOMPARE(flat->menu(), dimensionMenu);
        QVERIFY(dimensionMenu->isEnabled() && !deviations->isHidden() && fit->isHidden());
        QVERIFY(!tolerances->isChecked());
    }
    void jawContactAndClipping()
    {
        const auto generated = pf::generate(pf::Parameters());
        QVERIFY(generated.ok());
        const auto& job = *generated.project;
        QImage image(900, 600, QImage::Format_RGB32);
        const QRectF bounds = image.rect();
        for (const auto* theme : {"light", "dark"})
        {
            pf::ui::applyTheme(theme);
            for (const auto& program : job.programs)
                for (const auto mode : {pf::ui::SetupView::Fixture, pf::ui::SetupView::FullPath})
                {
                    const auto& setup = program.setup;
                    const auto fit = pf::ui::fitSetup(bounds, job.parameters, setup, mode, true);
                    auto view = fit;
                    const double centerZ = setup.jawsFrontZ - setup.gripLength / 2;
                    const double r = setup.gripDiameter / 2;
                    const auto render = [&] {
                        image.fill(pf::ui::paper());
                        QPainter painter(&image);
                        pf::ui::drawSetup(painter, bounds, job.parameters, setup, {}, mode, view);
                    };
                    const auto pixel = [&](double z, double radius) {
                        return image.pixelColor(view.map(z, radius).toPoint());
                    };
                    const auto isJaw = [](QColor c) {
                        return c.saturation() < 40 && std::abs(c.lightness() - pf::ui::paper().lightness()) > 60;
                    };
                    render();
                    const auto original = image;
                    for (int sign : {-1, 1})
                    {
                        const auto body = pixel(centerZ, sign * (r + 7));
                        QVERIFY(isJaw(body));
                        const auto grip = pixel(centerZ, sign * (r + 2. / fit.scale));
                        QVERIFY(isJaw(grip) && std::abs(grip.lightness() - body.lightness()) >= 20);
                        // No label in the clear area over or under the jaw.
                        const auto edge = view.map(centerZ, sign * (r + 15)).toPoint();
                        const int half = std::min(36, int(setup.gripLength * fit.scale * .45));
                        for (int y = 4; y <= 20; ++y)
                            for (int x = -half; x <= half; ++x)
                            {
                                const auto testPoint = edge + QPoint(x, -sign * y);
                                QVERIFY2(image.pixelColor(testPoint) == pf::ui::paper(),
                                         qUtf8Printable(QString("%1 / %2 × %3").arg(setup.id).arg(testPoint.x()).arg(testPoint.y())));
                            }
                    }
                    for (const int side : {-1, 1})
                    {
                        const double edge = side < 0 ? bounds.left() : bounds.right();
                        view = fit;
                        view.origin.rx() += edge - view.map(centerZ, 0).x();
                        render();
                        const QPoint visible(int(edge) - side * 4, qRound(view.map(centerZ, r + 7).y()));
                        QVERIFY(isJaw(image.pixelColor(visible)));
                        view.origin.rx() += side * (setup.gripLength * view.scale / 2 + 2);
                        render();
                        // The projecting shoulder of the flipped part may occupy this pixel.
                        // With the jaws fully off-screen the scene must match the part alone.
                        auto without = setup;
                        without.gripDiameter = 0;
                        QImage bare(image.size(), image.format());
                        bare.fill(pf::ui::paper());
                        QPainter paint(&bare);
                        pf::ui::drawSetup(paint, bounds, job.parameters, without, {}, mode, view);
                        paint.end();
                        QCOMPARE(image, bare);
                    }
                    view = fit;
                    view.scale = 2 * bounds.height() / setup.gripDiameter;
                    view.origin += bounds.center() - view.map(centerZ, 0);
                    render();
                    QVERIFY(!isJaw(image.pixelColor(bounds.center().toPoint() + QPoint(0, 9))));
                    view.origin += bounds.center() - view.map(centerZ, -r - 15);
                    render();
                    QVERIFY(isJaw(pixel(centerZ, -r - 7)));
                    view = fit;
                    render();
                    QCOMPARE(image, original);
                }
        }
        pf::ui::applyTheme("light");
    }
    void technologyAxesInCorner()
    {
        const auto generated = pf::generate(pf::Parameters());
        QVERIFY(generated.ok());
        const auto& job = *generated.project;
        const QRectF narrowPanel(0, 0, 150, 650);
        const auto fitted = pf::ui::fitSetup(narrowPanel, job.parameters, job.programs[0].setup, pf::ui::SetupView::Fixture, true);
        QVERIFY(fitted.scale * job.calculations.targetLength > narrowPanel.width() / 3);
        const auto verifyAxes = [](QWidget* canvas, int direction)
        {
            QImage image(canvas->size(), QImage::Format_RGB32);
            canvas->render(&image);
            const QPoint base = pf::ui::partAxesOrigin(image.size(), direction).toPoint();
            const auto marked = [&](QPoint p)
            {
                return std::abs(image.pixelColor(p).lightness() - pf::ui::paper().lightness()) > 30;
            };
            for (int d = 5; d <= 38; ++d)
            {
                const QPoint vertical = base - QPoint(0, d), horizontal = base + QPoint(direction * d, 0);
                QVERIFY(marked(vertical) || marked(vertical - QPoint(1, 0)));
                QVERIFY(marked(horizontal) || marked(horizontal - QPoint(0, 1)));
            }
        };
        pf::ui::Window w;
        QVERIFY(showActive(w));
        for (const auto size : {w.minimumSize(), QSize(1200, 720)})
        {
            w.resize(size);
            for (int side : {0, 1})
                for (int page : {1, 2, 3})
                {
                    w.selectMachiningSection(page);
                    w.process->setupChoice->setCurrentIndex(side);
                    QApplication::processEvents();
                    verifyAxes(w.process->diagram, 1);
                }
        }
        auto profile = pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"));
        auto shape = pf::profileOf(profile);
        for (int orientation : {0, 1})
        {
            if (orientation)
            {
                shape.changeFirstEnd(profile);
                profile.set("turning", shape.json());
            }
            w.setParameters(profile, false);
            auto* view = w.findChild<pf::ui::ProfileView*>("profileTechnology");
            QVERIFY(view);
            auto* section = view->findChild<pf::ui::ProfileSection*>();
            auto* side = view->findChild<pf::ui::SetupSelector*>("fixturePreview");
            QVERIFY(section && side);
            constexpr int direction = 1;
            w.selectMachiningSection(1);
            for (int setup : {0, 1})
            {
                side->setCurrentIndex(setup);
                QApplication::processEvents();
                verifyAxes(section, direction);
            }
            w.selectMachiningSection(2);
            QTRY_VERIFY(section->isVisible());
            verifyAxes(section, direction);
            w.selectMachiningSection(3);
            auto* path = view->findChild<pf::ui::TrajectoryCanvas*>("cutPreviewPath");
            QTRY_VERIFY(path && path->isVisible());
            verifyAxes(path, direction);
        }
    }
    void compactPanelsAndTopAlignment()
    {
        pf::ui::Window w;
        QVERIFY(showWithSidebar(w));
        QTRY_VERIFY(w.isReady());
        const auto checkSheet = [](QWidget* page, QWidget* sheet, QWidget* left)
        {
            QVERIFY(sheet && left && sheet->isVisible() && left->isVisible());
            const int boundary = qobject_cast<QSplitterHandle*>(left) ? left->contentsRect().right() + 1 : left->width();
            // Both belong to the same window. Global coordinates on an odd physical
            // pixel at 200% round to the next logical pixel on a round trip.
            const int leftEdge = page->mapFrom(page->window(), left->mapTo(page->window(), QPoint(boundary, 0))).x();
            const auto* controls = page->findChild<QWidget*>("fixturePreview");
            if (controls && controls->isVisibleTo(page))
                QVERIFY(controls->mapTo(page, controls->rect().topRight()).x() < leftEdge);
            QCOMPARE(sheet->mapTo(page, QPoint()), QPoint(leftEdge, 0));
            const auto tip = sheet->mapTo(page, sheet->rect().bottomRight());
            QVERIFY2(tip == page->rect().bottomRight(), qPrintable(
                QString("%1 on %2: drawing ends at %3, page ends at %4").arg(sheet->objectName(),
                    page->metaObject()->className(), QDebug::toString(tip), QDebug::toString(page->rect().bottomRight()))));
        };
        auto* sidebar = w.findChild<QWidget*>("navigationSidebar");
        auto* dimensions = w.findChild<QWidget*>("dimensionHost");
        QVERIFY(sidebar && dimensions && dimensions->isVisible());
        QCOMPARE(dimensions->mapTo(&w, QPoint()), sidebar->mapTo(&w, QPoint(sidebar->width(), 0)));
        checkSheet(w.part, w.part->canvas, dimensions);
        auto* hide = w.part->dimensionPanel()->findChild<QToolButton*>("hideDimensions");
        QVERIFY(hide && hide->isVisible());
        QTest::mouseClick(hide, Qt::LeftButton);
        QTRY_COMPARE(w.part->mapTo(&w, QPoint()), sidebar->mapTo(&w, QPoint(sidebar->width(), 0)));
        QVERIFY(!dimensions->isVisible());
        checkSheet(w.part, w.part->canvas, sidebar);
        showDimensions(w);
        auto* panel = w.part->dimensionPanel();
        auto* collapse = w.findChild<QToolButton*>("sidebarToggle");
        QVERIFY(panel->isVisible() && collapse);
        const int openWidth = w.part->canvas->width();
        collapse->click();
        QTRY_VERIFY(w.part->canvas->width() > openWidth);
        QVERIFY(panel->isVisible());
        collapse->click();
        showDimensions(w);
        QTRY_COMPARE(w.part->canvas->width(), openWidth);
        QVERIFY(panel->isVisible());
        QCOMPARE(w.part->canvas->mapTo(w.part, QPoint()).y(), 0);
        const auto* toolbar = w.part->findChild<pf::ui::DrawingToolbar*>();
        QVERIFY(toolbar && toolbar->isVisible());
        const QRect toolsOnCanvas(w.part->canvas->mapFrom(w.part, toolbar->mapTo(w.part, QPoint())), toolbar->size());
        QVERIFY2(w.part->canvas->rect().contains(toolsOnCanvas),
                 qPrintable(QDebug::toString(toolsOnCanvas) + " on " + QDebug::toString(w.part->canvas->rect())));
        for (const auto& d : pf::dimensions())
            QVERIFY2(!toolsOnCanvas.intersects(w.part->canvas->dimensionBounds(d.key).toAlignedRect()), qPrintable(d.key));
        QCOMPARE(w.part->canvas->mapTo(w.part, w.part->canvas->rect().bottomRight()), w.part->rect().bottomRight());
        QApplication::processEvents();
        QVERIFY(!w.part->canvas->grab().isNull());
        const auto origin = w.part->canvas->projectPoint(0, 0);
        const auto available = w.part->canvas->width();
        w.part->openDimension("length");
        QTRY_COMPARE(w.part->canvas->width(), available);
        const auto openCanvas = w.part->canvas->grab();
        if (!output.isEmpty())
            QVERIFY(openCanvas.save(QDir(output).filePath("sleeve-editor-drawing.png")));
        for (const auto& d : pf::dimensions())
        {
            const auto label = w.part->canvas->dimensionBounds(d.key);
            QVERIFY2(!label.isEmpty() && w.part->canvas->rect().contains(label.toAlignedRect()),
                     qPrintable(QString("%1 label %2,%3 %4x%5 on %6x%7").arg(d.key).arg(label.x()).arg(label.y())
                                    .arg(label.width()).arg(label.height()).arg(w.part->canvas->width())
                                    .arg(w.part->canvas->height())));
        }
        w.part->closeDimension();
        QTRY_COMPARE(w.part->canvas->width(), available);
        QApplication::processEvents();
        QVERIFY(!w.part->canvas->grab().isNull());
        QCOMPARE(w.part->canvas->projectPoint(0, 0), origin);
        w.selectMachiningSection(1);
        QApplication::processEvents();
        auto parameters = w.findChild<QStackedWidget*>("processParameters");
        QVERIFY(parameters);
        const auto checkPanels = [&]
        {
            const auto drawing = w.process->diagram;
            QVERIFY(parameters->width() <= 320);
            checkSheet(w.process, drawing, parameters->parentWidget());
            QVERIFY(w.process->setupChoice->mapTo(w.process, w.process->setupChoice->rect().topRight()).x() < drawing->x());
            QCOMPARE(drawing->drawingRect().top(), pf::ui::PanelInset);
            QVERIFY(!drawing->visibleRegion().isEmpty());
        };
        checkPanels();
        const auto normalHeight = w.process->diagram->height();
        const auto bounds = w.process->diagram->geometry();
        for (const int section : {2, 3, 1})
        {
            w.selectMachiningSection(section);
            QApplication::processEvents();
            QCOMPARE(w.process->diagram->geometry(), bounds);
        }
        w.showMaximized();
        QApplication::processEvents();
        checkPanels();
        QVERIFY2(w.process->diagram->height() >= normalHeight,
                 qPrintable(QString("Normal %1, maximized %2 on %3").arg(normalHeight)
                                .arg(w.process->diagram->height()).arg(QDebug::toString(w.screen()->availableGeometry()))));
        screenshot(w, "compact-technology-top");
        pf::ui::PartCanvas canvas;
        canvas.resize(500, 650);
        canvas.setParameters(w.parameters());
        canvas.grab();
        const auto topOffset = [&]
        { return canvas.projectPoint(0, w.parameters().n("flangeDiameter") / 2).y() - canvas.height() / 2.; };
        const auto firstTop = topOffset();
        canvas.resize(500, 950);
        canvas.grab();
        // The extra height can make room for an external depth lane. Once width is
        // the limiting dimension, further vertical space only recentres the sheet.
        QVERIFY(topOffset() <= firstTop + 1.);
        const auto widthLimitedTop = topOffset();
        canvas.resize(500, 1250);
        canvas.grab();
        QCOMPARE(topOffset(), widthLimitedTop);

        QVERIFY(w.openProject(QFINDTESTDATA("data/step/flanged-shaft.step")));
        auto* part = w.findChild<pf::ui::ProfileView*>("profilePart");
        auto* technology = w.findChild<pf::ui::ProfileView*>("profileTechnology");
        QVERIFY(part && technology);
        checkSheet(part, part->findChild<pf::ui::ProfileSection*>(), dimensions);
        w.selectMachiningSection(1);
        QTRY_VERIFY(technology->isVisible());
        auto* split = technology->findChild<pf::ui::Splitter*>();
        QVERIFY(split && split->count() == 2);
        auto* section = technology->findChild<pf::ui::ProfileSection*>();
        checkSheet(technology, section, split->handle(1));
        auto* toolbar3D = technology->findChild<QToolButton*>("processProfileview3D");
        QVERIFY(section && toolbar3D);
        const QRect button(toolbar3D->mapTo(technology, QPoint()), toolbar3D->size());
        const QRect drawing(section->mapTo(technology, QPoint()), section->size());
        QCOMPARE(button.top() - drawing.top(), pf::ui::PanelInset);
        QCOMPARE(drawing.right() - button.right(), pf::ui::PanelInset);
    }
    void stableSetupOrientationAndHatching()
    {
        // Measure the rendered pitch perpendicular to the lines at three drawing sizes.
        double previousPitch = 0;
        for (const int span : {100, 330, 1000})
        {
            QImage sample(span, span, QImage::Format_RGB32);
            sample.fill(Qt::white);
            QPainter painter(&sample);
            QPainterPath material;
            material.addRect(sample.rect());
            pf::ui::drawHatching(painter, material, {}, pf::ui::sectionHatchPitch(sample.size()), Qt::black, 1);
            painter.end();
            QVector<int> crossings;
            for (int x = 1; x < span - 2; ++x)
                if (sample.pixelColor(x, 12) == Qt::black && sample.pixelColor(x - 1, 12) != Qt::black)
                {
                    crossings.append(x);
                    QCOMPARE(sample.pixelColor(x - 1, 13), QColor(Qt::black));
                }
            QVERIFY(crossings.size() >= 4);
            const auto pitch = (crossings.last() - crossings.first()) / ((crossings.size() - 1) * std::sqrt(2.));
            const double pitchMm = pitch * 25.4 / 96.;
            QVERIFY(pitchMm >= 1 && pitchMm <= 10 && pitch > previousPitch);
            previousPitch = pitch;
        }
        const auto g = pf::generate(pf::Parameters());
        QVERIFY(g.ok());
        const auto& p = g.project->parameters;
        const QRectF area(0, 0, 900, 650);
        const auto first = pf::ui::fitSetup(area, p, g.project->programs[0].setup, pf::ui::SetupView::Fixture, true);
        const auto second = pf::ui::fitSetup(area, p, g.project->programs[1].setup, pf::ui::SetupView::Fixture, true);
        for (auto point : pf::axisContour(p, true))
        {
            const auto back = -g.project->calculations.targetLength - point.x();
            QCOMPARE(first.map(point.x(), point.y()).y(), second.map(back, point.y()).y());
            QVERIFY(std::abs(first.map(point.x(), point.y()).x() + second.map(back, point.y()).x() -
                             (first.map(0, 0).x() + first.map(-g.project->calculations.targetLength, 0).x())) < .001);
        }
        const auto render = [&](pf::ui::SetupMapping mapping)
        {
            QImage image(900, 650, QImage::Format_ARGB32);
            image.fill(pf::ui::paper());
            QPainter painter(&image);
            pf::ui::drawSetup(painter, area, p, g.project->programs[0].setup, {}, pf::ui::SetupView::Fixture, mapping);
            return image;
        };
        const auto before = render(first);
        auto moved = first;
        const QPoint shift(23, 11);
        moved.origin += shift;
        const auto after = render(moved);
        const auto patch = QRect(first.map(-60, 35).toPoint() - QPoint(7, 7), QSize(14, 14));
        QCOMPARE(before.copy(patch), after.copy(patch.translated(shift)));
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        auto collapse = w.findChild<QToolButton*>("sidebarToggle");
        collapse->click();
        QApplication::processEvents();
        QCOMPARE(w.part->canvas->mapTo(w.part, w.part->canvas->rect().bottomRight()), w.part->rect().bottomRight());
        w.selectMachiningSection(1);
        w.editValue("cutoffWidth", "4,5");
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.currentProject()->calculations.cutoffWidth, 4.5);
        w.process->focusField("cutoffWidth");
        QCOMPARE(w.process->sectionIndex(), int(pf::ui::ProcessView::Tooling));
        QCOMPARE(w.process->diagram->highlightedField(), QString("cutoffWidth"));
        auto parting = w.process->findChild<QWidget*>("partingParameters");
        QVERIFY(parting && parting->isVisible());
        screenshot(w, "cutoff-width-adjustment");
        w.process->setupChoice->setCurrentIndex(1);
        QVERIFY(!parting->isVisible());
        QVERIFY(w.process->diagram->highlightedField() != "cutoffWidth");
    }
    void invalidGeometryViews()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        w.part->views->setCurrentIndex(1);
        QTest::qWait(200);
        QVERIFY(w.part->model->isValid());
        w.part->views->setCurrentIndex(0);
        w.editValue("length", "110");
        QTRY_VERIFY(w.isReady());
        w.editValue("flangeWidth", "116");
        QVERIFY(!w.isReady());
        w.part->views->setCurrentIndex(1);
        QTest::qWait(100);
        const auto lastValid = w.part->model->grabFramebuffer();
        w.part->views->setCurrentIndex(0);
        w.editValue("flangeWidth", "12");
        QTRY_VERIFY(w.isReady());
        w.part->views->setCurrentIndex(1);
        QTest::qWait(100);
        QCOMPARE(w.part->model->grabFramebuffer(), lastValid);
        w.selectMachiningSection(1);
        const auto diagram = w.process->diagram->grab().toImage();
        w.editValue("boreDiameter", "110");
        QCOMPARE(w.process->diagram->grab().toImage(), diagram);
    }
    void interruptedDrag()
    {
        auto w = std::make_unique<pf::ui::Window>();
        QVERIFY(showActive(*w));
        QTRY_VERIFY(w->isReady());
        auto canvas = w->part->canvas;
        const auto start = canvas->edgePoint("flangeWidth").toPoint();
        const auto origin = canvas->projectPoint(0, 0);
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(canvas, start - QPoint(20, 0));
        QVERIFY(canvas->isDragging());
        const auto accepted = w->parameters();
        QWheelEvent wheel(start, canvas->mapToGlobal(start), {}, QPoint(0, 120), Qt::LeftButton, Qt::ControlModifier,
                          Qt::NoScrollPhase, false);
        QApplication::sendEvent(canvas, &wheel);
        QCOMPARE(canvas->projectPoint(0, 0), origin);
        QEvent deactivate(QEvent::WindowDeactivate);
        QApplication::sendEvent(canvas, &deactivate);
        QVERIFY(!canvas->isDragging());
        QTest::mouseMove(canvas, start - QPoint(40, 0));
        QCOMPARE(w->parameters(), accepted);
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, start - QPoint(40, 0));
        QTRY_VERIFY(w->isReady());
        // Destruction while a grab is active must not re-enter a destroyed future watcher.
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, canvas->edgePoint("flangeWidth").toPoint());
        QTest::mouseMove(canvas, start - QPoint(50, 0));
        w.reset();
        QWidget receiver;
        QTest::mouseRelease(&receiver, Qt::LeftButton);
    }
    void sectionLabelsKeepEdgesVisible()
    {
        for (const auto size : {QSize(500, 350), QSize(700, 500)})
            for (const double diameter : {124., 200.})
            {
                auto parameters = pf::Parameters();
                parameters.set("autoStock", true);
                parameters.set("flangeDiameter", diameter);
                if (diameter == 200.)
                {
                    parameters.set("flangeWidthLowerDeviation", -.1);
                    parameters.set("counterboreDepthLowerDeviation", -.05);
                }
                parameters = pf::resolveStock(pf::resolveTolerances(parameters));
                QVERIFY(pf::validate(parameters).isEmpty());
                pf::ui::PartCanvas canvas;
                canvas.resize(size);
                canvas.setParameters(parameters);
                canvas.setShowTolerances(true);
                const auto image = canvas.grab().toImage();
                QPainterPath edges;
                const auto contour = pf::axisContour(parameters);
                for (const int side : {1, -1})
                {
                    edges.moveTo(canvas.projectPoint(contour[0].x(), side * contour[0].y()));
                    for (qsizetype i = 1; i < contour.size(); ++i)
                        edges.lineTo(canvas.projectPoint(contour[i].x(), side * contour[i].y()));
                    edges.closeSubpath();
                }
                for (const auto& edge : pf::sectionProjectionEdges(parameters))
                {
                    edges.moveTo(canvas.projectPoint(edge.x1(), edge.y1()));
                    edges.lineTo(canvas.projectPoint(edge.x2(), edge.y2()));
                }
                QPainterPathStroker stroker;
                stroker.setWidth(2);
                const auto visibleEdges = stroker.createStroke(edges);
                QVector<QRectF> diameterLabels;
                QSignalSpy edit(&canvas, &pf::ui::PartCanvas::editRequested);
                for (const auto& d : pf::dimensions())
                {
                    const auto label = canvas.dimensionBounds(d.key);
                    if (d.key.endsWith("Diameter"))
                    {
                        QVERIFY(label.height() > label.width());
                        const auto radius = parameters.n(d.nominal) / 2;
                        const double top = canvas.projectPoint(0, radius).y(), bottom = canvas.projectPoint(0, -radius).y();
                        const bool inside = label.top() >= top && label.bottom() <= bottom;
                        QVERIFY(inside || label.top() > bottom || label.bottom() < top);
                        if (inside)
                        {
                            const bool bore = d.key == "boreDiameter" || d.key == "counterboreDiameter";
                            const auto axis = canvas.projectPoint(0, 0).y();
                            QVERIFY(bore ? label.center().y() >= axis - .01 : label.center().y() <= axis + .01);
                        }
                        const auto margin = QPointF(label.left() + 1, label.center().y());
                        QCOMPARE(image.pixelColor((margin * image.devicePixelRatio()).toPoint()), pf::ui::paper());
                        for (const auto& previous : diameterLabels)
                            QVERIFY2(!previous.intersects(label), qPrintable(d.key));
                        diameterLabels.append(label);
                        const QPointF linePoint(label.right() + pf::ui::DimensionTextGap, label.center().y());
                        for (const auto point : {label.center(), linePoint})
                        {
                            QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, point.toPoint());
                            QCOMPARE(edit.count(), 1);
                            QCOMPARE(edit.takeFirst().first().toString(), d.key);
                        }
                    }
                    // Allow the contour stroke and keep five more logical pixels clear of the caption.
                    QVERIFY2(!visibleEdges.intersects(label.adjusted(-5, -5, 5, 5)), qPrintable(QString("%1, %2x%3, Ø%4, box %5,%6 %7x%8").arg(d.key).arg(size.width()).arg(size.height()).arg(diameter).arg(label.x()).arg(label.y()).arg(label.width()).arg(label.height())));
                    QVERIFY2(QRectF(canvas.rect()).contains(label), qPrintable(d.key));
                }
                if (!output.isEmpty())
                    QVERIFY(image.save(
                        QDir(output).filePath(QString("16-section-%1-%2.png").arg(size.width()).arg(diameter))));
            }
    }
    void sectionProjection()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        auto canvas = w.part->canvas;
        const auto image = canvas->grab().toImage();
        if (!output.isEmpty())
            image.save(QDir(output).filePath("11-section-projection-canvas.png"));
        const auto color = pf::ui::ink();
        const auto hasEdge = [&](double z, double radius)
        {
            const auto point = canvas->projectPoint(z, radius) * image.devicePixelRatio();
            for (int y = qRound(point.y()) - 2; y <= qRound(point.y()) + 2; ++y)
                for (int x = qRound(point.x()) - 2; x <= qRound(point.x()) + 2; ++x)
                {
                    const auto pixel = image.pixelColor(x, y);
                    // Thin edges can share coverage across two pixels at fractional DPI.
                    if (std::abs(pixel.lightness() - pf::ui::paper().lightness()) >
                        .6 * std::abs(color.lightness() - pf::ui::paper().lightness()))
                        return true;
                }
            return false;
        };
        // Independent CAD half-body projection: both faces and the bore shoulder remain visible in the hole.
        for (const double z : {-116., -28., 0.})
            for (const double radius : {-10., 10.})
                QVERIFY2(hasEdge(z, radius), qPrintable(QString("Missing section edge Z%1 R%2").arg(z).arg(radius)));
        QVERIFY(!hasEdge(-70, 10));
        screenshot(w, "11-section-projection");
    }
    void draftRecovery()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        w.part->openDimension("boreDiameter");
        auto upper = w.part->dimensionPane()->upper;
        w.part->dimensionPane()->focusField(upper);
        upper->selectAll();
        QTest::keyClicks(upper, "-");
        QVERIFY(!w.isReady());
        w.part->closeDimension();
        w.editValue("gripLength", "30");
        w.part->openDimension("boreDiameter");
        QCOMPARE(w.part->dimensionPane()->upper->text(), QString("-"));
        QVERIFY(!w.isReady());
        upper = w.part->dimensionPane()->upper;
        w.part->dimensionPane()->focusField(upper);
        upper->selectAll();
        QTest::keyClicks(upper, "0.5");
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(1);

        w.editValue("stockDiameter", "-");
        QVERIFY(!w.isReady());
        QTest::mouseClick(w.process->resetStock, Qt::LeftButton);
        QTRY_VERIFY(w.isReady());
        auto stock = w.findChild<pf::ui::NumericEdit*>("parameter_stockDiameter");
        QVERIFY(stock->isEnabled());
        QVERIFY(stock->text() != "-");
    }
    void ncCenteredWhenPaneGrows()
    {
        const auto g = pf::generate(pf::Parameters());
        QVERIFY(g.ok());
        const auto& job = *g.project;
        const auto fit = [&](int height)
        {
            return pf::ui::fitSetup({0, 0, 400, double(height)}, job.parameters, job.programs.first().setup, pf::ui::SetupView::FullPath, true);
        };
        const auto before = fit(600), after = fit(900);
        QCOMPARE(after.scale, before.scale);
        QCOMPARE(after.origin - before.origin, QPointF(0, 150));
    }
    void hollowSecondSetup()
    {
        const auto g = pf::generate(pf::Parameters());
        QVERIFY(g.ok());
        for (const auto mode : {pf::ui::SetupView::Fixture, pf::ui::SetupView::FullPath})
        {
            QImage image(900, 650, QImage::Format_ARGB32);
            image.fill(pf::ui::paper());
            QPainter painter(&image);
            const auto mapping = pf::ui::drawSetup(painter, image.rect(), g.project->parameters,
                                                   g.project->programs[1].setup, {}, mode);
            painter.end();
            for (const int side : {-1, 1})
            {
                QCOMPARE(image.pixelColor(mapping.map(1, side * 10).toPoint()), pf::ui::paper());
                QCOMPARE(image.pixelColor(mapping.map(1, side * 32).toPoint()), pf::ui::selection());
            }
        }
    }
    void machiningIndicators()
    {
        for (const auto& controller : {"axioma", "sinumerik840dsl"})
        {
            pf::Parameters parameters;
            parameters.set("controller", controller);
            const auto g = pf::generate(parameters);
            QVERIFY(g.ok());
            for (const auto& program : g.project->programs)
                for (const auto& feed : {"feedRough", "feedFinish"})
                {
                    QImage image(900, 650, QImage::Format_ARGB32);
                    image.fill(pf::ui::paper());
                    QPainter painter(&image);
                    const auto mapping =
                        pf::ui::drawSetup(painter, image.rect(), g.project->parameters, program.setup, feed);
                    painter.end();
                    const auto direction = mapping.parameterIndicator.p2() - mapping.parameterIndicator.p1();
                    bool matched = false;
                    const auto& moves = program.verification.moves;
                    for (qsizetype i = 1; i < moves.size(); ++i)
                    {
                        if (moves[i].mode != "G1" || moves[i].feed != parameters.n(feed))
                            continue;
                        if (!program.setup.flipped &&
                            (moves[i - 1].x != moves[i].x ||
                             std::none_of(program.transitions.cbegin(), program.transitions.cend(), [&](const auto& t) {
                                 return t.kind == "body" && t.blocks.contains(moves[i].line);
                             })))
                            continue;
                        const auto cut =
                            mapping.map(moves[i].z, moves[i].x / 2) - mapping.map(moves[i - 1].z, moves[i - 1].x / 2);
                        QVERIFY(QPointF::dotProduct(direction, cut) > 0);
                        QVERIFY(std::abs(direction.x() * cut.y() - direction.y() * cut.x()) < 1e-6);
                        matched = true;
                        break;
                    }
                    QVERIFY(matched);
                }
            QImage image(900, 650, QImage::Format_ARGB32);
            image.fill(pf::ui::paper());
            QPainter painter(&image);
            const auto mapping = pf::ui::drawSetup(painter, image.rect(), g.project->parameters,
                                                   g.project->programs[0].setup, "depthInside");
            painter.end();
            const auto& rough = g.project->programs[0].transitions[5];
            QVERIFY(!rough.finishing && rough.sleeveSurface() == "counterboreDiameter");
            // The highlighted layer is the first actual pass of counterbore roughing.
            QCOMPARE(mapping.parameterIndicator.p1().y(), mapping.map(0, rough.startDiameter / 2).y());
            QCOMPARE(mapping.parameterIndicator.p2().y(), mapping.map(0, rough.passes.first() / 2).y());
            const auto& c = g.project->calculations;
            const auto shoulder =
                mapping.map(-c.targetCounterboreDepth, (c.targetBoreDiameter + c.targetCounterboreDiameter) / 4)
                    .toPoint();
            bool visible = false;
            for (int y = shoulder.y() - 2; y <= shoulder.y() + 2; ++y)
                for (int x = shoulder.x() - 2; x <= shoulder.x() + 2; ++x)
                {
                    const auto pixel = image.pixelColor(x, y), edge = pf::ui::ink();
                    // A fractional column shares the outline between adjacent pixels. Distinguish the neutral
                    // edge from the colored roughing passes which terminate at the same shoulder.
                    const int paper = pf::ui::paper().lightness();
                    visible |= std::abs(pixel.red() - pixel.green()) <= 3 &&
                               std::abs(pixel.blue() - pixel.green()) <= 3 &&
                               std::abs(pixel.lightness() - paper) > .65 * std::abs(edge.lightness() - paper);
                }
            QVERIFY2(visible, "The depth label must leave the counterbore shoulder visible.");
        }
    }
    void simulationBlankAndToolAssignments()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        w.setController("sinumerik840dsl");
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(1);
        auto blank = w.findChild<QCheckBox*>("simulationBlank");
        QVERIFY(blank && blank->isVisible() && !blank->isChecked());
        QVERIFY(!w.parameters().b("simulationBlank"));
        QVERIFY(!w.currentProject()->programs[0].text.contains("WORKPIECE"));
        QTemporaryDir kit;
        QVERIFY(w.exportTo(kit.filePath("without-blank")));
        QTest::mouseClick(blank, Qt::LeftButton);
        QTRY_VERIFY(w.isReady());
        QVERIFY(w.parameters().b("simulationBlank"));
        QVERIFY(w.currentProject()->programs[0].text.contains("WORKPIECE"));
        w.selectMachiningSection(2);
        auto outer = w.findChild<pf::ui::ChoiceList*>("outerTools");
        QVERIFY(outer);
        chooseFromList(outer, outer->findData("custom"));
        w.editValue("customOuterName", "My turning tool");
        w.editValue("outerToolNumber", "7");
        w.editValue("outerCorrector", "2");
        w.editValue("boringToolNumber", "9");
        w.editValue("boringCorrector", "3");
        auto body = w.findChild<pf::ui::ChoiceList*>("bodyTools");
        QVERIFY(body);
        auto* tools = w.findChild<QWidget*>("setupToolTable");
        QVERIFY(tools && tools->isAncestorOf(outer) && tools->isAncestorOf(body));
        for (const auto& role : QStringList{"outer", "body", "boring"})
        {
            auto* t = tools->findChild<pf::ui::NumericEdit*>("parameter_" + role + "ToolNumber");
            auto* d = tools->findChild<pf::ui::NumericEdit*>("parameter_" + role + "Corrector");
            auto* instrument = tools->findChild<pf::ui::ChoiceList*>(role + "Tools");
            QVERIFY(t && d && instrument);
            QTRY_COMPARE(t->mapTo(tools, QPoint()).y(), d->mapTo(tools, QPoint()).y());
            QTRY_COMPARE(t->mapTo(tools, QPoint()).y(), instrument->mapTo(tools, QPoint()).y());
        }
        chooseFromList(body, body->findData("custom"));
        w.editValue("customBodyName", "My reverse tool");
        w.editValue("bodyToolNumber", "12");
        w.editValue("bodyCorrector", "4");
        QTRY_VERIFY(w.isReady());
        QVERIFY(w.currentProject()->programs[0].text.contains("T7 D2"));
        QVERIFY(w.currentProject()->programs[0].text.contains("T9 D3"));
        QVERIFY(w.currentProject()->programs[0].text.contains("T12 D4"));
        for (const auto theme : {"light", "dark"})
        {
            pf::ui::applyTheme(theme);
            w.process->focusField("outerToolNumber");
            QCOMPARE(w.process->diagram->highlightedField(), QString("outerTooling"));
            screenshot(w, QString("tools-outer-") + theme);
            w.process->focusField("bodyToolNumber");
            QCOMPARE(w.process->diagram->highlightedField(), QString("bodyTooling"));
            screenshot(w, QString("tools-body-") + theme);
            w.process->focusField("boringToolNumber");
            QCOMPARE(w.process->diagram->highlightedField(), QString("boringTooling"));
            screenshot(w, QString("tools-boring-") + theme);
            for (const auto key : {"depthOutside", "depthInside"})
            {
                w.process->focusField(key);
                screenshot(w, QString("passes-") + key + "-" + theme);
            }
        }
        w.process->setupChoice->setCurrentIndex(1);
        w.process->focusField("outerToolNumber");
        QCOMPARE(w.process->setupChoice->currentIndex(), 1);
        QVERIFY(w.findChild<pf::ui::NumericEdit*>("parameter_outerToolNumber")->isVisible());
        QVERIFY(!w.findChild<pf::ui::NumericEdit*>("parameter_bodyToolNumber")->isVisible());
        QVERIFY(!blank->isVisible());
        w.selectPage(0);
        QVERIFY(w.saveProject(kit.filePath("tools.json")));
        QVERIFY(w.openProject(kit.filePath("tools.json")));
        QTRY_VERIFY(w.isReady());
        QCOMPARE(w.parameters().n("outerToolNumber"), 7.);
        QCOMPARE(w.parameters().s("customOuterName"), QString("My turning tool"));
        QCOMPARE(w.parameters().n("bodyToolNumber"), 12.);
        QCOMPARE(w.parameters().s("customBodyName"), QString("My reverse tool"));
        pf::ui::applyTheme("light");
    }
    void mouseAndKeyboardFocusFrames()
    {
        pf::ui::Window w;
        QVERIFY(showWithSidebar(w));
        const auto countFocusPixels = [](QWidget* control)
        {
            auto* frame = control->findChild<QWidget*>("controlFrame", Qt::FindDirectChildrenOnly);
            if (!frame)
                return -1;
            QImage image(frame->size(), QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            frame->render(&image, {}, {}, QWidget::RenderFlags{});
            const QColor focus = control->property("dimensionInput").toBool() ? pf::ui::muted()
                : pf::ui::dark() ? QColor("#eeeeee") : QColor("#272727");
            int pixels = 0;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    pixels += image.pixelColor(x, y) == focus;
            return pixels;
        };
        auto* page = w.findChild<QToolButton*>("section_0_0");
        QVERIFY(page && page->isVisible());
        const auto click = [&](QWidget* target)
        {
            QTest::mouseClick(w.windowHandle(), Qt::LeftButton, Qt::NoModifier,
                              target->mapTo(&w, target->rect().center()));
        };
        click(w.pageButtons[1]);
        click(page);
        QVERIFY(page->hasFocus() && atNavigationSection(w, 0, 0));
        const QRect focusBand(8, 0, page->width() - 16, 5);
        const auto mouseAppearance = renderedArea(page, focusBand);
        w.pageButtons[1]->setFocus(Qt::ShortcutFocusReason);
        page->setFocus(Qt::ShortcutFocusReason);
        QVERIFY(renderedArea(page, focusBand) != mouseAppearance);
        click(page);
        QCOMPARE(renderedArea(page, focusBand), mouseAppearance);

        auto* field = nominalEditor(w);
        click(field);
        QVERIFY(field->hasFocus());
        QCOMPARE(countFocusPixels(field), 0);
        QTest::keyClick(field, Qt::Key_Tab);
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_Backtab);
        QTRY_VERIFY(field->hasFocus());
        QVERIFY(countFocusPixels(field) > 0);
    }
    void controlFramesOnPhysicalPixels()
    {
        const auto previousTheme = QSettings().value("appearance/theme", "system").toString();
        const auto restoreTheme = qScopeGuard([&] { pf::ui::applyTheme(previousTheme); });
#ifdef Q_OS_WIN
        int fontId = -1;
        if (QGuiApplication::platformName() == "offscreen" && !QFontDatabase::hasFamily("Segoe UI"))
            fontId = QFontDatabase::addApplicationFont(QStandardPaths::locate(QStandardPaths::FontsLocation, "segoeui.ttf"));
        const auto removeFont = qScopeGuard([&] { if (fontId >= 0) QFontDatabase::removeApplicationFont(fontId); });
#endif
        QWidget panel;
        panel.setAttribute(Qt::WA_DontShowOnScreen);
        panel.resize(168, 244);
        QLineEdit field(&panel);
        field.setText("А");
        pf::ui::ChoiceList combo(&panel);
        combo.setEditable(true);
        combo.addItem("Материал");
        combo.lineEdit()->setCursorPosition(0);
        QDoubleSpinBox spin(&panel);
        spin.setValue(12.5);
        QPushButton command("Сохранить", &panel);
        QToolButton tool(&panel);
        tool.setText("2D");
        QFrame dropArea(&panel);
        dropArea.setObjectName("stepDropArea");
        const QList<QWidget*> controls{&field, &combo, &spin, &command, &tool, &dropArea};
        panel.show();
        panel.activateWindow();
        combo.setFocus();
        QTRY_VERIFY(combo.hasFocus());
        QTest::keyClick(&combo, Qt::Key_Backtab);
        QTRY_VERIFY(field.hasFocus());
        QVERIFY(panel.testAttribute(Qt::WA_KeyboardFocusChange));
        QVERIFY(field.fontMetrics().inFont(QChar(u'А')));
        for (const auto& theme : {QString("light"), QString("dark")})
        {
            pf::ui::applyTheme(theme);
            QTRY_COMPARE(pf::ui::dark(), theme == "dark");
            const QColor focus = pf::ui::dark() ? QColor("#eeeeee") : QColor("#272727");
            for (int phase = 0; phase < 4; ++phase)
            {
                for (qsizetype i = 0; i < controls.size(); ++i)
                    controls[i]->setGeometry(5 + phase, 6 + phase + i * 39, 145, 31);
                field.setProperty("invalidFrame", phase % 2 != 0);
                for (const double dpr : {1., 1.25, 1.5, 2.})
                {
                    QImage image(qCeil(panel.width() * dpr), qCeil(panel.height() * dpr),
                                 QImage::Format_ARGB32_Premultiplied);
                    image.setDevicePixelRatio(dpr);
                    image.fill(Qt::transparent);
                    panel.render(&image);
                    if (phase == 0 && !output.isEmpty())
                        QVERIFY(image.save(QDir(output).filePath(QString("control-frames-%1-%2.png")
                                                                    .arg(theme).arg(qRound(100 * dpr)))));
                    for (const auto* control : controls)
                    {
                        auto color = control != &field ? pf::ui::border() : phase % 2 ? QColor("#bd6161") : focus;
                        QRectF box(control->geometry());
                        if (control == &dropArea)
                        {
                            box.adjust(8, 8, -8, -8);
                            color = pf::ui::dark() ? QColor("#858585") : QColor("#929292");
                        }
                        const int cx = qRound(box.center().x() * dpr), cy = qRound(box.center().y() * dpr);
                        const int left = qRound(box.left() * dpr), right = qRound(box.right() * dpr);
                        const int top = qRound(box.top() * dpr), bottom = qRound(box.bottom() * dpr);
                        if (control == &field || control == &combo || control == &spin)
                        {
                            for (const QPoint point : {QPoint(cx, top), QPoint(cx, bottom - 1), QPoint(left, cy), QPoint(right - 1, cy)})
                                QCOMPARE(image.pixelColor(point) == color, control == &field);
                            continue;
                        }
                        const int corner = qCeil(pf::ui::ControlCornerRadius * dpr);
                        QVERIFY(image.pixelColor(left, top) != color);
                        QCOMPARE(image.pixelColor(left + corner, top), color);
                        QCOMPARE(image.pixelColor(left, top + corner), color);
                        const int width = qRound(dpr);
                        for (int i = -1; i <= width; ++i)
                            for (const auto& point : {QPoint(left + i, cy), QPoint(right - 1 - i, cy),
                                                      QPoint(cx, top + i), QPoint(cx, bottom - 1 - i)})
                                QVERIFY2((image.pixelColor(point) == color) == (i >= 0 && i < width),
                                         qPrintable(QString("%1, %2, DPR %3, position %4, pixel (%5,%6)")
                                                        .arg(control->metaObject()->className(), theme)
                                                        .arg(dpr).arg(phase).arg(point.x()).arg(point.y())));
                    }
                }
            }
        }
        QStyleOptionSpinBox spinOption;
        spinOption.initFrom(&spin);
        spinOption.frame = spin.hasFrame();
        spinOption.buttonSymbols = spin.buttonSymbols();
        const auto up = spin.style()->subControlRect(QStyle::CC_SpinBox, &spinOption, QStyle::SC_SpinBoxUp, &spin);
        const auto down = spin.style()->subControlRect(QStyle::CC_SpinBox, &spinOption, QStyle::SC_SpinBoxDown, &spin);
        QVERIFY(!up.isEmpty());
        QVERIFY(!down.isEmpty());
        QTest::mouseMove(panel.windowHandle(), spin.mapTo(&panel, up.center()));
        QTRY_VERIFY(hasAccent(spin.grab(up).toImage()));
        QVERIFY(!hasAccent(spin.grab(down).toImage()));
        QTest::mouseMove(panel.windowHandle(), spin.mapTo(&panel, down.center()));
        QTRY_VERIFY(hasAccent(spin.grab(down).toImage()));
        QVERIFY(!hasAccent(spin.grab(up).toImage()));
        QTest::mouseClick(&spin, Qt::LeftButton, Qt::NoModifier, up.center());
        QCOMPARE(spin.value(), 13.5);
        QCOMPARE(panel.childAt(command.geometry().center()), &command);
        QSignalSpy clicks(&command, &QPushButton::clicked);
        QTest::mouseClick(&command, Qt::LeftButton);
        QCOMPARE(clicks.count(), 1);
        field.selectAll();
        QTest::keyClicks(&field, "A");
        QCOMPARE(field.text(), QString("A"));
        QVERIFY(combo.lineEdit()->isVisible() && spin.findChild<QLineEdit*>()->isVisible());
    }
    void processDrawings()
    {
        pf::ui::Window w;
        QVERIFY(showActive(w));
        QTRY_VERIFY(w.isReady());
        w.selectMachiningSection(1);
        auto process = w.process;
        w.selectMachiningSection(2);
        QCOMPARE(process->diagram->highlightedField(), QString("tooling"));
        w.selectMachiningSection(1);
        QVERIFY(process->diagram->highlightedField() != "tooling");
        const QVector<QStringList> fields = {
            {"stockDiameter", "stockBore", "blankLength", "blankOverhang", "trimAllowance", "frontFacingAllowance"},
            {"cutoffWidth"},
            {"depthOutside", "depthInside", "finishAllowance", "cuttingSpeed", "feedRough", "feedFinish", "rpmMax",
             "clearanceX", "clearanceZ"},
            {}};
        for (int section = 0; section <= pf::ui::ProcessView::Regimes; ++section)
        {
            w.selectMachiningSection(section + 1);
            const int setups = 2;
            for (int setup = 0; setup < setups; ++setup)
            {
                process->setupChoice->setCurrentIndex(setup);
                const auto prefix = QString("process-%1-%2").arg(section).arg(setup);
                if (fields[section].isEmpty() || (section == pf::ui::ProcessView::Preparation && setup == 1))
                    screenshot(w, prefix);
                for (const auto& key : fields[section])
                {
                    auto row = w.findChild<pf::ui::ParameterRow*>("row_" + key);
                    if (!row->isVisible())
                        continue;
                    row->setFocus();
                    QCOMPARE(process->diagram->highlightedField(), key);
                    screenshot(w, prefix + "-" + key);
                }
                for (auto area : process->findChildren<QScrollArea*>())
                    if (area->isVisible())
                        QVERIFY2(area->horizontalScrollBar()->maximum() == 0,
                                 qPrintable(QString("Horizontal overflow section %1: %2 > %3")
                                                .arg(section)
                                                .arg(area->widget()->minimumSizeHint().width())
                                                .arg(area->viewport()->width())));
            }
        }
    }
  private Q_SLOTS:
    void finalBaselineTabsCapture();
    void editedBoreRadiusInWindow();
    void toolStageSummary_data();
    void toolStageSummary();
    void hollowShaftFromStep_data();
    void hollowShaftFromStep();
    void automaticFilletFromStep();
    void analyticMachiningFromStep_data();
    void analyticMachiningFromStep();
};
#include "final_tabs_capture.inc"
#include "analytic_machining_ui_tests.inc"
QTEST_MAIN(UiTests)
#include "ui_tests.moc"
