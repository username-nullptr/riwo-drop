#include "network/nearbycatalog.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <QNetworkDatagram>
#include <QUdpSocket>
#include <QPointer>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <iostream>

namespace net = drop::nearby;
void check(bool ok, const char* why)
{
    if (!ok) throw std::runtime_error(why);
}

void wait(auto condition, const char* why)
{
    check(QTest::qWaitFor(condition,3500),why);
}

QByteArray manifest(const QString& name, bool image = false)
{
    QJsonArray files;
    if (!name.isEmpty()) {
        QJsonObject file{{"id",QString(24,'a')},{"name",name},{"size",42},{"sha256",QString(64,'b')}};
        if (image) file.insert("imageFile",true);
        files.append(file);
    }
    return QJsonDocument(QJsonObject{{"host",QString(32,'c')},{"files",files}}).toJson();
}

// The search runs on .1 and receives a real response from .2. Discovery and
// HTTP can fail independently, and a response can be delayed across revisions.
struct Peer {
    const QHostAddress address{"127.0.0.2"};
    QUdpSocket queries, replies;
    QTcpServer server;
    QString id = QString(24,'d');
    int heartbeats = 0, requests = 0, revision = 1, status = 200;
    bool online = true, hold = false;
    QByteArray body = manifest("one");
    QPointer<QTcpSocket> held;

    Peer()
    {
        check(queries.bind(QHostAddress::LocalHost,0) && replies.bind(address,0) &&
              server.listen(address,0),"loopback sockets");
        QObject::connect(&queries,&QUdpSocket::readyRead,&queries,[this] {
            while (queries.hasPendingDatagrams()) {
                const auto query = queries.receiveDatagram();
                if (!online) continue;
                ++heartbeats;
                QJsonObject data{{"id",id},{"port",server.serverPort()},{"revision",revision}};
                const auto packet = query.data()+QJsonDocument(data).toJson(QJsonDocument::Compact);
                replies.writeDatagram(packet,query.senderAddress(),query.senderPort());
            }
        });
        QObject::connect(&server,&QTcpServer::newConnection,&server,[this] {
            while (auto socket = server.nextPendingConnection()) {
                QObject::connect(socket,&QTcpSocket::disconnected,socket,&QObject::deleteLater);
                QObject::connect(socket,&QTcpSocket::readyRead,socket,[this,socket] {
                    if (!socket->peek(8192).contains("\r\n\r\n")) return;
                    const auto request = socket->readAll();
                    ++requests;
                    if (!request.startsWith("GET /lan/"+id.toLatin1()+"/files ")) respond(socket,404,{});
                    else if (hold) held = socket;
                    else respond(socket,status,body);
                });
            }
        });
    }

    static void respond(QTcpSocket* socket, int status, const QByteArray& body)
    {
        socket->write("HTTP/1.1 "+QByteArray::number(status)+" Response\r\nConnection: close\r\nContent-Length: "+
                      QByteArray::number(body.size())+"\r\n\r\n"+body);
        socket->disconnectFromHost();
    }

    net::Config config(int recheck = 30000) const
    {
        net::Network local;
        local.ip = asio::ip::address_v4::loopback();
        local.prefix = 8;
        return {[local]{ return QList{local}; },queries.localPort(),60,1200,recheck};
    }
};

void switchEncryption()
{
    Peer peer;
    drop::NearbyCatalog catalog(peer.config());
    catalog.start("local");
    wait([&]{ return !catalog.files().isEmpty(); },"plain catalog before switch");
    const auto requests = peer.requests;
    const auto probes = peer.heartbeats;
    drop::NetworkOptions options;
    options.encryptedOnly = true;
    catalog.setNetwork(options);
    wait([&]{ return peer.heartbeats>=probes+4; },"continue discovery while encrypted");
    check(catalog.files().isEmpty() && peer.requests==requests,"no cleartext HTTP or cached plain peers");
    options.encryptedOnly = false;
    catalog.setNetwork(options);
    wait([&]{ return !catalog.files().isEmpty(); },"plain peer returns when explicitly allowed");
}

