#pragma once
#include "network/network.h"
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QNetworkAccessManager>
#include <QProcess>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QVariantMap>

namespace drop {

struct ReleaseSource {
    bool github;
    QString repo;
    QString site() const;
    QUrl latest(bool list = false) const;
    QUrl asset(const QString& tag, const QString& name) const;
    bool allows(const QUrl& url) const;
};

class Updates final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap info READ info NOTIFY changed)
    Q_PROPERTY(bool automatic READ automatic WRITE setAutomatic NOTIFY automaticChanged)
    Q_PROPERTY(bool previews READ previews WRITE setPreviews NOTIFY previewsChanged)
public:
    static QList<ReleaseSource> repositories();
    static QString nativePackage();
    static QByteArray signingKey();
    Updates(QSettings& settings, const NetworkOptions& options,
            QList<ReleaseSource> sources = repositories(), QString package = nativePackage(),
            QByteArray key = signingKey(), QNetworkAccessManager* transport = nullptr);
    void start();
    void checkAutomatically();
    bool automatic() const;
    void setAutomatic(bool enabled);
    bool previews() const;
    void setPreviews(bool enabled);
    QVariantMap info() const;
    Q_INVOKABLE void check();
    Q_INVOKABLE void skip();
    Q_INVOKABLE void download();
    Q_INVOKABLE void cancel();
    void installOnExit();
    bool launch(bool restart = true);
    static qint64 otherInstance();
Q_SIGNALS:
    void changed();
    void automaticChanged();
    void previewsChanged();
    void newVersion(QString version);
private:
    enum class Request { Release, Checksum, Signature, Package };
    void request(Request kind, QUrl url = {}, int redirects = 0);
    void finish(Request kind);
    void failed(Request kind, const QString& reason, const QString& detail = {});
    void prepareFailed(const QString& reason, const QString& detail = {});
    bool launchFailed(const QString& reason, const QString& detail = {});
    void offer(bool complete);
    void prepare();
    void setPhase(QString value);
    void schedule();
    void checkNow(bool background);
    void resetProgress();
    void sampleSpeed();
    QSettings& settings;
    const NetworkOptions& options;
    const QList<ReleaseSource> sources;
    const QString package;
    const QByteArray key;
    QNetworkAccessManager* manager;
    QTimer timer{this};
    bool started = false;
    bool launching = false;
    bool deferred = false;
    int source = 0;
    bool silent = false;
    bool includePreviews = false, preview = false, partialPreview = false;
    bool listing = false;
    QVariantList problems;
    QString published;
    QString phase = "idle", tag, notes, partialTag, partialNotes, lastOffered;
    QUrl page;
    QNetworkReply* active = nullptr;
    QByteArray buffer, checksum;
    QTimer speedTimer;
    QElapsedTimer sampleTime;
    qint64 received = 0, total = -1, sampled = 0, bytesPerSecond = 0;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    std::unique_ptr<QTemporaryDir> work;
    QFile file;
    QProcess extract;
};
} // namespace drop
