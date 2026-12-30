#pragma once
#include "nearby.h"
#include "remote.h"
#include <QElapsedTimer>
#include <QDeadlineTimer>
#include <QMap>
#include <QNetworkAccessManager>
#include <QTimer>
#include <memory>
#include <vector>

namespace drop {

// All discovery and manifest I/O lives on the Qt event loop.
class NearbyCatalog final : public QObject {
    Q_OBJECT
public:
    explicit NearbyCatalog(nearby::Config config);
    ~NearbyCatalog() override;
    void start(const QString& hostId);
    void setNetwork(const NetworkOptions&);
    void refreshInterfaces();
    const QList<nearby::Network>& networks() const { return interfaces; }
    int advertisedCount() const { return int(responders.size()); }
    void advertise(const State& state);
    void manifestChanged();

    const QList<Remote>& files() const { return combined; }
    const QMap<QString,QString>& removed() const { return withdrawn; }
    // Only known discovery endpoints can be refreshed. Concurrent hints coalesce.
    void invalidate(const QUrl& endpoint);

Q_SIGNALS:
    void interfacesChecked(bool changed);
    void filesChanged(CatalogChange change);

private:
    struct Peer {
        nearby::Device device;
        QElapsedTimer age, lastSuccess, failingSince;
        QDeadlineTimer expires{QDeadlineTimer::Forever};
        QNetworkReply* pending = nullptr;
        bool refreshAgain = false;
        QList<Remote> files;
        QMap<QString,QString> removed;
    };

    void scan();
    void remember(const nearby::Device&);
    void rebuild(CatalogChange change);

    nearby::Config config;
    QString localHost, localId;
    qint64 revision = 0;
    struct Advertisement {
        nearby::Network network;
        LanEndpoint endpoint;
        std::unique_ptr<nearby::Responder> responder;
    };
    std::vector<Advertisement> responders;
    QList<nearby::Network> interfaces;
    QMap<QUrl,Peer> peers;
    QList<Remote> combined;
    QMap<QString,QString> withdrawn, lost;
    QNetworkAccessManager manager;
    std::unique_ptr<nearby::Search> finder;
    QTimer refresh;
#ifdef Q_OS_WIN
    QTimer interfaceChange;
    void* notification = nullptr;
#endif
};
} // namespace drop
