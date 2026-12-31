#include "nearby.h"
#include "network.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <riwo/core/execution.h>
#include <asio/ip/multicast.hpp>
#include <openssl/hpke.h>
#include <openssl/evp.h>
#include <openssl/err.h>
#include <QSocketNotifier>
#include <QRegularExpression>
#include <QSysInfo>
#include <QUuid>
#include <algorithm>
#ifdef Q_OS_WIN
#include <ws2tcpip.h>
#include <mswsock.h>
#endif

namespace drop::nearby {
namespace {
using asio::ip::udp;
using asio::ip::address_v4;
const auto group = asio::ip::make_address_v4("239.255.71.89");
const QByteArray signature = "RiwoDrop/2 ";
constexpr int nonceBytes = 16;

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

bool Network::accepts(address_v4 sender, unsigned interfaceIndex) const
{
    if (!prefix || prefix>32 || sender.is_multicast() || sender.is_unspecified() ||
        sender==broadcast || (interfaceIndex && index && interfaceIndex!=index)) return false;
    const auto mask = asio::ip::network_v4(ip,static_cast<unsigned short>(prefix)).netmask().to_uint();
    return (sender.to_uint() & mask)==(ip.to_uint() & mask);
}

QString localName()
{
    return deviceName(QSysInfo::machineHostName());
}

QUrl Device::endpoint() const
{
    QUrl url;
    url.setScheme(fingerprint.isEmpty() ? "http" : "https");
    url.setHost(QString::fromStdString(ip.to_string()));
    url.setPort(port);
    url.setPath("/lan/"+id);
    return url;
}

namespace {
// Discovery has no shared secret. The only public probe fields are a version
// and a fresh HPKE recipient key. A reply is valid for just this search round.
// As in the original protocol, anyone on the LAN can initiate a search.
const QByteArray probeVersion = QByteArray::fromHex("52440301");
constexpr OSSL_HPKE_SUITE suite{OSSL_HPKE_KEM_ID_X25519,OSSL_HPKE_KDF_ID_HKDF_SHA256,
                                 OSSL_HPKE_AEAD_ID_AES_GCM_256};
constexpr int keySize = 32, tagSize = 16;
constexpr unsigned char info[] = "RiwoDrop LAN announcement v3";
using Key = std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)>;
using Hpke = std::unique_ptr<OSSL_HPKE_CTX,decltype(&OSSL_HPKE_CTX_free)>;

const unsigned char* bytes(const QByteArray& data)
{
    return reinterpret_cast<const unsigned char*>(data.constData());
}

QByteArray makeProbe(Key& key)
{
    unsigned char pub[keySize];
    size_t size = sizeof(pub);
    EVP_PKEY* secret = nullptr;
    const auto ok = OSSL_HPKE_keygen(suite,pub,&size,&secret,nullptr,0,nullptr,nullptr);
    key.reset(secret);
    if (ok!=1 || !key || size!=keySize) return {};
    return probeVersion+QByteArray(reinterpret_cast<const char*>(pub),keySize);
}

QByteArray seal(const QByteArray& probe, const QByteArray& reply)
{
    if (probe.size()!=probeVersion.size()+keySize || !probe.startsWith(probeVersion)) return {};
    Hpke ctx(OSSL_HPKE_CTX_new(OSSL_HPKE_MODE_BASE,suite,OSSL_HPKE_ROLE_SENDER,nullptr,nullptr),
             OSSL_HPKE_CTX_free);
    QByteArray packet(keySize+reply.size()+tagSize,Qt::Uninitialized);
    auto out = reinterpret_cast<unsigned char*>(packet.data());
    size_t enc = keySize, size = reply.size()+tagSize;
    if (!ctx || OSSL_HPKE_encap(ctx.get(),out,&enc,bytes(probe)+probeVersion.size(),keySize,info,sizeof(info))!=1 ||
        enc!=keySize || OSSL_HPKE_seal(ctx.get(),out+enc,&size,bytes(probe),probe.size(),
                                        bytes(reply),reply.size())!=1 || size!=reply.size()+tagSize) {
        ERR_clear_error();
        return {};
    }
    return packet;
}

QByteArray openReply(const Key& key, const QByteArray& probe, const QByteArray& packet)
{
    if (!key || probe.isEmpty() || packet.size()<=keySize+tagSize || packet.size()>512+keySize+tagSize) return {};
    Hpke ctx(OSSL_HPKE_CTX_new(OSSL_HPKE_MODE_BASE,suite,OSSL_HPKE_ROLE_RECEIVER,nullptr,nullptr),
             OSSL_HPKE_CTX_free);
    size_t size = packet.size()-keySize;
    QByteArray plain(size,Qt::Uninitialized);
    if (!ctx || OSSL_HPKE_decap(ctx.get(),bytes(packet),keySize,key.get(),info,sizeof(info))!=1 ||
        OSSL_HPKE_open(ctx.get(),reinterpret_cast<unsigned char*>(plain.data()),&size,bytes(probe),
                       probe.size(),bytes(packet)+keySize,packet.size()-keySize)!=1) {
        ERR_clear_error();
        return {};
    }
    plain.resize(size);
    return plain;
}

// Asio owns the sockets. Integrate their readability with the GUI dispatcher,
// without a polling timer or a thread per interface. On wildcard listeners use
// packet info to distinguish NICs even when their IPv4 subnets overlap.
struct DatagramSocket {
    udp::socket socket{riwo::io_context()};
    std::unique_ptr<QSocketNotifier> ready;
#ifdef Q_OS_WIN
    LPFN_WSARECVMSG receiveMessage = nullptr;
#endif
    bool bind(address_v4 ip, quint16 port, bool shared = false)
    {
        riwo::error_code error;
        socket.open(udp::v4(),error);
        if (error || !preventSocketInheritance(qintptr(socket.native_handle()))) return false;
        if (shared) {
            socket.set_option(udp::socket::reuse_address(true),error);
            if (error) return false;
        }
        socket.bind({ip,port},error);
        if (error) return false;
        socket.non_blocking(true,error);
        if (error) return false;
#if defined(IP_PKTINFO)
        if (ip.is_unspecified()) {
            const int enable = 1;
            if (setsockopt(socket.native_handle(),IPPROTO_IP,IP_PKTINFO,
                           reinterpret_cast<const char*>(&enable),sizeof(enable))!=0) return false;
#ifdef Q_OS_WIN
            GUID guid = WSAID_WSARECVMSG;
            DWORD count = 0;
            if (WSAIoctl(socket.native_handle(),SIO_GET_EXTENSION_FUNCTION_POINTER,&guid,sizeof(guid),
                         &receiveMessage,sizeof(receiveMessage),&count,nullptr,nullptr)!=0) return false;
#endif
        }
#endif
        return true;
    }

