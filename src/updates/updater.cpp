#include "updatefiles.h"
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDateTime>
#include <QLockFile>
#include <QProcess>
#include <QSettings>
#include <QThread>
#ifdef Q_OS_WIN
#include <QCryptographicHash>
#include <QScopeGuard>
#include <QTemporaryFile>
#include <QtEndian>
#include <winsock2.h>
#include <qt_windows.h>
#include <iphlpapi.h>
#include <shellapi.h>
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

bool runtimeCheck(const QString& program,QString& detail,const QString& version = {})
{
    QProcess proc;
    proc.setWorkingDirectory(QFileInfo(program).absolutePath());
    QStringList args{"--check-runtime"};
    if (!version.isEmpty()) args.append("--expect-version="+version);
    proc.start(program,args);
    if (!proc.waitForFinished(30000) || proc.exitStatus()!=QProcess::NormalExit) {
        detail = proc.errorString();
        return false;
    }
    if (!proc.exitCode()) return true;
    detail = QString::number(proc.exitCode());
    return false;
}

void report(const QString& reason, const QString& detail = {})
{
    QSettings settings(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    // Keep the boolean for previous versions that restart after rollback.
    settings.setValue("updates/failed",true);
    settings.setValue("updates/failureReason",reason);
    settings.setValue("updates/failureDetail",detail);
    settings.sync();
}

#ifdef Q_OS_WIN
// Portable clients through 0.1.3 start this helper with their listeners
// inherited, then erase the web address and adapter. The saved port survives.
QByteArray previousListeners(DWORD pid)
{
    if (!pid) return {};
    DWORD bytes = 4096;
    for (int i=0;i<3;++i) {
        QByteArray buffer(bytes,Qt::Uninitialized);
        const auto status = GetExtendedTcpTable(buffer.data(),&bytes,FALSE,AF_INET,TCP_TABLE_OWNER_PID_LISTENER,0);
        if (status==ERROR_INSUFFICIENT_BUFFER) continue;
        if (status!=NO_ERROR) return {};
        const auto table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(buffer.constData());
        QByteArrayList entries;
        for (DWORD n=0;n<table->dwNumEntries;++n) {
            const auto& row = table->table[n];
            if (row.dwOwningPid!=pid || !row.dwLocalAddr) continue;
            entries.append(QByteArray::number(qFromBigEndian<quint32>(row.dwLocalAddr))+":"+
                           QByteArray::number(qFromBigEndian<quint16>(row.dwLocalPort)));
        }
        return entries.join(',');
    }
    return {};
}

int installWindows(const QStringList& args)
{
    const bool manual = args.size()==7 && args.last()=="--no-restart";
    if (args.size()!=6 && !manual) return 1;
    const QDir target(args[2]);
    QDir work(QCoreApplication::applicationDirPath());
    if (!target.isAbsolute() || target.isRoot() || !target.exists("Uninstall.exe") ||
        !target.exists("RiwoDrop.exe") || !target.exists("qt.conf") || args[4].isEmpty() ||
        !work.dirName().startsWith("install-") || !work.cdUp() || !work.dirName().startsWith("update-")) return 2;
    if (!waitForExit(args[3].toLongLong())) {
        report("locked");
        return 3;
    }

    const auto program = target.filePath("RiwoDrop.exe");
    const auto finish = [&](int code) {
        QFile done(work.filePath(".complete"));
        done.open(QIODevice::WriteOnly);
        return code;
    };
    // The user may have deferred installation for hours. Verify the file again
    // immediately before asking Windows to run it, keeping it locked against writes.
    const auto installer = QDir::toNativeSeparators(work.filePath("RiwoDrop-Windows-x64.exe")).toStdWString();
    const auto file = CreateFileW(installer.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                                  FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if (file==INVALID_HANDLE_VALUE) {
        report("start",QString::number(GetLastError()));
        return finish(3);
    }
    const auto closeFile = qScopeGuard([file]{ CloseHandle(file); });
    QCryptographicHash hash(QCryptographicHash::Sha256);
    QByteArray block(256*1024,Qt::Uninitialized);
    DWORD count;
    for (;;) {
        if (!ReadFile(file,block.data(),DWORD(block.size()),&count,nullptr)) {
            report("checksum");
            return finish(3);
        }
        if (!count) break;
        hash.addData(QByteArrayView(block.constData(),count));
    }
    if (hash.result().toHex()!=args[5].toLatin1()) {
        report("checksum");
        return finish(3);
    }

    // NSIS consumes the entire unquoted remainder after /D=, including spaces.
    // Only the installer requests elevation through its own manifest.
    const auto params = ("/S /D="+QDir::toNativeSeparators(target.absolutePath())).toStdWString();
    const auto com = CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const auto comCleanup = qScopeGuard([com]{ if (SUCCEEDED(com)) CoUninitialize(); });
    SHELLEXECUTEINFOW open{};
    open.cbSize = sizeof(open);
    open.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    open.lpFile = installer.c_str();
    open.lpParameters = params.c_str();
    open.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&open) || !open.hProcess) {
        const auto error = GetLastError();
        report(error==ERROR_CANCELLED ? "denied" : "start",QString::number(error));
        if (!manual && error==ERROR_CANCELLED) QProcess::startDetached(program,{},target.path());
        return finish(3);
    }
    const auto closeInstaller = qScopeGuard([&]{ CloseHandle(open.hProcess); });
    DWORD code = 1;
    if (WaitForSingleObject(open.hProcess,INFINITE)!=WAIT_OBJECT_0 ||
        !GetExitCodeProcess(open.hProcess,&code) || code) {
        report("replace",QString::number(code));
        return finish(4);
    }
    QString detail;
    if (!runtimeCheck(program,detail,args[4])) {
        report(detail=="9" ? "version" : "checkInstalled",detail);
        return finish(6);
    }
    if (!manual && !QProcess::startDetached(program,{},target.path())) {
        report("restart");
        return finish(5);
    }
    return finish(0);
}
#else
int restartInstalled(const QStringList& args)
{
    const QDir target(args.at(2));
    const auto version = args.at(3);
    if (!target.isAbsolute() || version.isEmpty()) return 1;
    // A .deb may be handed off to an already running software center.
    if (args.size()!=4 || target.path()!="/usr/lib/riwodrop") return 1;
    QDeadlineTimer deadline(15*60*1000);
    QDateTime lastChange;
    for (;;) {
        if (deadline.hasExpired()) return 3;
        QThread::sleep(2);
        const auto modified = QFileInfo("/var/lib/dpkg/status").lastModified();
        if (modified.isValid() && modified==lastChange) continue;
        lastChange = modified;
        QProcess query;
        query.start("/usr/bin/dpkg-query",{"-W","-f=${Status} ${Version}","riwodrop"});
        if (!query.waitForFinished(5000)) return 3;
        if (!query.exitCode() && query.readAllStandardOutput()=="install ok installed "+version.toUtf8()) break;
    }
    const auto program = target.filePath("RiwoDrop");
    QString detail;
    if (!runtimeCheck(program,detail,version)) return 6;
    return QProcess::startDetached(program,{},target.path()) ? 0 : 5;
}
#endif
}

