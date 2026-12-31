#include "network/nearby.h"
#include "app/controller.h"
#include <QFile>
#include <QNetworkDatagram>
#include <QUdpSocket>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QJsonArray>
#include "share/relay.h"
#include <QCoreApplication>
#include <QNetworkAccessManager>
#include "testpeer.h"
#include <QNetworkProxy>
#include <QWebSocket>
#include <QSslConfiguration>
#include <QTcpSocket>
#include <QTest>
#include <asio/ip/tcp.hpp>
#include <iostream>
#include <optional>

using namespace std::chrono_literals;
namespace net = drop::nearby;
void check(bool ok, const char* why)
{
    if (!ok) throw std::runtime_error(why);
}

// Inspect actual UDP frames. Forward them unchanged except for deliberate
// corruption, so a plaintext echo or an earlier search cannot pass as HPKE.
void encryptedDiscovery(const net::Network& loopback)
{
    QUdpSocket wire;
    check(wire.bind(QHostAddress::LocalHost,0),"capture discovery");
    const QByteArray pin(64,'a');
    const QString id(24,'b');
    net::Responder server;
    check(server.start(loopback,12345,id,0,pin),"encrypted responder");
    int accepted = 0;
    net::Search search({loopback},[&](const auto& d) {
        check(d.fingerprint==pin && d.id==id && d.endpoint().scheme()=="https","encrypted endpoint");
        ++accepted;
    },wire.localPort(),true);
    auto receive = [&] {
        check(QTest::qWaitFor([&] { return wire.hasPendingDatagrams(); }),"captured packet");
        return wire.receiveDatagram();
    };
    check(search.query(),"encrypted probe");
    const auto query = receive();
    check(query.data().size()==36 && !query.data().contains("RiwoDrop/2") && !wire.hasPendingDatagrams(),
          "only a version and ephemeral public key");
    wire.writeDatagram("RiwoDrop/2 "+QByteArray(16,'x'),QHostAddress::LocalHost,server.localPort());
    QTest::qWait(80);
    check(!wire.hasPendingDatagrams(),"encrypted service ignores plaintext discovery");
    wire.writeDatagram(query.data(),QHostAddress::LocalHost,server.localPort());
    const auto reply = receive().data();
    check(!reply.contains(pin) && !reply.contains(id.toLatin1()) && !reply.contains("\"port\""),
          "no cleartext identity, port or pin");
    auto send = [&](const QByteArray& packet) {
        wire.writeDatagram(packet,query.senderAddress(),query.senderPort());
    };
    auto damaged = reply;
    damaged.back() ^= 1;
    send(damaged);
    send(query.data()+QJsonDocument(QJsonObject{{"id",id},{"port",12345}}).toJson());
    QTest::qWait(80);
    check(!accepted,"reject corrupted or plaintext discovery");
    send(reply);
    check(QTest::qWaitFor([&] { return accepted==1; }),"valid sealed announcement");
    check(search.query() && receive().data()!=query.data(),"rotate recipient key");
    send(reply);
    QTest::qWait(80);
    check(accepted==1,"ignore previous round");
}

