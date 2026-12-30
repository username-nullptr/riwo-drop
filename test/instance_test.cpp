#include "app/instance.h"
#include <QApplication>
#include <QMessageBox>
#include <QProcess>
#include <QSettings>
#include <QTemporaryDir>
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
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc,argv);
    app.setApplicationDisplayName("Riwo Drop");
    const auto args = app.arguments();
    if (args.size()==1) {
        QTemporaryDir dir;
        check(dir.isValid(),"temporary instance directory");
        check(QProcess::execute(app.applicationFilePath(),{dir.path()})==0,"first launch");
        check(QProcess::execute(app.applicationFilePath(),{dir.path()})==0,"restart after exit");
        check(drop::startInstance(app.applicationFilePath())==drop::InstanceResult::Failed,
              "unusable lock directory prevents startup");
        return 0;
    }
    if (args.size()==2) {
        check(drop::startInstance(args[1])==drop::InstanceResult::Primary,"primary owns the lock");
        // The primary has no event loop to handle activation or acknowledge a request.
        for (const auto language : {"zh_CN","en"})
            check(QProcess::execute(app.applicationFilePath(),{args[1],language})==0,"secondary launch");
        return 0;
    }

    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,args[1]);
    QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    prefs.setValue("ui/language",args[2]);
    prefs.sync();
    bool seen = false;
    QTimer::singleShot(0,[&] {
        auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!dialog) return;
        const auto expected = args[2]=="en" ? "Riwo Drop is already running." : "Riwo Drop 已在运行。";
        seen = dialog->icon()==QMessageBox::Information && dialog->windowTitle()=="Riwo Drop"
            && dialog->text().startsWith(expected) && dialog->standardButtons()==QMessageBox::Ok;
        dialog->accept();
    });
    check(drop::startInstance(args[1])==drop::InstanceResult::AlreadyRunning,"existing process detected");
    check(seen,"secondary shows a localized information dialog");
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