void revisions()
{
    Peer peer;
    drop::NearbyCatalog catalog(peer.config());
    QSignalSpy changes(&catalog,&drop::NearbyCatalog::filesChanged);
    catalog.start("local");
    auto current = [&](const QString& name) {
        return catalog.files().size()==1 && catalog.files().first().file.name==name;
    };
    wait([&]{ return current("one"); },"initial manifest");
    const auto base = catalog.files().first().base;
    catalog.invalidate(QUrl("http://127.0.0.2:"+QString::number(peer.server.serverPort())+"/unknown"));
    wait([&]{ return peer.heartbeats>=6; },"steady discovery");
    check(peer.requests==1,"unchanged revision and unknown endpoints do not fetch");

    peer.body = manifest("two",true);
    ++peer.revision;
    wait([&]{ return current("two"); },"revision change");
    check(catalog.files().first().file.imageFile,"remote image without an extension");
    peer.revision = 1;
    const auto count = peer.heartbeats;
    wait([&]{ return peer.heartbeats>=count+3; },"out-of-order discovery");
    check(peer.requests==2,"ignore duplicate and stale revisions");
    peer.revision = 2;

    peer.hold = true;
    catalog.invalidate(base);
    wait([&]{ return peer.held!=nullptr; },"held request");
    catalog.invalidate(base);
    catalog.invalidate(base);
    peer.hold = false;
    peer.body = manifest("three.GIF");
    Peer::respond(peer.held,200,manifest({}));
    wait([&]{ return current("three.GIF"); },"coalesced refresh");
    check(catalog.files().first().file.imageFile,"older peers use the image suffix");
    check(changes.size()==3 && peer.requests==4,"no transient withdrawal or duplicate follow-up");

    for (int status : {503,200}) {
        const int before = peer.requests;
        peer.status = status;
        peer.body = R"({"host":"cccccccccccccccccccccccccccccccc","files":null})";
        // An explicit refresh must also retry when a newer revision hasn't arrived.
        catalog.invalidate(base);
        wait([&]{ return peer.requests>=before+3; },"retry temporary or malformed response");
        check(current("three.GIF") && changes.size()==3,"failed fetch preserves last good list");
    }
    peer.body = manifest("four");
    wait([&]{ return current("four"); },"recover without a revision change");
    check(changes.size()==4,"no false withdrawal during recovery");

    for (int status : {200,404,410}) {
        peer.status = status;
        peer.body = manifest({});
        ++peer.revision;
        wait([&]{ return catalog.files().isEmpty(); }, status==200 ? "empty list" :
              status==404 ? "missing endpoint" : "expired endpoint");
        check(changes.last().first().value<drop::CatalogChange>()==drop::CatalogChange::Manifest,
              "explicit withdrawal");
        peer.status = 200;
        peer.body = manifest("back");
        ++peer.revision;
        wait([&]{ return current("back"); },"rediscover after removal");
    }
    peer.status = 503;
    ++peer.revision;
    wait([&]{ return catalog.files().isEmpty(); },"continuous HTTP failure expires stale data");
    check(changes.last().first().value<drop::CatalogChange>()==drop::CatalogChange::Offline,
          "network failure is not a revocation");
    peer.status = 200;
    wait([&]{ return current("back"); },"live peer retries after expiry");
    peer.hold = true;
    catalog.invalidate(base);
    wait([&]{ return peer.held!=nullptr; },"pending request before departure");
    peer.online = false;
    wait([&]{ return catalog.files().isEmpty() && !peer.held; },"offline peer and pending reply removed");
    check(changes.last().first().value<drop::CatalogChange>()==drop::CatalogChange::Offline,
          "discovery timeout is not a revocation");
}

void rotation()
{
    Peer peer;
    peer.revision = 12;
    auto config = peer.config();
    config.peerTimeoutMs = 7000;
    drop::NearbyCatalog catalog(config);
    catalog.start("local");
    wait([&]{ return catalog.files().size()==1; },"original session");
    const auto original = catalog.files().first();
    peer.id = QString(24,'e');
    peer.revision = 1;
    wait([&]{
        return catalog.files().size()==1 && catalog.files().first().base.path()=="/lan/"+peer.id;
    },"new endpoint wins before old discovery times out");
    check(catalog.files().first().key()==original.key() && peer.requests==3,
          "recheck previous session once and keep stable file identity");
}

void fallback()
{
    Peer peer;
    drop::NearbyCatalog catalog(peer.config(400));
    catalog.start("local");
    wait([&]{ return catalog.files().size()==1; },"fallback initial list");
    peer.body = manifest({});
    wait([&]{ return catalog.files().isEmpty(); },"periodic recheck repairs missed changes");
    check(peer.heartbeats>3 && peer.requests==2,"recheck less frequent than discovery");
}

int main(int argc, char** argv)
try {
    QCoreApplication app(argc,argv);
    switchEncryption();
    revisions();
    rotation();
    fallback();
    return 0;
} catch(const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