    bool send(const QByteArray& data, const udp::endpoint& target)
    {
        if (data.isEmpty()) return false;
        riwo::error_code error;
        return socket.send_to(asio::buffer(data.constData(),data.size()),target,0,error)==data.size() && !error;
    }

    int receive(char* buffer, int length, udp::endpoint& from, unsigned& index, bool wildcard)
    {
#if defined(IP_PKTINFO)
        if (wildcard) {
#ifdef Q_OS_WIN
            WSABUF body{ULONG(length),buffer};
            alignas(WSACMSGHDR) char control[WSA_CMSG_SPACE(sizeof(IN_PKTINFO))];
            WSAMSG msg{from.data(),int(from.capacity()),&body,1,{sizeof(control),control},0};
            DWORD count = 0;
            if (receiveMessage(socket.native_handle(),&msg,&count,nullptr,nullptr)!=0) return -1;
            for (auto c=WSA_CMSG_FIRSTHDR(&msg); c; c=WSA_CMSG_NXTHDR(&msg,c))
                if (c->cmsg_level==IPPROTO_IP && c->cmsg_type==IP_PKTINFO)
                    index = reinterpret_cast<const IN_PKTINFO*>(WSA_CMSG_DATA(c))->ipi_ifindex;
#else
            iovec body{buffer,size_t(length)};
            alignas(cmsghdr) char control[CMSG_SPACE(sizeof(in_pktinfo))];
            msghdr msg{};
            msg.msg_name = from.data();
            msg.msg_namelen = from.capacity();
            msg.msg_iov = &body;
            msg.msg_iovlen = 1;
            msg.msg_control = control;
            msg.msg_controllen = sizeof(control);
            const auto count = recvmsg(socket.native_handle(),&msg,0);
            if (count<0) return -1;
            for (auto c=CMSG_FIRSTHDR(&msg); c; c=CMSG_NXTHDR(&msg,c))
                if (c->cmsg_level==IPPROTO_IP && c->cmsg_type==IP_PKTINFO)
                    index = reinterpret_cast<const in_pktinfo*>(CMSG_DATA(c))->ipi_ifindex;
#endif
            return index ? int(count) : 0;
        }
#endif
        riwo::error_code error;
        auto count = socket.receive_from(asio::buffer(buffer,length),from,0,error);
        return error ? -1 : int(count);
    }

