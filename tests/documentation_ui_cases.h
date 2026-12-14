#pragma once
#include "core/engine.h"
#include "desktop/documentation_view.h"
#include "desktop/drawing.h"
#include "desktop/part_view.h"
#include "desktop/profile_section.h"
#include "desktop/theme.h"
#include "desktop/window.h"
#include "files/part_file.h"
#include "files/step_import.h"
#include <QAbstractTextDocumentLayout>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDir>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QWheelEvent>
#include <QPainter>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QTextEdit>
#include <QTimer>
#include <QToolTip>

inline QPoint cardLinkPoint(QTableWidget* rows, int row, const QString& key)
{
    auto* cell = rows->item(row, 1);
    rows->scrollToItem(cell, QAbstractItemView::PositionAtCenter);
    const auto rect = rows->visualItemRect(cell);
    QTextDocument text;
    text.setDefaultFont(rows->font());
    text.setDocumentMargin(0);
    text.setHtml("<body>" + cell->data(Qt::UserRole + 1).toString() + "</body>");
    text.setTextWidth(rect.width() - 16);
    const int height = qCeil(text.size().height());
    const QPoint origin(rect.left() + 8, rect.top() + std::max(5, (rect.height() - height) / 2));
    for (int y = 2; y < height; y += 4)
        for (int x = 1; x < text.textWidth(); x += 3)
            if (text.documentLayout()->anchorAt(QPoint(x, y)) == key)
                return origin + QPoint(x, y);
    return QPoint(-1, -1);
}

