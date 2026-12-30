#include "downloads.h"
#include <riwo/crypto/sha256.h>
#include <riwo/system/filesystem_watcher.h>
#include "fileidentity.h"
#include <QDateTime>
#include <QRegularExpression>
#include <QCryptographicHash>
#include <thread>
#include <atomic>
#include <array>
#include <utility>
#include <QDesktopServices>
#include <QDir>
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QProcess>
#include <QSaveFile>
#include <QSettings>
#include <QSslConfiguration>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QNetworkReply>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>
#include <QWebSocket>
#include <QWebSocketServer>
#include <algorithm>

namespace drop {
// The GUI samples one snapshot per active file. Workers never queue per-block
// messages, and a resumed download gets a fresh cancellation flag and baseline.
struct TransferState {
    std::shared_ptr<const QSslConfiguration> receiverTls;
    std::atomic<qint64> initial{-1}, received{-1};
    std::atomic_bool checking{false}, cancelled{false};
    bool interrupted() const {
        return cancelled || QThread::currentThread()->isInterruptionRequested();
    }
};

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

enum class Result { Saved, Conflict, Paused, Cancelled, Network, Disk, Changed, Updated, Deleted, Corrupt, Locked };
struct Outcome {
    Result result = Result::Paused;
    QString path;
    DownloadConflict conflict;
};

// One event loop and connection pool per download, regardless of file size.
// Only the first range writes directly. Later ranges wait in bounded buffers
// until all previous bytes are on disk, so a .part is always a valid prefix.
Result fetch(const Remote& remote, QIODevice& part, TransferState& progress, qint64 start, qint64 end = -1)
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
        if (progress.interrupted()) return Result::Paused;
        QEventLoop loop;
        QTimer cancel;
        Result result = Result::Saved;
        qint64 next = start, total = start;
        int count = 0, pending = 0;
        auto drain = [&](Slice& slice) {
            auto reply = slice.reply;
            if (!slice.checked) {
                const bool range = bounded || slice.first!=0;
                const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (!status || status==408 || status==409 || status==429 || status>=500) return Result::Network;
                if (status==410) return Result::Deleted;
                if ((remote.file.versioned && (status==200 || status==206) && !reply->hasRawHeader("X-File-SHA256")) ||
                    status==412 || (reply->hasRawHeader("X-File-SHA256") &&
                    reply->rawHeader("X-File-SHA256")!=remote.file.sha.toLatin1())) return Result::Updated;
                const auto expected = "bytes "+QByteArray::number(slice.first)+"-"+
                    QByteArray::number(slice.end-1)+"/"+QByteArray::number(size);
                if (status!=(range ? 206 : 200) ||
                    (range && reply->rawHeader("Content-Range")!=expected) ||
                    reply->header(QNetworkRequest::ContentLengthHeader).toLongLong()!=slice.end-slice.first)
                    return Result::Changed;
                slice.checked = true;
            }
            while (reply->bytesAvailable()>0) {
                if (progress.interrupted()) return Result::Paused;
                qint64 n = std::min<qint64>(blockSize,reply->bytesAvailable());
                if (const auto& bandwidth = remote.network.download) {
                    const auto budget = bandwidth->reserve(n);
                    n = budget.bytes;
                    if (budget.wait.count()>0) std::this_thread::sleep_for(budget.wait);
                }
                const auto data = reply->read(n);
                if (data.isEmpty() || data.size()>slice.end-slice.first-slice.received) return Result::Network;
                if (&slice==&slices.front()) {
                    if (part.write(data)!=data.size()) return Result::Disk;
                } else slice.data.append(data);
                slice.received += data.size();
                total += data.size();
                progress.received = total;
            }
            return Result::Saved;
        };
        auto consume = [&](Slice& slice, bool finished) {
            if (result!=Result::Saved) return;
            result = drain(slice);
            if (finished && result==Result::Saved) {
                if (slice.reply->error()!=QNetworkReply::NoError || slice.received!=slice.end-slice.first)
                    result = Result::Network;
                --pending;
            }
            if (!pending || result!=Result::Saved) loop.quit();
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
        if (pending && result==Result::Saved) loop.exec();
        if (progress.interrupted()) result = Result::Paused;
        // Commit every contiguous byte even if pause arrived just before
        // the last reply. Never skip a gap to write a later completed range.
        for (int i=0; i<count; ++i) {
            auto& slice = slices[i];
            if (i && part.write(slice.data)!=slice.data.size()) return Result::Disk;
            if (slice.received!=slice.end-slice.first) break;
        }
        progress.received = part.pos();
        if (result!=Result::Saved) return result;
        for (int i=0; i<count; ++i) delete slices[i].reply;
        start = next;
    }
    return Result::Saved;
}

