#include "downloads/downloads.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QSettings>
#include <QSaveFile>
#include <QSignalSpy>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include "testpeer.h"
#include <QWebSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <algorithm>
#include <iostream>

void check(bool ok, const char* why)
{
    if (!ok) throw std::runtime_error(why);
}

// A deterministic sender that can drop a connection midway or ignore Range.
struct Sender {
    static constexpr int chunk = 128*1024;
    QTcpServer server;
    QByteArray bytes = QByteArray(768*1024+7,'A');
    QString id = QString(24,'a');
    QString sha;
    enum Mode { Stall, Drop, IgnoreRange, WrongRange, Corrupt, Normal } mode = Stall;
    qint64 offset = -1;
    Sender()
    {
        bytes.replace(134122,4,"abcd");
        bytes[bytes.size()-1] = 0;
        sha = QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();
        check(server.listen(QHostAddress::LocalHost),"server");
        QObject::connect(&server,&QTcpServer::newConnection,&server,[this] {
            while (auto socket = server.nextPendingConnection()) {
                QObject::connect(socket,&QTcpSocket::disconnected,socket,&QObject::deleteLater);
                QObject::connect(socket,&QTcpSocket::readyRead,socket,[this,socket] {
                    if (!socket->peek(8192).contains("\r\n\r\n")) return;
                    const auto request = socket->readAll();
                    if (request.startsWith("HEAD ")) {
                        socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
                    } else if (request.contains("/get/")) {
                        auto range = request.toLower().indexOf("range: bytes=");
                        offset = range<0 ? 0 : request.mid(range+13).split('-').first().toLongLong();
                        auto from = mode==IgnoreRange ? 0 : offset;
                        auto data = bytes.mid(from);
                        QByteArray status = "HTTP/1.1 200 OK\r\n";
                        if (from) {
                            status = "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes "+
                                QByteArray::number(from+(mode==WrongRange))+"-"+QByteArray::number(bytes.size()-1)+
                                "/"+QByteArray::number(bytes.size())+"\r\n";
                        }
                        socket->write(status+"Connection: close\r\nContent-Length: "+QByteArray::number(data.size())+"\r\n\r\n");
                        if (mode==Corrupt) data[0]='!';
                        socket->write(mode==Stall || mode==Drop ? data.left(chunk) : data);
                        if (mode==Stall) return;
                    } else socket->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n");
                    socket->disconnectFromHost();
                });
            }
        });
    }
};

// Run the real relay and desktop download worker. Only the publishing tab is
// simulated. A dropped direct socket must resume over HTTP at the exact byte.
enum class BrowserRoute { Direct, Disconnect, Untrusted, Host };

