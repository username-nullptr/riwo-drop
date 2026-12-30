#include "downloadhistory.h"
#include "files/fileidentity.h"
#include "transferengine.h"
#include <riwo/system/filesystem_watcher.h>
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonDocument>
#include <QSet>
#include <QSettings>
#include <QTimer>
#include <algorithm>
#include <thread>
#include <utility>

namespace drop {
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
struct DownloadHistory::Monitor {
    using Watcher = riwo::system::filesystem_watcher;
    DownloadHistory& ui;
    riwo::io_context_t io;
    // A native notification can be lost during registration or replacement.
    // Allow the fallback scan and the 320 ms batch to finish within a second.
    Watcher watcher = Watcher::open(io,std::chrono::milliseconds(600)).value();
    WatchPaths wanted, tracked, pending;
    riwo::work_canceller_t retryAdd, retryWait, flush;
    static constexpr auto initialRetry = std::chrono::milliseconds(80);
    std::chrono::milliseconds retryDelay = initialRetry;
    bool stopping = false;
    std::thread thread;

    explicit Monitor(DownloadHistory& owner) : ui(owner)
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
                // Windows can briefly deny metadata access during a batch delete.
                // Retry the snapshot promptly, backing off for persistent errors.
                // Only checkDownloads may remove a confirmed missing file.
                retryWait = riwo::post(io,retryDelay,[this] { wait(); });
                retryDelay = std::min(retryDelay*2,std::chrono::milliseconds(1000));
                return;
            }
            retryDelay = initialRetry;
            for (const auto& change : changes) {
                changed(change.path);
                if (!change.old_path.empty()) changed(change.old_path);
            }
            wait();
        });
    }
};

bool DownloadHistory::missing(const QString& path)
{
    return missingDownload(watchPath(path));
}

DownloadHistory::DownloadHistory()
{
    checksPool.setMaxThreadCount(1);
    QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    const auto stored = QJsonDocument::fromJson(prefs.value("download/records").toByteArray()).array();
    for (const auto& entry : stored) {
        const auto data = entry.toObject();
        const QFileInfo info(data["path"].toString());
        if (!info.isAbsolute() || missing(info.absoluteFilePath())) continue;
        auto record = DownloadRecord::restore(data);
        record.recordId = QString::number(++lastRecordId);
        records.append(record);
    }
    syncWatches();
    if (records.size()!=stored.size()) persist();
}

DownloadHistory::~DownloadHistory()
{
    closing = true;
    monitor.reset();
    checksPool.clear();
    checksPool.waitForDone();
}

void DownloadHistory::add(const Remote& remote, const QString& path)
{
    auto record = DownloadRecord::saved(remote,path);
    const auto savedPath = pathKey(path);
    records.removeIf([&](const DownloadRecord& entry) {
        return pathKey(entry.file.path)==savedPath;
    });
    record.recordId = QString::number(++lastRecordId);
    records.prepend(record);
    syncWatches();
    persist();
}

bool DownloadHistory::erase(const QStringList& recordIds, bool trash)
{
    // A new download can reuse a path while the confirmation dialog is open.
    const QSet<QString> ids(recordIds.cbegin(),recordIds.cend());
    bool skipped = false;
    const auto removed = records.removeIf([&](const DownloadRecord& record) {
        if (!ids.contains(record.recordId)) return false;
        if (!trash) return true;
        const auto path = record.file.path;
        const QFileInfo file(path);
        if (missing(path)) return true;
        if (!record.localState.isEmpty() ||
            fileIdentity(path).key()!=record.identity) { skipped = true; return false; }
        if (file.isFile() && !file.isSymLink() && file.size()==record.file.bytes &&
            file.lastModified().toMSecsSinceEpoch()==record.modified && QFile::moveToTrash(path))
            return true;
        skipped = true;
        return false;
    });
    if (removed) {
        syncWatches();
        persist();
        Q_EMIT changed();
    }
    return !skipped;
}

void DownloadHistory::persist()
{
    QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    QJsonArray saved;
    for (const auto& record : std::as_const(records)) saved.append(record.settings());
    prefs.setValue("download/records",QJsonDocument(saved).toJson(QJsonDocument::Compact));
}

void DownloadHistory::syncWatches()
{
    if (records.isEmpty()) {
        monitor.reset();
        return;
    }
    if (!monitor) monitor = std::make_unique<Monitor>(*this);
    WatchPaths paths;
    for (const auto& entry : std::as_const(records))
        paths.insert(watchPath(entry.file.path));
    monitor->update(std::move(paths));
}

void DownloadHistory::checkDownloads(const WatchPaths& paths)
{
    // File events are hints. Only a confirmed absence removes a record. Hash on
    // a dedicated worker, and ignore results for replaced records or newer events.
    const auto removed = records.removeIf([&](const DownloadRecord& record) {
        const auto path = record.file.path;
        if (!paths.contains(watchPath(path))) return false;
        const auto id = record.recordId;
        if (missing(path)) {
            checks.remove(id);
            return true;
        }
        const auto generation = checks[id] = ++lastCheck;
        checksPool.start([this,path,id,generation,record] {
            const auto before = existingTarget(path);
            QString state;
            if (before.bytes<0) state = "unavailable";
            else if (before.bytes!=record.file.bytes) state = "modified";
            else if (before.identity!=record.identity ||
                     before.modified!=record.modified ||
                     !record.localState.isEmpty()) {
                QFile input(path);
                QCryptographicHash hash(QCryptographicHash::Sha256);
                if (!input.open(QIODevice::ReadOnly)) state = "unavailable";
                while (state.isEmpty() && !input.atEnd()) {
                    if (closing) return;
                    const auto block = input.read(128*1024);
                    if (block.isEmpty()) { state = "unavailable"; break; }
                    hash.addData(block);
                }
                if (state.isEmpty() && QString::fromLatin1(hash.result().toHex())!=record.file.sha)
                    state = "modified";
            }
            if (closing) return;
            const bool retry = existingTarget(path)!=before;
            QMetaObject::invokeMethod(this,[this,id,path,generation,before,state,retry] {
                if (checks.value(id)!=generation) return;
                checks.remove(id);
                for (auto& entry : records) {
                    auto current = entry;
                    if (current.recordId!=id) continue;
                    if (retry || state=="unavailable") {
                        QTimer::singleShot(retry ? 400 : 5000,this,[this,path] { checkDownloads({watchPath(path)}); });
                        if (retry) return;
                    }
                    const bool stateChanged = current.localState!=state;
                    current.localState = state;
                    if (state.isEmpty()) {
                        current.identity = before.identity;
                        current.modified = before.modified;
                    }
                    if (entry!=current) { entry = current; persist(); }
                    if (stateChanged) Q_EMIT changed();
                    return;
                }
            },Qt::QueuedConnection);
        });
        return false;
    });
    if (!removed) return;
    syncWatches();
    persist();
    Q_EMIT changed();
}

} // namespace drop