// Browsers cannot listen for incoming TCP connections. For another desktop's
// browser, invite it to connect back to this download only. HTTPS sources
// require the receiver's HTTPS identity, even on a trusted LAN.
Result directBrowser(const Remote& remote,QFile& part,TransferState& progress)
{
    const bool secure = remote.base.scheme()=="https";
    if (secure && !progress.receiverTls) return Result::Network;
    QWebSocketServer server("Riwo Drop",secure ? QWebSocketServer::SecureMode : QWebSocketServer::NonSecureMode);
    if (secure) server.setSslConfiguration(*progress.receiverTls);
    server.setProxy(QNetworkProxy::NoProxy);
    if (!server.listen(QHostAddress::AnyIPv4,0)) return Result::Network;
    const auto nonce = QUuid::createUuid().toString(QUuid::Id128);
    QNetworkAccessManager manager;
    configureProxy(manager,remote.network);
    auto req = request(remote.base,"/connect/"+remote.file.id);
    req.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
    const QJsonObject offer{{"nonce",nonce},{"port",int(server.serverPort())},{"secure",secure},
                            {"node",Remote::accessNode()},{"start",part.pos()},{"sha256",remote.file.sha}};
    QEventLoop loop;
    QTimer timeout,cancel;
    Result result = Result::Network;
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
            if (part.write(data)!=data.size()) { result = Result::Disk; loop.quit(); return; }
            progress.received = part.pos();
            if (part.pos()==remote.file.bytes) {
                result = Result::Saved;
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
    return progress.interrupted() ? Result::Paused : result;
}

Result transfer(const Remote& remote, QFile& part, TransferState& progress)
{
    if (remote.file.onDemand && remote.base.path().startsWith("/lan/") &&
        (remote.base.scheme()=="http" || remote.base.scheme()=="https") &&
        (remote.network.proxy=="system" || remote.network.proxy=="direct")) {
        const auto result = directBrowser(remote,part,progress);
        if (result!=Result::Network) return result;
        // Fall back from the first unreceived byte, including mid-stream disconnects.
    }
    return fetch(remote,part,progress,part.pos());
}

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

Outcome download(const Remote& remote, const QDir& folder, bool number,
                 const DownloadConflict& overwrite, const QVariantMap& saved, TransferState& progress)
{
    const auto& file = remote.file;
    const auto target = folder.filePath(file.name);
    // Compare the current target on the worker, including while the watcher is
    // debouncing an edit. A batch overwrite must never replace a modified copy.
    const auto existing = existingTarget(target);
    if (!existing.path.isEmpty() && !saved.isEmpty() && (!saved["localState"].toString().isEmpty() ||
        existing.identity!=saved["identity"].toString() || existing.modified!=saved["modified"].toLongLong() ||
        existing.bytes!=saved["bytes"].toLongLong())) number = true;
    if (!number) {
        // Never let a shared filename replace a partial or its lock.
        if (file.name.startsWith(".riwo-",Qt::CaseInsensitive) &&
            (file.name.endsWith(".part",Qt::CaseInsensitive) || file.name.endsWith(".part.lock",Qt::CaseInsensitive)))
            return {Result::Conflict,{},{target}};
        if (!existing.path.isEmpty() && existing!=overwrite) return {Result::Conflict,{},existing};
    }
    // The content hash survives token rotation and app restarts.
    // No secret URL or remote path is persisted.
    const auto path = folder.filePath(".riwo-"+file.sha+".part");
    QLockFile lock(path+".lock");
    lock.setStaleLockTime(0);
    if (!lock.tryLock()) return {Result::Locked};
    QFile part(path);
    const QFileInfo info(path);
    if (info.isSymLink() || (info.exists() && !info.isFile()) ||
        !part.open(QIODevice::ReadWrite|(info.exists() ? QIODevice::ExistingOnly : QIODevice::NewOnly)))
        return {Result::Disk};
    const auto start = part.size();
    if (start<0 || !part.seek(start)) return {Result::Disk};
    if (start>file.bytes) {
        // Keep a damaged or unexpectedly large partial separate from a new retry.
        part.close();
        return {part.rename(path+".invalid") ? Result::Corrupt : Result::Disk};
    }
    progress.initial = start;
    progress.received = start;
    const auto result = start==file.bytes ? Result::Saved : transfer(remote,part,progress);
    if (!part.flush()) return {Result::Disk};
    if (result!=Result::Saved) return {result};
    progress.received = file.bytes;
    progress.checking = true;
    if (!part.seek(0)) return {Result::Disk};
    riwo::crypto::sha256 digest;
    QByteArray block(blockSize,Qt::Uninitialized);
    for (;;) {
        if (progress.interrupted()) return {Result::Paused};
        const auto n = part.read(block.data(),block.size());
        if (n<0) return {Result::Disk};
        if (!n) break;
        digest.append(block.constData(),size_t(n));
    }
    part.close();
    if (QString::fromStdString(digest.finalize().hex(false))!=file.sha) {
        if (!part.remove()) return {Result::Disk};
        return {Result::Corrupt};
    }

    if (progress.interrupted()) return {Result::Paused};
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
    if (progress.interrupted()) return {Result::Paused};
    const int status = head->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status==410) return {Result::Deleted};
    if (status==200 && remote.file.versioned && (!head->hasRawHeader("X-File-SHA256") ||
        head->header(QNetworkRequest::ContentLengthHeader).toLongLong()!=file.bytes)) return {Result::Updated};
    if (status==409) return {Result::Network};
    if (status==412 || (head->hasRawHeader("X-File-SHA256") &&
        head->rawHeader("X-File-SHA256")!=file.sha.toLatin1())) return {Result::Updated};
    if (status==404 || status==403) return {Result::Changed};
    if (head->error()!=QNetworkReply::NoError || status!=200) return {Result::Network};

    // Check again after verification. A late collision keeps the verified partial
    // for the next run without consuming a transfer slot while the dialog is open.
    if (progress.interrupted()) return {Result::Paused};
    if (!number) {
        const auto existing = existingTarget(target);
        if (existing.path.isEmpty()) {
            if (part.rename(target)) return {Result::Saved,target};
            const auto late = existingTarget(target);
            if (late.path.isEmpty()) return {Result::Disk};
            return {Result::Conflict,{},late};
        }
        if (existing!=overwrite || existing.bytes<0) return {Result::Conflict,{},existing};
        // Replace in the same directory without deleting the original first.
        std::error_code error;
        std::filesystem::rename(part.filesystemFileName(),QFileInfo(target).filesystemFilePath(),error);
        if (error) return {Result::Disk};
        return {Result::Saved,target};
    }

    const auto dot = file.name.lastIndexOf('.');
    const auto stem = dot>0 ? file.name.left(dot) : file.name;
    const auto ext = file.name.mid(stem.size());
    for (int i=1;i<10000;++i) {
        if (progress.interrupted()) return {Result::Paused};
        const auto destination = folder.filePath(stem+" ("+QString::number(i)+")"+ext);
        if (!existingTarget(destination).path.isEmpty()) continue;
        if (part.rename(destination)) return {Result::Saved,destination};
        if (existingTarget(destination).path.isEmpty()) return {Result::Disk};
    }
    return {Result::Disk};
}

bool validFolder(const QUrl& url)
{
    const QFileInfo info(url.toLocalFile());
    return url.isLocalFile() && info.isAbsolute() && info.isDir();
}

QUrl systemFolder()
{
    const auto path = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    return QUrl::fromLocalFile(QFileInfo(path).isDir() ? path : QDir::homePath());
}
} // namespace

