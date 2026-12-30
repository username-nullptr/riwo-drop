#include "web/receiverpage.h"
#include "app/controller.h"
#include "ui/art.h"
#include "app/instance.h"
#include "app/traymenu.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QLibraryInfo>
#include <QMediaPlayer>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <openssl/ssl.h>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QQuickStyle>
#include <QScreen>
#include <QSystemTrayIcon>
#include <QWindow>

// Exercise the installed plugins without opening a window or restoring a share.
static int checkRuntime()
{
    QStandardPaths::setTestModeEnabled(true);
    // CPack supplies the source directory. An installed copy must still be
    // able to check itself without access to a checkout.
    const auto args = QCoreApplication::arguments();
    const bool installed = args.size()==3 && args.last().startsWith("--expect-version=");
    if (args.size()==3 && !installed) {
        const QDir source(QDir(args.last()).filePath("web"));
        for (const auto& name : drop::receiverFiles()) {
            QFile bundled(QStringLiteral(":/web/")+name), input(source.filePath(name));
            if (!bundled.open(QIODevice::ReadOnly) || !input.open(QIODevice::ReadOnly) ||
                bundled.readAll()!=input.readAll()) {
                qWarning() << "Missing or outdated web resource" << name;
                return 8;
            }
        }
    }
    QTemporaryDir config;
    if (!config.isValid()) return 1;
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,config.path());
    drop::Controller controller({[] { return QList<drop::nearby::Network>{}; }});
    if (installed && args.last()!="--expect-version="+controller.versions()["app"].toString()) return 9;
    QQmlApplicationEngine engine;
    engine.setInitialProperties({{"visible",false}});
    controller.load(engine);
    if (engine.rootObjects().isEmpty()) return 2;
    QQmlComponent video(&engine,QUrl("qrc:/qml/preview/VideoPreview.qml"));
    if (!video.isReady()) {
        qWarning().noquote() << video.errorString();
        return 3;
    }
    if (!QMediaPlayer().isAvailable()) return 4;
    auto tls = SSL_CTX_new(TLS_client_method());
    if (!tls) return 5;
    SSL_CTX_free(tls);
    QTranslator qt;
    if (!qt.load("qt_zh_CN",QLibraryInfo::path(QLibraryInfo::TranslationsPath))) return 6;
    const auto formats = QImageReader::supportedImageFormats();
    for (auto format : {"webp","tiff","pdf"}) {
        if (!formats.contains(format)) {
            qWarning() << "Missing preview format" << format;
            return 7;
        }
    }
    return 0;
}

int main(int argc, char** argv)
{
    const bool check = (argc==2 || argc==3) && qstrcmp(argv[1],"--check-runtime")==0;
    if (check) qputenv("QT_QPA_PLATFORM","offscreen");
    QApplication app(argc,argv);
    app.setApplicationName("RiwoDrop");
    app.setApplicationDisplayName("Riwo Drop");
    app.setWindowIcon(QIcon(drop::logo(64)));
    QQuickStyle::setStyle("Basic");
    if (check) return checkRuntime();
    const auto instance = drop::startInstance(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
    if (instance==drop::InstanceResult::Failed) return 1;
    if (instance==drop::InstanceResult::AlreadyRunning) {
        QQmlApplicationEngine engine;
        drop::Controller::loadStartup(engine);
        return engine.rootObjects().isEmpty() ? 1 : app.exec();
    }
    QList<QUrl> files;
    for (const auto& arg : app.arguments().mid(1)) {
        QFileInfo file(arg);
        if (file.isFile()) files.append(QUrl::fromLocalFile(file.absoluteFilePath()));
    }
#ifdef Q_OS_WIN
    QSettings loginItems(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run"),
                         QSettings::NativeFormat);
    drop::Controller controller({},&loginItems);
#else
    drop::Controller controller;
#endif
    QQmlApplicationEngine engine;
    const bool hasTray = QSystemTrayIcon::isSystemTrayAvailable();
    engine.setInitialProperties({{"trayAvailable",hasTray}});
    controller.load(engine);
    if (engine.rootObjects().isEmpty()) return 1;
    auto window = qobject_cast<QWindow*>(engine.rootObjects().first());
    if (auto screen = window->screen()) {
        const auto area = screen->availableGeometry();
        const auto size = window->size().boundedTo(area.size()).expandedTo(window->minimumSize());
        if (window->size()!=size) {
            window->resize(size);
            window->setPosition(area.topLeft()+QPoint((area.width()-size.width())/2,(area.height()-size.height())/2));
        }
    }
    auto restore = [window] {
        QMetaObject::invokeMethod(window,"restoreFromTray");
    };
    drop::TrayMenu menu(controller);
    QSystemTrayIcon tray(app.windowIcon());
    if (hasTray) {
        QObject::connect(&app,&QCoreApplication::aboutToQuit,&tray,&QSystemTrayIcon::hide);
        QObject::connect(menu.restoreAction,&QAction::triggered,window,restore);
        QObject::connect(menu.quitAction,&QAction::triggered,window,[window] {
            QMetaObject::invokeMethod(window,"requestExit");
        });
        QObject::connect(&controller,&drop::Controller::sessionChanged,&tray,[&] {
            const QUrl link(controller.session()["link"].toString());
            tray.setToolTip(link.isEmpty() ? app.applicationDisplayName() :
                app.applicationDisplayName()+" · "+link.authority());
        });
        QObject::connect(&tray,&QSystemTrayIcon::activated,window,[restore](auto reason) {
            if (reason==QSystemTrayIcon::Trigger || reason==QSystemTrayIcon::DoubleClick) restore();
        });
        QObject::connect(&controller,&drop::Controller::updateAvailable,&tray,[&](const QString& message) {
            if ((!window->isVisible() || window->visibility()==QWindow::Minimized) && QSystemTrayIcon::supportsMessages())
                tray.showMessage(app.applicationDisplayName(),message,QSystemTrayIcon::Information);
        });
        QObject::connect(&tray,&QSystemTrayIcon::messageClicked,window,[window,restore] {
            restore();
            QMetaObject::invokeMethod(window,"showAvailableUpdate");
        });
        menu.attach(tray);
        tray.show();
    }
    controller.addFiles(files);
    controller.startUpdates();
    return app.exec();
}