inline void testDocumentationEditor(pf::ui::Window& window)
{
    const auto originalTheme = QSettings().value("appearance/theme", "system").toString();
    const auto restoreTheme = qScopeGuard([&] { pf::ui::applyTheme(originalTheme); });
    for (const bool imported : {false, true})
    {
        const auto theme = imported ? QStringLiteral("dark") : QStringLiteral("light");
        pf::ui::applyTheme(theme);
        const auto sample = qEnvironmentVariable("PARAMFORGE_CARD_SAMPLE");
        const auto parameters = !imported          ? pf::Parameters{}
                                : sample.isEmpty() ? pf::importStep(QFINDTESTDATA("data/step/stepped-sleeve.step"))
                                                   : pf::readPartFile(sample).parameters;
        if (imported) window.showMaximized();
        else { window.showNormal(); window.resize(920, 610); }
        window.setParameters(parameters, false);
        QTRY_VERIFY(window.isReady());
        window.selectDocumentationSection(1);
        auto& view = *window.findChild<pf::ui::DocumentationView*>();
        auto* rows = view.findChild<QTableWidget*>("cardRows");
        QTextEdit* edit = nullptr;
        auto* open = view.findChild<QPushButton*>("openCardDimensions");
        auto* zoom = view.findChild<QPushButton*>("cardZoom");
        QVERIFY(!view.findChild<QPushButton*>("resetCardZoom"));
        const auto standardZoom = [&] {
            auto* menu = zoom->menu();
            QVERIFY(menu);
            for (auto* action : menu->actions())
                if (action->data().toInt() == 100)
                    action->trigger();
            QTRY_COMPARE(zoom->text(), QString("100 %"));
        };
        QVERIFY(open && zoom && !view.findChild<QMenu*>("insertCardValue"));
        auto begin = [&]() -> QTextEdit* {
            auto* item = rows->item(rows->currentRow(), 1);
            rows->scrollToItem(item);
            QTest::mouseDClick(rows->viewport(), Qt::LeftButton, {}, rows->visualItemRect(item).center());
            auto* widget = rows->cellWidget(rows->currentRow(), 1);
            return widget ? widget->findChild<QTextEdit*>("cardText") : nullptr;
        };
        standardZoom();
        const auto roll = [&](int steps) {
            const QPoint point = rows->viewport()->rect().center();
            QWheelEvent wheel(point, rows->viewport()->mapToGlobal(point), {}, {0,120*steps}, Qt::NoButton,
                              Qt::ControlModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(rows->viewport(), &wheel);
        };
        QCOMPARE(rows->mapTo(&view, QPoint()), QPoint(0, pf::ui::SidebarBandHeight + 1));
        QCOMPARE(rows->width(), view.width());
        for (const int card : {0, 1})
        {
            view.setCard(card);
            QVERIFY(rows->rowCount() >= 2);
            rows->selectRow(0);
            rows->scrollToTop();
            const auto output = qEnvironmentVariable("PARAMFORGE_QA_DIR");
            if (!output.isEmpty())
                QVERIFY(view.grab().save(QDir(output).filePath(QString("card-rows-%1-%2.png").arg(card).arg(theme))));
            auto* entry = rows->item(0, 1);
            const auto original = entry->text();
            const int originalHeight = rows->rowHeight(0);
            auto buttonPos = zoom->mapToGlobal(QPoint());
            roll(10);
            QCOMPARE(zoom->text(), QString("200 %"));
            QVERIFY(rows->rowHeight(0) > originalHeight);
            rows->scrollToBottom();
            QCOMPARE(zoom->mapToGlobal(QPoint()), buttonPos);
            view.setCard(1-card);
            QCOMPARE(zoom->text(), QString("200 %"));
            view.setCard(card);
            standardZoom();
            QCOMPARE(zoom->text(), QString("100 %"));
            rows->scrollToTop();
            entry->setText(original + "\nПродолжение той же записи");
            rows->resizeRowToContents(0);
            QApplication::processEvents();
            const auto img = rows->viewport()->grab().toImage();
            const auto dpr = img.devicePixelRatio();
            for (int row = 0; row < 2; ++row)
            {
                const auto label = rows->visualItemRect(rows->item(row, 0));
                const auto content = rows->visualItemRect(rows->item(row, 1));
                const int bottom = qRound((content.bottom() + 1) * dpr) - 1;
                const int left = qMax(0, qRound((label.left() + 1) * dpr));
                const int right = qMin(img.width(), qRound(content.right() * dpr));
                const int background =
                    rows->palette().color(row == 0 ? QPalette::Highlight : QPalette::Base).lightness();
                const int border = pf::ui::border().lightness();
                QVERIFY(right > left);
                bool continuous = false;
                for (int y = qMax(0, bottom - 1); y <= qMin(img.height() - 1, bottom + 1); ++y)
                {
                    continuous = true;
                    // Fractional display scaling blends a one-pixel CSS border with the cell background.
                    for (int x = left; x < right; ++x)
                        if (4 * qAbs(img.pixelColor(x, y).lightness() - border) > 3 * qAbs(background - border))
                        {
                            continuous = false;
                            break;
                        }
                    if (continuous)
                        break;
                }
                QVERIFY2(continuous, qPrintable(QString("Missing separator across row %1 of card %2 (%3, DPR %4)")
                                                    .arg(row)
                                                    .arg(card)
                                                    .arg(theme)
                                                    .arg(dpr)));
            }
            entry->setText(original);
        }
        window.selectDocumentationSection(1);
        auto model = pf::cardDocument(*window.currentProject());
        QString rowKey, sizeKey, surfaceId;
        for (const auto& row : model.rows)
        {
            if (row.card != "ОК" ||
                (!row.defaultText.contains("диаметр", Qt::CaseInsensitive) && !row.defaultText.contains("до Ø")))
                continue;
            for (const auto& part : pf::cardFragments(row.defaultText))
                for (const auto& b : model.bindings)
                    if (b.key == part.key && !b.sizeId.isEmpty() && b.diameter)
                    {
                        rowKey = row.key;
                        sizeKey = b.key;
                        surfaceId = b.sizeId;
                        break;
                    }
            if (!rowKey.isEmpty())
                break;
        }
        QVERIFY(!rowKey.isEmpty());
        for (int i = 0; i < rows->rowCount(); ++i)
            if (rows->item(i, 0)->data(Qt::UserRole) == rowKey)
                rows->selectRow(i);
        edit = begin();
        QVERIFY(edit);
        const auto body = edit->toPlainText();
        QVERIFY(body.contains(QChar::ObjectReplacementCharacter));
        const auto before = pf::cardOverrides(window.parameters()).value(rowKey);
        edit->setFocus();
        edit->selectAll();
        QTest::keyClick(edit, Qt::Key_Backspace);
        QTest::keyClicks(edit, "7");
        QApplication::clipboard()->setText("99");
        edit->paste();
        QCOMPARE(edit->toPlainText(), body);
        QCOMPARE(pf::cardOverrides(window.parameters()).value(rowKey), before);
        edit->moveCursor(QTextCursor::End);
        edit->insertPlainText(" Проверить в 2 сечениях.");
        QVERIFY(!edit->extraSelections().isEmpty());
        QCOMPARE(pf::cardOverrides(window.parameters()).value(rowKey), before);
        const auto qaDraft = qEnvironmentVariable("PARAMFORGE_QA_DIR");
        if (!qaDraft.isEmpty()) QVERIFY(view.grab().save(QDir(qaDraft).filePath("inline-draft-" + theme + ".png")));
        edit->undo();
        QCOMPARE(edit->toPlainText(), body);
        edit->insertPlainText("Discard");
        QTest::keyClick(edit, Qt::Key_Escape);
        QCOMPARE(pf::cardOverrides(window.parameters()).value(rowKey), before);
        edit = begin();
        QVERIFY(edit);
        edit->moveCursor(QTextCursor::End);
        QTest::keyClick(edit, Qt::Key_Return, Qt::ShiftModifier);
        edit->insertPlainText("line two");
        QTest::keyClick(edit, Qt::Key_Return);
        QVERIFY(pf::cardOverrides(window.parameters()).value(rowKey).toString().endsWith("\nline two"));
        auto position = rows->visualItemRect(rows->item(rows->currentRow(), 1)).center();
        QTimer::singleShot(0, [] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) return;
            for (auto* action : menu->actions()) if (action->text() == "Вернуть автотекст")
            { QTest::mouseClick(menu, Qt::LeftButton, {}, menu->actionGeometry(action).center()); return; }
            menu->close();
        });
        QContextMenuEvent context(QContextMenuEvent::Mouse, position, rows->viewport()->mapToGlobal(position));
        QApplication::sendEvent(rows->viewport(), &context);
        QCOMPARE(pf::cardOverrides(window.parameters()).value(rowKey), before);
        edit = begin();
        QVERIFY(edit);

        const auto atField = [&](const QString& binding)
        {
            for (auto block = edit->document()->begin(); block.isValid(); block = block.next())
                for (auto it = block.begin(); !it.atEnd(); ++it)
                {
                    auto fragment = it.fragment();
                    if (fragment.charFormat().stringProperty(QTextFormat::UserProperty + 1) != binding)
                        continue;
                    QTextCursor c(edit->document());
                    c.setPosition(fragment.position());
                    edit->setTextCursor(c);
                    edit->ensureCursorVisible();
                    return edit->cursorRect(c).center() + QPoint(3, 0);
                }
            return QPoint(-1, -1);
        };
        QTest::keyClick(edit, Qt::Key_Escape);
        roll(10);
        auto point = cardLinkPoint(rows, rows->currentRow(), sizeKey);
        QTest::mouseDClick(rows->viewport(), Qt::LeftButton, {}, point);
        QTest::qWait(QApplication::doubleClickInterval() + 20);
        QVERIFY(!window.findChild<QWidget*>("cardDimensionsPane"));
        auto* widget = rows->cellWidget(rows->currentRow(), 1);
        QVERIFY(widget);
        edit = widget->findChild<QTextEdit*>("cardText");
        QTest::keyClick(edit, Qt::Key_Escape);
        point = cardLinkPoint(rows, rows->currentRow(), sizeKey);
        QVERIFY(point.x() >= 0);
        QTest::mouseClick(rows->viewport(), Qt::LeftButton, {}, point);
        QTRY_VERIFY(window.findChild<QWidget*>("cardDimensionsPane"));
        auto* dialog = window.findChild<QWidget*>("cardDimensionsPane");
        QVERIFY(dialog->isVisible());
        standardZoom();
        auto* panel = dialog->findChild<pf::ui::DimensionPanel*>("dimensionList");
        QVERIFY(panel && panel->editingRow());
        QCOMPARE(panel->editingRow()->key, imported ? surfaceId + "/diameter" : surfaceId);
        auto* input = panel->editor()->nominal;
        QTRY_VERIFY2(dialog->childAt(input->mapTo(dialog, input->rect().center())) == input,
                     qPrintable(QString("Поле %1, строка %2, список %3; в центре %4")
                         .arg(QDebug::toString(QRect(input->mapTo(dialog, QPoint()), input->size())),
                              QDebug::toString(QRect(panel->editingRow()->mapTo(dialog, QPoint()), panel->editingRow()->size())),
                              QDebug::toString(QRect(panel->mapTo(dialog, QPoint()), panel->size())),
                              QDebug::toString(dialog->childAt(input->mapTo(dialog, input->rect().center()))))));
        const auto qa = qEnvironmentVariable("PARAMFORGE_QA_DIR");
        if (!qa.isEmpty())
            QVERIFY(dialog->grab().save(QDir(qa).filePath("card-dimensions-" + theme + ".png")));
        QTest::mouseClick(input, Qt::LeftButton);
        const auto value = input->text();
        bool ok = false;
        const double number = QString(value).replace(',', '.').toDouble(&ok);
        QVERIFY(ok);
        input->selectAll();
        QTest::keyClicks(input, QString::number(number + 1));
        QTRY_VERIFY(window.isReady());
        QCOMPARE(rows->item(rows->currentRow(), 0)->data(Qt::UserRole).toString(), rowKey);
        QVERIFY(rows->item(rows->currentRow(), 1)->text().contains(pf::localized(number + 1)));
        auto* tab = dialog->findChild<QToolButton*>("cardDimensionsTab");
        QVERIFY(tab && tab->isVisible() && tab->isChecked());
        tab->click();
        QVERIFY(dialog->isVisible() && tab->isVisible() && !tab->isChecked() && !panel->isVisible());
        tab->click();
        QVERIFY(panel->isVisible() && tab->isVisible() && tab->isChecked());
        QVERIFY(open->isChecked());
        QCOMPARE(window.findChildren<QWidget*>("cardDimensionsPane").size(), 1);
        if (imported && !sample.isEmpty())
        {
            // The adapter's overall length and first land diameter both read 82 mm.
            const auto profile = pf::profileOf(window.parameters());
            const auto& first = profile.outer.first();
            QCOMPARE(first.diameter.nominal, profile.total());
            const QString diameterKey = pf::cardDimensionKey(first.id, true, true) + ".specified";
            for (const auto& key : {QString("geometry.length"), diameterKey})
            {
                int hit = -1;
                for (int i = 0; i < rows->rowCount() && hit < 0; ++i)
                    if (rows->item(i, 1)->data(Qt::UserRole + 1).toString().contains("href=\"" + key + "\""))
                        hit = i;
                QVERIFY(hit >= 0);
                const auto linkPoint = cardLinkPoint(rows, hit, key);
                QVERIFY(rows->viewport()->rect().contains(linkPoint));
                QTest::mouseClick(rows->viewport(), Qt::LeftButton, {}, linkPoint);
                QTRY_VERIFY(panel->editingRow());
                QTRY_COMPARE(panel->editingRow()->key, key == diameterKey ? first.id + "/diameter" : QString("total"));
                QCOMPARE(window.findChild<QWidget*>("cardDimensionsPane"), dialog);
            }
        }
        open->click();
        QTRY_VERIFY(window.findChildren<QWidget*>("cardDimensionsPane").isEmpty());
        QVERIFY(view.isVisible());
        for (int i = 0; i < rows->rowCount(); ++i)
            if (rows->item(i, 0)->data(Qt::UserRole) == rowKey)
                rows->selectRow(i);
        const auto selected =
            std::find_if(model.rows.cbegin(), model.rows.cend(), [&](const auto& row) { return row.key == rowKey; });
        QVERIFY(selected != model.rows.cend());
        edit = begin();
        QVERIFY(edit);
        const auto endKey = selected->bindingPrefix + "zEnd";
        const auto techPos = atField(endKey);
        if (techPos.x() >= 0)
        {
            QTest::mouseClick(edit->viewport(), Qt::LeftButton, {}, techPos);
            QVERIFY(QToolTip::text().contains(selected->transition));
            QVERIFY(QToolTip::text().contains("координата Z"));
            QVERIFY(!window.findChild<QWidget*>("cardDimensionsPane"));
        }
        QTest::keyClick(edit, Qt::Key_Escape);
        if (imported)
        {
            QString nameKey;
            for (const auto& b : model.bindings)
                if (b.surfaceId == surfaceId)
                    nameKey = b.key;
            const auto namePos = cardLinkPoint(rows, rows->currentRow(), nameKey);
            QVERIFY(rows->viewport()->rect().contains(namePos));
            bool pickedRename = false;
            QTimer::singleShot(
                0,
                [&]
                {
                    auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                    if (!menu)
                        return;
                    for (auto* action : menu->actions())
                        if (action->text().contains("Переименовать"))
                        {
                            pickedRename = true;
                            QTimer::singleShot(
                                0,
                                []
                                {
                                    if (auto* prompt = qobject_cast<QInputDialog*>(QApplication::activeModalWidget()))
                                    {
                                        prompt->setTextValue("Посадочный пояс");
                                        prompt->accept();
                                    }
                                });
                            QTest::mouseClick(menu, Qt::LeftButton, {}, menu->actionGeometry(action).center());
                            break;
                        }
                });
            QContextMenuEvent ev(QContextMenuEvent::Mouse, namePos, rows->viewport()->mapToGlobal(namePos));
            QApplication::sendEvent(rows->viewport(), &ev);
            QVERIFY(pickedRename);
            QTRY_VERIFY(window.isReady());
            QCOMPARE(pf::profileOf(window.parameters()).label(surfaceId), QString("Посадочный пояс"));
            QVERIFY(rows->item(rows->currentRow(), 1)->text().contains("Посадочный пояс"));
        }
        if (!qa.isEmpty())
        {
            QVERIFY(view.grab().save(QDir(qa).filePath("protected-editor-" + theme + ".png")));
            QVERIFY(window.exportTo(QDir(qa).filePath("cards-" + theme)));
        }
        edit = begin();
        QVERIFY(edit);
        edit->moveCursor(QTextCursor::End);
        edit->insertPlainText(" Контроль в 2 сечениях.");
        QTemporaryDir saved;
        const auto path = saved.filePath("Изменённая деталь.pfpart");
        QVERIFY(window.saveProject(path));
        QVERIFY(window.openProject(path));
        QTRY_VERIFY(window.isReady());
        QVERIFY(pf::cardOverrides(window.parameters()).value(rowKey).toString().endsWith("Контроль в 2 сечениях."));
        if (imported)
            QCOMPARE(pf::profileOf(window.parameters()).label(surfaceId), QString("Посадочный пояс"));
        auto old = window.parameters();
        pf::setCardOverride(old, rowKey,
                            "{{geometry.length}}" + pf::cardDocument(*window.currentProject()).rows.last().defaultText);
        window.setParameters(old);
        QTRY_VERIFY(window.isReady());
        window.selectDocumentationSection(1);
        for (int i = 0; i < rows->rowCount(); ++i)
            if (rows->item(i, 0)->data(Qt::UserRole) == rowKey)
                rows->selectRow(i);
        auto* review = view.findChild<QPushButton*>("reviewCardText");
        QVERIFY(!rows->cellWidget(rows->currentRow(), 1) && review->isVisible());
        const auto stored = pf::cardOverrides(window.parameters());
        QTimer::singleShot(0,
                           [&]
                           {
                               if (auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
                                   d->reject();
                           });
        review->click();
        QCOMPARE(pf::cardOverrides(window.parameters()), stored);
        QTimer::singleShot(0,
                           [&]
                           {
                               if (auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
                               {
                                   if (!qa.isEmpty())
                                       QVERIFY(d->grab().save(QDir(qa).filePath("card-review-" + theme + ".png")));
                                   auto* proposed = d->findChild<QTextEdit*>("reviewWording");
                                   QVERIFY(proposed);
                                   proposed->moveCursor(QTextCursor::End);
                                   proposed->insertPlainText(" Осмотреть после обработки.");
                                   d->accept();
                               }
                           });
        review->click();
        QVERIFY(
            pf::cardOverrides(window.parameters()).value(rowKey).toString().endsWith(" Осмотреть после обработки."));
        QVERIFY(!review->isVisible());
        auto* bulk = view.findChild<QPushButton*>("resetCardEdits");
        QVERIFY(bulk && bulk->isVisible());
        for (const auto button : {QMessageBox::Cancel, QMessageBox::Yes}) {
            QTimer::singleShot(0, [button] {
                if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                    box->button(button)->click();
            });
            bulk->click();
            QCOMPARE(pf::cardOverrides(window.parameters()).contains(rowKey), button == QMessageBox::Cancel);
            QCOMPARE(bulk->isVisible(), button == QMessageBox::Cancel);
            QCOMPARE(rows->item(rows->currentRow(), 0)->data(Qt::UserRole + 1).toString().contains("Изменено"),
                     button == QMessageBox::Cancel);
        }
    }
}

inline void testDrawingAxesAndOrigin()
{
    QImage image(180, 160, QImage::Format_ARGB32_Premultiplied);
    const QColor material(108, 139, 131);
    image.fill(material);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    pf::ui::drawWorkOrigin(painter, {100, 100});
    for (const double sign : {-1., 1.})
        for (const int width : {300, 540, 980})
        {
            const QSize viewport(width, 160);
            const auto bounds = pf::ui::drawCoordinateAxes(painter, viewport, sign);
            QVERIFY(bounds.left() >= 2.99);
            QVERIFY(bounds.width() > 44 && bounds.height() > 44);
            const auto area = pf::ui::dimensionSheetArea(viewport, 1, painter.fontMetrics(), sign);
            QVERIFY(area.left() >= bounds.right() + pf::ui::DimensionTextGap ||
                    area.bottom() <= bounds.top() - pf::ui::DimensionTextGap + 2);
        }
    painter.end();
    // At radius 9.9 a diagonal hatch can meet the ring without being erased.
    QCOMPARE(image.pixelColor(107, 107), material);
}
