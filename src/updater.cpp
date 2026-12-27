#include "updatefiles.h"
#include <QCoreApplication>
#include <QLockFile>
#include <QProcess>
#include <QSettings>
#include <QThread>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <signal.h>
#endif

namespace {
bool waitForExit(qint64 pid)
{
    if (pid<=0 || pid>0x7fffffff) return false;
#ifdef Q_OS_WIN
    HANDLE process = OpenProcess(SYNCHRONIZE,FALSE,DWORD(pid));
    if (!process) return GetLastError()==ERROR_INVALID_PARAMETER;
    const auto result = WaitForSingleObject(process,60000);
    CloseHandle(process);
    return result==WAIT_OBJECT_0;
#else
    for (int i=0;i<600;++i) {
        if (::kill(pid_t(pid),0)<0) return errno==ESRCH;
        QThread::msleep(100);
    }
    return false;
#endif
}

bool runtimeCheck(const QString& program)
{
    QProcess proc;
    proc.setWorkingDirectory(QFileInfo(program).absolutePath());
    proc.start(program,{"--check-runtime"});
    return proc.waitForFinished(30000) && proc.exitStatus()==QProcess::NormalExit && !proc.exitCode();
}
}

// Runs from the staged package, outside the tree whose loaded DLLs will be replaced.
int main(int argc,char** argv)
{
    QCoreApplication app(argc,argv);
    const auto args = app.arguments();
    if (args.size()!=5) return 1;
    const QDir payload(app.applicationDirPath()), target(args[1]), work(args[4]);
#ifdef Q_OS_WIN
    const QString name = "RiwoDrop.exe";
#else
    const QString name = "RiwoDrop";
#endif
    const auto program = target.filePath(name);
    if (!target.isAbsolute() || !work.isAbsolute() || target==payload || !target.exists(name) ||
        !target.exists("qt.conf") || !target.exists(QFileInfo(app.applicationFilePath()).fileName()) ||
        !payload.exists(name) || !payload.canonicalPath().startsWith(work.canonicalPath()+"/payload/")) return 2;
    QLockFile lock(target.filePath(".riwodrop-update.lock"));
    if (!waitForExit(args[2].toLongLong()) || !lock.tryLock()) return 3;
    auto result = drop::InstallResult::Restored;
    if ((args[3]==DROP_VERSION || args[3]=="v" DROP_VERSION) && work.mkdir("backup")) {
        result = drop::replaceFiles(payload,target,QDir(work.filePath("backup")),[&] {
            return runtimeCheck(program);
        });
    }
    QSettings settings(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    if (result!=drop::InstallResult::Installed) {
        settings.setValue("updates/failed",true);
        settings.sync();
    }
    // Keep backups available for manual recovery if any file could not be restored.
    if (result==drop::InstallResult::RestoreFailed) return 4;
    lock.unlock();
    if (!QProcess::startDetached(program,{},target.path())) return 5;
    QFile done(work.filePath(".complete"));
    done.open(QIODevice::WriteOnly);
    return result==drop::InstallResult::Installed ? 0 : 6;
}
