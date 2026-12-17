#include "window.h"
#include "controls.h"
#include "files/kit_location.h"
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QTextEdit>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidgetAction>
#include <algorithm>

namespace pf::ui
{
namespace
{
const auto moveCaption = QStringLiteral("Переместить комплект и запомнить папку для следующих выпусков");

class MoveKitButton final : public QPushButton
{
  public:
    explicit MoveKitButton(QWidget* parent) : QPushButton(parent)
    {
        setObjectName("moveExportedKit");
        setAccessibleName(moveCaption);
        setAutoDefault(false);
        setToolTip(accessibleName());
        setCursor(Qt::PointingHandCursor);
    }

  protected:
    void paintEvent(QPaintEvent* event) override
    {
        QPushButton::paintEvent(event);
        QPainter painter(this);
        painter.translate(QRectF(rect()).center() - QPointF(9.5, 8.5));
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(palette().color(QPalette::ButtonText), 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolyline(QPolygonF{{17, 7}, {17, 4}, {8, 4}, {6, 2}, {1, 2}, {1, 15}, {9, 15}});
        painter.drawLine(QPointF(8, 11), QPointF(18, 11));
        painter.drawPolyline(QPolygonF{{14, 7}, {18, 11}, {14, 15}});
    }
};

class KitLocation final : public ElidedButton
{
  public:
    explicit KitLocation(QWidget* parent) : ElidedButton(parent)
    {
        setObjectName("kitLocation");
        setAccessibleName(tr("Путь к комплекту"));
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        setFlat(true);
        setAutoDefault(false);
        setCursor(Qt::PointingHandCursor);
        setStyleSheet("text-align: left");
        elideMode = Qt::ElideMiddle;
        edit = new QAction(tr("Ввести путь…"), this);
        edit->setShortcut(Qt::Key_F2);
        addAction(edit);
        clickTimer.setSingleShot(true);
        connect(&clickTimer, &QTimer::timeout, this, &QPushButton::click);
        connect(this, &QPushButton::clicked, this, &KitLocation::showAddress);
    }

    void setPath(const QString& path)
    {
        setAccessibleDescription(path);
        setText(QString(path).replace('&', "&&"));
    }

    QAction* edit;

  protected:
    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton)
            return ElidedButton::mouseDoubleClickEvent(event);
        clickTimer.stop();
        setDown(false);
        edit->trigger();
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        // A popup on the first release would intercept the second click.
        if (event->button() != Qt::LeftButton || !isDown() || !hitButton(event->position().toPoint()))
            return ElidedButton::mouseReleaseEvent(event);
        const QSignalBlocker block(this);
        ElidedButton::mouseReleaseEvent(event);
        clickTimer.start(QApplication::doubleClickInterval());
    }

    void focusOutEvent(QFocusEvent* event) override
    {
        clickTimer.stop();
        ElidedButton::focusOutEvent(event);
    }