bool fetchPreview(const Remote& source, QIODevice& output, qint64 first, qint64 end)
{
    TransferState preview;
    return !source.base.isEmpty() && first>=0 && first<=end && end<=source.file.bytes &&
           fetch(source,output,preview,first,end)==Result::Saved;
}

bool reveal(const QString& path)
{
    const QFileInfo info(path);
    if (!info.isAbsolute() || !info.isFile()) return false;
#ifdef Q_OS_WIN
    return QProcess::startDetached("explorer.exe",{"/select,",QDir::toNativeSeparators(path)});
#else
    return QDesktopServices::openUrl(QUrl::fromLocalFile(info.absolutePath()));
#endif
}

namespace {
std::filesystem::path watchPath(const QString& path)
{
    // Riwo reports normalized absolute paths, including for restored records.
    return QFileInfo(path).filesystemFilePath().lexically_normal();
}

bool missingDownload(const std::filesystem::path& path)
{
    std::error_code error;
    const auto status = std::filesystem::status(path,error);
    // Access errors don't prove a download was deleted.
    if (status.type()==std::filesystem::file_type::not_found) {
        // An unmounted volume or unreachable share is not evidence that the
        // user deleted this file. Retry when the containing folder returns.
        return std::filesystem::is_directory(path.parent_path(),error) && !error;
    }
    return !error && !std::filesystem::is_regular_file(status);
}
} // namespace

// Keep registration, notification batching and file checks on the Riwo context.
struct Downloads::Monitor {
    using Watcher = riwo::system::filesystem_watcher;
    Downloads& ui;
    riwo::io_context_t io;
    Watcher watcher = Watcher::open(io).value();
    WatchPaths wanted, tracked, pending;
    riwo::work_canceller_t retryAdd, retryWait, flush;
    bool stopping = false;
    std::thread thread;

    explicit Monitor(Downloads& owner) : ui(owner)
    {
        wait();
        thread = std::thread([this] { io.run(); });
    }

    ~Monitor()
    {
        riwo::post(io,[this] {
            stopping = true;
            if (retryAdd) retryAdd();
            if (retryWait) retryWait();
            if (flush) flush();
            watcher.cancel();
        });
        thread.join();
    }

    void changed(const Watcher::path_t& path)
    {
        if (!wanted.contains(path)) return;
        pending.insert(path);
        if (flush) return;
        flush = riwo::post(io,std::chrono::milliseconds(320),[this] {
            flush = {};
            auto paths = std::exchange(pending,{});
            std::erase_if(paths,[this](const auto& path) {
                return !wanted.contains(path);
            });
            if (paths.empty()) return;
            QMetaObject::invokeMethod(&ui,[target=&ui,paths=std::move(paths)] {
                target->checkDownloads(paths);
            },Qt::QueuedConnection);
        });
    }

    void update(WatchPaths paths)
    {
        riwo::post(io,[this,paths=std::move(paths)]() mutable {
            wanted = std::move(paths);
            sync();
        });
    }

    void sync()
    {
        if (retryAdd) {
            retryAdd();
            retryAdd = {};
        }
        std::erase_if(tracked,[this](const auto& path) {
            if (wanted.contains(path)) return false;
            (void)watcher.remove(path);
            return true;
        });
        for (const auto& path : wanted) {
            if (tracked.contains(path)) continue;
            if (watcher.add_file(path)) tracked.insert(path);
            // The file can disappear before registration takes its baseline.
            changed(path);
        }
        // A failed registration cannot itself wake a wait on other files.
        if (tracked!=wanted)
            retryAdd = riwo::post(io,std::chrono::seconds(2),[this] { sync(); });
    }

    void wait()
    {
        watcher.wait([this](riwo::error_code error, Watcher::changes_t changes) {
            if (stopping) return;
            if (error) {
                // Keep transient filesystem errors from causing a busy loop.
                retryWait = riwo::post(io,std::chrono::seconds(1),[this] { wait(); });
                return;
            }
            for (const auto& change : changes) {
                changed(change.path);
                if (!change.old_path.empty()) changed(change.old_path);
            }
            wait();
        });
    }
};

Downloads::Downloads()
{
    // Publish one progress update for all concurrent transfers per tick.
    progressTimer.setInterval(100);
    connect(&progressTimer,&QTimer::timeout,this,&Downloads::updateProgress);
    workers.setMaxThreadCount(transferLimit());
    copies.setMaxThreadCount(1);
    checksPool.setMaxThreadCount(1);
    directory = fallback = systemFolder();
    QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    const auto stored = QJsonDocument::fromJson(prefs.value("download/records").toByteArray()).array();
    for (const auto& entry : stored) {
        auto record = entry.toObject().toVariantMap();
        const QFileInfo info(record.value("path").toString());
        if (!info.isAbsolute() || missingDownload(watchPath(info.absoluteFilePath()))) continue;
        if (info.size()!=record.value("bytes").toLongLong() ||
            info.lastModified().toMSecsSinceEpoch()!=record["modified"].toLongLong() ||
            fileIdentity(info.absoluteFilePath()).key()!=record["identity"].toString())
            record["localState"] = "checking";
        if (record.take("isNote").toBool()) {
            QFile input(info.absoluteFilePath());
            if (input.open(QIODevice::ReadOnly)) {
                const auto excerpt = noteExcerpt(input.read(noteLimit));
                record["note"] = excerpt;
                record["completeNote"] = excerpt.toUtf8().size()==info.size();
            }
        }
        if (!record.contains("textFile")) record["textFile"] = hasTextSuffix(info.fileName());
        if (!record.contains("imageFile")) record["imageFile"] = hasImageSuffix(info.fileName());
        if (!record.contains("videoType") && !record["textFile"].toBool() && !record["imageFile"].toBool())
            record["videoType"] = videoTypeForName(info.fileName());
        if (!record["textFile"].toBool() && !record["imageFile"].toBool() && record["videoType"].toString().isEmpty()) {
            if (!record.contains("audioType")) record["audioType"] = audioTypeForName(info.fileName());
            if (!record.contains("pdfFile")) record["pdfFile"] = info.suffix().toLower()=="pdf";
        }
        record["recordId"] = QString::number(++lastRecordId);
        records.append(record);
    }
    syncWatches();
    if (records.size()!=stored.size()) persist();
    cleanupPartials({});
}