void browserDownload(BrowserRoute route, bool secure)
{
    const bool dropDirect = route==BrowserRoute::Disconnect;
    const bool host = route==BrowserRoute::Host;
    QTemporaryDir folder;
    drop::State state;
    QObject observer;
    drop::Relay relay([&](const drop::State& next,QString,bool) {
        QMetaObject::invokeMethod(&observer,[&,next] { state = next; });
    });
    relay.listen("127.0.0.1",std::chrono::seconds(30),true,0,secure);
    check(QTest::qWaitFor([&] { return !state.link.isEmpty(); }),"browser test link");
    const QByteArray owner(32,'e'),local(32,'f');
    QWebSocket browser;
    browser.setProxy(QNetworkProxy::NoProxy);
    QObject::connect(&browser,&QWebSocket::sslErrors,[&](const QList<QSslError>& errors) {
        if (browser.sslConfiguration().peerCertificate().digest(QCryptographicHash::Sha256).toHex()==state.fingerprint)
            browser.ignoreSslErrors(errors);
    });
    browser.open(QUrl("ws"+state.link.mid(4)+"/live"));
    check(QTest::qWaitFor([&] { return browser.isValid(); }),"publishing tab connected");
    browser.sendTextMessage(QString::fromLatin1(owner));
    constexpr qint64 batch = 8*1024*1024;
    QByteArray bytes((host ? 3*batch : 1024*1024)+23,'X');
    for (int pos=0; pos<bytes.size(); pos+=524288) bytes[pos]=char(pos/524288);
    const auto sha = QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();
    const QString name = dropDirect ? "resumed.bin" : "direct.bin";
    const QJsonObject meta{{"name",name},{"size",bytes.size()},{"sha256",QString::fromLatin1(sha)}};
    QNetworkAccessManager http;
    http.setProxy(QNetworkProxy::NoProxy);
    QNetworkRequest publish(QUrl(state.link+"/publish"));
    publish.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
    publish.setRawHeader("X-Riwo-Client",owner);
    publish.setRawHeader("X-Riwo-Item",local);
    auto reply = http.post(publish,QJsonDocument(meta).toJson(QJsonDocument::Compact));
    drop::verifyPeer(reply,state.fingerprint);
    check(QTest::qWaitFor([&] { return reply->isFinished() && state.items.size()==1; }) &&
          reply->attribute(QNetworkRequest::HttpStatusCodeAttribute)==201,"metadata-only publication");
    const auto item = state.items.first();
    check(item.onDemand && item.path.isEmpty() && item.id==reply->readAll(),"browser serves the file");
    browser.sendTextMessage("[\""+item.id+"\"]");
    QWebSocket direct;
    direct.setProxy(QNetworkProxy::NoProxy);
    QByteArray ticket;
    bool rejected = false;
    drop::State receiver;
    drop::Relay other([&](const drop::State& next,QString,bool) {
        QMetaObject::invokeMethod(&observer,[&,next] { receiver = next; });
    });
    if (secure && !host) {
        other.listen("127.0.0.1",std::chrono::seconds(30),true,0,true);
        check(QTest::qWaitFor([&] { return receiver.receiverTls!=nullptr; }),"receiver HTTPS identity");
        QObject::connect(&direct,&QWebSocket::sslErrors,[&](const QList<QSslError>& errors) {
            if (route==BrowserRoute::Untrusted) {
                rejected = true;
                browser.sendBinaryMessage(ticket); // Report failed WSS without a plaintext retry.
                return;
            }
            if (direct.sslConfiguration().peerCertificate().digest(QCryptographicHash::Sha256).toHex()==receiver.fingerprint)
                direct.ignoreSslErrors(errors);
        });
    }
    QString nonce;
    qint64 sent = 0,firstRange = -1;
    qint64 gate = host ? batch : bytes.size();
    bool secureInvite = false;
    QObject::connect(&browser,&QWebSocket::textMessageReceived,&observer,[&](const QString& text) {
        const auto cmd = QJsonDocument::fromJson(text.toUtf8()).object();
        const auto request = cmd["request"].toString().toLatin1();
        if (cmd["type"]=="desktop") {
            check(cmd["node"]==drop::Remote::accessNode(),"direct and relayed downloads use the same node");
            ticket = request;
            nonce = cmd["nonce"].toString();
            secureInvite = cmd["secure"].toBool();
            direct.open(QUrl((secureInvite ? "wss://" : "ws://")+cmd["ip"].toString()+":"+QString::number(cmd["port"].toInt())+"/"+nonce));
        } else if (cmd["type"]=="read") {
            const auto start = cmd["start"].toInteger();
            if (start>=gate) return; // Pause with four pending reads, before any reply.
            if (firstRange<0) firstRange = start;
            browser.sendBinaryMessage(request+bytes.mid(start,cmd["length"].toInt()));
        }
    });
    QObject::connect(&direct,&QWebSocket::textMessageReceived,&observer,[&](const QString& token) {
        if (token!=nonce) return;
        if (!sent) browser.sendBinaryMessage(ticket+"ready");
        else if (dropDirect) { direct.close(); return; }
        const auto block = bytes.mid(sent,512*1024);
        sent += block.size();
        direct.sendBinaryMessage(block);
    });
    drop::Downloads downloads;
    downloads.setReceiverTls(receiver.receiverTls);
    const QUrl lan(QUrl(state.link).scheme()+"://127.0.0.1:"+QString::number(state.lan.first().port)+"/lan/"+state.discoveryId);
    const drop::Remote source{item,host ? QUrl(state.link) : lan,"test-browser",
                              host ? state.fingerprint : state.lan.first().fingerprint};
    downloads.setDefaultFolder(QUrl::fromLocalFile(folder.path()));
    downloads.setAvailable({source});
    QSignalSpy saved(&downloads,&drop::Downloads::saved);
    downloads.start(source.key());
    if (host) {
        auto current = [&] { return downloads.progress()["current"].toLongLong(); };
        check(QTest::qWaitFor([&] { return current()==batch; }),"first four ranges written");
        downloads.togglePause(source.key());
        check(downloads.files().first().toMap()["paused"].toBool(),"pause button changes immediately");
        // Resume before the previous run can post its completion to the GUI.
        downloads.togglePause(source.key());
        gate = 2*batch;
        check(QTest::qWaitFor([&] { return current()==gate; }),"rapid resume while stopping");
        downloads.togglePause(source.key());
        check(QTest::qWaitFor([&] { return downloads.progress()["paused"].toBool(); }),"second pause");
        const QFileInfo part(folder.filePath(".riwo-"+item.sha+".part"));
        check(part.size()==gate && current()==gate,"flushed resume position");
        gate = bytes.size();
        downloads.togglePause(source.key());
    }
    if (!QTest::qWaitFor([&]{ return !saved.empty(); },10000)) {
        qWarning()<<"Failed download: secure / drop / host"<<secure<<dropDirect<<host
                  <<"direct bytes / first range"<<sent<<firstRange<<direct.errorString()<<downloads.progress();
        check(false,"save live browser file");
    }
    if (host) check(ticket.isEmpty() && firstRange>=0,"host fetches from its browser");
    else if (route==BrowserRoute::Untrusted)
        check(secureInvite && rejected && sent==0 && firstRange==0,"untrusted WSS stays on encrypted relay");
    else check(secureInvite==secure && (dropDirect ? sent==524288 && firstRange==sent : sent==bytes.size() && firstRange==-1),
          "direct first, fall back only for missing bytes");
    QFile output(folder.filePath(name));
    check(output.open(QIODevice::ReadOnly) && output.readAll()==bytes,"browser bytes verified");
    browser.close();
}

