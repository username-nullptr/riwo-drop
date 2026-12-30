#include "network/httpclient.h"
#include "share/relay.h"
#include <QCoreApplication>
#include <QNetworkProxy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <iostream>

namespace {
void check(bool ok,const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

void cancelBeforeHeaders()
{
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    check(server.listen(QHostAddress::LocalHost),"listen for cancellation test");
    const QUrl base(QString("http://127.0.0.1:%1").arg(server.serverPort()));
    const auto accept = [&] {
        check(QTest::qWaitFor([&]{ return server.hasPendingConnections(); }),"missing HTTP connection");
        return server.nextPendingConnection();
    };
    const auto request = [](QTcpSocket* peer,const QByteArray& start) {
        check(QTest::qWaitFor([&]{ return peer->peek(4096).contains("\r\n\r\n"); },2000) &&
              peer->readAll().startsWith(start),"request on expected connection");
    };
    drop::NetworkOptions options;
    options.proxy = "direct";
    drop::HttpClient client(options);
    auto stalled = client.get({base.resolved(QUrl("/stall"))},{});
    auto first = accept();
    request(first,"GET /stall ");
    const drop::HttpRequest next{base.resolved(QUrl("/range"))};
    auto reply = client.get(next,{});
    auto second = accept();
    request(second,"GET /range ");
    stalled->abort();
    check(stalled->error==drop::HttpReply::Cancelled &&
          QTest::qWaitFor([&]{ return first->state()==QAbstractSocket::UnconnectedState; },2000),
          "abort closes the stalled GET while the client is still alive");

    // A sibling request must survive cancellation and its connection must
    // remain reusable after a completed reply is destroyed.
    for (int i=0;i<2;++i) {
        if (i) {
            reply = client.get(next,{});
            request(second,"GET /range ");
        }
        second->write("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
        check(QTest::qWaitFor([&]{ return reply->isFinished(); },2000) &&
              reply->status==200 && reply->readAll()=="ok","sibling GET completes");
        delete reply;
    }
    auto head = client.head(next,{});
    request(second,"HEAD /range ");
    delete head;
    check(QTest::qWaitFor([&]{ return second->state()==QAbstractSocket::UnconnectedState; },2000),
          "discarding a stalled HEAD closes its connection");
}

enum class Scenario { Forward, WrongPin, WrongIp, Refuse, Stall, Cancel, Update, Direct, Environment, Bypass };

// An independent proxy on loopback. Accept only the fixture's destination.
// Inspect the CONNECT / SOCKS5 bytes before forwarding the opaque TLS stream.
struct Proxy {
    QTcpServer server;
    QTcpSocket upstream;
    QByteArray data;
    bool greeted = false, requested = false, tunnel = false;
    int connections = 0;
    const bool socks;
    const quint16 port;
    const Scenario scenario;

    Proxy(bool useSocks,quint16 destination,Scenario behavior) : socks(useSocks),port(destination),scenario(behavior)
    {
        server.setProxy(QNetworkProxy::NoProxy);
        upstream.setProxy(QNetworkProxy::NoProxy);
        check(server.listen(QHostAddress::LocalHost),"listen for proxy");
        QObject::connect(&server,&QTcpServer::newConnection,&server,[this] {
            auto socket = server.nextPendingConnection();
            if (++connections>1) return socket->abort();
            QObject::connect(&upstream,&QTcpSocket::readyRead,socket,[this,socket] {
                socket->write(upstream.readAll());
            });
            QObject::connect(&upstream,&QTcpSocket::disconnected,socket,&QTcpSocket::disconnectFromHost);
            QObject::connect(socket,&QTcpSocket::readyRead,&server,[this,socket] {
                if (tunnel) {
                    upstream.write(socket->readAll());
                    return;
                }
                data += socket->readAll();
                if (socks) {
                    if (!greeted) {
                        if (data.size()<3) return;
                        if (data!=QByteArray::fromHex("050100")) return socket->abort();
                        greeted = true;
                        data.clear();
                        socket->write(QByteArray::fromHex("0500"));
                        return;
                    }
                    // Riwo's standard connector encodes even numeric hosts as names.
                    QByteArray expected = scenario==Scenario::Update ?
                        QByteArray::fromHex("0501000309")+"127.0.0.1" : QByteArray::fromHex("050100017f0000");
                    if (scenario!=Scenario::Update) expected += char(scenario==Scenario::WrongIp ? 2 : 1);
                    expected += char(port>>8);
                    expected += char(port);
                    if (data.size()<expected.size()) return;
                    if (data!=expected) return socket->abort();
                } else {
                    if (!data.contains("\r\n\r\n")) return;
                    const auto authority = (scenario==Scenario::WrongIp ? "127.0.0.2:" : "127.0.0.1:")+QByteArray::number(port);
                    if (data!="CONNECT "+authority+" HTTP/1.1\r\nHost: "+authority+"\r\n\r\n") return socket->abort();
                }
                requested = true;
                if (scenario==Scenario::Stall || scenario==Scenario::Cancel) return;
                if (scenario==Scenario::Refuse) {
                    socket->write(socks ? QByteArray::fromHex("05020001000000000000") :
                        QByteArray("HTTP/1.1 407 Proxy Authentication Required\r\nContent-Length: 0\r\n\r\n"));
                    return;
                }
                tunnel = true;
                upstream.connectToHost(QHostAddress::LocalHost,port);
                socket->write(socks ? QByteArray::fromHex("05000003036162630050") :
                    QByteArray("HTTP/1.1 200 Tunnel established\r\nProxy-Agent: fixture\r\n\r\n"));
            });
        });
    }
};

void exercise(const drop::State& state,const QString& mode,Scenario scenario)
{
    const auto endpoint = state.lan.value("127.0.0.1");
    Proxy proxy(mode=="socks5",endpoint.port,scenario);
    drop::NetworkOptions options;
    options.proxy = scenario==Scenario::Direct ? "direct" : mode;
    options.host = "127.0.0.1";
    options.port = proxy.server.serverPort();
    options.encryptedOnly = true;
#ifdef Q_OS_LINUX
    if (scenario==Scenario::Environment || scenario==Scenario::Bypass) {
        options.proxy = "system";
        const auto route = mode.toLatin1()+"://127.0.0.1:"+QByteArray::number(options.port);
        qputenv("https_proxy",route);
        qputenv("no_proxy",scenario==Scenario::Bypass ? "127.0.0.1" : "localhost");
    }
#endif
    drop::HttpClient client(options);
    auto url = QUrl(QString("https://127.0.0.1:%1/lan/%2/files").arg(endpoint.port).arg(state.discoveryId));
    if (scenario==Scenario::WrongIp) url.setHost("127.0.0.2");
    const drop::HttpRequest request{url,scenario==Scenario::Stall ? 400 : 3000};
    const auto pin = scenario==Scenario::WrongPin ? QByteArray(64,'0') : endpoint.fingerprint;
    auto reply = scenario==Scenario::Update ? client.getUpdate(request) : client.get(request,pin);
    if (scenario==Scenario::Cancel) {
        check(QTest::qWaitFor([&]{ return proxy.requested; }),"cancel before proxy reply");
        reply->abort();
        check(reply->isFinished() && reply->error==drop::HttpReply::Cancelled,"cancelled tunnel");
        return;
    }
    check(QTest::qWaitFor([&]{ return reply->isFinished(); },5000),"proxy request did not finish");
    const bool direct = scenario==Scenario::Direct || scenario==Scenario::Bypass;
    if (direct) check(!proxy.connections,"direct mode contacted the proxy");
    else check(proxy.connections==1 && proxy.requested,"missing or unexpected proxy negotiation");
    if (scenario==Scenario::Forward || scenario==Scenario::Environment || direct) {
        check(reply->error==drop::HttpReply::NoError && reply->status==200 && reply->readAll().contains("files"),
              "pinned HTTPS failed");
        // A pool with a good TLS connection must not bypass a new proxy.
        Proxy deny(mode=="socks5",endpoint.port,Scenario::Refuse);
        options.proxy = mode;
        options.port = deny.server.serverPort();
        client.configure(options);
        reply = client.get(request,pin);
        check(QTest::qWaitFor([&]{ return reply->isFinished(); }) && deny.requested &&
              reply->error!=drop::HttpReply::NoError && !reply->status,"reconfigured proxy was bypassed");
    } else {
        check(reply->error!=drop::HttpReply::NoError && !reply->status && !reply->bytesAvailable(),
              "failed tunnel or trust check must not deliver a response or retry directly");
        if (scenario==Scenario::Stall) check(reply->error==drop::HttpReply::TimeoutError,"proxy deadline");
    }
}
}

int main(int argc,char** argv)
try {
    QCoreApplication app(argc,argv);
    cancelBeforeHeaders();
    drop::State state;
    drop::Relay relay([&](const auto& next,QString,bool) {
        QMetaObject::invokeMethod(&app,[&,next]{ state = next; },Qt::QueuedConnection);
    });
    relay.listen("127.0.0.1",std::chrono::seconds(60),false,0,true);
    check(QTest::qWaitFor([&]{ return !state.lan.value("127.0.0.1").fingerprint.isEmpty(); }),"TLS listener");
    exercise(state,"http",Scenario::Direct);
    for (auto mode : {"http","socks5"}) {
        for (auto scenario : {Scenario::Forward,Scenario::WrongPin,Scenario::WrongIp,Scenario::Refuse,Scenario::Stall,Scenario::Cancel,Scenario::Update}) {
            std::cout << mode << " scenario " << int(scenario) << std::endl;
            exercise(state,mode,scenario);
        }
#ifdef Q_OS_LINUX
        exercise(state,mode,Scenario::Environment);
        exercise(state,mode,Scenario::Bypass);
#endif
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
