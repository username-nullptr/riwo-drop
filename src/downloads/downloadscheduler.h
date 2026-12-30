#pragma once
#include "transferengine.h"
#include <QHash>
#include <QSet>

namespace drop {
// Owned by the GUI thread. Reservations outlive cancellation until a worker
// reports completion, so a partial file never has two simultaneous writers.
class DownloadScheduler {
public:
    using Clock = std::chrono::steady_clock;
    enum class OnConflict { Ask, Overwrite, Number, Cancel };
    struct Task {
        Remote remote;
        QString folder;
        bool paused = false;
        qint64 received = 0;
        bool offline = false;
        int retries = 0;
        Clock::time_point retryAt{};
        int position = 0;
        quint64 conflictId = 0, batchId = 0;
        OnConflict policy = OnConflict::Ask;
        DownloadConflict overwrite;
        bool number = false;
    };
    enum class Stop { None, Pause, Cancelled, Revoked, Offline, Requeue };
    struct Run {
        std::shared_ptr<TransferState> state;
        QString folder, sha, target;
        qint64 received;
        bool checking = false;
        Stop stop = Stop::None;
        qint64 sampledBytes = -1;
        Clock::time_point sampledAt{};
        qint64 bytesPerSecond = 0;
    };

    bool setCapacity(int count);
    bool pause(const QStringList& keys, bool paused);
    bool cancel(const QStringList& keys);
    bool resolve(quint64 token, OnConflict action, bool applyToBatch);
    QList<Task> reserve(Clock::time_point now = Clock::now());
    int limit() const { return capacity; }

    QList<Task> queue;
    QHash<QString,Run> running;
private:
    int capacity = defaultTransfers;
};
} // namespace drop