// Exercise the real HTTP response mid-flight rather than replacing only the
// receiver's manifest. The old URL must not begin serving the new bytes.
void editWhileReading()
{
    QTemporaryDir dir;
    QFile original(dir.filePath("source.bin"));
    const QByteArray bytes(3*1024*1024,'\0');
    check(original.open(QIODevice::WriteOnly) && original.write(bytes)==bytes.size(),"write live fixture");
    original.close();
    drop::State state;
    QObject context;
    drop::Relay relay([&](const drop::State& next,QString,bool) {
        QMetaObject::invokeMethod(&context,[&,next] { state = next; },Qt::QueuedConnection);
    });
    auto rate = std::make_shared<drop::Bandwidth>();
    rate->set(256);
    relay.setLimits(std::make_shared<drop::Bandwidth>(),rate);
    relay.listen("127.0.0.1",std::chrono::seconds(60));
    relay.share(original.fileName());
    check(QTest::qWaitFor([&] { return state.items.size()==1 && !state.link.isEmpty(); }),"source published");
    const auto item = state.items.first();
    const auto url = drop::Remote{item,QUrl(state.link),"publisher"}.readUrl("play");
    QNetworkAccessManager client;
    client.setProxy(QNetworkProxy::NoProxy);
    const auto viewPath = "http://127.0.0.1:"+QString::number(state.lan.first().port)+"/lan/"+
                          state.discoveryId+"/get/"+item.id+"/view?v=";
    const auto tab = "&node="+QString(32,'a');
    QNetworkRequest view(QUrl(viewPath+item.sha+tab));
    view.setRawHeader("Origin","http://127.0.0.1:8080");
    auto first = client.get(view);
    auto second = client.get(view);
    check(QTest::qWaitFor([&] {
        const auto rows = state.readers.value(item.id);
        return rows.size()==1 && rows.first().toObject()["connections"]==2 &&
               rows.first().toObject()["ports"].toArray().size()==2 &&
               rows.first().toObject()["client"]=="web" && first->bytesAvailable() && second->bytesAvailable();
    }) && first->rawHeader("Access-Control-Allow-Origin")=="*","two ports on one tab share one node");
    first->abort();
    check(QTest::qWaitFor([&] {
        const auto rows = state.readers.value(item.id);
        return rows.size()==1 && rows.first().toObject()["connections"]==1 &&
               rows.first().toObject()["ports"].toArray().size()==1 &&
               rows.first().toObject()["mode"]=="preview" && !second->isFinished();
    }),"closing one preview leaves the other active");
    auto otherTab = client.get(QNetworkRequest(QUrl(viewPath+item.sha+"&node="+QString(32,'b'))));
    auto reply = client.get(QNetworkRequest(url));
    check(QTest::qWaitFor([&] {
        const auto rows = state.readers.value(item.id);
        int apps = 0, tabs = 0;
        for (const auto& entry : rows) {
            const auto row = entry.toObject();
            if (row["ip"]!="127.0.0.1") return false;
            if (row["client"]=="app") ++apps;
            if (row["client"]=="web") ++tabs;
        }
        return reply->bytesAvailable()>0 && otherTab->bytesAvailable() && apps==1 && tabs==2;
    }),"a desktop and two tabs on the same IP are separate nodes");
    check(original.open(QIODevice::ReadWrite) && original.seek(bytes.size()-1) && original.write("X",1)==1,
          "edit while reading");
    original.close();
    check(QTest::qWaitFor([&] {
        return reply->isFinished() && second->isFinished() && otherTab->isFinished() &&
               state.readers.isEmpty() && state.items.first().sha!=item.sha;
    }),"external edit aborts the transfer and preview and updates the manifest");
    check(reply->readAll().size()<bytes.size(),"never finish the old response with changed bytes");
    auto head = client.head(QNetworkRequest(url));
    check(QTest::qWaitFor([&] { return head->isFinished(); }) &&
          head->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()==412,"reject stale final HEAD");
    auto stale = client.get(view);
    check(QTest::qWaitFor([&] { return stale->isFinished(); }) &&
          stale->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()==412,"reject stale preview");
    const QNetworkRequest legacy(QUrl(viewPath+state.items.first().sha));
    auto current = client.get(legacy);
    auto another = client.get(legacy);
    check(QTest::qWaitFor([&] { return state.readers.value(item.id).size()==2; }),
          "without node IDs separate source ports count individually");
    relay.remove(item.id);
    check(QTest::qWaitFor([&] { return current->isFinished() && another->isFinished() && state.readers.isEmpty(); }),
          "withdrawing a share cancels the preview");
}

