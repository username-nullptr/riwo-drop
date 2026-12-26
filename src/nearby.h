#pragma once
#include <QJsonObject>
#include <QNetworkInterface>
#include <QUdpSocket>
#include <QUrl>
#include <functional>

namespace drop::nearby {
constexpr quint16 port = 47529;

enum class InterfaceType { Unknown, Ethernet, Wifi, Cellular };

struct Network {
    QNetworkInterface adapter;
    QNetworkAddressEntry address;
    InterfaceType type = InterfaceType::Unknown;
    QString id; // Stable OS interface identifier, independent of the current DHCP lease.
    bool operator==(const Network& other) const;
    bool accepts(const QNetworkDatagram&) const;
};
QList<Network> networks();
QString localName();

struct Config {
    std::function<QList<Network>()> interfaces = networks;
    quint16 udpPort = port;
    int discoveryIntervalMs = 2200;
    int peerTimeoutMs = 7000;
    int recheckIntervalMs = 30000;
};

struct Device {
    QHostAddress ip;
    quint16 port = 0;
    QString name, id;
    qint64 revision = 0; // Zero means a legacy peer without a revision.
    QByteArray fingerprint;
    QUrl endpoint() const;
};

// Reply on the network where the query arrived with its read-only App endpoint.
class Responder final : public QObject {
public:
    explicit Responder(QObject* parent = nullptr);
    bool start(const Network&, quint16 httpPort, const QString& id, quint16 udpPort = port,
               const QByteArray& fingerprint = {}, qint64 revision = 1);
    void manifestChanged();
    void stop();
    quint16 localPort() const { return listener.localPort(); }
private:
    QUdpSocket listener, outgoing;
    Network network;
    QJsonObject announcement;
    QByteArray reply;
};

// A fresh search has a fresh nonce and an ephemeral reply port on each interface.
class Search final : public QObject {
public:
    using Found = std::function<void(const Device&)>;
    Search(const QList<Network>& networks, Found found, quint16 udpPort = port);
    bool query();
    qsizetype channelCount() const { return channels.size(); }
private:
    struct Channel {
        Network network;
        QUdpSocket* socket;
    };
    QList<Channel> channels;
    QByteArray queryBytes;
    quint16 udpPort;
};

} // namespace drop::nearby