// Runs from the staged package, outside the tree whose loaded DLLs will be replaced.
int main(int argc,char** argv)
{
    QCoreApplication app(argc,argv);
    const auto args = app.arguments();
#ifdef Q_OS_WIN
    if (args.value(1)=="--install") return installWindows(args);
#else
    if (args.size()>=4 && args[1]=="--restart-installed") return restartInstalled(args);
#endif
    const bool manual = args.size()==6 && args.last()=="--no-restart";
    if (args.size()!=5 && !manual) return 1;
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
#ifdef Q_OS_WIN
    const auto listeners = manual ? QByteArray{} : previousListeners(args[2].toUInt());
#endif
    if (!waitForExit(args[2].toLongLong()) || !lock.tryLock()) {
        report("locked");
        return 3;
    }
    auto result = drop::InstallResult::Restored;
    if (args[3]!=DROP_VERSION && args[3]!="v" DROP_VERSION) {
        report("version",args[3]+" / " DROP_VERSION);
    } else if (!work.mkdir("backup")) {
        report("disk");
    } else {
        QString failedFile, checkError;
        result = drop::replaceFiles(payload,target,QDir(work.filePath("backup")),[&](const QDir& root) {
            return runtimeCheck(root.filePath(name),checkError);
        },&failedFile);
        if (result==drop::InstallResult::RestoreFailed) report("restore",work.filePath("backup"));
        else if (result!=drop::InstallResult::Installed) {
            if (!checkError.isEmpty()) report("runtime",checkError);
            else report("replace",failedFile);
        }
    }
    // Keep backups available for manual recovery if any file could not be restored.
    if (result==drop::InstallResult::RestoreFailed) return 4;
    lock.unlock();
    QProcess restart;
    restart.setProgram(program);
    restart.setWorkingDirectory(target.path());
#ifdef Q_OS_WIN
    // Only the restarted app should consume this snapshot. Close the
    // temporary file's native handle before the app tries to remove it.
    auto env = QProcessEnvironment::systemEnvironment();
    env.remove("RIWODROP_RESUME_FILE");
    QString resumePath;
    if (result==drop::InstallResult::Installed && !listeners.isEmpty()) {
        QTemporaryFile resume(target.filePath(".riwodrop-resume-XXXXXXXXXXXX"));
        if (resume.open() && resume.write(listeners)==listeners.size() && resume.flush()) {
            resumePath = resume.fileName();
            resume.setAutoRemove(false);
            env.insert("RIWODROP_RESUME_FILE",QFileInfo(resumePath).fileName());
        }
    }
    restart.setProcessEnvironment(env);
    restart.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
        args->inheritHandles = false;
        args->startupInfo->dwFlags &= ~STARTF_USESTDHANDLES;
    });
#endif
    if (!manual && !restart.startDetached()) {
#ifdef Q_OS_WIN
        if (!resumePath.isEmpty()) QFile::remove(resumePath);
#endif
        if (result==drop::InstallResult::Installed) report("restart");
        return 5;
    }
    QFile done(work.filePath(".complete"));
    done.open(QIODevice::WriteOnly);
    return result==drop::InstallResult::Installed ? 0 : 6;
}