void schedulerReservations(const QString& folder)
{
    drop::DownloadScheduler scheduler;
    scheduler.setCapacity(2);
    const auto now = drop::DownloadScheduler::Clock::now();
    auto enqueue = [&](QString id,QString name,QString hash) {
        drop::Remote remote;
        remote.file = {id,name,hash};
        scheduler.queue.append({remote,folder});
        return remote.key();
    };
    const auto first = enqueue("a","one","sha1");
    enqueue("b","two","sha1");
    enqueue("c","one","sha2");
    const auto last = enqueue("d","three","sha3");
    const auto ready = scheduler.reserve(now);
    check(ready.size()==2 && ready.first().remote.key()==first && ready.last().remote.key()==last,
          "a reserved partial or destination blocks only conflicting jobs");
    check(scheduler.queue[1].position==1 && scheduler.queue[2].position==2,"FIFO among blocked jobs");
    check(scheduler.pause({first},true) && scheduler.pause({first},false) &&
          scheduler.running[first].state->cancelled && scheduler.reserve(now).isEmpty(),
          "resume waits for the old writer to exit");
    scheduler.running.remove(first);
    check(scheduler.reserve(now).first().remote.key()==first,"resume retains original queue position");
    check(scheduler.setCapacity(1) && scheduler.running[last].state->cancelled &&
          !scheduler.running[first].state->cancelled,"reducing capacity yields the newest job");
}

void pauseBeforeHeaders(const QString& folder)
{
    QTcpServer server;
    server.setProxy(QNetworkProxy::NoProxy);
    check(server.listen(QHostAddress::LocalHost),"stalled download server");
    drop::Item item{"blocked","blocked.bin",QString(64,'a'),9*1024*1024};
    drop::Remote remote{item,QUrl(QString("http://127.0.0.1:%1").arg(server.serverPort())),"peer"};
    remote.network.proxy = "direct";
    drop::Downloads session;
    session.setAvailable({remote});
    session.start(remote.key(),QUrl::fromLocalFile(folder));
    QList<QTcpSocket*> peers;
    check(QTest::qWaitFor([&] {
        while (server.hasPendingConnections()) peers.append(server.nextPendingConnection());
        return peers.size()==4 && std::ranges::all_of(peers,[](QTcpSocket* peer) {
            return peer->peek(4096).contains("\r\n\r\n");
        });
    }),"all four ranges are waiting for response headers");
    for (auto peer : peers) peer->readAll();
    session.togglePause(remote.key());
    check(QTest::qWaitFor([&] {
        return session.progress()["paused"].toBool() && std::ranges::all_of(peers,[](QTcpSocket* peer) {
            return peer->state()==QAbstractSocket::UnconnectedState;
        });
    },2000),"pause closes all pending ranges before the server replies");
    session.cancel(remote.key());
}

static void numberedCopies(const QTemporaryDir& folder, int rounds)
{
    drop::DownloadHistory history;
    drop::Remote sample;
    sample.file.bytes = 4;
    sample.file.sha = QCryptographicHash::hash("data",QCryptographicHash::Sha256).toHex();
    auto save = [&](const QString& name) {
        QFile file(folder.filePath(name));
        check(file.open(QIODevice::WriteOnly) && file.write("data")==4,"create numbered copy");
        file.close();
        history.add(sample,file.fileName());
        return file.fileName();
    };
    const auto original = save("report.txt");
    for (int i=0;i<rounds;++i) {
        const auto first = save("report (1).txt");
        const auto second = save("report (2).txt");
        // Let the first registration batch settle. The final copy should
        // still be pending when Windows reports the three removals.
        QTest::qWait(410+i%7);
        const auto third = save("report (3).txt");
        QTest::qWait(12+i%17);
        check(history.entries().size()==4,"registered all copies");
        QElapsedTimer elapsed;
        elapsed.start();
        check(QFile::remove(first) && QFile::remove(second) && QFile::remove(third),"remove copies");
        check(QTest::qWaitFor([&]{ return history.entries().size()==1; },1200) &&
              history.entries().first().file.path==original && QFile::exists(original),
              "batch deletion leaves only the original within 1200 ms");
        std::cout << "history refresh " << elapsed.elapsed() << " ms\n";
    }
}

