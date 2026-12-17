#include "theme.h"
#include "window.h"
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLibraryInfo>
#include <QLocale>
#include <QScreen>
#include <QSettings>
#include <QSurfaceFormat>
#include <QTimer>
#include <QTranslator>
#include <QWindow>
#include <functional>
#include <optional>

int main(int argc, char** argv)
{
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QSurfaceFormat format;
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
#ifdef Q_OS_WIN
    // Desktop Window Manager presents the frame. Waiting for vblank here would also block mouse input.
    format.setSwapInterval(0);
#endif
    QSurfaceFormat::setDefaultFormat(format);
    QApplication app(argc, argv);
    app.setOrganizationName("ParamForge");
    app.setApplicationName("ParamForge");
    app.setApplicationVersion(pf::Version);
    pf::ui::initializeWidgetStyle();
    QLocale::setDefault(QLocale(QLocale::Russian, QLocale::Russia));
    QTranslator russian;
    if (russian.load("qtbase_ru", QCoreApplication::applicationDirPath() + "/translations") ||
        russian.load("qtbase_ru", QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
        app.installTranslator(&russian);
    const auto arguments = app.arguments();
    const auto check = arguments.indexOf("--check-startup");
    if (check >= 0 && check + 1 < arguments.size())
    {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QDir(arguments[check + 1]).filePath("settings"));
    }
    QString requestedFile;
    for (qsizetype i = 1; i < arguments.size(); ++i)
    {
        if (arguments[i] == "--monitor" || arguments[i] == "--check-startup")
        {
            ++i;
            continue;
        }
        const auto suffix = QFileInfo(arguments[i]).suffix().toLower();
        if (suffix == "step" || suffix == "stp" || suffix == "pfpart" || suffix == "pfarc" || suffix == "json")
        {
            requestedFile = arguments[i];
            break;
        }
    }
    const bool restoreRecent = !arguments.contains("--start-page");
    std::optional<pf::ui::InitialPart> initial;
    if (!requestedFile.isEmpty() || restoreRecent)
        initial.emplace(requestedFile);
    pf::ui::applyTheme(QSettings().value("appearance/theme", "system").toString());
    pf::ui::Window window;
    app.setWindowIcon(window.windowIcon());
    const auto monitor = arguments.indexOf("--monitor");
    if (monitor >= 0 && monitor + 1 < arguments.size())
    {
        window.winId();
        const int index = arguments[monitor + 1].toInt();
        const auto screens = QGuiApplication::screens();
        if (index >= 0 && index < screens.size())
        {
            window.windowHandle()->setScreen(screens[index]);
            const auto bounds = screens[index]->availableGeometry();
            window.setGeometry(QRect(bounds.topLeft() + QPoint(20, 20),
                                     QSize(std::min(1280, bounds.width() - 40), std::min(820, bounds.height() - 60))));
        }
    }
    const bool opened = initial && window.openInitialPart(*initial);
    initial.reset();
    window.show();
    if (check >= 0 && check + 1 < arguments.size() && !arguments.contains("--interactive"))
    {
        const QDir folder(arguments[check + 1]);
        QDir().mkpath(folder.path());
        const auto initialFile = !opened ? QString() : requestedFile.isEmpty()
                                                           ? QSettings().value("files/recentParts").toStringList().value(0)
                                                           : QFileInfo(requestedFile).absoluteFilePath();
        if (!opened)
        {
            if (!requestedFile.isEmpty() || !window.findChild<QWidget*>("startPage")->isVisible() ||
                window.exportButton->isEnabled())
                return 2;
            window.grab().save(folder.filePath("start.png"));
            window.setParameters(pf::Parameters{}, false);
        }
        auto timer = new QTimer(&window);
        timer->setInterval(150);
        auto phase = std::make_shared<int>(0);
        auto ticks = std::make_shared<int>(0);
        QObject::connect(
            timer, &QTimer::timeout, &window,
            [&, folder, timer, phase, ticks, initialFile]
            {
                if (++*ticks > 100)
                {
                    app.exit(1);
                    return;
                }
                if (!window.isReady())
                    return;
                try
                {
                    if (*phase < 3)
                    {
                        window.selectPage(*phase);
                        window.grab().save(folder.filePath("page-" + QString::number(*phase) + ".png"));
                        ++*phase;
                        return;
                    }
                    if (*phase == 3)
                    {
                        window.selectPage(0);
                        if (window.part->isVisible())
                            window.part->views->setCurrentIndex(1);
                        else
                            window.findChild<QWidget*>("profilePart")
                                ->findChild<QToolButton*>("profileview3D")
                                ->click();
                        ++*phase;
                        return;
                    }
                    if (*phase == 4)
                    {
                        auto* model =
                            window.part->isVisible()
                                ? window.part->model
                                : window.findChild<QWidget*>("profilePart")->findChild<pf::ui::Part3D*>("profile3D");
                        if (!model || !model->isValid() || model->grabFramebuffer().isNull())
                        {
                            app.exit(1);
                            return;
                        }
                        window.grab().save(folder.filePath("3d.png"));
                        window.setController("sinumerik840dsl");
                        ++*phase;
                        return;
                    }
                    if (*phase == 5)
                    {
                        const auto partFile = folder.filePath("project.pfpart");
                        if (!window.saveProject(partFile) || !window.openProject(partFile))
                        {
                            app.exit(1);
                            return;
                        }
                        ++*phase;
                        return;
                    }
                    const bool ok = window.currentProject().has_value() && window.exportTo(folder.filePath("cards"));
                    QFile report(folder.filePath("startup.json"));
                    if (!report.open(QIODevice::WriteOnly))
                    {
                        app.exit(1);
                        return;
                    }
                    report.write(QJsonDocument(QJsonObject{{"ok", ok},
                                                           {"initialFile", initialFile},
                                                           {"version", pf::Version},
                                                           {"dpi", window.screen()->logicalDotsPerInch()},
                                                           {"monitor", window.screen()->name()},
                                                           {"programs", 2}})
                                     .toJson());
                    timer->stop();
                    app.exit(ok ? 0 : 1);
                }
                catch (...)
                {
                    app.exit(1);
                }
            });
        timer->start();
    }
    return app.exec();
}
