#include "transferengine.h"
#include "files/fileidentity.h"
#include <riwo/crypto/sha256.h>
#include <QCryptographicHash>
#include <QDateTime>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSslConfiguration>
#include <QTimer>
#include <QUuid>
#include <QWebSocket>
#include <QWebSocketServer>
#include <algorithm>
#include <array>
#include <thread>
#include <utility>

namespace drop {
namespace {
constexpr int blockSize = 128*1024;

QNetworkRequest request(const QUrl& base, const QString& path)
{
    QUrl url(base);
    if (!path.isEmpty()) url.setPath(url.path()+path);
    QNetworkRequest req(url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    req.setRawHeader("Accept-Encoding","identity");
    req.setTransferTimeout(15000);
    return req;
}

// One event loop and connection pool per download, regardless of file size.
// Only the first range writes directly. Later ranges wait in bounded buffers
// until all previous bytes are on disk, so a .part is always a valid prefix.
TransferResult fetch(const Remote& remote, QIODevice& part, TransferState& progress, qint64 start, qint64 end = -1)
{
    constexpr qint64 span = 2*1024*1024;
    constexpr int lanes = 4;
    struct Slice {
        QNetworkReply* reply = nullptr;
        qint64 first = 0, end = 0, received = 0;
        QByteArray data;
        bool checked = false;
    };
    const auto size = remote.file.bytes;
    const bool preview = end>=0;
    if (!preview) end = size;
    const bool bounded = end!=size || size-start>span;
    QNetworkAccessManager manager;
    configureProxy(manager,remote.network);
    std::array<Slice,lanes> slices;
    while (start<end) {
        if (progress.interrupted()) return TransferResult::Paused;
        QEventLoop loop;
        QTimer cancel;
        TransferResult result = TransferResult::Saved;
        qint64 next = start, total = start;
        int count = 0, pending = 0;
        auto drain = [&](Slice& slice) {
            auto reply = slice.reply;
            if (!slice.checked) {
                const bool range = bounded || slice.first!=0;
                const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (!status || status==408 || status==409 || status==429 || status>=500) return TransferResult::Network;
                if (status==410) return TransferResult::Deleted;
                if ((remote.file.versioned && (status==200 || status==206) && !reply->hasRawHeader("X-File-SHA256")) ||
                    status==412 || (reply->hasRawHeader("X-File-SHA256") &&
                    reply->rawHeader("X-File-SHA256")!=remote.file.sha.toLatin1())) return TransferResult::Updated;
                const auto expected = "bytes "+QByteArray::number(slice.first)+"-"+
                    QByteArray::number(slice.end-1)+"/"+QByteArray::number(size);
                if (status!=(range ? 206 : 200) ||
                    (range && reply->rawHeader("Content-Range")!=expected) ||
                    reply->header(QNetworkRequest::ContentLengthHeader).toLongLong()!=slice.end-slice.first)
                    return TransferResult::Changed;
                slice.checked = true;
            }
            while (reply->bytesAvailable()>0) {
                if (progress.interrupted()) return TransferResult::Paused;
                qint64 n = std::min<qint64>(blockSize,reply->bytesAvailable());
                if (const auto& bandwidth = remote.network.download) {
                    const auto budget = bandwidth->reserve(n);
                    n = budget.bytes;
                    if (budget.wait.count()>0) std::this_thread::sleep_for(budget.wait);
                }
                const auto data = reply->read(n);
                if (data.isEmpty() || data.size()>slice.end-slice.first-slice.received) return TransferResult::Network;
                if (&slice==&slices.front()) {
                    if (part.write(data)!=data.size()) return TransferResult::Disk;
                } else slice.data.append(data);
                slice.received += data.size();
                total += data.size();
                progress.received = total;
            }
            return TransferResult::Saved;
        };
        auto consume = [&](Slice& slice, bool finished) {
            if (result!=TransferResult::Saved) return;
            result = drain(slice);
            if (finished && result==TransferResult::Saved) {
                if (slice.reply->error()!=QNetworkReply::NoError || slice.received!=slice.end-slice.first)
                    result = TransferResult::Network;
                --pending;
            }
            if (!pending || result!=TransferResult::Saved) loop.quit();
        };
        while (count<lanes && next<end) {
            auto& slice = slices[count++];
            slice.first = next;
            next += std::min(end-next,span);
            slice.end = next;
            slice.received = 0;
            slice.checked = false;
            slice.data.resize(0);
            auto req = request(remote.readUrl(preview ? "preview" : ""),{});
            if (bounded || slice.first) req.setRawHeader("Range","bytes="+QByteArray::number(slice.first)+"-"+
                (bounded ? QByteArray::number(slice.end-1) : QByteArray{}));
            auto reply = slice.reply = manager.get(req);
            ++pending;
            verifyPeer(reply,remote.fingerprint);
            reply->setReadBufferSize(2*blockSize);
            QObject::connect(reply,&QNetworkReply::readyRead,&loop,[&] { consume(slice,false); });
            QObject::connect(reply,&QNetworkReply::finished,&loop,[&] { consume(slice,true); });
            if (reply->isFinished()) consume(slice,true);
        }
        QObject::connect(&cancel,&QTimer::timeout,&loop,[&] { if (progress.interrupted()) loop.quit(); });
        cancel.start(50);
        if (pending && result==TransferResult::Saved) loop.exec();
        if (progress.interrupted()) result = TransferResult::Paused;
        // Commit every contiguous byte even if pause arrived just before
        // the last reply. Never skip a gap to write a later completed range.
        for (int i=0; i<count; ++i) {
            auto& slice = slices[i];
            if (i && part.write(slice.data)!=slice.data.size()) return TransferResult::Disk;
            if (slice.received!=slice.end-slice.first) break;
        }
        progress.received = part.pos();
        if (result!=TransferResult::Saved) return result;
        for (int i=0; i<count; ++i) delete slices[i].reply;
        start = next;
    }
    return TransferResult::Saved;
}

// Browsers cannot listen for incoming TCP connections. For another desktop's
// browser, invite it to connect back to this download only. HTTPS sources
// require the receiver's HTTPS identity, even on a trusted LAN.
TransferResult directBrowser(const Remote& remote,QFile& part,TransferState& progress)
{
    const bool secure = remote.base.scheme()=="https";
    if (secure && !progress.receiverTls) return TransferResult::Network;
    QWebSocketServer server("Riwo Drop",secure ? QWebSocketServer::SecureMode : QWebSocketServer::NonSecureMode);
    if (secure) server.setSslConfiguration(*progress.receiverTls);
    server.setProxy(QNetworkProxy::NoProxy);
    if (!server.listen(QHostAddress::AnyIPv4,0)) return TransferResult::Network;
    const auto nonce = QUuid::createUuid().toString(QUuid::Id128);
    QNetworkAccessManager manager;
    configureProxy(manager,remote.network);
    auto req = request(remote.base,"/connect/"+remote.file.id);
    req.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
    const QJsonObject offer{{"nonce",nonce},{"port",int(server.serverPort())},{"secure",secure},
                            {"node",Remote::accessNode()},{"start",part.pos()},{"sha256",remote.file.sha}};
    QEventLoop loop;
    QTimer timeout,cancel;
    TransferResult result = TransferResult::Network;
    QWebSocket* sender = nullptr;
    auto reply = manager.post(req,QJsonDocument(offer).toJson(QJsonDocument::Compact));
    verifyPeer(reply,remote.fingerprint);
    QObject::connect(reply,&QNetworkReply::finished,&loop,[&] {
        if (!sender && reply->error()!=QNetworkReply::NoError) loop.quit();
    });
    QObject::connect(&server,&QWebSocketServer::newConnection,&loop,[&] {
        auto socket = server.nextPendingConnection();
        if (!socket) return;
        socket->setParent(&server);
        if (sender || socket->requestUrl().path()!="/"+nonce) {
            socket->abort();
            socket->deleteLater();
            return;
        }
        server.close();
        sender = socket;
        static constexpr qint64 block = 512*1024;
        sender->setMaxAllowedIncomingMessageSize(block);
        sender->setMaxAllowedIncomingFrameSize(block);
        QObject::connect(sender,&QWebSocket::disconnected,&loop,&QEventLoop::quit);
        QObject::connect(sender,&QWebSocket::binaryMessageReceived,&loop,[&](const QByteArray& data) {
            if (data.size()!=std::min<qint64>(block,remote.file.bytes-part.pos())) {
                loop.quit();
                return;
            }
            if (const auto& limit = remote.network.download) {
                for (qint64 n=data.size(); n>0 && !progress.interrupted();) {
                    const auto budget = limit->reserve(n);
                    std::this_thread::sleep_for(budget.wait);
                    n -= budget.bytes;
                }
            }
            if (progress.interrupted()) { loop.quit(); return; }
            if (part.write(data)!=data.size()) { result = TransferResult::Disk; loop.quit(); return; }
            progress.received = part.pos();
            if (part.pos()==remote.file.bytes) {
                result = TransferResult::Saved;
                loop.quit();
            } else {
                timeout.start(15000);
                sender->sendTextMessage(nonce);
            }
        });
        sender->sendTextMessage(nonce);
    });
    QObject::connect(&timeout,&QTimer::timeout,&loop,&QEventLoop::quit);
    QObject::connect(&cancel,&QTimer::timeout,&loop,[&] { if (progress.interrupted()) loop.quit(); });
    timeout.start(3500);
    cancel.start(50);
    loop.exec();
    if (sender) sender->abort();
    if (!reply->isFinished()) reply->abort();
    return progress.interrupted() ? TransferResult::Paused : result;
}

TransferResult transfer(const Remote& remote, QFile& part, TransferState& progress)
{
    if (remote.file.onDemand && remote.base.path().startsWith("/lan/") &&
        (remote.base.scheme()=="http" || remote.base.scheme()=="https") &&
        (remote.network.proxy=="system" || remote.network.proxy=="direct")) {
        const auto result = directBrowser(remote,part,progress);
        if (result!=TransferResult::Network) return result;
        // Fall back from the first unreceived byte, including mid-stream disconnects.
    }
    return fetch(remote,part,progress,part.pos());
}

} // namespace

// A completed record can be exported even after the source stops sharing.
bool copyFile(const QString& path, const QString& destination)
{
    QFile source(path);
    QSaveFile out(destination);
    if (!source.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly)) return false;
    QByteArray block(blockSize,Qt::Uninitialized);
    for (;;) {
        const auto n = source.read(block.data(),block.size());
        if (n<0) return false;
        if (!n) return out.commit();
        if (out.write(block.constData(),n)!=n) return false;
    }
}

DownloadConflict existingTarget(const QString& path)
{
    const QFileInfo info(path);
    if (info.isSymLink()) return {path};
    if (!info.exists()) return {};
    if (!info.isFile()) return {path};
    return {path,info.size(),info.lastModified().toMSecsSinceEpoch(),fileIdentity(path).key()};
}

TransferOutcome download(const Remote& remote, const QDir& folder, bool number,
                 const DownloadConflict& overwrite, const DownloadRecord& saved, TransferState& progress)
{
    const auto& file = remote.file;
    const auto target = folder.filePath(file.name);
    // Compare the current target on the worker, including while the watcher is
    // debouncing an edit. A batch overwrite must never replace a modified copy.
    const auto existing = existingTarget(target);
    if (!existing.path.isEmpty() && !saved.file.path.isEmpty() && (!saved.localState.isEmpty() ||
        existing.identity!=saved.identity || existing.modified!=saved.modified ||
        existing.bytes!=saved.file.bytes)) number = true;
    if (!number) {
        // Never let a shared filename replace a partial or its lock.
        if (file.name.startsWith(".riwo-",Qt::CaseInsensitive) &&
            (file.name.endsWith(".part",Qt::CaseInsensitive) || file.name.endsWith(".part.lock",Qt::CaseInsensitive)))
            return {TransferResult::Conflict,{},{target}};
        if (!existing.path.isEmpty() && existing!=overwrite) return {TransferResult::Conflict,{},existing};
    }
    // The content hash survives token rotation and app restarts.
    // No secret URL or remote path is persisted.
    const auto path = folder.filePath(".riwo-"+file.sha+".part");
    QLockFile lock(path+".lock");
    lock.setStaleLockTime(0);
    if (!lock.tryLock()) return {TransferResult::Locked};
    QFile part(path);
    const QFileInfo info(path);
    if (info.isSymLink() || (info.exists() && !info.isFile()) ||
        !part.open(QIODevice::ReadWrite|(info.exists() ? QIODevice::ExistingOnly : QIODevice::NewOnly)))
        return {TransferResult::Disk};
    const auto start = part.size();
    if (start<0 || !part.seek(start)) return {TransferResult::Disk};
    if (start>file.bytes) {
        // Keep a damaged or unexpectedly large partial separate from a new retry.
        part.close();
        return {part.rename(path+".invalid") ? TransferResult::Corrupt : TransferResult::Disk};
    }
    progress.initial = start;
    progress.received = start;
    const auto result = start==file.bytes ? TransferResult::Saved : transfer(remote,part,progress);
    if (!part.flush()) return {TransferResult::Disk};
    if (result!=TransferResult::Saved) return {result};
    progress.received = file.bytes;
    progress.checking = true;
    if (!part.seek(0)) return {TransferResult::Disk};
    riwo::crypto::sha256 digest;
    QByteArray block(blockSize,Qt::Uninitialized);
    for (;;) {
        if (progress.interrupted()) return {TransferResult::Paused};
        const auto n = part.read(block.data(),block.size());
        if (n<0) return {TransferResult::Disk};
        if (!n) break;
        digest.append(block.constData(),size_t(n));
    }
    part.close();
    if (QString::fromStdString(digest.finalize().hex(false))!=file.sha) {
        if (!part.remove()) return {TransferResult::Disk};
        return {TransferResult::Corrupt};
    }

    if (progress.interrupted()) return {TransferResult::Paused};
    // The server can revoke even an empty file, or a fully resumed partial,
    // while it is being verified. Check membership before committing the file.
    QNetworkAccessManager manager;
    configureProxy(manager,remote.network);
    auto head = manager.head(request(remote.readUrl(),{}));
    verifyPeer(head,remote.fingerprint);
    QEventLoop loop;
    QTimer timer;
    QObject::connect(head,&QNetworkReply::finished,&loop,&QEventLoop::quit);
    QObject::connect(&timer,&QTimer::timeout,&loop,[&] { if (progress.interrupted()) head->abort(); });
    timer.start(50);
    if (!head->isFinished()) loop.exec();
    if (progress.interrupted()) return {TransferResult::Paused};
    const int status = head->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status==410) return {TransferResult::Deleted};
    if (status==200 && remote.file.versioned && (!head->hasRawHeader("X-File-SHA256") ||
        head->header(QNetworkRequest::ContentLengthHeader).toLongLong()!=file.bytes)) return {TransferResult::Updated};
    if (status==409) return {TransferResult::Network};
    if (status==412 || (head->hasRawHeader("X-File-SHA256") &&
        head->rawHeader("X-File-SHA256")!=file.sha.toLatin1())) return {TransferResult::Updated};
    if (status==404 || status==403) return {TransferResult::Changed};
    if (head->error()!=QNetworkReply::NoError || status!=200) return {TransferResult::Network};

