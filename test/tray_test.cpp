#include "app/controller.h"
#include "ui/themes.h"
#include "app/traymenu.h"
#include <QApplication>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QTemporaryDir>
#include <QTest>
#include <iostream>

namespace {
void check(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}
}

int main(int argc,char** argv)
try {
    QApplication app(argc,argv);
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir config;
    check(config.isValid(),"temporary configuration");
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,config.path());
    drop::Controller controller;
    drop::TrayMenu menu(controller);
    QSystemTrayIcon tray;
    menu.attach(tray);
    check(menu.restoreAction->text()=="显示主窗口" && menu.quitAction->text()=="退出","tray labels");
    for (const auto& theme : drop::themes) {
        controller.setTheme(theme.name);
        menu.resize(menu.sizeHint());
        menu.setActiveAction(menu.restoreAction);
        const auto image = menu.grab().toImage();
        const auto row = menu.actionGeometry(menu.restoreAction);
        const auto sample = QPoint(row.right()-8,row.center().y()) * image.devicePixelRatio();
        if (qEnvironmentVariableIsSet("RIWODROP_SHOTS"))
            image.save("qml-tray-"+theme.name+".png");
        check(row.height()==40 && menu.actionGeometry(menu.quitAction).top()>row.bottom()+8,
              "tray row height and separator");
        check(image.pixelColor(0,0).alpha()==0 && image.pixelColor(sample)==theme.tint,
              "transparent corner and themed selection");
    }
    for (const QString lang : {"zh_TW","en","ja","ko","ru","de","es","fr","it","pt_BR","tr","zh_CN"}) {
        controller.setLanguage(lang);
        check((lang=="zh_CN")==(menu.restoreAction->text()=="显示主窗口"),"live tray translation");
        menu.resize(menu.sizeHint());
        check(menu.fontMetrics().horizontalAdvance(menu.restoreAction->text())<=
              menu.actionGeometry(menu.restoreAction).width()-54,"translated tray label fits");
    }
    if (app.platformName()=="offscreen") {
        QSignalSpy restore(menu.restoreAction,&QAction::triggered), quit(menu.quitAction,&QAction::triggered);
        auto open = [&] {
#ifdef Q_OS_WIN
            tray.activated(QSystemTrayIcon::Context);
#else
            tray.contextMenu()->popup({50,50});
#endif
            check(menu.isVisible(),"tray context menu opens");
        };
        open();
        QTest::mouseMove(&menu,menu.actionGeometry(menu.restoreAction).center());
        check(menu.cursor().shape()==Qt::PointingHandCursor,"hand cursor on tray action");
        QTest::mouseMove(&menu,menu.actionGeometry(menu.actions().at(1)).center());
        check(menu.cursor().shape()==Qt::ArrowCursor,"arrow on tray separator");
        QTest::keyClick(&menu,Qt::Key_Escape);
        check(!menu.isVisible() && restore.empty() && quit.empty(),"escape dismisses tray menu");
        open();
        QTest::mouseClick(&menu,Qt::LeftButton,Qt::NoModifier,menu.actionGeometry(menu.restoreAction).center());
        check(!menu.isVisible() && restore.size()==1 && quit.empty(),"tray restore triggered");
        open();
        menu.setActiveAction(menu.restoreAction);
        QTest::keyClick(&menu,Qt::Key_Down);
        QTest::keyClick(&menu,Qt::Key_Return);
        check(!menu.isVisible() && restore.size()==1 && quit.size()==1,"tray quit triggered");
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