  private:
    QTimer clickTimer;
    void showAddress()
    {
        const auto path = accessibleDescription();
        QMenu popup(this);
        auto* fullPath = new QTextEdit(&popup);
        fullPath->setObjectName("fullKitLocation");
        fullPath->setReadOnly(true);
        fullPath->setFrameShape(QFrame::NoFrame);
        fullPath->setPlainText(path);
        fullPath->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        const int room = screen()->availableGeometry().width() - 2 * PanelInset;
        const int width = std::min({fullPath->fontMetrics().horizontalAdvance(path) + 2 * PanelInset,
                                    window()->width() - 2 * PanelInset, room});
        // The text edit still has its initial viewport size until its menu opens.
        QTextDocument measure;
        measure.setDefaultFont(fullPath->font());
        measure.setDefaultTextOption(fullPath->document()->defaultTextOption());
        measure.setPlainText(path);
        measure.setTextWidth(width);
        const int textHeight = qCeil(measure.size().height()) + PanelInset;
        const int maximum = screen()->availableGeometry().height() / 2;
        fullPath->setVerticalScrollBarPolicy(textHeight > maximum ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
        fullPath->setFixedSize(width, std::min(textHeight, maximum));
        auto* address = new QWidgetAction(&popup);
        address->setDefaultWidget(fullPath);
        popup.addAction(address);
        popup.addAction(edit);
        auto* copy = popup.addAction(tr("Копировать путь"));
        if (popup.exec(mapToGlobal(QPoint(0, height()))) == copy)
            QApplication::clipboard()->setText(path);
    }
};

QString enteredDirectory(QString address)
{
    address = address.trimmed();
    // Windows Explorer's Copy as path surrounds the directory with quotes.
    if (address.size() > 1 && address.startsWith('"') && address.endsWith('"'))
        address = address.mid(1, address.size() - 2);
    return QDir::fromNativeSeparators(address);
}
} // namespace

void Window::exportDialog()
{
    if (!documentOpen && !analyticMachining)
        return;
    const auto explainFailure = [this] { QMessageBox::information(this, "Документы не выпущены", status->text()); };
    if (!analyticMachining)
        commitFocusedInput();
    if (!ensureReady())
    {
        explainFailure();
        return;
    }
    auto folder = QSettings().value("files/exportDirectory").toString();
    if (folder.isEmpty() || !QDir(folder).exists())
    {
        if (!chooseExportDirectory())
            return;
        folder = QSettings().value("files/exportDirectory").toString();
    }
    if (exportTo(folder))
        showExportResult();
    else
        explainFailure();
}
bool Window::chooseExportDirectory()
{
    const auto folder = QFileDialog::getExistingDirectory(
        this, "Папка для комплектов — каждый выпуск в отдельной подпапке",
        QSettings()
            .value("files/exportDirectory", QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation))
            .toString());
    if (folder.isEmpty())
        return false;
    QSettings().setValue("files/exportDirectory", folder);
    return true;
}
void Window::showExportResult()
{
    if (exportedFiles.isEmpty())
        return;
    QDialog dialog(this);
    dialog.setObjectName("exportResult");
    dialog.setWindowTitle("Документы готовы");
    auto layout = new QVBoxLayout(&dialog);
    auto files = new QListWidget(&dialog);
    files->setObjectName("exportedFiles");
    files->setItemDelegate(new ItemDelegate(files));
    QStringList operations;
    const auto* issued = analyticMachining ? analyticMachiningProject() : (project ? &*project : nullptr);
    if (issued)
        for (const auto& program : issued->programs)
            operations << program.setupId;
    for (const auto& path : exportedFiles)
    {
        auto label = QFileInfo(path).fileName();
        if (label == "Операционная карта.docx" && operations.size() > 1)
            label = tr("Операционные карты %1  ·  DOCX").arg(operations.join(tr(" и ")));
        auto item = new QListWidgetItem(label, files);
        item->setData(Qt::UserRole, path);
        item->setToolTip(path);
    }
    files->setCurrentRow(0);
    layout->addWidget(files);

    auto* label = new QLabel(tr("Папка для этого и следующих комплектов"), &dialog);
    auto* target = new QLineEdit(&dialog);
    target->setObjectName("kitDestination");
    target->setAccessibleName(label->text());
    label->setBuddy(target);
    layout->addWidget(label);
    auto* location = new KitLocation(&dialog);
    auto* move = new MoveKitButton(&dialog);
    location->ensurePolished();
    const int locationHeight = location->sizeHint().height();
    move->setFixedSize(locationHeight, locationHeight);
    target->setFixedHeight(locationHeight);
    auto* locationRow = new QHBoxLayout;
    locationRow->addWidget(location, 1);
    locationRow->addWidget(target, 1);
    locationRow->addWidget(move, 0, Qt::AlignVCenter);
    layout->addLayout(locationRow);

    auto buttons = new QDialogButtonBox(&dialog);
    auto open = buttons->addButton("Открыть файл", QDialogButtonBox::ActionRole);
    auto folder = buttons->addButton("Открыть папку", QDialogButtonBox::ActionRole);
    auto close = buttons->addButton("Закрыть", QDialogButtonBox::RejectRole);
    const auto openSelected = [files, target]
    {
        if (target->isHidden() && files->currentItem())
            QDesktopServices::openUrl(QUrl::fromLocalFile(files->currentItem()->data(Qt::UserRole).toString()));
    };
    connect(open, &QPushButton::clicked, &dialog, openSelected);
    connect(files, &QListWidget::itemActivated, &dialog, openSelected);
    connect(folder, &QPushButton::clicked, &dialog, [this]
            { QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(exportedFiles.first()).absolutePath())); });
    auto* confirm = buttons->addButton(tr("Переместить"), QDialogButtonBox::ActionRole);
    confirm->setObjectName("confirmKitMove");
    auto* escape = new QShortcut(Qt::Key_Escape, &dialog);
    const auto parentPath = [this] { return QFileInfo(QFileInfo(exportedFiles.first()).absolutePath()).absolutePath(); };
    const auto setEditing = [=, this](bool active)
    {
        const auto kit = QFileInfo(exportedFiles.first()).absoluteDir();
        location->setPath(QDir::toNativeSeparators(kit.absolutePath()));
        location->setVisible(!active);
        target->setVisible(active);
        label->setVisible(active);
        open->setVisible(!active);
        folder->setVisible(!active);
        confirm->setVisible(active);
        escape->setEnabled(active);
        close->setText(active ? tr("Отмена") : tr("Закрыть"));
        move->setAccessibleName(active ? tr("Выбрать папку") : moveCaption);
        move->setToolTip(move->accessibleName());
        if (active)
        {
            target->setText(QDir::toNativeSeparators(parentPath()));
            confirm->setEnabled(false);
            target->setFocus();
            target->selectAll();
        }
        else
            files->setFocus();
    };
    setEditing(false);
    connect(location->edit, &QAction::triggered, &dialog, [=] { setEditing(true); });
    connect(escape, &QShortcut::activated, &dialog, [=] { setEditing(false); });
    connect(close, &QPushButton::clicked, &dialog, [=, &dialog]
    {
        if (target->isHidden())
            dialog.reject();
        else
            setEditing(false);
    });

    const auto transfer = [=, this, &dialog](const QString& root)
    {
        try
        {
            exportedFiles = moveExportedKit(exportedFiles, root);
            for (int i = 0; i < files->count(); ++i)
            {
                files->item(i)->setData(Qt::UserRole, exportedFiles[i]);
                files->item(i)->setToolTip(exportedFiles[i]);
            }
            QSettings().setValue("files/exportDirectory", QFileInfo(root).absoluteFilePath());
            setEditing(false);
        }
        catch (const std::exception& e)
        {
            QMessageBox::information(&dialog, tr("Комплект не перемещён"), QString::fromUtf8(e.what()));
            if (!target->isHidden())
                target->setFocus();
        }
    };
    connect(move, &QPushButton::clicked, &dialog, [=, &dialog]
    {
        const bool editing = !target->isHidden();
        const auto path = enteredDirectory(target->text());
        const auto start = editing && QFileInfo(path).isDir() ? path : parentPath();
        const auto root = QFileDialog::getExistingDirectory(&dialog, editing ? tr("Выбрать папку") : moveCaption, start);
        if (root.isEmpty())
            return;
        if (editing)
        {
            target->setText(QDir::toNativeSeparators(root));
            target->setFocus();
        }
        else
            transfer(root);
    });
    connect(target, &QLineEdit::textChanged, &dialog, [=](const QString& value)
    {
        const auto root = enteredDirectory(value);
        confirm->setEnabled(!root.isEmpty() && QDir::cleanPath(root).compare(parentPath(), Qt::CaseInsensitive) != 0);
    });
    connect(confirm, &QPushButton::clicked, &dialog, [=, &dialog]
    {
        const auto root = enteredDirectory(target->text());
        if (!QDir::isAbsolutePath(root))
        {
            QMessageBox::information(&dialog, tr("Комплект не перемещён"), tr("Введите полный путь к папке."));
            target->setFocus();
            return;
        }
        transfer(root);
    });
    for (auto* button : {open, folder, close, confirm})
        button->setAutoDefault(false);
    connect(target, &QLineEdit::returnPressed, confirm, &QPushButton::click);
    layout->addWidget(buttons);
    dialog.resize(520, 300);
    dialog.exec();
}
} // namespace pf::ui
