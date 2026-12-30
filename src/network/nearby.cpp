#include "nearby.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkDatagram>
#include <QNetworkProxy>
#include <QRegularExpression>
#include <QSysInfo>
#include <QUuid>
#include <algorithm>
#ifdef Q_OS_WIN
#include <ws2tcpip.h>
#include <iphlpapi.h>
#endif

namespace drop::nearby {
namespace {
const auto group = QHostAddress("239.255.71.89");
const QByteArray signature = "RiwoDrop/2 ";
constexpr int nonceBytes = 16;

InterfaceType interfaceType(const QNetworkInterface& adapter, QString& id)
{
    id = adapter.name();
    // Qt 6.5 has no cellular type. Some modems also present an Ethernet link.
#ifdef Q_OS_WIN
    MIB_IF_ROW2 row{};
    row.InterfaceIndex = adapter.index();
    if (GetIfEntry2(&row)==NO_ERROR) {
        // Windows can reuse an interface index or alias after unplugging an adapter.
        const QUuid guid(row.InterfaceGuid);
        if (!guid.isNull()) id = guid.toString(QUuid::WithoutBraces);
        if (row.Type==IF_TYPE_WWANPP || row.Type==IF_TYPE_WWANPP2 ||
            row.PhysicalMediumType==NdisPhysicalMediumWirelessWan)
            return InterfaceType::Cellular;
    }
#else
    // Match device names only, never user labels or generic PPP connections.
    static const QRegularExpression cellular(
        R"(^(?:wwan\d+|ww[ops]\d+|wwx[0-9a-fA-F]{12}|rmnet(?:_data)?\d+|ccmni\d+|pdp_ip\d+))");
    if (cellular.match(adapter.name()).hasMatch()) return InterfaceType::Cellular;
#endif
    if (adapter.type()==QNetworkInterface::Wifi) return InterfaceType::Wifi;
    return adapter.type()==QNetworkInterface::Ethernet ? InterfaceType::Ethernet : InterfaceType::Unknown;
}

QString deviceName(QString name)
{
    static const QRegularExpression invalid(R"([^\p{L}\p{M}\p{N} ._-])");
    return name.left(48).remove(invalid).simplified();
}

bool validId(const QString& id)
{
    static const QRegularExpression valid(R"(\A[A-Za-z0-9_-]{24}\z)");
    return valid.match(id).hasMatch();
}
} // namespace

bool Network::operator==(const Network& other) const
{
    return id==other.id && adapter.index()==other.adapter.index() && type==other.type &&
           adapter.humanReadableName()==other.adapter.humanReadableName() &&
           address.ip()==other.address.ip() && address.prefixLength()==other.address.prefixLength() &&
           address.broadcast()==other.address.broadcast();
}

bool Network::accepts(const QNetworkDatagram& datagram) const
{
    const auto ip = datagram.senderAddress();
    return ip.protocol() == QAbstractSocket::IPv4Protocol &&
        !ip.isMulticast() && !ip.isNull() && ip != QHostAddress::AnyIPv4 &&
        ip != address.broadcast() && address.prefixLength() > 0 &&
        ip.isInSubnet(address.ip(),address.prefixLength()) &&
        (!datagram.interfaceIndex() || !adapter.isValid() ||
         datagram.interfaceIndex() == adapter.index());
}

QString localName()
{
    return deviceName(QSysInfo::machineHostName());
}

QList<Network> networks()
{
    QList<Network> result;
    for (const auto& iface : QNetworkInterface::allInterfaces()) {
        const auto flags = iface.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) ||
            !flags.testFlag(QNetworkInterface::IsRunning) ||
            flags.testFlag(QNetworkInterface::IsLoopBack)) continue;
        QString id;
        const auto type = interfaceType(iface,id);
        for (const auto& entry : iface.addressEntries()) {
            if (entry.ip().protocol()==QAbstractSocket::IPv4Protocol && !entry.ip().isLoopback()
                && !entry.ip().isNull() && entry.prefixLength()>0)
                result.append({iface,entry,type,id});
        }
    }
    return result;
}

QUrl Device::endpoint() const
{
    QUrl url;
    url.setScheme(fingerprint.isEmpty() ? "http" : "https");
    url.setHost(ip.toString());
    url.setPort(port);
    url.setPath("/lan/"+id);
    return url;
}

