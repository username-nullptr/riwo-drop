#pragma once
#include "downloadrecord.h"
#include <QDir>
#include <QThread>
#include <atomic>

namespace drop {
// Snapshot of the file shown in the conflict dialog. A changed target needs a new decision.
struct DownloadConflict {
    QString path;
    qint64 bytes = -1;
    qint64 modified = 0;
    QString identity;
    bool operator==(const DownloadConflict&) const = default;
};

// The GUI samples one snapshot per active file. Workers never queue per-block
// messages, and a resumed download gets a fresh cancellation flag and baseline.
struct TransferState {
    std::shared_ptr<riwo::http::server_tls_context> receiverTls;
    std::atomic<qint64> initial{-1}, received{-1};
    std::atomic_bool checking{false}, cancelled{false};
    bool interrupted() const {
        return cancelled || QThread::currentThread()->isInterruptionRequested();
    }
};

enum class TransferResult { Saved, Conflict, Paused, Cancelled, Network, Disk, Changed, Updated, Deleted, Corrupt, Locked };
struct TransferOutcome {
    TransferResult result = TransferResult::Paused;
    QString path;
    DownloadConflict conflict;
};

bool fetchMedia(const Remote&, QIODevice&, qint64 first, qint64 end, TransferState&);
DownloadConflict existingTarget(const QString& path);
bool copyFile(const QString& path, const QString& destination);
TransferOutcome download(const Remote& remote, const QDir& folder, bool number,
                         const DownloadConflict& overwrite, const DownloadRecord& saved, TransferState& progress);
} // namespace drop
