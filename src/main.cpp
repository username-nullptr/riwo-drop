#include "controller.h"
#include "art.h"
#include "traymenu.h"
#include <QApplication>
#include <QFileInfo>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QSystemTrayIcon>
#include <QWindow>

int main(int argc, char** argv)
{
    QApplication app(argc,argv);
    app.setApplicationName("RiwoDrop");
    app.setApplicationDisplayName("Riwo Drop");
    app.setWindowIcon(QIcon(drop::logo(64)));
    QQuickStyle::setStyle("Basic");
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
    drop::TrayMenu menu(controller);
    QSystemTrayIcon tray(app.windowIcon());
    if (hasTray) {
        QObject::connect(&app,&QCoreApplication::aboutToQuit,&tray,&QSystemTrayIcon::hide);
        auto restore = [window] {
            QMetaObject::invokeMethod(window,"restoreFromTray");
        };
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
        QObject::connect(&tray,&QSystemTrayIcon::messageClicked,window,restore);
        menu.attach(tray);
        tray.show();
    }
    QList<QUrl> files;
    for (const auto& arg : app.arguments().mid(1)) {
        QFileInfo file(arg);
        if (file.isFile()) files.append(QUrl::fromLocalFile(file.absoluteFilePath()));
    }
    controller.addFiles(files);
    return app.exec();
}
