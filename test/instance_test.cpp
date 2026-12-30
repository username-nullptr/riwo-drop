#include "app/instance.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <iostream>

namespace {
void check(bool ok,const char* message)
{
    if (!ok) throw std::runtime_error(message);
}
}

int main(int argc,char** argv)
try {
    QCoreApplication app(argc,argv);
    const auto args = app.arguments();
    if (args.size()==1) {
        QTemporaryDir dir;
        check(dir.isValid(),"temporary instance directory");
        check(QProcess::execute(app.applicationFilePath(),{dir.path()})==0,"first launch");
        check(QProcess::execute(app.applicationFilePath(),{dir.path()})==0,"restart after exit");
        drop::SingleInstance invalid;
        check(invalid.start(app.applicationFilePath(),{})==drop::SingleInstance::Failed,
              "unusable lock directory prevents startup");
        return 0;
    }

    drop::SingleInstance instance;
    if (args.size()>2) {
        QList<QUrl> files;
        for (const auto& path : args.mid(3)) files.append(QUrl::fromLocalFile(path));
        check(instance.start(args[1],files)==drop::SingleInstance::Forwarded,"secondary launch");
        return 0;
    }
    check(instance.start(args[1],{})==drop::SingleInstance::Primary,"primary owns the lock");
    QList<QList<QUrl>> activations;
    QObject::connect(&instance,&drop::SingleInstance::activated,[&](const QList<QUrl>& files) {
        activations.append(files);
    });
    const auto path = QDir(args[1]).filePath("测试 file.txt");
    check(QFile(path).open(QIODevice::WriteOnly),"create file");
    QProcess activate, open;
    activate.start(app.applicationFilePath(),{args[1],"--forward"});
    open.start(app.applicationFilePath(),{args[1],"--forward",path,args[1],path+".missing"});
    for (auto child : {&activate,&open}) {
        check(QTest::qWaitFor([&] { return child->state()==QProcess::NotRunning; },10000),"secondary exits");
        check(child->exitStatus()==QProcess::NormalExit && child->exitCode()==0,"activation acknowledged");
    }
    check(activations.size()==2 && activations.contains(QList<QUrl>{}),"activate without files");
    check(activations.contains(QList{QUrl::fromLocalFile(path)}),
          "forward existing files only");
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
