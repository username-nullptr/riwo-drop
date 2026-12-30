#include "files/filemetadata.h"
#include "downloads.h"
#include "files/fileidentity.h"
#include <QDateTime>
#include <QRegularExpression>
#include <QDesktopServices>
#include <QProcess>
#include <QSettings>
#include <QJsonDocument>
#include <QLockFile>
#include <QStandardPaths>
#include <algorithm>
#include <utility>

namespace drop {
namespace {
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

Downloads::Downloads()
{
    // Publish one progress update for all concurrent transfers per tick.
    progressTimer.setInterval(100);
    connect(&progressTimer,&QTimer::timeout,this,&Downloads::updateProgress);
    workers.setMaxThreadCount(transferLimit());
    copies.setMaxThreadCount(1);
    directory = fallback = systemFolder();
    connect(&history,&DownloadHistory::changed,this,&Downloads::filesChanged);
    cleanupPartials({});
}

Downloads::~Downloads()
{
    copies.waitForDone();
    for (const auto& run : std::as_const(scheduler.running)) run.state->cancelled = true;
    workers.waitForDone();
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
    for (int i=scheduler.queue.size()-1;i>=0;--i) {
        auto& task = scheduler.queue[i];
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
        if (auto it = scheduler.running.find(key); it!=scheduler.running.end()) {
            if (!recover && it->stop!=Stop::Cancelled) it->stop = Stop::Revoked;
            else if (it->stop==Stop::None) it->stop = Stop::Offline;
            it->state->cancelled = true;
        } else if (!recover) {
            reportChange(task);
            scheduler.queue.removeAt(i);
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
    for (const auto& record : history.entries()) {
        if (record.key==key && record.file.path==savedPath && record.localState.isEmpty()) {
            Remote source{record.file};
            source.savedModified = record.modified;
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
    for (const auto& record : history.entries()) {
        if (record.key!=key && record.key.section('/',0,1)==remote.identity()) newer = true;
        if (record.key==key) {
            if (!record.localState.isEmpty()) {
                localState = record.localState;
                continue;
            }
            localState.clear();
            path = record.file.path;
            recordId = record.recordId;
            break;
        }
    }
    const auto task = std::ranges::find_if(scheduler.queue,[&](const Task& t) { return t.remote.key()==key; });
    const bool pending = task!=scheduler.queue.end();
    auto fields = displayFile(file);
    fields.insert(QVariantMap{{"key",key},
        {"newVersion",newer && path.isEmpty() && localState.isEmpty()},{"localState",localState},
        {"source",file.source},{"path",path},{"recordId",recordId},{"running",pending},{"failed",failures.contains(key)},
        {"waiting",pending && (task->offline || task->retryAt>Clock::now())},
        {"conflict",pending && task->conflictId!=0},{"position",pending ? task->position : 0},
        {"paused",pending && (task->paused || scheduler.running.value(key).stop==Stop::Pause)},
        {"received",pending ? task->received : 0}});
    return fields;
}

QVariantList Downloads::finished() const
{
    QVariantList list;
    for (const auto& record : history.entries()) list.append(record.display());
    return list;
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
    for (const auto& task : scheduler.queue) result.append(row(task.remote));
    return result;
}

void Downloads::updateProgress()
{
    const auto now = Clock::now();
    bool changed = false;
    for (auto& run : scheduler.running) {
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
    for (auto it=scheduler.running.cbegin(); it!=scheduler.running.cend(); ++it) {
        const bool active = !it->checking && it->stop==Stop::None;
        if (active) {
            totalRate += it->bytesPerSecond;
            downloading = true;
        }
        transfers.insert(it.key(),QVariantMap{{"current",it->received},{"checking",it->checking},
            {"speed",active ? formatSize(it->bytesPerSecond)+"/s" : QString{}}});
    }
    // Retain the single-file summary for existing consumers.
    const auto first = std::ranges::find_if(scheduler.queue,[&](const Task& t) { return scheduler.running.contains(t.remote.key()); });
    const auto* task = first!=scheduler.queue.end() ? &*first : (scheduler.queue.isEmpty() ? nullptr : &scheduler.queue.first());
    const auto key = task ? task->remote.key() : QString{};
    const auto total = task ? task->remote.file.bytes : 0;
    const auto current = first!=scheduler.queue.end() ? scheduler.running.value(key).received : task ? task->received : 0;
    const bool waiting = scheduler.running.isEmpty() && std::ranges::any_of(scheduler.queue,[](const Task& t) { return !t.paused; });
    return {{"busy",!scheduler.running.isEmpty()},{"waiting",waiting},{"paused",task && task->paused},
            {"transfers",transfers},{"count",scheduler.running.size()},{"key",key},
            {"totalSpeed",downloading ? formatSize(totalRate)+"/s" : QString{}},
            {"checking",first!=scheduler.queue.end() && scheduler.running.value(key).checking},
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
    if (history.missing(path)) forget(path);
    Q_EMIT failed(tr("无法打开文件位置"));
}

void Downloads::saveAs(const QString& path, const QUrl& destination)
{
    const auto target = destination.toLocalFile();
    const auto copy = qMakePair(pathKey(path),pathKey(target));
    if (pendingCopies.contains(copy)) return;
    const bool recorded = std::ranges::any_of(history.entries(),[&](const DownloadRecord& record) {
        return record.file.path==path;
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
    for (const auto& record : history.entries()) {
        if (record.file.path==path) return forgetMany({record.recordId});
    }
}

void Downloads::remove(const QString& path)
{
    for (const auto& record : history.entries()) {
        if (record.file.path==path) return removeMany({record.recordId});
    }
}

void Downloads::forgetMany(const QStringList& recordIds)
{
    history.erase(recordIds,false);
}

void Downloads::removeMany(const QStringList& recordIds)
{
    if (!history.erase(recordIds,true)) Q_EMIT failed(tr("文件已更改或无法移入回收站"));
}

void Downloads::start(const QString& key, const QUrl& target)
{
    const auto it = std::ranges::find(available,key,&Remote::key);
    if (it==available.end()) { Q_EMIT failed(tr("下载失败，分享已取消")); return; }
    if (std::ranges::any_of(scheduler.queue,[&](const Task& t) { return t.remote.key()==key; })) return;
    const auto dir = target.isEmpty() ? defaultFolder() : target;
    if (!validFolder(dir)) {
        Q_EMIT failed(tr("无法保存，请检查磁盘空间和目录权限"));
        return;
    }
    if (!target.isEmpty()) chooseFolder(target);
    failures.remove(key);
    scheduler.queue.append({*it,dir.toLocalFile()});
    schedule();
}

void Downloads::setMaxTransfers(int count)
{
    if (!scheduler.setCapacity(count)) return;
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
    for (const auto& task : std::as_const(scheduler.queue)) pending.remove(task.remote.key());
    // Only an explicit selection can request another copy of a saved note.
    for (const auto& record : history.entries()) {
        if (record.localState.isEmpty() && (all || (record.file.note.isEmpty() && !record.file.imageNote)))
            pending.remove(record.key);
    }
    const auto first = scheduler.queue.size();
    for (const auto& remote : std::as_const(available)) {
        const auto key = remote.key();
        if (!pending.remove(key)) continue;
        failures.remove(key);
        scheduler.queue.append({remote,dir.toLocalFile()});
    }
    if (scheduler.queue.size()==first) return;
    if (scheduler.queue.size()-first>1) {
        ++lastBatchId;
        for (auto i=first;i<scheduler.queue.size();++i) scheduler.queue[i].batchId = lastBatchId;
    }
    schedule();
}

QVariantMap Downloads::conflict() const
{
    const Task* next = nullptr;
    for (const auto& task : scheduler.queue) {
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
    const auto action = choice=="overwrite" ? OnConflict::Overwrite :
                        choice=="number" ? OnConflict::Number : OnConflict::Cancel;
    if (scheduler.resolve(token,action,applyToBatch)) schedule();
}

void Downloads::togglePause(const QString& key)
{
    auto task = std::ranges::find_if(scheduler.queue,[&](const Task& t) { return t.remote.key()==key; });
    if (task!=scheduler.queue.end()) pauseMany({key},!task->paused && scheduler.running.value(key).stop!=Stop::Pause);
}

void Downloads::pauseMany(const QStringList& keys, bool paused)
{
    if (scheduler.pause(keys,paused)) schedule();
}

void Downloads::cancel(const QString& key)
{
    cancelMany({key});
}

void Downloads::cancelMany(const QStringList& keys)
{
    if (scheduler.cancel(keys)) schedule();
}

void Downloads::schedule()
{
    for (const auto& task : scheduler.reserve()) launch(task);
    if (scheduler.running.isEmpty()) progressTimer.stop();
    else if (!progressTimer.isActive()) progressTimer.start();
    Q_EMIT progressChanged();
    Q_EMIT filesChanged();
}

void Downloads::launch(const Task& task)
{
    const auto key = task.remote.key();
    auto outcome = std::make_shared<TransferOutcome>();
    const auto& reservation = scheduler.running[key];
    const auto state = reservation.state;
    const auto target = reservation.target;
    if (task.remote.file.onDemand) state->receiverTls = receiverTls;
    auto finish = [this,key,outcome] {
        const auto run = scheduler.running.take(key);
        auto task = std::ranges::find_if(scheduler.queue,[&](const Task& t) { return t.remote.key()==key; });
        Q_ASSERT(task!=scheduler.queue.end());
        const auto received = run.state->received.load();
        if (received>=0) task->received = received;
        QString reason, savedName;
        if (outcome->result!=TransferResult::Saved) {
            switch (run.stop) {
            case Stop::None: break;
            case Stop::Cancelled: outcome->result = TransferResult::Cancelled; break;
            case Stop::Revoked: outcome->result = TransferResult::Changed; break;
            case Stop::Offline: outcome->result = TransferResult::Network; break;
            case Stop::Pause: outcome->result = TransferResult::Paused; break;
            case Stop::Requeue: schedule(); return;
            }
        }
        switch (outcome->result) {
        case TransferResult::Saved: {
            const QFileInfo file(outcome->path);
            if (!file.isFile()) break;
            history.add(task->remote,outcome->path);
            savedName = file.fileName();
            break;
        }
        case TransferResult::Conflict:
            task->overwrite = outcome->conflict;
            task->conflictId = ++lastConflictId;
            schedule();
            return;
        case TransferResult::Cancelled: break;
        case TransferResult::Paused:
            task->paused = true;
            schedule();
            return;
        case TransferResult::Network:
            if (!task->offline && run.stop!=Stop::Offline) {
                const auto delay = std::chrono::seconds(1 << std::min(task->retries++,5));
                task->retryAt = Clock::now()+delay;
                QTimer::singleShot(delay,Qt::PreciseTimer,this,&Downloads::schedule);
            }
            schedule();
            return;
        case TransferResult::Disk: reason = tr("无法保存，请检查磁盘空间和目录权限"); break;
        case TransferResult::Updated:
        case TransferResult::Deleted:
        case TransferResult::Changed:
            reportChange(*task,outcome->result==TransferResult::Updated ? "updated" :
                               outcome->result==TransferResult::Deleted ? "deleted" : "");
            if (std::ranges::find(available,key,&Remote::key)!=available.end()) failures.insert(key);
            break;
        case TransferResult::Corrupt: reason = tr("校验失败，请重新下载"); break;
        case TransferResult::Locked: reason = tr("另一个窗口正在下载该文件"); break;
        }
        const auto name = task->remote.file.name;
        scheduler.queue.erase(task);
        if (!reason.isEmpty() && std::ranges::find(available,key,&Remote::key)!=available.end())
            failures.insert(key);
        schedule();
        if (!savedName.isEmpty()) Q_EMIT saved(savedName);
        if (!reason.isEmpty()) Q_EMIT failed(reason+" · "+name);
    };
    DownloadRecord saved;
    for (const auto& record : history.entries()) {
        if (pathKey(record.file.path)==target) { saved = record; break; }
    }
    workers.start([this,task,state,outcome,finish,saved] {
        try {
            *outcome = download(task.remote,QDir(task.folder),task.number,task.overwrite,saved,*state);
        } catch (const std::exception&) {
            outcome->result = TransferResult::Disk;
        }
        QMetaObject::invokeMethod(this,finish,Qt::QueuedConnection);
    });
}
} // namespace drop