// Two isolated /24 subnets with real UDP discovery and HTTP downloads on loopback.
void aggregate(const net::Network& loopback)
{
    QTemporaryDir dir;
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
    auto wait = [](auto condition, const char* message) {
        check(QTest::qWaitFor(condition,6500),message);
    };
    drop::State a,b;
    QObject owner;
    auto observe = [&](drop::State& out) {
        return [&](const drop::State& state,QString,bool) {
            QMetaObject::invokeMethod(&owner,[&out,state] { out = state; },Qt::QueuedConnection);
        };
    };
    drop::Relay first(observe(a)), second(observe(b));
    first.listen("127.0.0.2",60s);
    second.listen("127.0.1.3",60s);
    first.note("same");
    second.note("same");
    wait([&]{ return !a.items.empty() && !b.items.empty(); },"LAN fixtures");
    net::Network lan = loopback;
    lan.id = "ethernet";
    lan.prefix = 24;
    auto wifi = lan;
    wifi.id = "wifi";
    wifi.ip = asio::ip::make_address_v4("127.0.1.1");
    QList adapters{lan,wifi};
    QUdpSocket queryA, queryB, left, right;
    check(queryA.bind(QHostAddress(lan.ip.to_uint()),0,QUdpSocket::DontShareAddress) &&
          queryB.bind(QHostAddress(wifi.ip.to_uint()),queryA.localPort(),QUdpSocket::DontShareAddress) &&
          left.bind(QHostAddress(a.address),0) && right.bind(QHostAddress(b.address),0),"UDP segments");
    auto forward = [&](QUdpSocket& query,QUdpSocket& peer,const drop::State& state) {
        QObject::connect(&query,&QUdpSocket::readyRead,&owner,[&] {
            while (query.hasPendingDatagrams()) {
                auto packet = query.receiveDatagram();
                QJsonObject info{{"name","Workstation"},{"id",state.discoveryId},{"port",int(state.lan.value(state.address).port)}};
                const auto response = packet.data()+QJsonDocument(info).toJson(QJsonDocument::Compact);
                peer.writeDatagram(response,packet.senderAddress(),packet.senderPort());
                query.writeDatagram(response,packet.senderAddress(),packet.senderPort()); // Ignore self.
            }
        });
    };
    forward(queryA,left,a);
    forward(queryB,right,b);
    drop::Controller client({[&]{ return adapters; },queryA.localPort(),120,1200});
    client.note("my file");
    wait([&]{ return client.downloads.files().size()==2 && client.shared().size()==1; },"two subnets before sharing");
    check(client.session()["link"].toString().isEmpty(),"receive without publishing a session");
    adapters.removeLast();
    wait([&]{ return client.downloads.files().size()==1; },"remove second subnet");
    client.start(lan.address(),lan.id);
    wait([&]{ return !client.session()["link"].toString().isEmpty(); },"start on Ethernet only");
    const auto link = client.session()["link"].toUrl();
    adapters.append(wifi);
    wait([&]{ return client.downloads.files().size()==2; },"discover hotplugged Wi-Fi while publishing on Ethernet");
    check(client.session()["link"].toUrl()==link,"new network keeps the active web URL");
    adapters.removeFirst();
    wait([&]{ return client.session()["link"].toString().isEmpty() && client.downloads.files().size()==1 &&
                     client.downloads.files().first().toMap()["source"].toString().contains(b.address); },
         "Wi-Fi discovery continues with Ethernet unplugged");
    adapters.append(lan);
    wait([&]{ return client.session()["link"].toUrl()==link && client.downloads.files().size()==2; },
         "reconnect the selected adapter without rotating the session");
    const auto files = client.downloads.files();
    check(files.first().toMap()["source"]!=files.last().toMap()["source"],"same hostname disambiguated by IP");
    QNetworkAccessManager browser;
    browser.setProxy(QNetworkProxy::NoProxy);
    auto get = [&](QString url) {
        auto reply = browser.get(QNetworkRequest(QUrl(url)));
        wait([&]{ return reply->isFinished(); },"browser manifest");
        reply->deleteLater();
        return reply->readAll();
    };
    const auto data = get(client.session()["link"].toString()+"/files");
    const auto list = QJsonDocument::fromJson(data).object()["files"].toArray();
    check(list.size()==3 && !data.contains(a.link.toLatin1()) && !data.contains(b.link.toLatin1()),
          "web sees host and both LAN shares without session keys");
    check(files.first().toMap()["note"]=="same" && files.first().toMap()["completeNote"].toBool() &&
          list.at(1).toObject()["note"]=="same","LAN note excerpt reaches desktop and browser");
    check(get(list.at(1).toObject()["url"].toString())=="same","browser LAN download");
    client.downloads.setDefaultFolder(QUrl::fromLocalFile(dir.path()));
    for (const auto& file : files) client.downloads.start(file.toMap()["key"].toString());
    wait([&]{
        const auto conflict = client.downloads.conflict();
        if (!conflict.isEmpty()) client.downloads.resolveConflict(conflict["id"].toString(),"number");
        return client.downloads.finished().size()==2;
    },"multi-host queue");
    {
        QSettings settings(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
        check(!settings.value("download/records").toByteArray().contains("\"note\":"),
              "note excerpt is not stored in settings");
        drop::Downloads reopened;
        check(reopened.finished().size()==2 && reopened.finished().first().toMap()["note"]=="same",
              "saved note previews restored from local files");
    }
    first.remove(a.items.first().id);
    wait([&]{ return client.downloads.files().size()==1; },"legacy peer withdrawal without revision");
    second.stop();
    wait([&]{ return client.downloads.files().isEmpty(); },"withdraw and stop");
    check(client.downloads.finished().size()==2,"keep both copies");
}

// Check the actual controller-to-responder wiring, including a rotated session.
void revisions(net::Network loopback)
{
    QTemporaryDir dir;
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
    loopback.ip = asio::ip::make_address_v4("127.0.0.2");
    QUdpSocket reserve;
    check(reserve.bind(QHostAddress(loopback.ip.to_uint()),0),"reserve discovery port");
    const auto port = reserve.localPort();
    reserve.close();
    drop::Controller sender({[loopback]{ return QList{loopback}; },port});
    sender.start(loopback.address());
    check(QTest::qWaitFor([&]{ return sender.session()["discoverable"].toBool(); }),"start LAN sharing");
    std::optional<net::Device> found;
    net::Search search({loopback},[&](const auto& device) { found = device; },port);
    auto query = [&] {
        found.reset();
        check(search.query() && QTest::qWaitFor([&]{ return found.has_value(); }),"revision reply");
        return *found;
    };
    const auto first = query();
    check(first.revision==1,"initial revision");
    sender.allowUploads(false);
    check(QTest::qWaitFor([&]{ return !sender.session()["uploads"].toBool(); }),"policy changed");
    check(query().revision==first.revision,"policy is not a LAN file change");
    sender.note("revision");
    check(QTest::qWaitFor([&]{ return sender.shared().size()==1; }),"publish");
    check(query().revision==2,"new file advertised");
    sender.remove(sender.shared().first().toMap()["id"].toString());
    check(QTest::qWaitFor([&]{ return sender.shared().isEmpty(); }),"withdraw");
    check(query().revision==3,"withdrawal advertised");
    const auto old = sender.session()["link"];
    sender.renew();
    check(QTest::qWaitFor([&]{ return sender.session()["link"]!=old; }),"rotate");
    const auto next = query();
    check(next.id!=first.id && next.revision==1,"session-scoped revision");
}

void publishAcrossNetworks(net::Network lan, bool https)
{
    QTemporaryDir dir;
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
    lan.id = "ethernet";
    lan.prefix = 24;
    auto wifi = lan;
    wifi.id = "wifi";
    wifi.ip = asio::ip::make_address_v4("127.0.1.1");
    QList adapters{lan};
    QUdpSocket reserve;
    check(reserve.bind(QHostAddress(lan.ip.to_uint()),0),"reserve discovery port");
    const auto port = reserve.localPort();
    reserve.close();
    drop::Controller sender({[&]{ return adapters; },port,100});
    sender.setHttps(https);
    sender.note("on both networks");
    sender.start(lan.address(),lan.id);
    auto waitFor = [&](int count) {
        check(QTest::qWaitFor([&]{ return sender.session()["appCount"].toInt()==count &&
                                          sender.shared().size()==1; }),"active discovery interfaces");
    };
    waitFor(1);
    const auto web = sender.session()["link"].toUrl();
    auto discover = [&](const net::Network& net) {
        std::optional<net::Device> result;
        net::Search search({net},[&](const auto& device) { result = device; },port);
        check(search.query() && QTest::qWaitFor([&]{ return result.has_value(); }),"discover selected segment");
        check(result->ip==net.ip && result->fingerprint.isEmpty()!=https,"per-network endpoint");
        return *result;
    };
    const auto a = discover(lan);
    adapters.append(wifi);
    waitFor(2);
    const auto b = discover(wifi);
    check(a.id==b.id && a.port!=web.port() && sender.session()["link"].toUrl()==web &&
          discover(lan).endpoint()==a.endpoint(),"hotplug only adds a read-only endpoint");
    const auto file = sender.shared().first().toMap()["id"].toString();
    auto fetch = [&](const net::Device& peer, const QString& path, int expected) {
        QNetworkAccessManager client;
        client.setProxy(QNetworkProxy::NoProxy);
        auto url = peer.endpoint();
        url.setPath(path);
        auto reply = client.get(QNetworkRequest(url));
        drop::verifyPeer(reply,peer.fingerprint);
        check(QTest::qWaitFor([&]{ return reply->isFinished(); }),"App HTTP response");
        check(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()==expected,
              "only App routes on the discovery port");
        return reply->readAll();
    };
    auto read = [&](const net::Device& peer) {
        check(fetch(peer,peer.endpoint().path()+"/files",200).contains(file.toLatin1()) &&
              fetch(peer,peer.endpoint().path()+"/get/"+file,200)=="on both networks",
              "manifest and download on this network");
        fetch(peer,web.path(),404);
        fetch(peer,web.path()+"/files",404);
    };
    read(a);
    read(b);
    auto otherWeb = web;
    otherWeb.setHost(wifi.address());
    QNetworkAccessManager browser;
    browser.setProxy(QNetworkProxy::NoProxy);
    auto unavailable = browser.get(QNetworkRequest(otherWeb));
    drop::verifyPeer(unavailable,sender.session()["fingerprint"].toByteArray());
    check(QTest::qWaitFor([&]{ return unavailable->isFinished(); }) && unavailable->error(),
          "web link cannot be opened on another interface");
    sender.start(wifi.address(),wifi.id);
    check(QTest::qWaitFor([&]{ return sender.session()["link"].toUrl().host()=="127.0.1.1"; }) &&
          discover(lan).endpoint()==a.endpoint() && discover(wifi).endpoint()==b.endpoint(),
          "changing the web network preserves both App endpoints");
    adapters.removeLast();
    waitFor(1);
    check(sender.session()["link"].toString().isEmpty() && discover(lan).endpoint()==a.endpoint(),
          "web adapter lost, independent App listener stays up");
    read(a);
    adapters.append(wifi);
    waitFor(2);
    const auto reconnected = discover(wifi);
    read(reconnected);
    sender.power();
    check(QTest::qWaitFor([&]{ return !sender.session()["running"].toBool(); }),"stop sharing");
    for (const auto& peer : {a,reconnected}) {
        QTcpSocket socket;
        socket.setProxy(QNetworkProxy::NoProxy);
        socket.connectToHost(QHostAddress(peer.ip.to_uint()),peer.port);
        check(!socket.waitForConnected(200),"stop closes all App ports");
    }
}

void hotplug(net::Network nic)
{
    QTemporaryDir dir;
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
    QSettings settings(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    settings.setValue("share/address","all");
    settings.setValue("network/https",true);
    settings.sync();
    nic.id = "usb";
    nic.ip = asio::ip::make_address_v4("127.0.0.2");
    QList adapters{nic};
    net::Config config{[&]{ return adapters; },0,100};
    {
        drop::Controller client(config);
        check(!settings.contains("share/address") && !client.session()["running"].toBool(),
              "legacy all-adapters setting never starts a listener");
        client.start("127.0.0.2",nic.id);
        check(QTest::qWaitFor([&]{ return client.session()["discoverable"].toBool(); }),"start on USB");
        const auto first = client.session()["link"].toUrl();
        const auto originalFingerprint = client.session()["fingerprint"];
        adapters[0].ip = asio::ip::make_address_v4("127.0.0.5");
        check(QTest::qWaitFor([&]{ return client.session()["link"].toUrl().host()=="127.0.0.5"; }),"new lease");
        const auto moved = client.session()["link"].toUrl();
        const auto fingerprint = client.session()["fingerprint"].toByteArray();
        check(moved.scheme()=="https" && moved.path()==first.path() && fingerprint.size()==64 &&
              fingerprint!=originalFingerprint.toByteArray(),"renew certificate for new DHCP address");
        QNetworkAccessManager browser;
        browser.setProxy(QNetworkProxy::NoProxy);
        auto response = browser.get(QNetworkRequest(moved));
        drop::verifyPeer(response,fingerprint);
        check(QTest::qWaitFor([&]{ return response->isFinished(); }) && !response->error() &&
              response->readAll().contains("wss://"),"reconnected HTTPS endpoint");
    }
    adapters.clear();
    {
        // An older updater can still own the saved port when the new app starts.
        asio::io_context io;
        const auto port = quint16(settings.value("share/port").toUInt());
        asio::ip::tcp::acceptor occupied(io,{nic.ip,port},true);
        drop::Controller client(config);
        check(QTest::qWaitFor([&]{ return client.session()["running"].toBool(); }) &&
              client.session()["link"].toString().isEmpty(),"wait for saved adapter after restart");
        adapters.append(nic);
        check(QTest::qWaitFor([&]{ return client.session()["link"].toUrl().host()=="127.0.0.2"; }),
              "restore by identity after address change");
        const auto link = client.session()["link"].toUrl();
        check(link.port()!=port && settings.value("share/port").toInt()==link.port(),
              "restore on a free port when the old listener is still open");
        QNetworkAccessManager browser;
        browser.setProxy(QNetworkProxy::NoProxy);
        auto page = browser.get(QNetworkRequest(link));
        drop::verifyPeer(page,client.session()["fingerprint"].toByteArray());
        check(QTest::qWaitFor([&]{ return page->isFinished(); }) && !page->error() &&
              page->readAll().contains("wss://"),"restored HTTPS share serves the new page");
        adapters.clear();
        check(QTest::qWaitFor([&]{ return client.session()["link"].toString().isEmpty(); }),"remove USB");
        client.power();
        check(QTest::qWaitFor([&]{ return !client.session()["running"].toBool(); }),"stop while disconnected");
        adapters.append(nic);
        check(QTest::qWaitFor([&]{ return client.addresses().size()==1; }),"detect USB after stop");
        QTest::qWait(250);
        check(!client.session()["running"].toBool() && !settings.contains("share/address"),
              "manual stop prevents automatic reactivation");
    }
}

int main(int argc,char** argv)
try {
    QCoreApplication app(argc,argv);
    drop::State state;
    QStringList errors;
    drop::Relay sender([&](const auto& snapshot,QString message,bool error) {
        QMetaObject::invokeMethod(&app,[&,snapshot,message,error] {
            state = snapshot;
            if (error || message.startsWith("发送中断")) errors.append(message);
        },Qt::QueuedConnection);
    });
    auto wait = [](auto condition, const char* why) {
        check(QTest::qWaitFor(condition,5000),why);
    };
    net::Network loopback;
    loopback.ip = asio::ip::address_v4::loopback();
    loopback.prefix = 8;
    encryptedDiscovery(loopback);
    net::Responder responder;
    auto start = [&](std::chrono::seconds life) {
        const auto old = state.link;
        sender.listen("127.0.0.1",life);
        wait([&] { return !state.discoveryId.isEmpty() && state.link!=old; },"share start");
        check(responder.start(loopback,state.lan.value(state.address).port,state.discoveryId,0),"UDP bind");
    };
    start(60s);
    std::optional<net::Device> found;
    net::Search search({loopback},[&](const auto& device) { found = device; },responder.localPort());
    check(search.query(),"discovery packet sent");
    wait([&] { return found.has_value(); },"discovery reply");
    check(found->ip==asio::ip::address_v4::loopback() && found->port==state.lan.value(state.address).port &&
          found->id==state.discoveryId && !state.link.contains(found->id),"public device record");

    sender.note("Riwo Drop");
    wait([&] { return state.items.size()==1; },"sender file");
    QNetworkAccessManager browser;
    browser.setProxy(QNetworkProxy::NoProxy);
    auto read = [&](const QString& path) {
        auto reply = browser.get(QNetworkRequest(QUrl(found->endpoint().toString()+path)));
        wait([&] { return reply->isFinished(); },"LAN read");
        reply->deleteLater();
        return reply->readAll();
    };
    const auto files = read("/files");
    check(files.contains(state.items.first().id.toLatin1()) && !files.contains(state.link.toLatin1()),
          "read-only discovery manifest");
    const auto path = "/get/"+state.items.first().id;
    check(read(path)=="Riwo Drop","no pairing needed");
    {
        QNetworkAccessManager direct;
        direct.setProxy(QNetworkProxy::NoProxy);
        QNetworkRequest request(QUrl(state.link+path));
        request.setAttribute(QNetworkRequest::Http2DirectAttribute,true);
        auto reply = direct.get(request);
        wait([&] { return reply->isFinished(); },"cleartext HTTP/2 request");
        check(reply->attribute(QNetworkRequest::Http2WasUsedAttribute).toBool() &&
              reply->readAll()=="Riwo Drop","HTTP/2 prior knowledge serves the shared file");
    }
    // Close the GET before the receiver can buffer the entire response.
    QTemporaryDir dir;
    QFile large(dir.filePath("interrupted.bin"));
    constexpr int length = 12*1024*1024;
    check(large.open(QIODevice::WriteOnly) && large.write(QByteArray(length,'a'))==length,"large fixture");
    large.close();
    sender.share(large.fileName());
    wait([&] { return state.items.size()==2; },"second file shared");
    const auto id = state.items.first().id;
    auto transfer = browser.get(QNetworkRequest(QUrl(found->endpoint().toString()+"/get/"+id)));
    transfer->setReadBufferSize(1024);
    wait([&] { return transfer->bytesAvailable()>0; },"download started");
    check(!transfer->isFinished() && transfer->header(QNetworkRequest::ContentLengthHeader).toInt()==length,
          "partial response");
    transfer->abort();
    transfer->deleteLater();
    check(read(path)=="Riwo Drop","sender still available after receiver cancellation");
    sender.remove(id);
    wait([&] { return state.items.size()==1; },"large fixture removed");
    check(errors.isEmpty(),"no sender error for receiver cancellation");

    sender.remove(state.items.first().id);
    wait([&] { return state.items.isEmpty(); },"removed");
    check(read(path)!="Riwo Drop","revoked");
    start(60s);
    check(!read("/files").contains("\"files\""),"rotation invalidates discovery endpoint");
    responder.stop();
    sender.listen("127.0.0.1",60s,true,0,true);
    wait([&] { return state.link.startsWith("https://") || !errors.isEmpty(); },"HTTPS start");
    if (!errors.isEmpty()) std::cerr << errors.last().toStdString() << '\n';
    const auto appEndpoint = state.lan.value(state.address);
    check(state.fingerprint.size()==64 && appEndpoint.fingerprint.size()==64 &&
          responder.start(loopback,appEndpoint.port,state.discoveryId,0,appEndpoint.fingerprint),"HTTPS discovery");
    std::optional<net::Device> secure;
    net::Search encrypted({loopback},[&](const auto& device) { secure = device; },responder.localPort(),true);
    check(encrypted.query(),"HTTPS query");
    wait([&] { return secure.has_value(); },"HTTPS reply");
    check(secure->endpoint().scheme()=="https" && secure->fingerprint==appEndpoint.fingerprint,"TLS fingerprint");
    drop::NetworkOptions options;
    options.encryptedOnly = true;
    options.proxy = "direct";
    drop::HttpClient pinned(options);
    auto fetch = [&](QUrl url,QByteArray digest,bool expected) {
        auto reply = pinned.get({url,2500},digest);
        wait([&]{ return reply->isFinished(); },"Riwo pinned request");
        check((reply->error==drop::HttpReply::NoError && reply->readAll().contains("files"))==expected,
              "HTTPS requires the advertised certificate");
        reply->deleteLater();
    };
    auto address = QUrl(secure->endpoint().toString()+"/files");
    fetch(address,appEndpoint.fingerprint,true);
    fetch(address,QByteArray(64,'0'),false);
    fetch(address,{},false);
    address.setScheme("http");
    fetch(address,{},false);
    QNetworkAccessManager tlsClient;
    tlsClient.setProxy(QNetworkProxy::NoProxy);
    auto manifest = tlsClient.get(QNetworkRequest(QUrl(secure->endpoint().toString()+"/files")));
    drop::verifyPeer(manifest,appEndpoint.fingerprint);
    wait([&] { return manifest->isFinished(); },"TLS request");
    if (manifest->error()) qWarning()<<manifest->errorString();
    check(!manifest->error() && manifest->readAll().contains("files"),"TLS read");
    check(manifest->attribute(QNetworkRequest::Http2WasUsedAttribute).toBool(),"default HTTPS negotiates HTTP/2");
    QNetworkRequest page(QUrl(state.link));
    const auto origin = page.url().adjusted(QUrl::RemovePath).toString();
    page.setRawHeader("Origin",origin.toLatin1());
    auto html = tlsClient.get(page);
    drop::verifyPeer(html,state.fingerprint);
    wait([&] { return html->isFinished(); },"TLS browser page");
    check(!html->error() && html->readAll().contains("wss://"),"accept only the serving HTTPS origin");
    QWebSocket live(origin);
    live.setProxy(QNetworkProxy::NoProxy);
    QObject::connect(&live,&QWebSocket::sslErrors,[&](const QList<QSslError>& errors) {
        if (live.sslConfiguration().peerCertificate().digest(QCryptographicHash::Sha256).toHex()==state.fingerprint)
            live.ignoreSslErrors(errors);
    });
    auto socketUrl = QUrl(state.link+"/live");
    socketUrl.setScheme("wss");
    live.open(socketUrl);
    wait([&] { return live.isValid() && state.clients==1; },"WSS receiver connected");
    live.close();
    QNetworkAccessManager wrong;
    auto invalid = wrong.get(QNetworkRequest(QUrl(state.link)));
    drop::verifyPeer(invalid,QByteArray(64,'0'));
    wait([&] { return invalid->isFinished(); },"reject other certificates");
    check(invalid->error()!=QNetworkReply::NoError,"wrong fingerprint rejected");
    sender.share(large.fileName());
    wait([&] { return state.items.size()==1; },"TLS share");
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
    drop::Downloads parallel;
    drop::Remote remote{state.items.first(),secure->endpoint(),"test",appEndpoint.fingerprint};
    auto limit = std::make_shared<drop::Bandwidth>();
    limit->set(8192);
    sender.setLimits(std::make_shared<drop::Bandwidth>(),limit);
    parallel.setAvailable({remote});
    QElapsedTimer elapsed;
    elapsed.start();
    parallel.start(remote.key(),QUrl::fromLocalFile(dir.path()));
    wait([&]{ return !parallel.conflict().isEmpty(); },"existing sender file prompts before transfer");
    parallel.resolveConflict(parallel.conflict()["id"].toString(),"number");
    wait([&] { return parallel.progress()["current"].toLongLong()>0; },"parallel ranges started");
    parallel.togglePause(remote.key());
    wait([&] { return parallel.progress()["paused"].toBool(); },"pause parallel ranges");
    check(parallel.progress()["current"].toLongLong()<length,"pause before publishing");
    parallel.togglePause(remote.key());
    wait([&] { return !parallel.finished().isEmpty(); },"parallel verified TLS download");
    check(elapsed.elapsed()>=1200,"parallel connections share the rate limit");
    check(QFileInfo(parallel.finished().first().toMap()["path"].toString()).size()==length,"full download");
    responder.stop();
    const auto previous = state.link;
    sender.listen("127.0.0.1",60s,true,0,true,false);
    wait([&] { return state.link.startsWith("https://") && state.link!=previous; },"HTTP/2 disabled");
    QNetworkAccessManager fallback;
    fallback.setProxy(QNetworkProxy::NoProxy);
    auto http1 = fallback.get(QNetworkRequest(QUrl(state.link+"/files")));
    drop::verifyPeer(http1,state.fingerprint);
    wait([&] { return http1->isFinished(); },"HTTP/1.1 request");
    check(!http1->error() && !http1->attribute(QNetworkRequest::Http2WasUsedAttribute).toBool() &&
          http1->readAll().contains("files"),"HTTP/2 off keeps HTTPS using HTTP/1.1");
    aggregate(loopback);
    revisions(loopback);
    hotplug(loopback);
    publishAcrossNetworks(loopback,false);
    publishAcrossNetworks(loopback,true);
    return 0;
} catch(const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