int main(int argc, char** argv)
try {
    QCoreApplication app(argc,argv);
    QTemporaryDir folder;
    check(folder.isValid(),"temp directory");
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,folder.path());
    if (app.arguments().value(1)=="--numbered-copies") {
        const int rounds = app.arguments().value(2,"5").toInt();
        check(rounds>0,"positive repeat count");
        numberedCopies(folder,rounds);
        return 0;
    }
    schedulerReservations(folder.path());
    pauseBeforeHeaders(folder.path());
    {
        drop::DownloadRecord record;
        record.file.path = folder.filePath("note.txt");
        record.file.name = "note.txt";
        record.file.note = "private note";
        record.file.bytes = 12;
        record.recordId = "21";
        record.localState = "modified";
        const auto data = record.settings();
        check(data["isNote"].toBool() && !data.contains("note") && !data.contains("localState") &&
              !data.contains("recordId") && !data.contains("running") && !data.contains("received"),
              "only persistent fields are written to the download history");
        QFile note(record.file.path);
        check(note.open(QIODevice::WriteOnly) && note.write("private note")==12,"write saved note");
        note.close();
        check(drop::DownloadRecord::restore(data).file.note==record.file.note,"restore excerpt from disk");
        record.file.note.clear();
        record.file.imageNote = record.file.imageFile = true;
        check(drop::DownloadRecord::restore(record.settings()).file.imageNote,"image note survives restart");
        check(drop::DownloadRecord::restore({{"path",record.file.path},{"name","note.txt"}}).file.textFile,
              "legacy history infers preview type from file name");
    }
    editWhileReading();
    Sender sender;
    const auto partial = folder.filePath(".riwo-"+sender.sha+".part");
    const auto path = folder.filePath("_.._test.bin");
    auto remote = [&] {
        drop::Item item{sender.id,drop::safeName("../test.bin"),sender.sha,sender.bytes.size(),{},"A"};
        return drop::Remote{item,QUrl("http://127.0.0.1:"+QString::number(sender.server.serverPort())+"/lan/peer"),"host"};
    };
    auto open = [&](drop::Downloads& session) {
        session.setDefaultFolder(QUrl::fromLocalFile(folder.path()));
        session.setAvailable({remote()});
        session.start(remote().key());
    };
    // TCP may split a write and QFile can buffer its tail. Wait for the worker's
    // progress, then check the exact on-disk prefix once the worker has flushed.
    auto received = [](const drop::Downloads& session) {
        return session.progress()["current"].toLongLong();
    };
    auto checkedPartial = [&](qint64 start) {
        QFile part(partial);
        check(part.open(QIODevice::ReadOnly),"open flushed partial");
        const auto data = part.readAll();
        check(data.size()>start && data.size()<=start+Sender::chunk && sender.bytes.startsWith(data),
              "exact partial content");
        return data.size();
    };
    {
        drop::Downloads active;
        QSignalSpy updates(&active,&drop::Downloads::updated);
        open(active);
        check(QTest::qWaitFor([&] { return received(active)>0; }),"read before version change");
        auto next = remote();
        next.file.sha = QString(64,'f');
        active.setAvailable({next});
        check(QTest::qWaitFor([&] { return active.active().isEmpty(); }) &&
              updates.size()==1 && active.sourceState(remote().key())["state"]=="updated" &&
              !QFile::exists(path),"version change stops transfer and offers a fresh download");
        checkedPartial(0);
        // Only a known, unchanged superseded partial is eligible for expiry.
        QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
        auto entries = QJsonDocument::fromJson(prefs.value("download/obsolete").toByteArray()).object();
        check(entries.contains(partial),"obsolete partial registered");
        auto stale = entries.value(partial).toObject();
        stale["at"] = 1;
        entries[partial] = stale;
        prefs.setValue("download/obsolete",QJsonDocument(entries).toJson());
        drop::Downloads cleanup;
        check(!QFile::exists(partial),"expire old partial");
    }
    qint64 resumeFrom = 0;
    {
        drop::Downloads first;
        open(first);
        check(QTest::qWaitFor([&] { return received(first)>0; }),"partial written");
        first.togglePause(remote().key());
        check(QTest::qWaitFor([&] { return first.progress()["paused"].toBool(); }),"paused");
        const auto paused = checkedPartial(0);
        check(received(first)==paused && !QFile::exists(path),"visible progress");
        sender.mode = Sender::Drop;
        first.togglePause(remote().key());
        check(QTest::qWaitFor([&] { return !first.active().isEmpty() && first.active().first().toMap()["waiting"].toBool(); }),"disconnected");
        resumeFrom = checkedPartial(paused);
        check(sender.offset==paused && resumeFrom==paused+Sender::chunk,"resume then network loss");
        check(!first.files().first().toMap()["failed"].toBool(),"transient error waits for recovery");
    }
    drop::Downloads second;
    sender.id = QString(24,'b');
    for (auto mode : {Sender::IgnoreRange,Sender::WrongRange}) {
        sender.mode = mode;
        open(second);
        check(QTest::qWaitFor([&] { return second.active().isEmpty(); }),"rejected range");
        check(sender.offset==resumeFrom && QFileInfo(partial).size()==resumeFrom && !QFile::exists(path),"never append wrong data");
    }
    sender.mode = Sender::Normal;
    open(second);
    check(QTest::qWaitFor([&] { return !second.finished().isEmpty(); }),"resumed after restart");
    QFile file(path);
    check(sender.offset==resumeFrom && file.open(QIODevice::ReadOnly) &&
          file.readAll()==sender.bytes && !QFile::exists(partial),"exact resumed content");
    file.close();
    auto resolve = [&](drop::Downloads& session, const QString& action, bool all = false) {
        check(QTest::qWaitFor([&]{ return !session.conflict().isEmpty(); }),"name conflict prompt");
        const auto prompt = session.conflict();
        check(!all || prompt["batch"].toBool(),"batch choice available");
        session.resolveConflict(prompt["id"].toString(),action,all);
    };
    sender.mode = Sender::Corrupt;
    open(second);
    resolve(second,"overwrite");
    check(QTest::qWaitFor([&] { return second.active().isEmpty(); }),"corrupt");
    check(file.open(QIODevice::ReadOnly) && file.readAll()==sender.bytes && !QFile::exists(partial),
          "failed verification preserves overwrite target");
    file.close();
    sender.mode = Sender::Stall;
    open(second);
    resolve(second,"number");
    check(QTest::qWaitFor([&] { return received(second)>0; }),"second transfer");
    QSignalSpy failures(&second,&drop::Downloads::failed);
    second.setAvailable({});
    check(QTest::qWaitFor([&] { return !failures.empty() && second.active().isEmpty(); }),"revoked mid-transfer");
    check(failures.takeFirst().first().toString().contains("分享已取消"),"explicit revoke message");
    const auto revokedAt = checkedPartial(0);
    open(second);
    resolve(second,"number");
    check(QTest::qWaitFor([&] { return received(second)>revokedAt; }) &&
          sender.offset==revokedAt,"resumed before outage");
    auto queued = remote();
    queued.file.id = QString(24,'c');
    second.setAvailable({remote(),queued});
    second.start(queued.key());
    second.setAvailable({},drop::CatalogChange::Offline);
    check(QTest::qWaitFor([&] { return !second.progress()["busy"].toBool() && second.active().size()==2; }),
          "offline queue retained");
    for (const auto& task : second.active()) check(task.toMap()["waiting"].toBool(),"waiting for rediscovery");
    check(failures.empty(),"offline is not an explicit revocation");
    checkedPartial(revokedAt);
    second.cancel(queued.key());
    sender.mode = Sender::Normal;
    second.setAvailable({remote()});
    check(QTest::qWaitFor([&] { return second.finished().size()==2; }),"automatic recovery on rediscovery");
    sender.mode = Sender::Drop;
    open(second);
    resolve(second,"number");
    check(QTest::qWaitFor([&] { return !second.active().isEmpty() &&
          second.active().first().toMap()["waiting"].toBool(); }),"connection dropped");
    sender.mode = Sender::Normal;
    check(QTest::qWaitFor([&] { return second.finished().size()==3; }) && sender.offset>0,
          "automatic retry from the partial without rediscovery");
    const auto extra = folder.filePath("_.._test (1).bin");
    const auto latest = folder.filePath("_.._test (2).bin");
    drop::Downloads restored;
    check(restored.finished().size()==3,"history survives restart");
    sender.server.close();
    QSignalSpy changes(&restored,&drop::Downloads::filesChanged);
    QTest::qWait(150); // Let the initial watch check finish before the deletion.
    const auto moved = folder.filePath("moved.bin");
    check(QFile::remove(extra) && QFile::rename(latest,moved),"delete and move restored downloads outside the app");
    check(QTest::qWaitFor([&] { return !changes.empty() && restored.finished().size()==1; },1200),
          "Riwo notifies the offline history of removed files");
    check(changes.size()==1 && QFile::exists(moved) && QFile::copy(path,extra) &&
          drop::Downloads().finished().size()==1,
          "one update for batch deletion and deleted record stays forgotten");
    auto renamed = folder.filePath("renamed.bin");
    QSignalSpy copies(&restored,&drop::Downloads::copied);
    for (int i=0;i<10;++i) restored.saveAs(path,QUrl::fromLocalFile(renamed));
    check(QTest::qWaitFor([&] { return copies.size()==1; }),"offline save as");
    QFile duplicate(renamed);
    check(duplicate.open(QIODevice::ReadOnly) && duplicate.readAll()==sender.bytes &&
          restored.finished().size()==1,"local export without second record");
    restored.setAvailable({remote()});
    check(restored.files().first().toMap()["path"]==path,"remaining copy still available");
    auto record = restored.finished().first().toMap();
    restored.forget(path);
    check(restored.finished().isEmpty() && QFile::exists(path) &&
          restored.files().first().toMap()["path"].toString().isEmpty(),"forget keeps file and clears status");
    check(drop::Downloads().finished().isEmpty(),"forgotten after restart");

    // Persisted paths can contain redundant separators or dot segments.
    // Riwo returns the normalized path, even when the UI keeps the original.
    const auto name = QStringLiteral("下载 副本.bin");
    const auto local = folder.filePath(name);
    check(QFile::copy(path,local),"make restored download");
    record["path"] = folder.path()+"/./"+name;
    QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    prefs.setValue("download/records",QJsonDocument(QJsonArray{QJsonObject::fromVariantMap(record)}).toJson());
    drop::Downloads online;
    online.setAvailable({remote()});
    check(QTest::qWaitFor([&] {
        return online.finished().size()==1 && online.files().first().toMap()["path"]==record["path"];
    }),"verify restored download at a different path");
    QSignalSpy refreshed(&online,&drop::Downloads::filesChanged);
    QTest::qWait(150);
    QSaveFile replacement(local);
    check(replacement.open(QIODevice::WriteOnly) && replacement.write(sender.bytes)==sender.bytes.size() &&
          replacement.commit(),"replace the watched file atomically");
    QTest::qWait(150);
    check(refreshed.isEmpty() && online.finished().size()==1,"replacement keeps the download");
    QFile changed(local);
    check(changed.open(QIODevice::ReadWrite) && changed.write("Z",1)==1,"edit without resizing");
    changed.close();
    check(QTest::qWaitFor([&] {
        return online.files().first().toMap()["localState"]=="modified";
    }) && online.finished().size()==1 && online.files().first().toMap()["path"].toString().isEmpty(),
          "modified file remains in history but can be downloaded again");
    online.remove(record["path"].toString());
    check(QFile::exists(local) && online.finished().size()==1,"do not trash a modified copy");
    refreshed.clear();
    check(QFile::remove(local),"delete normalized path");
    check(QTest::qWaitFor([&] { return online.finished().isEmpty(); },1200) &&
          refreshed.size()==1 && online.files().first().toMap()["path"].toString().isEmpty(),
          "external deletion updates both lists once after replacement");
    check(drop::Downloads().finished().isEmpty(),"deleted copy stays forgotten after restart");

    // The target name cannot resolve locally. Only the configured proxy can
    // deliver both the file and its final membership check.
    Sender proxy;
    proxy.mode = Sender::Normal;
    auto proxied = remote();
    proxied.base = QUrl("http://files.invalid:8989/lan/peer");
    proxied.network.proxy = "http";
    proxied.network.host = "127.0.0.1";
    proxied.network.port = proxy.server.serverPort();
    online.setAvailable({proxied});
    online.start(proxied.key(),QUrl::fromLocalFile(folder.path()));
    resolve(online,"number");
    check(QTest::qWaitFor([&] { return online.finished().size()==1; }) && proxy.offset==0,
          "download and HEAD use manual HTTP proxy");
    online.startAll();
    check(online.active().isEmpty(),"skip completed files on download all");

    drop::Downloads batch;
    batch.setDefaultFolder(QUrl::fromLocalFile(folder.path()));
    check(drop::transferLimitForCores(-1)==8 && drop::transferLimitForCores(2)==8 &&
          drop::transferLimitForCores(8)==16 && drop::transferLimitForCores(24)==48 &&
          drop::transferLimitForCores(128)==64,"I/O concurrency scales with CPU count within bounds");
    check(batch.transferLimit()==drop::transferLimitForCores(QThread::idealThreadCount()),
          "limit follows the available logical processors");
    batch.setMaxTransfers(batch.transferLimit());
    check(batch.maxTransfers()==batch.transferLimit(),"accept this machine's maximum");
    batch.setMaxTransfers(2);
    batch.setMaxTransfers(0);
    batch.setMaxTransfers(batch.transferLimit()+1);
    check(batch.maxTransfers()==2,"reject out-of-range limits");
    QList<drop::Remote> jobs;
    for (int i=0;i<5;++i) {
        auto job = proxied;
        job.file.id = QString(24,QChar('g'+i));
        job.file.name = QString("job%1.bin").arg(i);
        job.file.sha = QString(64,QChar('0'+i));
        jobs.append(job);
    }
    proxy.mode = Sender::Stall;
    batch.setAvailable(jobs);
    auto running = [&] { return batch.progress()["transfers"].toMap(); };
    auto has = [&](int i) { return running().contains(jobs[i].key()); };
    batch.start(jobs[2].key());
    batch.startAll();
    batch.startAll();
    check(batch.active().size()==5 && running().size()==2 && has(2) && has(0),
          "existing request precedes ordered batch, no duplicate tasks");
    check(batch.active().at(2).toMap()["position"]==1,"first FIFO position");
    batch.togglePause(jobs[2].key());
    check(QTest::qWaitFor([&] { return has(1) && !has(2); }) && has(0),"pause immediately fills vacancy");
    batch.togglePause(jobs[2].key());
    check(!has(2),"resuming cannot interrupt another task");
    batch.cancel(jobs[0].key());
    check(QTest::qWaitFor([&] { return has(2) && !has(0); }) && has(1),"resume retains original priority");
    batch.setMaxTransfers(1);
    check(QTest::qWaitFor([&] { return running().size()==1 && has(2); }),"lower limit requeues newer jobs");
    batch.cancel(jobs[3].key());
    batch.setMaxTransfers(3);
    check(running().size()==3 && has(2) && has(1) && has(4),"increase fills slots and skips cancelled job");
    batch.setAvailable({},drop::CatalogChange::Offline);
    check(QTest::qWaitFor([&] { return running().isEmpty(); }) && batch.active().size()==3,"offline releases all slots");
    batch.setAvailable(jobs);
    check(running().size()==3,"eligible jobs refill slots on rediscovery");
    for (const auto& job : jobs) batch.cancel(job.key());
    check(QTest::qWaitFor([&] { return batch.active().isEmpty(); }),"cancel all workers independently");

    const QStringList selected{jobs[3].key(),jobs[0].key(),jobs[2].key(),jobs[3].key()};
    batch.startMany(selected);
    check(batch.active().size()==3 && has(0) && has(2),"selected files use list order without duplicates");
    QSignalSpy notifications(&batch,&drop::Downloads::filesChanged);
    batch.startMany(selected);
    check(notifications.isEmpty(),"repeated start does not refresh unchanged rows");
    batch.pauseMany(selected,true);
    batch.pauseMany(selected,true);
    check(notifications.size()==1,"repeated pause while flushing is a no-op");
    check(QTest::qWaitFor([&] { return running().isEmpty(); }),"pause all selected");
    batch.pauseMany(selected,true);
    check(running().isEmpty(),"pause is idempotent");
    batch.pauseMany(selected,false);
    check(running().size()==3,"resume all selected");
    batch.cancelMany(selected);
    notifications.clear();
    batch.cancelMany(selected);
    check(notifications.isEmpty(),"repeated cancellation does not reschedule");
    check(QTest::qWaitFor([&] { return batch.active().isEmpty(); }),"cancel selected");
    proxy.mode = Sender::Normal;
    auto shared = proxied;
    shared.file.id = QString(24,'m');
    shared.file.name = "batch-one.bin";
    auto identical = shared;
    identical.file.id = QString(24,'n');
    identical.file.name = "batch-two.bin";
    batch.setAvailable({shared,identical});
    QSignalSpy completed(&batch,&drop::Downloads::saved);
    batch.startAll();
    check(running().size()==1 && running().contains(shared.key()),"same partial is never written concurrently");
    check(QTest::qWaitFor([&] { return completed.size()==2; }) && batch.active().isEmpty() &&
          completed.front().front()=="batch-one.bin" && completed.back().front()=="batch-two.bin",
          "completion automatically advances FIFO");
    batch.startAll();
    check(batch.active().isEmpty(),"completed batch is not queued twice");
    QTemporaryDir destination;
    check(destination.isValid(),"test target");
    auto alternate = shared;
    alternate.file.id = QString(24,'z');
    batch.setAvailable({alternate,shared});
    batch.startMany({alternate.key(),shared.key()},QUrl::fromLocalFile(destination.path()));
    check(QTest::qWaitFor([&] { return completed.size()==3; }) && batch.active().isEmpty() &&
          QFile::exists(destination.filePath(alternate.file.name)) &&
          batch.defaultFolder().toLocalFile()==folder.path(),"batch target leaves default intact");
    // Each batch owns its choice, including conflicts found after the first file finishes.
    drop::Downloads choices;
    choices.setMaxTransfers(1);
    choices.setDefaultFolder(QUrl::fromLocalFile(destination.path()));
    auto job = [&](char id,const QString& name) {
        auto remote = proxied;
        remote.file.id = QString(24,id);
        remote.file.name = name;
        return remote;
    };
    const auto nameInUse = shared.file.name;
    auto done = [&] { return QTest::qWaitFor([&]{ return choices.active().isEmpty(); }); };
    QSignalSpy saves(&choices,&drop::Downloads::saved);
    choices.setAvailable({job('1',nameInUse),job('2',nameInUse),job('3',"fresh.bin")});
    choices.startAll();
    resolve(choices,"cancel",true);
    check(done() && saves.size()==1 && saves.last().first()=="fresh.bin",
          "skip conflicts without cancelling unrelated downloads");
    choices.setAvailable({job('4',nameInUse),job('5',nameInUse)});
    choices.startAll();
    resolve(choices,"number",true);
    check(done() && saves.size()==3 && saves[1][0]=="batch-one (1).bin" && saves[2][0]=="batch-one (2).bin",
          "remember numbering only for the new batch");
    choices.setAvailable({job('6',nameInUse),job('7',nameInUse)});
    choices.startAll();
    resolve(choices,"overwrite",true);
    check(done() && saves.size()==5 && saves[3][0]==nameInUse && saves[4][0]==nameInUse,
          "same-name overwrites apply in order with no second prompt");
    choices.setAvailable({job('8',nameInUse),job('9',"fresh.bin")});
    choices.startAll();
    resolve(choices,"cancel");
    resolve(choices,"cancel");
    check(done() && saves.size()==5,"unchecked choice prompts for the next file");
    auto late = job('0',"late.bin");
    choices.setAvailable({late});
    proxy.mode = Sender::Stall;
    choices.start(late.key());
    check(QTest::qWaitFor([&] { return received(choices)>0; }),"start without conflict");
    choices.togglePause(late.key());
    check(QTest::qWaitFor([&] { return choices.progress()["paused"].toBool(); }),"paused before collision");
    QFile added(destination.filePath(late.file.name));
    check(added.open(QIODevice::WriteOnly) && added.write("original")==8,"create a late conflict");
    added.close();
    proxy.mode = Sender::Normal;
    choices.togglePause(late.key());
    resolve(choices,"cancel");
    check(done() && added.open(QIODevice::ReadOnly) && added.readAll()=="original" && saves.size()==5,
          "a file appearing before resume is never silently replaced");
    const auto protectedFile = job('p',"keep-edits.bin");
    choices.setAvailable({protectedFile});
    choices.startAll();
    check(done() && saves.size()==6,"download a copy to edit");
    QFile edited(destination.filePath(protectedFile.file.name));
    check(edited.open(QIODevice::WriteOnly) && edited.write("local change")==12,"modify downloaded file");
    edited.close();
    check(QTest::qWaitFor([&] { return choices.files().first().toMap()["localState"]=="modified"; }),
          "length change restores the download action");
    choices.startAll();
    check(done() && saves.size()==7 && QFile::exists(destination.filePath("keep-edits (1).bin")) &&
          edited.open(QIODevice::ReadOnly) && edited.readAll()=="local change","redownload preserves edits with a numbered copy");
    for (bool secure : {false,true}) {
        browserDownload(BrowserRoute::Direct,secure);
        browserDownload(BrowserRoute::Disconnect,secure);
        browserDownload(BrowserRoute::Host,secure);
    }
    browserDownload(BrowserRoute::Untrusted,true);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
