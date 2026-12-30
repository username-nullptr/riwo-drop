#pragma once
#include "downloadscheduler.h"
#include "downloadhistory.h"
#include <QSet>
#include <QHash>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>

namespace drop {
bool reveal(const QString& path);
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
    void setReceiverTls(std::shared_ptr<riwo::http::server_tls_context> tls) { receiverTls = std::move(tls); }
    Remote previewSource(const QString& key, const QString& savedPath) const;
    QVariantList files() const;
    QVariantList active() const;
    QVariantMap conflict() const;
    Q_INVOKABLE void resolveConflict(const QString& id, const QString& choice, bool applyToBatch = false);
    QVariantList finished() const;
    QVariantMap progress() const;
    int maxTransfers() const { return scheduler.limit(); }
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
    using Clock = DownloadScheduler::Clock;
    using Task = DownloadScheduler::Task;
    using Stop = DownloadScheduler::Stop;
    using OnConflict = DownloadScheduler::OnConflict;
    DownloadScheduler scheduler;
    void schedule();
    void launch(const Task&);
    void updateProgress();
    DownloadHistory history;
    QVariantMap row(const Remote&) const;
    QUrl directory, fallback;
    QList<Remote> available;
    quint64 lastConflictId = 0, lastBatchId = 0;
    QSet<QString> failures;
    QMap<QString,QString> absent;
    void cleanupPartials(const QString& obsolete);
    void reportChange(const Task& task, const QString& fallback = {});
    QTimer progressTimer;
    QSet<QPair<QString,QString>> pendingCopies;
    QThreadPool workers, copies;
    std::shared_ptr<riwo::http::server_tls_context> receiverTls;
};
} // namespace drop
