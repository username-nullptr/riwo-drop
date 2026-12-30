#include "instance.h"
#include <riwo/system/process.h>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QThread>
#include <QTimer>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace drop {
namespace {
bool forward(const QString& name, quint64 pid, const QList<QUrl>& files)
{
    QLocalSocket socket;
    // Riwo publishes the PID just before the first process starts listening.
    for (int attempt=0;attempt<20;++attempt) {
        socket.connectToServer(name);
        if (socket.waitForConnected(100)) break;
        socket.abort();
        QThread::msleep(50);
    }
    if (socket.state()!=QLocalSocket::ConnectedState) return false;
#ifdef Q_OS_WIN
    AllowSetForegroundWindow(DWORD(pid));
#else
    Q_UNUSED(pid)
#endif
    QJsonArray paths;
    for (const auto& file : files) paths.append(file.toLocalFile());
    const auto request = QJsonDocument(paths).toJson(QJsonDocument::Compact)+'\n';
    return socket.write(request)==request.size() && socket.waitForReadyRead(5000) && socket.read(1)=="1";
}
} // namespace

SingleInstance::Result SingleInstance::start(const QString& directory, const QList<QUrl>& files)
{
    if (directory.isEmpty()) return Failed;
    const QDir dir(directory);
    const auto owner = riwo::system::process::set_single(dir.filesystemPath(),"RiwoDrop");
    if (!owner) {
        qCritical() << "Cannot acquire RiwoDrop instance lock:" << owner.error().message().c_str();
        return Failed;
    }
#ifdef Q_OS_WIN
    const auto name = QStringLiteral("RiwoDrop-%1").arg(*owner);
#else
    const auto name = dir.filePath("RiwoDrop.sock");
#endif
    if (*owner!=quint64(QCoreApplication::applicationPid())) {
        if (forward(name,*owner,files)) return Forwarded;
        qWarning() << "Cannot activate RiwoDrop process" << *owner;
        return Failed;
    }

    // Only the lock owner may remove a socket left behind after a crash.
    QLocalServer::removeServer(name);
    setSocketOptions(QLocalServer::UserAccessOption);
    connect(this,&QLocalServer::newConnection,this,[this] {
        auto socket = nextPendingConnection();
        socket->setReadBufferSize(4*1024*1024);
        connect(socket,&QLocalSocket::disconnected,socket,&QObject::deleteLater);
        QTimer::singleShot(5000,socket,&QObject::deleteLater);
        auto receive = [this,socket] {
            if (!socket->canReadLine()) return;
            const auto request = QJsonDocument::fromJson(socket->readLine());
            if (request.isArray()) {
                QList<QUrl> files;
                for (const auto& path : request.array()) {
                    const QFileInfo file(path.toString());
                    if (file.isAbsolute() && file.isFile()) files.append(QUrl::fromLocalFile(file.filePath()));
                }
                Q_EMIT activated(files);
                socket->write("1");
            }
            socket->disconnectFromServer();
        };
        connect(socket,&QLocalSocket::readyRead,socket,receive);
        receive();
    });
    if (!listen(name)) {
        qCritical() << "Cannot listen for RiwoDrop launches:" << errorString();
        return Failed;
    }
    return Primary;
}
} // namespace drop