Downloads::~Downloads()
{
    closing = true;
    monitor.reset();
    checksPool.clear();
    checksPool.waitForDone();
    copies.waitForDone();
    for (const auto& run : std::as_const(running)) run.state->cancelled = true;
    workers.waitForDone();
}

void Downloads::persist()
{
    QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    // Keep clipboard content out of the settings file.
    QJsonArray saved;
    for (const auto& entry : std::as_const(records)) {
        auto record = entry.toMap();
        if (!record.take("note").toString().isEmpty()) record["isNote"] = true;
        record.remove("completeNote");
        record.remove("recordId");
        record.remove("newVersion");
        record.remove("localState");
        saved.append(QJsonObject::fromVariantMap(record));
    }
    prefs.setValue("download/records",QJsonDocument(saved).toJson(QJsonDocument::Compact));
}

void Downloads::syncWatches()
{
    if (records.isEmpty()) {
        monitor.reset();
        return;
    }
    if (!monitor) monitor = std::make_unique<Monitor>(*this);
    WatchPaths paths;
    for (const auto& entry : std::as_const(records))
        paths.insert(watchPath(entry.toMap().value("path").toString()));
    monitor->update(std::move(paths));
}

void Downloads::checkDownloads(const WatchPaths& paths)
{
    // File events are hints. Only a confirmed absence removes a record. Hash on
    // a dedicated worker, and ignore results for replaced records or newer events.
    const auto removed = records.removeIf([&](const QVariant& entry) {
        auto record = entry.toMap();
        const auto path = record["path"].toString();
        if (!paths.contains(watchPath(path))) return false;
        const auto id = record["recordId"].toString();
        if (missingDownload(watchPath(path))) {
            checks.remove(id);
            return true;
        }
        const auto generation = checks[id] = ++lastCheck;
        checksPool.start([this,path,id,generation,record] {
            const auto before = existingTarget(path);
            QString state;
            if (before.bytes<0) state = "unavailable";
            else if (before.bytes!=record["bytes"].toLongLong()) state = "modified";
            else if (before.identity!=record["identity"].toString() ||
                     before.modified!=record["modified"].toLongLong() ||
                     !record["localState"].toString().isEmpty()) {
                QFile input(path);
                QCryptographicHash hash(QCryptographicHash::Sha256);
                if (!input.open(QIODevice::ReadOnly)) state = "unavailable";
                while (state.isEmpty() && !input.atEnd()) {
                    if (closing) return;
                    const auto block = input.read(blockSize);
                    if (block.isEmpty()) { state = "unavailable"; break; }
                    hash.addData(block);
                }
                if (state.isEmpty() && QString::fromLatin1(hash.result().toHex())!=record["sha"].toString())
                    state = "modified";
            }
            if (closing) return;
            const bool retry = existingTarget(path)!=before;
            QMetaObject::invokeMethod(this,[this,id,path,generation,before,state,retry] {
                if (checks.value(id)!=generation) return;
                checks.remove(id);
                for (auto& entry : records) {
                    auto current = entry.toMap();
                    if (current["recordId"]!=id) continue;
                    if (retry || state=="unavailable") {
                        QTimer::singleShot(retry ? 400 : 5000,this,[this,path] { checkDownloads({watchPath(path)}); });
                        if (retry) return;
                    }
                    const bool changed = current["localState"].toString()!=state;
                    current["localState"] = state;
                    if (state.isEmpty()) {
                        current["identity"] = before.identity;
                        current["modified"] = before.modified;
                    }
                    if (entry!=current) { entry = current; persist(); }
                    if (changed) Q_EMIT filesChanged();
                    return;
                }
            },Qt::QueuedConnection);
        });
        return false;
    });
    if (!removed) return;
    syncWatches();
    persist();
    Q_EMIT filesChanged();
}

QVariantMap Downloads::sourceState(const QString& key) const
{
    const auto identity = key.section('/',0,1);
    for (const auto& peer : available) {
        if (peer.identity()!=identity) continue;
        return {{"state",peer.key()==key ? "available" : "updated"},{"file",row(peer)}};
    }
    return {{"state",absent.value(identity,"revoked")}};
}

// Only expire a partial we observed being superseded. A resumed or replaced
// file has a different identity or timestamp and must survive the cleanup.
void Downloads::cleanupPartials(const QString& obsolete)
{
    QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    auto old = QJsonDocument::fromJson(prefs.value("download/obsolete").toByteArray()).object();
    const auto now = QDateTime::currentMSecsSinceEpoch();
    if (!obsolete.isEmpty()) {
        const auto f = existingTarget(obsolete);
        if (f.bytes>=0 && f.identity!=FileIdentity{}.key()) old.insert(obsolete,QJsonObject{{"identity",f.identity},{"modified",f.modified},{"at",now}});
    }
    static const QRegularExpression pattern(R"(^\.riwo-[0-9a-f]{64}\.part$)");
    for (const auto& path : old.keys()) {
        const auto row = old.value(path).toObject();
        if (now-row["at"].toInteger()<7LL*86400000) continue;
        if (!QDir::isAbsolutePath(path) || !pattern.match(QFileInfo(path).fileName()).hasMatch()) continue;
        QLockFile lock(path+".lock");
        lock.setStaleLockTime(0);
        if (!lock.tryLock()) continue;
        const auto f = existingTarget(path);
        if (f.bytes>=0 && f.identity==row["identity"].toString() && f.modified==row["modified"].toInteger() &&
            !QFile::remove(path)) continue;
        old.remove(path);
    }
    if (!old.isEmpty() || prefs.contains("download/obsolete"))
        prefs.setValue("download/obsolete",QJsonDocument(old).toJson(QJsonDocument::Compact));
}

