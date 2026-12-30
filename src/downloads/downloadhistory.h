#pragma once
#include "downloadrecord.h"
#include <QObject>
#include <QThreadPool>
#include <atomic>
#include <filesystem>
#include <set>

namespace drop {
// Owns the local copies and their filesystem checks independently of live transfers.
class DownloadHistory final : public QObject {
    Q_OBJECT
public:
    DownloadHistory();
    ~DownloadHistory() override;
    const QList<DownloadRecord>& entries() const { return records; }
    static bool missing(const QString& path);
    void add(const Remote& remote, const QString& path);
    bool erase(const QStringList& recordIds, bool trash);
Q_SIGNALS:
    void changed();
private:
    struct Monitor;
    using WatchPaths = std::set<std::filesystem::path>;
    void persist();
    void syncWatches();
    void checkDownloads(const WatchPaths& paths);

    QList<DownloadRecord> records;
    quint64 lastRecordId = 0;
    std::unique_ptr<Monitor> monitor;
    QHash<QString,quint64> checks;
    quint64 lastCheck = 0;
    QThreadPool checksPool;
    std::atomic_bool closing{false};
};
} // namespace drop