    // Check again after verification. A late collision keeps the verified partial
    // for the next run without consuming a transfer slot while the dialog is open.
    if (progress.interrupted()) return {TransferResult::Paused};
    if (!number) {
        const auto existing = existingTarget(target);
        if (existing.path.isEmpty()) {
            if (part.rename(target)) return {TransferResult::Saved,target};
            const auto late = existingTarget(target);
            if (late.path.isEmpty()) return {TransferResult::Disk};
            return {TransferResult::Conflict,{},late};
        }
        if (existing!=overwrite || existing.bytes<0) return {TransferResult::Conflict,{},existing};
        // Replace in the same directory without deleting the original first.
        std::error_code error;
        std::filesystem::rename(part.filesystemFileName(),QFileInfo(target).filesystemFilePath(),error);
        if (error) return {TransferResult::Disk};
        return {TransferResult::Saved,target};
    }

    const auto dot = file.name.lastIndexOf('.');
    const auto stem = dot>0 ? file.name.left(dot) : file.name;
    const auto ext = file.name.mid(stem.size());
    for (int i=1;i<10000;++i) {
        if (progress.interrupted()) return {TransferResult::Paused};
        const auto destination = folder.filePath(stem+" ("+QString::number(i)+")"+ext);
        if (!existingTarget(destination).path.isEmpty()) continue;
        if (part.rename(destination)) return {TransferResult::Saved,destination};
        if (existingTarget(destination).path.isEmpty()) return {TransferResult::Disk};
    }
    return {TransferResult::Disk};
}

bool fetchPreview(const Remote& source, QIODevice& output, qint64 first, qint64 end)
{
    TransferState preview;
    return !source.base.isEmpty() && first>=0 && first<=end && end<=source.file.bytes &&
           fetch(source,output,preview,first,end)==TransferResult::Saved;
}

} // namespace drop