void Downloads::reportChange(const Task& task,const QString& fallback)
{
    const auto info = sourceState(task.remote.key());
    auto status = info["state"].toString();
    if (status=="available" && !fallback.isEmpty()) status = fallback;
    const auto name = task.remote.file.name;
    if (status=="updated") {
        cleanupPartials(QDir(task.folder).filePath(".riwo-"+task.remote.file.sha+".part"));
        Q_EMIT updated(name,task.remote.key(),QUrl::fromLocalFile(task.folder));
        Q_EMIT failed(tr("下载已停止，文件已更新")+" · "+name);
    } else if (status=="expired") {
        Q_EMIT failed(tr("下载已停止，分享已到期")+" · "+name);
    } else if (status=="deleted" || status=="replaced") {
        Q_EMIT failed(tr("下载已停止，源文件已删除或替换")+" · "+name);
    } else Q_EMIT failed(tr("下载失败，分享已取消")+" · "+name);
}

void Downloads::setAvailable(QList<Remote> items, CatalogChange change,const QMap<QString,QString>& removed)
{
    if (items==available && std::all_of(removed.keyValueBegin(),removed.keyValueEnd(),
        [&](const auto& entry) { return absent.value(entry.first)==entry.second; })) return;
    const auto previous = std::exchange(available,std::move(items));
    for (const auto& old : previous) {
        const auto id = old.identity();
        absent[id] = change==CatalogChange::Offline ? "offline" : "revoked";
    }
    absent.insert(removed);
    for (const auto& item : std::as_const(available)) absent.remove(item.identity());
    while (absent.size()>4096) absent.erase(absent.begin());
    Q_EMIT sourcesChanged();
    QSet<QString> present;
    for (const auto& item : std::as_const(available)) present.insert(item.key());
    failures.intersect(present);
    for (int i=queue.size()-1;i>=0;--i) {
        auto& task = queue[i];
        const auto key = task.remote.key();
        const auto peer = std::ranges::find(available,key,&Remote::key);
        if (peer!=available.end()) {
            const bool moved = task.remote.base!=peer->base || task.remote.fingerprint!=peer->fingerprint;
            if (task.remote.file.name!=peer->file.name) {
                task.conflictId = 0;
                task.overwrite = {};
                task.number = false;
            }
            task.remote = *peer;
            if (task.offline || moved) task.retryAt = {};
            task.offline = false;
            if (!moved) continue;
        } else {
            // Unrelated manifests must not turn an offline peer into a revocation.
            const auto status = sourceState(key)["state"].toString();
            if (std::ranges::find(previous,key,&Remote::key)==previous.end() &&
                status!="updated" && !removed.contains(task.remote.identity())) continue;
            task.offline = status=="offline";
        }
        const bool recover = task.offline || peer!=available.end();
        if (auto it = running.find(key); it!=running.end()) {
            if (!recover && it->stop!=Stop::Cancelled) it->stop = Stop::Revoked;
            else if (it->stop==Stop::None) it->stop = Stop::Offline;
            it->state->cancelled = true;
        } else if (!recover) {
            reportChange(task);
            queue.removeAt(i);
        }
    }
    schedule();
}

Remote Downloads::previewSource(const QString& key, const QString& savedPath) const
{
    if (savedPath.isEmpty()) {
        auto it = std::ranges::find(available,key,&Remote::key);
        return it==available.end() ? Remote{} : *it;
    }
    // Resolve the exact saved copy even if the peer is no longer available.
    for (const auto& entry : records) {
        const auto row = entry.toMap();
        if (row["key"]==key && row["path"]==savedPath && row["localState"].toString().isEmpty()) {
            Item file;
            file.name = row["name"].toString();
            file.path = savedPath;
            file.sha = row["sha"].toString();
            file.bytes = row["bytes"].toLongLong();
            file.note = row["note"].toString();
            file.textFile = row["textFile"].toBool();
            file.imageFile = row["imageFile"].toBool();
            file.imageNote = row["imageNote"].toBool();
            file.videoType = row["videoType"].toString();
            file.audioType = row["audioType"].toString();
            file.pdfFile = row["pdfFile"].toBool();
            Remote source{file};
            if (row.contains("modified")) source.savedModified = row["modified"].toLongLong();
            return source;
        }
    }
    return {};
}

QVariantMap Downloads::row(const Remote& remote) const
{
    const auto& file = remote.file;
    const auto key = remote.key();
    QString path, recordId, localState;
    bool newer = false;
    for (const auto& entry : records) {
        const auto record = entry.toMap();
        if (record["key"]!=key && record["key"].toString().section('/',0,1)==remote.identity()) newer = true;
        if (record["key"]==key) {
            if (!record["localState"].toString().isEmpty()) {
                localState = record["localState"].toString();
                continue;
            }
            localState.clear();
            path = record["path"].toString();
            recordId = record["recordId"].toString();
            break;
        }
    }
    const auto task = std::ranges::find_if(queue,[&](const Task& t) { return t.remote.key()==key; });
    const bool pending = task!=queue.end();
    return {{"key",key},{"name",file.name},{"bytes",file.bytes},{"sha",file.sha},{"size",formatSize(file.bytes)},
        {"note",file.note},{"completeNote",file.completeNote()},{"imageNote",file.imageNote},
        {"textFile",file.textFile},{"imageFile",file.imageFile},
        {"videoType",file.videoType},{"audioType",file.audioType},{"pdfFile",file.pdfFile},
        {"newVersion",newer && path.isEmpty() && localState.isEmpty()},{"localState",localState},
        {"source",file.source},{"path",path},{"recordId",recordId},{"running",pending},{"failed",failures.contains(key)},
        {"waiting",pending && (task->offline || task->retryAt>Clock::now())},
        {"conflict",pending && task->conflictId!=0},{"position",pending ? task->position : 0},
        {"paused",pending && (task->paused || running.value(key).stop==Stop::Pause)},
        {"received",pending ? task->received : 0}};
}

QVariantList Downloads::files() const
{
    QVariantList result;
    for (const auto& remote : available) result.append(row(remote));
    return result;
}

QVariantList Downloads::active() const
{
    QVariantList result;
    for (const auto& task : queue) result.append(row(task.remote));
    return result;
}

