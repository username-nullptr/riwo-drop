#pragma once
#include <QJsonObject>
#include <asio/ip/address_v4.hpp>
#include <QObject>
#include <memory>
#include <vector>
#include <QUrl>
#include <functional>

namespace drop::nearby {
constexpr quint16 port = 47529;

enum class InterfaceType { Unknown, Ethernet, Wifi, Cellular };

struct Network {
    asio::ip::address_v4 ip, broadcast;
    unsigned prefix = 0, index = 0;
    bool multicast = false;
    InterfaceType type = InterfaceType::Unknown;
    QString id, name;
    QString address() const { return QString::fromStdString(ip.to_string()); }
    bool operator==(const Network& other) const = default;
    bool accepts(asio::ip::address_v4 sender, unsigned interfaceIndex = 0) const;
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
    asio::ip::address_v4 ip;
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
    ~Responder() override;
    quint16 localPort() const;
private:
    struct Sockets;
    std::unique_ptr<Sockets> sockets;
    QJsonObject announcement;
    QByteArray reply;
};

// A fresh search has a fresh nonce and an ephemeral reply port on each interface.
class Search final : public QObject {
public:
    using Found = std::function<void(const Device&)>;
    Search(const QList<Network>& networks, Found found, quint16 udpPort = port, bool encryptedOnly = false);
    ~Search() override;
    bool query();
    qsizetype channelCount() const { return channels.size(); }
private:
    struct Channel;
    std::vector<std::unique_ptr<Channel>> channels;
    bool encryptedOnly;
    quint16 udpPort;
};

} // namespace drop::nearby