Responder::Responder(QObject* parent) : QObject(parent)
{
    listener.setProxy(QNetworkProxy::NoProxy);
    outgoing.setProxy(QNetworkProxy::NoProxy);
    connect(&listener,&QUdpSocket::readyRead,this,[this] {
        while (listener.hasPendingDatagrams()) {
            const auto datagram = listener.receiveDatagram(128);
            const auto data = datagram.data();
            if (reply.isEmpty() || !network.accepts(datagram) ||
                data.size()!=signature.size()+nonceBytes || !data.startsWith(signature)) continue;
            outgoing.writeDatagram(data+reply,datagram.senderAddress(),datagram.senderPort());
        }
    });
}

bool Responder::start(const Network& net, quint16 httpPort, const QString& id, quint16 udpPort,
                      const QByteArray& fingerprint, qint64 revision)
{
    stop();
    const auto ip = net.address.ip();
    const auto bindAddress = ip.isLoopback() ? ip : QHostAddress(QHostAddress::AnyIPv4);
    if (!validId(id) || !httpPort || !outgoing.bind(ip,0) ||
        !listener.bind(bindAddress,udpPort,QUdpSocket::ShareAddress|QUdpSocket::ReuseAddressHint)) {
        stop();
        return false;
    }
    network = net;
    if (net.adapter.isValid() && net.adapter.flags().testFlag(QNetworkInterface::CanMulticast))
        listener.joinMulticastGroup(group,net.adapter);
    // Only the public session identifier is advertised. No URL, download key or filenames.
    announcement = {{"name",localName()},{"id",id},{"port",int(httpPort)},{"revision",revision-1}};
    if (!fingerprint.isEmpty()) announcement.insert("tls",QString::fromLatin1(fingerprint));
    manifestChanged();
    return true;
}

void Responder::manifestChanged()
{
    if (announcement.isEmpty()) return;
    // Revisions are scoped to a discovery ID. Update the cached reply without rebinding.
    announcement.insert("revision",announcement.value("revision").toInteger()+1);
    reply = QJsonDocument(announcement).toJson(QJsonDocument::Compact);
}

void Responder::stop()
{
    announcement = {};
    reply.clear();
    listener.close();
    outgoing.close();
}

Search::Search(const QList<Network>& networks, Found found, quint16 udpPort)
    : queryBytes(signature+QUuid::createUuid().toRfc4122()), udpPort(udpPort)
{
    for (const auto& net : networks) {
        auto socket = new QUdpSocket(this);
        socket->setProxy(QNetworkProxy::NoProxy);
        if (!socket->bind(net.address.ip(),0)) continue;
        if (net.adapter.isValid() && net.adapter.flags().testFlag(QNetworkInterface::CanMulticast)) {
            socket->setMulticastInterface(net.adapter);
            socket->setSocketOption(QAbstractSocket::MulticastTtlOption,1);
        }
        channels.append({net,socket});
        connect(socket,&QUdpSocket::readyRead,this,[this,socket,net,found] {
            while (socket->hasPendingDatagrams()) {
                const auto datagram = socket->receiveDatagram(513);
                const auto data = datagram.data();
                if (!net.accepts(datagram) || data.size()>512 || !data.startsWith(queryBytes)) continue;
                const auto record = QJsonDocument::fromJson(data.mid(queryBytes.size())).object();
                const auto id = record.value("id").toString();
                const int portNumber = record.value("port").toInt();
                if (!validId(id) || portNumber<1024 || portNumber>65535) continue;
                // The host comes from the network stack, never from an advertised URL.
                const auto revision = record.value("revision").toInteger();
                const auto tls = record.value("tls").toString();
                static const QRegularExpression digest(R"(\A[0-9a-f]{64}\z)");
                if (record.contains("tls") && !digest.match(tls).hasMatch()) continue;
                found({datagram.senderAddress(),quint16(portNumber),
                       deviceName(record.value("name").toString()),id,revision>0 ? revision : 0,tls.toLatin1()});
            }
        });
    }
}

bool Search::query()
{
    bool sent = false;
    for (const auto& channel : std::as_const(channels)) {
        const auto& net = channel.network;
        const auto target = net.address.ip().isLoopback() ? net.address.ip() : net.address.broadcast();
        if (!target.isNull() && channel.socket->writeDatagram(queryBytes,target,udpPort)>0)
            sent = true;
        if (net.adapter.isValid() && net.adapter.flags().testFlag(QNetworkInterface::CanMulticast)
            && channel.socket->writeDatagram(queryBytes,group,udpPort)>0)
            sent = true;
    }
    return sent;
}

} // namespace drop::nearby