void Downloads::updateProgress()
{
    const auto now = Clock::now();
    bool changed = false;
    for (auto& run : running) {
        const bool checking = run.state->checking;
        const auto received = run.state->received.load();
        if (received<0) continue;
        if (checking!=run.checking || received!=run.received) changed = true;
        run.checking = checking;
        run.received = received;
        if (checking || run.stop!=Stop::None) continue;
        if (run.sampledBytes<0) run.sampledBytes = run.state->initial;
        const auto elapsed = now-run.sampledAt;
        if (elapsed<std::chrono::milliseconds(450)) continue;
        // Keep sampling when no data arrives so a stalled connection shows zero.
        const auto bytes = std::max<qint64>(0,run.received-run.sampledBytes);
        const auto rate = qRound64(bytes/std::chrono::duration<double>(elapsed).count());
        if (rate!=run.bytesPerSecond) changed = true;
        run.bytesPerSecond = rate;
        run.sampledBytes = run.received;
        run.sampledAt = now;
    }
    if (changed) Q_EMIT progressChanged();
}

QVariantMap Downloads::progress() const
{
    QVariantMap transfers;
    qint64 totalRate = 0;
    bool downloading = false;
    for (auto it=running.cbegin(); it!=running.cend(); ++it) {
        const bool active = !it->checking && it->stop==Stop::None;
        if (active) {
            totalRate += it->bytesPerSecond;
            downloading = true;
        }
        transfers.insert(it.key(),QVariantMap{{"current",it->received},{"checking",it->checking},
            {"speed",active ? formatSize(it->bytesPerSecond)+"/s" : QString{}}});
    }
    // Retain the single-file summary for existing consumers.
    const auto first = std::ranges::find_if(queue,[&](const Task& t) { return running.contains(t.remote.key()); });
    const auto* task = first!=queue.end() ? &*first : (queue.isEmpty() ? nullptr : &queue.first());
    const auto key = task ? task->remote.key() : QString{};
    const auto total = task ? task->remote.file.bytes : 0;
    const auto current = first!=queue.end() ? running.value(key).received : task ? task->received : 0;
    const bool waiting = running.isEmpty() && std::ranges::any_of(queue,[](const Task& t) { return !t.paused; });
    return {{"busy",!running.isEmpty()},{"waiting",waiting},{"paused",task && task->paused},
            {"transfers",transfers},{"count",running.size()},{"key",key},
            {"totalSpeed",downloading ? formatSize(totalRate)+"/s" : QString{}},
            {"checking",first!=queue.end() && running.value(key).checking},
            {"ratio",total ? double(current)/total : 0.0},{"current",current},
            {"amount",formatSize(current)+" / "+formatSize(total)}};
}

QUrl Downloads::defaultFolder() const { return validFolder(fallback) ? fallback : systemFolder(); }
QUrl Downloads::folder() const { return validFolder(directory) ? directory : defaultFolder(); }
QString Downloads::defaultPath() const { return QDir::toNativeSeparators(defaultFolder().toLocalFile()); }

void Downloads::setDefaultFolder(const QUrl& url)
{
    if (!validFolder(url)) return;
    if (fallback!=url) {
        fallback = url;
        Q_EMIT defaultFolderChanged();
    }
    chooseFolder(url);
}

void Downloads::chooseFolder(const QUrl& url)
{
    if (directory==url || !validFolder(url)) return;
    directory = url;
    Q_EMIT folderChanged();
}

void Downloads::show(const QString& path)
{
    if (reveal(path)) return;
    if (missingDownload(watchPath(path))) forget(path);
    Q_EMIT failed(tr("无法打开文件位置"));
}

void Downloads::saveAs(const QString& path, const QUrl& destination)
{
    const auto target = destination.toLocalFile();
    const auto copy = qMakePair(pathKey(path),pathKey(target));
    if (pendingCopies.contains(copy)) return;
    const bool recorded = std::ranges::any_of(records,[&](const QVariant& record) {
        return record.toMap().value("path")==path;
    });
    if (!recorded || !QFileInfo(path).isFile() || !QFileInfo(target).isAbsolute()) {
        Q_EMIT failed(tr("无法保存，请检查磁盘空间和目录权限"));
        return;
    }
    if (QFileInfo(path)==QFileInfo(target)) return;
    pendingCopies.insert(copy);
    copies.start([this,path,target,copy] {
        const bool ok = copyFile(path,target);
        QMetaObject::invokeMethod(this,[this,target,ok,copy] {
            pendingCopies.remove(copy);
            if (!ok) {
                Q_EMIT failed(tr("无法保存，请检查磁盘空间和目录权限"));
                return;
            }
            Q_EMIT copied(target);
        },Qt::QueuedConnection);
    });
}

void Downloads::forget(const QString& path)
{
    for (const auto& item : std::as_const(records)) {
        const auto record = item.toMap();
        if (record["path"]==path) return forgetMany({record["recordId"].toString()});
    }
}

void Downloads::remove(const QString& path)
{
    for (const auto& item : std::as_const(records)) {
        const auto record = item.toMap();
        if (record["path"]==path) return removeMany({record["recordId"].toString()});
    }
}

void Downloads::forgetMany(const QStringList& recordIds)
{
    eraseRecords(recordIds,false);
}

void Downloads::removeMany(const QStringList& recordIds)
{
    eraseRecords(recordIds,true);
}

void Downloads::eraseRecords(const QStringList& recordIds, bool trash)
{
    // A new download can reuse a path while the confirmation dialog is open.
    const QSet<QString> ids(recordIds.cbegin(),recordIds.cend());
    bool skipped = false;
    const auto removed = records.removeIf([&](const QVariant& item) {
        const auto record = item.toMap();
        if (!ids.contains(record["recordId"].toString())) return false;
        if (!trash) return true;
        const auto path = record["path"].toString();
        const QFileInfo file(path);
        if (missingDownload(watchPath(path))) return true;
        if (!record["localState"].toString().isEmpty() ||
            fileIdentity(path).key()!=record["identity"].toString()) { skipped = true; return false; }
        if (file.isFile() && !file.isSymLink() && file.size()==record["bytes"].toLongLong() &&
            file.lastModified().toMSecsSinceEpoch()==record["modified"].toLongLong() && QFile::moveToTrash(path))
            return true;
        skipped = true;
        return false;
    });
    if (removed) {
        syncWatches();
        persist();
        Q_EMIT filesChanged();
    }
    if (skipped) Q_EMIT failed(tr("文件已更改或无法移入回收站"));
}

