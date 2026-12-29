#pragma once
#include "remote.h"
#include <QSet>
#include <QHash>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>
#include <filesystem>
#include <atomic>
#include <set>

namespace drop {
bool reveal(const QString& path);
struct TransferState;

// Snapshot of the file shown in the conflict dialog. A changed target needs a new decision.
struct DownloadConflict {
    QString path;
    qint64 bytes = -1;
    qint64 modified = 0;
    QString identity;
    bool operator==(const DownloadConflict&) const = default;
};

class Downloads final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList files READ files NOTIFY filesChanged)
    Q_PROPERTY(QVariantMap conflict READ conflict NOTIFY filesChanged)
    Q_PROPERTY(QVariantList active READ active NOTIFY filesChanged)
    Q_PROPERTY(QVariantList finished READ finished NOTIFY filesChanged)
    Q_PROPERTY(QUrl folder READ folder NOTIFY folderChanged)
    Q_PROPERTY(QUrl defaultFolder READ defaultFolder NOTIFY defaultFolderChanged)
    Q_PROPERTY(QString defaultPath READ defaultPath NOTIFY defaultFolderChanged)
    Q_PROPERTY(int maxTransfers READ maxTransfers WRITE setMaxTransfers NOTIFY maxTransfersChanged)
    Q_PROPERTY(int transferLimit READ transferLimit CONSTANT)
    Q_PROPERTY(QVariantMap progress READ progress NOTIFY progressChanged)
public:
    Downloads();
    ~Downloads() override;
    void setAvailable(QList<Remote> files, CatalogChange change = CatalogChange::Manifest,
                      const QMap<QString,QString>& removed = {});
    Q_INVOKABLE QVariantMap sourceState(const QString& key) const;
    void setReceiverTls(std::shared_ptr<const QSslConfiguration> tls) { receiverTls = std::move(tls); }
    Remote previewSource(const QString& key, const QString& savedPath) const;
    QVariantList files() const;
    QVariantList active() const;
    QVariantMap conflict() const;
    Q_INVOKABLE void resolveConflict(const QString& id, const QString& choice, bool applyToBatch = false);
    QVariantList finished() const { return records; }
    QVariantMap progress() const;
    int maxTransfers() const { return capacity; }
    int transferLimit() const { return maxTransferLimit(); }
    void setMaxTransfers(int count);
    Q_INVOKABLE void startAll();
    Q_INVOKABLE void startMany(const QStringList& keys, const QUrl& target = {}, bool all = false);
    Q_INVOKABLE void pauseMany(const QStringList& keys, bool paused);
    Q_INVOKABLE void cancelMany(const QStringList& keys);
    Q_INVOKABLE void forgetMany(const QStringList& recordIds);
    Q_INVOKABLE void removeMany(const QStringList& recordIds);
    QUrl folder() const;
    QUrl defaultFolder() const;
    QString defaultPath() const;

    Q_INVOKABLE void chooseFolder(const QUrl& url);
    Q_INVOKABLE void setDefaultFolder(const QUrl& url);
    Q_INVOKABLE void start(const QString& key, const QUrl& target = {});
    Q_INVOKABLE void saveAs(const QString& path, const QUrl& destination);
    Q_INVOKABLE void forget(const QString& path);
    Q_INVOKABLE void show(const QString& path);
    Q_INVOKABLE void remove(const QString& path);
    Q_INVOKABLE void togglePause(const QString& key);
    Q_INVOKABLE void cancel(const QString& key);
Q_SIGNALS:
    void maxTransfersChanged();
    void filesChanged();
    void sourcesChanged();
    void updated(QString name, QString key, QUrl folder);
    void progressChanged();
    void folderChanged();
    void defaultFolderChanged();
    void saved(QString name);
    void copied(QString path);
    void failed(QString reason);

private:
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
    void schedule();
    void launch(const Task&, const QString& target);
    void updateProgress();
    void persist();
    using WatchPaths = std::set<std::filesystem::path>;
    void syncWatches();
    void checkDownloads(const WatchPaths& paths);
    QVariantMap row(const Remote&) const;
    QUrl directory, fallback;
    QList<Remote> available;
    QList<Task> queue;
    QVariantList records;
    quint64 lastRecordId = 0, lastConflictId = 0, lastBatchId = 0;
    void eraseRecords(const QStringList& recordIds, bool trash);
    struct Monitor;
    std::unique_ptr<Monitor> monitor;
    QSet<QString> failures;
    QMap<QString,QString> absent;
    QHash<QString,quint64> checks;
    quint64 lastCheck = 0;
    void cleanupPartials(const QString& obsolete);
    void reportChange(const Task& task, const QString& fallback = {});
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
    QTimer progressTimer;
    int capacity = defaultTransfers;
    QHash<QString,Run> running;
    QSet<QPair<QString,QString>> pendingCopies;
    QThreadPool workers, copies, checksPool;
    std::atomic_bool closing{false};
    std::shared_ptr<const QSslConfiguration> receiverTls;
};
} // namespace drop
