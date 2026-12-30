#include "app/instance.h"
#include "app/controller.h"
#include "ui/languages.h"
#include "ui/themes.h"
#include <QGuiApplication>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool ok,const char* message)
{
    if (!ok) throw std::runtime_error(message);
}
}

int main(int argc,char** argv)
try {
    qputenv("QT_QPA_PLATFORM","offscreen");
    QGuiApplication app(argc,argv);
    app.setApplicationDisplayName("Riwo Drop");
    QQuickStyle::setStyle("Basic");
    const auto args = app.arguments();
    if (args.size()==1) {
        QTemporaryDir dir;
        check(dir.isValid(),"temporary instance directory");
        check(QProcess::execute(app.applicationFilePath(),{dir.path(),"Dark"})==0,"first launch");
        check(QProcess::execute(app.applicationFilePath(),{dir.path(),"Light"})==0,"restart after exit");
        check(drop::startInstance(app.applicationFilePath())==drop::InstanceResult::Failed,
              "unusable lock directory prevents startup");
        return 0;
    }
    check(args.size()==3 || args.size()==4,"expected directory, theme and optional language");
    const auto theme = args[2];
    check(drop::findTheme(theme),"valid test theme");
    if (args.size()==3) {
        check(drop::startInstance(args[1])==drop::InstanceResult::Primary,"primary owns the lock");
        // The primary has no event loop to handle activation or acknowledge a request.
        for (const auto& language : drop::languages)
            check(QProcess::execute(app.applicationFilePath(),{args[1],theme,language.code})==0,"secondary launch");
        return 0;
    }

    const auto language = args[3];
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,args[1]);
    QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    prefs.setFallbacksEnabled(false);
    prefs.setValue("ui/language",language);
    prefs.setValue("ui/theme",theme);
    prefs.sync();
    check(drop::startInstance(args[1])==drop::InstanceResult::AlreadyRunning,"existing process detected");
    bool warnings = false;
    QQmlApplicationEngine engine;
    QObject::connect(&engine,&QQmlEngine::warnings,[&] { warnings = true; });
    drop::Controller::loadStartup(engine);
    auto window = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0));
    check(window && window->title()=="Riwo Drop" && QTest::qWaitForWindowExposed(window),
          "secondary shows a Quick window");
    auto heading = window->findChild<QQuickItem*>("startupHeading");
    auto message = window->findChild<QQuickItem*>("startupMessage");
    auto confirm = window->findChild<QQuickItem*>("confirm");
    auto close = window->findChild<QQuickItem*>("closeStartup");
    check(heading && message && confirm && close,"startup controls");
    if (language=="en") {
        check(heading->property("text")=="Riwo Drop is already running" &&
              message->property("text").toString().startsWith("Switch to the existing window") &&
              confirm->property("text")=="OK","English startup notice");
    } else if (language=="zh_CN") {
        check(heading->property("text")=="Riwo Drop 已在运行" && confirm->property("text")=="确定",
              "Chinese startup notice");
    }
    check(confirm->property("baseFill").value<QColor>()==drop::findTheme(theme)->brand,"saved theme");
    for (auto label : {heading,message})
        check(label->height()>=label->implicitHeight()-1 && !label->property("truncated").toBool(),
              "translated text fits");
    if (qEnvironmentVariableIsSet("RIWODROP_SHOTS"))
        check(window->grabWindow().save("qml-startup-"+language+"-"+theme+".png"),"startup snapshot");

    QTimer::singleShot(0,[&] {
        if (language=="en") QTest::keyClick(window,Qt::Key_Escape);
        else if (language=="de") QTest::keyClick(window,Qt::Key_Return);
        else if (language=="ja") QTest::keyClick(window,Qt::Key_Enter);
        else {
            auto button = language=="fr" ? close : confirm;
            QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,
                              button->mapToScene(button->boundingRect().center()).toPoint());
        }
    });
    QTimer::singleShot(3000,[] { QCoreApplication::exit(1); });
    check(app.exec()==0 && !window->isVisible(),"dismissing the notice exits the secondary process");
    check(!warnings,"no startup QML warnings");
    check(!prefs.contains("share/host"),"secondary did not initialize sharing");
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