void Downloads::start(const QString& key, const QUrl& target)
{
    const auto it = std::ranges::find(available,key,&Remote::key);
    if (it==available.end()) { Q_EMIT failed(tr("下载失败，分享已取消")); return; }
    if (std::ranges::any_of(queue,[&](const Task& t) { return t.remote.key()==key; })) return;
    const auto dir = target.isEmpty() ? defaultFolder() : target;
    if (!validFolder(dir)) {
        Q_EMIT failed(tr("无法保存，请检查磁盘空间和目录权限"));
        return;
    }
    if (!target.isEmpty()) chooseFolder(target);
    failures.remove(key);
    queue.append({*it,dir.toLocalFile()});
    schedule();
}

void Downloads::setMaxTransfers(int count)
{
    if (count<1 || count>transferLimit() || count==capacity) return;
    capacity = count;
    // Return the newest active tasks to their original queue positions. Their
    // slots stay occupied until the workers have flushed and released the files.
    int keep = capacity;
    for (const auto& task : std::as_const(queue)) {
        auto it = running.find(task.remote.key());
        if (it==running.end() || it->stop!=Stop::None) continue;
        if (keep>0) { --keep; continue; }
        it->stop = Stop::Requeue;
        it->state->cancelled = true;
    }
    Q_EMIT maxTransfersChanged();
    schedule();
}

void Downloads::startAll()
{
    QStringList keys;
    for (const auto& remote : std::as_const(available)) keys.append(remote.key());
    startMany(keys,{},true);
}

void Downloads::startMany(const QStringList& keys, const QUrl& target, bool all)
{
    if (keys.isEmpty()) return;
    const auto dir = target.isEmpty() ? defaultFolder() : target;
    if (!validFolder(dir)) {
        Q_EMIT failed(tr("无法保存，请检查磁盘空间和目录权限"));
        return;
    }
    if (!target.isEmpty()) chooseFolder(target);
    QSet<QString> pending(keys.cbegin(),keys.cend());
    for (const auto& task : std::as_const(queue)) pending.remove(task.remote.key());
    // Only an explicit selection can request another copy of a saved note.
    for (const auto& entry : std::as_const(records)) {
        const auto record = entry.toMap();
        if (record["localState"].toString().isEmpty() && (all || (record["note"].toString().isEmpty() && !record["imageNote"].toBool())))
            pending.remove(record["key"].toString());
    }
    const auto first = queue.size();
    for (const auto& remote : std::as_const(available)) {
        const auto key = remote.key();
        if (!pending.remove(key)) continue;
        failures.remove(key);
        queue.append({remote,dir.toLocalFile()});
    }
    if (queue.size()==first) return;
    if (queue.size()-first>1) {
        ++lastBatchId;
        for (auto i=first;i<queue.size();++i) queue[i].batchId = lastBatchId;
    }
    schedule();
}

QVariantMap Downloads::conflict() const
{
    const Task* next = nullptr;
    for (const auto& task : queue) {
        if (task.conflictId && (!next || task.conflictId<next->conflictId)) next = &task;
    }
    if (!next) return {};
    return {{"id",QString::number(next->conflictId)},{"path",QDir::toNativeSeparators(next->overwrite.path)},
            {"source",next->remote.file.source},{"size",formatSize(next->remote.file.bytes)},
            {"batch",next->batchId!=0},{"canOverwrite",next->overwrite.bytes>=0}};
}

void Downloads::resolveConflict(const QString& id, const QString& choice, bool applyToBatch)
{
    const auto token = id.toULongLong();
    if (!token) return;
    auto task = std::ranges::find(queue,token,&Task::conflictId);
    if (task==queue.end()) return;
    const auto action = choice=="overwrite" ? OnConflict::Overwrite :
                        choice=="number" ? OnConflict::Number : OnConflict::Cancel;
    if (action==OnConflict::Overwrite && task->overwrite.bytes<0) return;
    task->policy = action;
    if (applyToBatch && task->batchId) {
        for (auto& other : queue)
            if (other.batchId==task->batchId && (other.conflictId || other.overwrite.path.isEmpty()))
                other.policy = action;
    }
    schedule();
}

void Downloads::togglePause(const QString& key)
{
    auto task = std::ranges::find_if(queue,[&](const Task& t) { return t.remote.key()==key; });
    if (task!=queue.end()) pauseMany({key},!task->paused && running.value(key).stop!=Stop::Pause);
}

void Downloads::pauseMany(const QStringList& keys, bool paused)
{
    const QSet<QString> chosen(keys.cbegin(),keys.cend());
    bool changed = false;
    for (auto& task : queue) {
        const auto key = task.remote.key();
        if (!chosen.contains(key)) continue;
        if (auto it = running.find(key); it!=running.end()) {
            if (it->stop==Stop::Cancelled || it->stop==Stop::Revoked) continue;
            // Resume may arrive before flush/close completes. Keep the slot
            // reserved and relaunch only after the old worker releases its lock.
            if (paused && it->stop!=Stop::Pause) {
                it->stop = Stop::Pause;
                it->state->cancelled = true;
                changed = true;
            } else if (!paused && it->stop==Stop::Pause) {
                it->stop = Stop::Requeue;
                changed = true;
            }
        } else if (task.paused!=paused) {
            task.paused = paused;
            task.retryAt = {};
            changed = true;
        }
    }
    if (changed) schedule();
}

void Downloads::cancel(const QString& key)
{
    cancelMany({key});
}

void Downloads::cancelMany(const QStringList& keys)
{
    const QSet<QString> chosen(keys.cbegin(),keys.cend());
    // Update every queued task before releasing any slots to the scheduler.
    bool changed = false;
    const auto removed = queue.removeIf([&](const Task& task) {
        const auto key = task.remote.key();
        if (!chosen.contains(key)) return false;
        auto it = running.find(key);
        if (it==running.end()) return true;
        if (it->stop==Stop::Cancelled) return false;
        it->stop = Stop::Cancelled;
        it->state->cancelled = true;
        changed = true;
        return false;
    });
    if (changed || removed) schedule();
}