    void listen(const Network& net, bool wildcard, auto callback)
    {
        ready = std::make_unique<QSocketNotifier>(qintptr(socket.native_handle()),QSocketNotifier::Read);
        QObject::connect(ready.get(),&QSocketNotifier::activated,ready.get(),[this,net,wildcard,callback] {
            for (int i=0; i<32; ++i) {
                char data[576];
                udp::endpoint sender;
                unsigned index = 0;
                const int n = receive(data,sizeof(data),sender,index,wildcard);
                if (n<0) break;
                if (n && net.accepts(sender.address().to_v4(),index)) callback(QByteArray(data,n),sender);
            }
        });
    }
};
} // namespace

struct Responder::Sockets {
    DatagramSocket listener, outgoing;
    quint16 port = 0;
};

Responder::Responder(QObject* parent) : QObject(parent) {}
Responder::~Responder() = default;
quint16 Responder::localPort() const { return sockets ? sockets->port : 0; }

bool Responder::start(const Network& net, quint16 httpPort, const QString& id, quint16 udpPort,
                      const QByteArray& fingerprint, qint64 revision)
{
    stop();
    const auto ip = net.ip;
    auto pair = std::make_unique<Sockets>();
    if (!validId(id) || !httpPort || !pair->outgoing.bind(ip,0) ||
        !pair->listener.bind(ip.is_loopback() ? ip : address_v4::any(),udpPort,true)) return false;
    riwo::error_code error;
    pair->port = pair->listener.socket.local_endpoint(error).port();
    if (error) return false;
    if (net.multicast) pair->listener.socket.set_option(asio::ip::multicast::join_group(group,ip),error);
    sockets = std::move(pair);
    announcement = {{"name",localName()},{"id",id},{"port",int(httpPort)},{"revision",revision-1}};
    if (!fingerprint.isEmpty()) announcement.insert("tls",QString::fromLatin1(fingerprint));
    manifestChanged();
    sockets->listener.listen(net,!ip.is_loopback(),[this,secure=!fingerprint.isEmpty()](const auto& data,const auto& sender) {
        if (secure) sockets->outgoing.send(seal(data,reply),sender);
        else if (data.size()==signature.size()+nonceBytes && data.startsWith(signature))
            sockets->outgoing.send(data+reply,sender);
    });
    return true;
}

void Responder::manifestChanged()
{
    if (announcement.isEmpty()) return;
    announcement.insert("revision",announcement.value("revision").toInteger()+1);
    reply = QJsonDocument(announcement).toJson(QJsonDocument::Compact);
}

void Responder::stop()
{
    sockets.reset();
    announcement = {};
    reply.clear();
}

struct Search::Channel {
    Network net;
    DatagramSocket socket;
    QByteArray plain, probe;
    Key key{nullptr,EVP_PKEY_free};
};

Search::~Search() = default;
Search::Search(const QList<Network>& networks, Found found, quint16 udpPort, bool encryptedOnly)
    : encryptedOnly(encryptedOnly), udpPort(udpPort)
{
    for (const auto& net : networks) {
        auto channel = std::make_unique<Channel>();
        auto& socket = channel->socket;
        const auto ip = net.ip;
        if (!socket.bind(ip,0)) continue;
        riwo::error_code error;
        socket.socket.set_option(asio::socket_base::broadcast(true),error);
        if (net.multicast) {
            socket.socket.set_option(asio::ip::multicast::outbound_interface(ip),error);
            socket.socket.set_option(asio::ip::multicast::hops(1),error);
        }
        channel->net = net;
        socket.listen(net,false,[c=channel.get(),found](const QByteArray& data,const udp::endpoint& from) {
            const bool plain = !c->plain.isEmpty() && data.startsWith(c->plain);
            const auto body = plain ? data.mid(c->plain.size()) : openReply(c->key,c->probe,data);
            if (body.isEmpty() || body.size()>512) return;
            const auto record = QJsonDocument::fromJson(body).object();
            const auto id = record.value("id").toString();
            const int portNumber = record.value("port").toInt();
            if (!validId(id) || portNumber<1024 || portNumber>65535) return;
            const auto revision = record.value("revision").toInteger();
            const auto tls = record.value("tls").toString();
            static const QRegularExpression digest(R"(\A[0-9a-f]{64}\z)");
            if ((!plain || record.contains("tls")) && !digest.match(tls).hasMatch()) return;
            found({from.address().to_v4(),quint16(portNumber),
                   deviceName(record.value("name").toString()),id,revision>0 ? revision : 0,tls.toLatin1()});
        });
        channels.push_back(std::move(channel));
    }
}

bool Search::query()
{
    bool sent = false;
    for (auto& channel : channels) {
        const auto& net = channel->net;
        const auto target = net.ip.is_loopback() ? net.ip : net.broadcast;
        channel->probe = makeProbe(channel->key);
        if (!encryptedOnly) channel->plain = signature+QUuid::createUuid().toRfc4122();
        auto send = [&](address_v4 address) {
            const udp::endpoint dest(address,udpPort);
            if (!encryptedOnly) sent |= channel->socket.send(channel->plain,dest);
            sent |= channel->socket.send(channel->probe,dest);
        };
        if (!target.is_unspecified()) send(target);
        if (net.multicast) send(group);
    }
    return sent;
}
} // namespace drop::nearby
