#include "downloadscheduler.h"
#include <algorithm>
#include <utility>

namespace drop {
bool DownloadScheduler::setCapacity(int count)
{
    if (count<1 || count>maxTransferLimit() || count==capacity) return false;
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
    return true;
}

bool DownloadScheduler::resolve(quint64 token, OnConflict action, bool applyToBatch)
{
    if (!token) return false;
    auto task = std::ranges::find(queue,token,&Task::conflictId);
    if (task==queue.end()) return false;
    if (action==OnConflict::Overwrite && task->overwrite.bytes<0) return false;
    task->policy = action;
    if (applyToBatch && task->batchId) {
        for (auto& other : queue)
            if (other.batchId==task->batchId && (other.conflictId || other.overwrite.path.isEmpty()))
                other.policy = action;
    }
    return true;
}

bool DownloadScheduler::pause(const QStringList& keys, bool paused)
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
    return changed;
}

bool DownloadScheduler::cancel(const QStringList& keys)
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
    return changed || removed;
}

QList<DownloadScheduler::Task> DownloadScheduler::reserve(Clock::time_point now)
{
    QList<Task> ready;
    // A batch choice only affects actual conflicts, including ones found later.
    queue.removeIf([](const Task& task) { return task.conflictId && task.policy==OnConflict::Cancel; });
    // FIFO among eligible tasks. A paused/offline job keeps its place but
    // never blocks later work. A partial is shared by content and destination.
    int position = 0;
    // Reserve the name while its prompt is open. A second download to the
    // same path must see the result of the first decision, not a stale file.
    QSet<QString> destinations;
    for (const auto& run : std::as_const(running)) destinations.insert(run.target);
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
            Run run{std::make_shared<TransferState>(),task.folder,task.remote.file.sha,target,task.received};
            run.sampledAt = now;
            running.insert(task.remote.key(),run);
            ready.append(task);
        }
    }
    return ready;
}
} // namespace drop