void Downloads::schedule()
{
    // A batch choice only affects actual conflicts, including ones found later.
    queue.removeIf([](const Task& task) { return task.conflictId && task.policy==OnConflict::Cancel; });
    // FIFO among eligible tasks. A paused/offline job keeps its place but
    // never blocks later work. A partial is shared by content and destination.
    int position = 0;
    // Reserve the name while its prompt is open. A second download to the
    // same path must see the result of the first decision, not a stale file.
    QSet<QString> destinations;
    for (const auto& run : std::as_const(running)) destinations.insert(run.target);
    const auto now = Clock::now();
    for (auto& task : queue) {
        task.position = 0;
        if (task.conflictId && task.policy!=OnConflict::Ask) {
            task.number = task.policy==OnConflict::Number;
            // Directories and links still need a choice, even in an overwrite batch.
            if (task.number || task.overwrite.bytes>=0) task.conflictId = 0;
            task.policy = OnConflict::Ask;
        }
        if (running.contains(task.remote.key()) || task.paused || task.offline || task.retryAt>now) continue;
        const auto target = pathKey(QDir(task.folder).filePath(task.remote.file.name));
        const bool occupied = destinations.contains(target) || std::ranges::any_of(running,[&](const Run& run) {
            return run.sha==task.remote.file.sha && QDir(run.folder)==QDir(task.folder);
        });
        if (task.conflictId) destinations.insert(target);
        else if (running.size()>=capacity || occupied) task.position = ++position;
        else {
            destinations.insert(target);
            launch(task,target);
        }
    }
    if (running.isEmpty()) progressTimer.stop();
    else if (!progressTimer.isActive()) progressTimer.start();
    Q_EMIT progressChanged();
    Q_EMIT filesChanged();
}

void Downloads::launch(const Task& task, const QString& target)
{
    const auto key = task.remote.key();
    auto outcome = std::make_shared<Outcome>();
    auto state = std::make_shared<TransferState>();
    if (task.remote.file.onDemand) state->receiverTls = receiverTls;
    Run run{state,task.folder,task.remote.file.sha,target,task.received};
    run.sampledAt = Clock::now();
    running.insert(key,run);
    auto finish = [this,key,outcome] {
        const auto run = running.take(key);
        auto task = std::ranges::find_if(queue,[&](const Task& t) { return t.remote.key()==key; });
        Q_ASSERT(task!=queue.end());
        const auto received = run.state->received.load();
        if (received>=0) task->received = received;
        QString reason, savedName;
        if (outcome->result!=Result::Saved) {
            switch (run.stop) {
            case Stop::None: break;
            case Stop::Cancelled: outcome->result = Result::Cancelled; break;
            case Stop::Revoked: outcome->result = Result::Changed; break;
            case Stop::Offline: outcome->result = Result::Network; break;
            case Stop::Pause: outcome->result = Result::Paused; break;
            case Stop::Requeue: schedule(); return;
            }
        }
        switch (outcome->result) {
        case Result::Saved: {
            const QFileInfo file(outcome->path);
            if (!file.isFile()) break;
            auto record = row(task->remote);
            record["path"] = outcome->path;
            record["modified"] = file.lastModified().toMSecsSinceEpoch();
            record["identity"] = fileIdentity(outcome->path).key();
            record.remove("localState");
            record.remove("newVersion");
            record["running"] = false;
            record["name"] = file.fileName();
            const auto savedPath = pathKey(outcome->path);
            records.removeIf([&](const QVariant& entry) {
                return pathKey(entry.toMap().value("path").toString())==savedPath;
            });
            record["recordId"] = QString::number(++lastRecordId);
            records.prepend(record);
            syncWatches();
            persist();
            savedName = file.fileName();
            break;
        }
        case Result::Conflict:
            task->overwrite = outcome->conflict;
            task->conflictId = ++lastConflictId;
            schedule();
            return;
        case Result::Cancelled: break;
        case Result::Paused:
            task->paused = true;
            schedule();
            return;
        case Result::Network:
            if (!task->offline && run.stop!=Stop::Offline) {
                const auto delay = std::chrono::seconds(1 << std::min(task->retries++,5));
                task->retryAt = Clock::now()+delay;
                QTimer::singleShot(delay,Qt::PreciseTimer,this,&Downloads::schedule);
            }
            schedule();
            return;
        case Result::Disk: reason = tr("无法保存，请检查磁盘空间和目录权限"); break;
        case Result::Updated:
        case Result::Deleted:
        case Result::Changed:
            reportChange(*task,outcome->result==Result::Updated ? "updated" :
                               outcome->result==Result::Deleted ? "deleted" : "");
            if (std::ranges::find(available,key,&Remote::key)!=available.end()) failures.insert(key);
            break;
        case Result::Corrupt: reason = tr("校验失败，请重新下载"); break;
        case Result::Locked: reason = tr("另一个窗口正在下载该文件"); break;
        }
        const auto name = task->remote.file.name;
        queue.erase(task);
        if (!reason.isEmpty() && std::ranges::find(available,key,&Remote::key)!=available.end())
            failures.insert(key);
        schedule();
        if (!savedName.isEmpty()) Q_EMIT saved(savedName);
        if (!reason.isEmpty()) Q_EMIT failed(reason+" · "+name);
    };
    QVariantMap saved;
    for (const auto& entry : std::as_const(records)) {
        const auto record = entry.toMap();
        if (pathKey(record["path"].toString())==target) { saved = record; break; }
    }
    workers.start([this,task,state,outcome,finish,saved] {
        try {
            *outcome = download(task.remote,QDir(task.folder),task.number,task.overwrite,saved,*state);
        } catch (const std::exception&) {
            outcome->result = Result::Disk;
        }
        QMetaObject::invokeMethod(this,finish,Qt::QueuedConnection);
    });
}
} // namespace drop
