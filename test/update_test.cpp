#include "app/controller.h"
#include "updates/updates.h"
#include "updates/updatefiles.h"
#include <QCoreApplication>
#include <QDesktopServices>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibraryInfo>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QSaveFile>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>
#include <openssl/evp.h>
#include <iostream>
#ifdef Q_OS_WIN
#include <asio/ip/tcp.hpp>
#endif
#ifdef Q_OS_LINUX
#include <filesystem>
#endif

namespace {
void check(bool ok,const char* what)
{
    if (!ok) throw std::runtime_error(what);
}

struct Response {
    int code;
    QByteArray data;
    QUrl location;
    qint64 pendingTotal = 0;
    drop::HttpReply::Error error = drop::HttpReply::NoError;
};

class Network : public drop::HttpClient {
public:
    QList<Response> replies;
    QList<QUrl> urls;
    drop::HttpReply* getUpdate(const drop::HttpRequest& req) override
    {
        check(!req.headers.contains("Authorization") && !req.headers.contains("Cookie"),"anonymous GET");
        urls.append(req.url);
        auto reply = new drop::HttpReply(this);
        const auto result = replies.empty() ? Response{500} : replies.takeFirst();
        QTimer::singleShot(0,reply,[reply,result] {
            if (reply->isFinished()) return;
            reply->status = result.code;
            if (!result.location.isEmpty()) reply->headers.insert("Location",result.location.toEncoded());
            if (result.pendingTotal) reply->headers.insert("Content-Length",QByteArray::number(result.pendingTotal));
            reply->append(result.data);
            if (!result.pendingTotal) reply->finish(result.error,"test network error");
        });
        return reply;
    }
};

const QString asset = "test-package.deb";
const QByteArray package("test payload");
const QByteArray digest = QCryptographicHash::hash(package,QCryptographicHash::Sha256).toHex()
                          +"  "+asset.toUtf8()+"\n";
Response release(QString version="v99.10.0",bool preview=false,bool complete=true,QString name=asset)
{
    QJsonArray assets{QJsonObject{{"name",name},{"browser_download_url","https://example.org/unsafe"}},
                      QJsonObject{{"name",name+".sha256.sig"}}};
    if (complete) assets.append(QJsonObject{{"name",name+".sha256"}});
    return {200,QJsonDocument(QJsonObject{{"tag_name",version},{"prerelease",preview},
                 {"assets",assets},{"body","changes"}}).toJson()};
}

void waitFor(drop::Updates& client,const char* phase)
{
    if (!QTest::qWaitFor([&]{return client.info()["phase"].toString()==phase;},3000)) {
        std::cerr << "actual phase = " << client.info()["phase"].toString().toStdString() << '\n';
        throw std::runtime_error(phase);
    }
}

class Installer : public QObject {
    Q_OBJECT
public:
    QList<QUrl> opened;
public Q_SLOTS:
    void open(const QUrl& url) { opened.append(url); }
};

void polling(QSettings& prefs)
{
    const drop::NetworkOptions opts{"direct"};
    Network net;
    drop::Updates client(prefs,opts,{{false,"one/drop"}},asset,{},&net);
    QSignalSpy notices(&client,&drop::Updates::newVersion);
    client.start();
    auto timer = client.findChild<QTimer*>("automaticUpdateCheck");
    check(timer && !timer->isSingleShot() && timer->isActive() && timer->interval()==60000,
          "first check after one minute on a repeating timer");
    // Drive real timer events without waiting half an hour per release.
    const auto tick = [&] {
        timer->start(0);
        check(QTest::qWaitFor([&]{ return timer->isActive() && timer->interval()==30*60000; },1000),
              "each timeout arms the next half-hour check");
    };
    net.replies = {release("v0.0.0"),{503},release(),release(),release("v99.11.0")};
    tick();
    waitFor(client,"ahead");
    tick();
    waitFor(client,"checkFailed");
    tick();
    waitFor(client,"available");
    tick();
    waitFor(client,"available");
    tick();
    waitFor(client,"available");
    check(net.urls.size()==5 && notices.size()==2 && notices.last().first()=="v99.11.0",
          "detect releases while running, recover after failure and notify once per version");

    const auto id = timer->timerId();
    net.replies = {{200,{},{},10}};
    client.start();
    client.check();
    client.check();
    check(timer->timerId()==id,"repeated start and manual checks leave the schedule alone");
    tick();
    check(net.urls.size()==6 && client.info()["phase"]=="checking","busy tick starts no second request");
    client.setAutomatic(false);
    check(!timer->isActive() && client.info()["phase"]=="checking","manual request survives disabling");
    client.cancel();
    client.setAutomatic(true);
    check(timer->isActive() && timer->interval()==60000,"re-enable first delay");
    net.replies = {{200,{},{},10}};
    tick();
    client.setAutomatic(false);
    check(!timer->isActive() && client.info()["phase"]=="idle","cancel only the background request");
    client.setAutomatic(true);
    net.replies = {release()};
    client.checkAutomatically();
    client.check();
    waitFor(client,"available");
    check(net.urls.size()==8 && notices.size()==2,"manual check reuses pending background request");
    net.replies = {{200,digest},{200,package}};
    client.download();
    client.download();
    client.check();
    tick();
    waitFor(client,"ready");
    tick();
    check(net.urls.size()==10 && client.info()["phase"]=="ready","polling preserves the verified package");

    Installer installer;
    QDesktopServices::setUrlHandler("file",&installer,"open");
    client.installOnExit();
    client.installOnExit();
    tick();
    check(installer.opened.isEmpty() && net.urls.size()==10 && client.info()["phase"]=="ready",
          "deferring keeps the verified package without starting installation");
    QTimer::singleShot(0,QCoreApplication::instance(),&QCoreApplication::quit);
    QCoreApplication::exec();
    QDesktopServices::unsetUrlHandler("file");
    check(installer.opened.size()==1 && installer.opened.first().fileName()==asset,
          "a normal exit starts the deferred installer exactly once");
    const QFileInfo staged(installer.opened.first().toLocalFile());
    check(staged.size()==package.size() && staged.dir().exists(".complete"),"deferred installer remains available");
    QFile::remove(staged.filePath());
    staged.dir().remove(".complete");
    QDir().rmdir(staged.absolutePath());
}

void previewChecks(QSettings& prefs)
{
    const drop::NetworkOptions opts{"direct"};
    const drop::ReleaseSource gitee{false,"one/drop"}, github{true,"two/drop"};
    Network net;
    drop::Updates client(prefs,opts,{gitee,github},asset,{},&net);
    const auto list = [](std::initializer_list<Response> entries) {
        QJsonArray items;
        for (const auto& entry : entries) items.append(QJsonDocument::fromJson(entry.data).object());
        items.append(QJsonObject{{"tag_name","v999.0.0"},{"draft",true}});
        return Response{200,QJsonDocument(items).toJson()};
    };
    check(!client.previews(),"stable by default");
    client.setPreviews(true);
    check(prefs.value("updates/previews").toBool(),"preview preference persisted");
    net.replies = {list({release("v99.1.0-beta.2",true),release("v99.1.0-beta.10",true),
                         release("v99.0.1"),release("update.test")})};
    client.checkAutomatically();
    waitFor(client,"available");
    check(net.urls.last().path().endsWith("/releases") && client.info()["version"]=="v99.1.0-beta.10" &&
          client.info()["preview"].toBool(),"newest preview even when not first");
    net.replies = {{500},list({release("v99.1.0-rc.1"),release("v99.1.0")})};
    client.check();
    waitFor(client,"available");
    check(net.urls.last().host()=="api.github.com" && net.urls.last().path().endsWith("/releases") &&
          client.info()["version"]=="v99.1.0" && !client.info()["preview"].toBool(),"final outranks rc on mirror");
    net.replies = {list({release("v99.2.0",true,false)}),
                   list({release("v99.3.0",true),release("v99.2.0",true)})};
    client.check();
    waitFor(client,"available");
    check(client.info()["preview"].toBool() && client.info()["version"]=="v99.2.0",
          "numeric preview and matching tag on mirror");
    client.setPreviews(false);
    check(client.info()["version"].toString().isEmpty(),"disable previews clears cached preview");
    const auto preview = release("v99.1.0",true);
    net.replies = {preview,list({preview,release("v99.0.1")})};
    client.check();
    waitFor(client,"available");
    check(client.info()["version"]=="v99.0.1" && client.info()["source"]=="Gitee" &&
          !client.info()["preview"].toBool(),"Gitee latest may mask an earlier stable release");
    net.replies = {preview,list({preview}),{404}};
    client.check();
    waitFor(client,"checkFailed");
    const auto issues = client.info()["problems"].toList();
    check(issues.size()==2 && issues.first().toMap()["reason"]=="preview" &&
          issues.first().toMap()["detail"]=="v99.1.0" && issues.last().toMap()["reason"]=="notFound",
          "preview-only primary and empty mirror are not network errors");
    net.replies = {{0,{},{},0,drop::HttpReply::NetworkError},{0,{},{},0,drop::HttpReply::TimeoutError}};
    client.check();
    waitFor(client,"checkFailed");
    const auto errors = client.info()["problems"].toList();
    check(errors.size()==2 && errors.first().toMap()["reason"]=="network" &&
          errors.last().toMap()["reason"]=="timeout","retain both source failures");
    net.replies = {{429},release("update.test")};
    client.check();
    waitFor(client,"checkFailed");
    const auto badTag = client.info()["problems"].toList();
    check(badTag.first().toMap()["reason"]=="limit" && badTag.last().toMap()["reason"]=="tag",
          "rate limit and invalid tag");
    client.setPreviews(true);
    net.replies = {{200,"[]"},{200,"not JSON"}};
    client.check();
    waitFor(client,"checkFailed");
    const auto none = client.info()["problems"].toList();
    check(none.first().toMap()["reason"]=="empty" && none.last().toMap()["reason"]=="invalid",
          "empty release list differs from malformed data");
    client.setPreviews(false);
}

void requests(QSettings& prefs)
{
    const drop::NetworkOptions opts{"direct"};
    const drop::ReleaseSource gitee{false,"one/drop"}, github{true,"two/drop"};
    Network net;
    drop::Updates client(prefs,opts,{gitee,github},asset,{},&net);
    QSignalSpy notices(&client,&drop::Updates::newVersion);
    check(client.automatic(),"automatic by default");
    client.setAutomatic(false);
    client.start();
    client.checkAutomatically();
    check(!client.automatic() && net.urls.isEmpty(),"disable background requests");
    net.replies = {release(QStringLiteral(DROP_VERSION).contains('-') ? "v0.0.0" : "v" DROP_VERSION)};
    client.check();
    client.check();
    waitFor(client,QStringLiteral(DROP_VERSION).contains('-') ? "ahead" : "current");
    check(client.info()["problems"].toList().isEmpty(),"no errors on a successful version check");
    check(net.urls==QList<QUrl>{QUrl("https://gitee.com/api/v5/repos/one/drop/releases/latest")},
          "primary only when successful, no duplicate checks");
    net.replies = {{404},release()};
    client.check();
    waitFor(client,"available");
    check(net.urls.last()==QUrl("https://api.github.com/repos/two/drop/releases/latest") &&
          client.info()["notes"]=="changes" && client.info()["source"]=="GitHub","fallback on HTTP error");
    client.skip();
    check(prefs.value("updates/skip")=="v99.10.0","skip persists");
    check(notices.isEmpty(),"manual checks do not send a second notification");
    client.setAutomatic(true);
    net.replies = {release()};
    client.checkAutomatically();
    waitFor(client,"idle");
    check(notices.isEmpty() && client.info()["version"].toString().isEmpty(),"skipped version stays hidden");
    net.replies = {{404},release("v99.11.0")};
    client.checkAutomatically();
    waitFor(client,"available");
    check(notices.size()==1 && notices.first().first()=="v99.11.0","notify after background fallback");
    net.replies = {release("v99.11.0")};
    client.checkAutomatically();
    waitFor(client,"available");
    check(notices.size()==1,"same version on primary does not repeat notification");
    net.replies = {release("v99.12.0")};
    client.checkAutomatically();
    waitFor(client,"available");
    check(notices.size()==2 && notices.last().first()=="v99.12.0","notify for subsequent newer version");
    client.setAutomatic(false);
    net.replies = {release("v100.0.0",true),{200,"[]"},release("v99.1.0-beta.2")};
    client.check();
    waitFor(client,"checkFailed");
    net.replies = {{200,"<html>login</html>"},release("v0.0.0")};
    client.check();
    waitFor(client,"ahead");
    check(client.info()["published"]=="v0.0.0" && client.info()["problems"].toList().isEmpty(),
          "successful fallback to an older release");
    net.replies = {release("v99.10.0",false,false),release("v99.10.0",false,false)};
    client.check();
    waitFor(client,"manual");
    client.download();
    check(client.info()["phase"]=="manual","no download without checksum");
    net.replies = {release("v99.10.0",false,false),release("v99.9.0")};
    client.check();
    waitFor(client,"manual");
    check(client.info()["source"]=="Gitee" && client.info()["version"]=="v99.10.0",
          "stale mirror cannot override primary release");
    net.replies = {release("v99.10.0",false,false),release()};
    client.check();
    waitFor(client,"available");
    check(client.info()["source"]=="GitHub","mirror supplies missing package for same tag");
    net.replies = {release()};
    client.check();
    client.cancel();
    waitFor(client,"idle");
    net.replies = {release()};
    client.check();
    waitFor(client,"available");
    check(client.info()["source"]=="Gitee","manual checks override skip, restart on primary");
    net.replies = {{200,digest},{200,QByteArray(4096,'a'),{},8192}};
    client.download();
    check(QTest::qWaitFor([&]{return client.info()["speed"].toString()!="0 B/s";},2500) &&
          client.info()["percent"]==50 && client.info()["amount"]=="4.0 KiB / 8.0 KiB","live bytes and speed");
    check(QTest::qWaitFor([&]{return client.info()["speed"]=="0 B/s";},2500),"speed decays while stalled");
    client.cancel();
    check(client.info()["received"]==0 && client.info()["percent"]==-1,"clear progress after cancel");
    net.replies = {{200,digest},{200,QByteArray(256,'a'),{},-1}};
    client.download();
    check(QTest::qWaitFor([&]{return client.info()["received"]==256;}) &&
          client.info()["percent"]==-1 && client.info()["amount"]=="256 B","bytes without total size");
    client.cancel();
    net.replies = {{302,{},QUrl("https://foruda.gitee.com/check")},{200,digest},
                   {200,"corrupt"},{302,{},QUrl("https://release-assets.githubusercontent.com/file")},{200,package}};
    client.download();
    waitFor(client,"ready");
    check(net.urls.at(net.urls.size()-3)==gitee.asset("v99.10.0",asset) &&
          net.urls.at(net.urls.size()-2)==github.asset("v99.10.0",asset),
          "pinned asset path, checksum mismatch retries identical tag on mirror");
    drop::Updates strict(prefs,opts,{gitee},asset,{},&net);
    net.replies = {release(),{200,digest},{302,{},QUrl("https://gitee.com.example.org/zip")}};
    strict.check();
    waitFor(strict,"available");
    strict.download();
    waitFor(strict,"downloadFailed");
    check(net.urls.last().host()=="gitee.com" && !strict.launch(),"forbid external redirect");
    net.replies = {{200,digest},{200,"tampered"}};
    strict.download();
    waitFor(strict,"downloadFailed");
    check(!strict.launch() && strict.info()["problems"].toList().first().toMap()["reason"]=="checksum",
          "reject corrupt package and explain checksum failure");
    net.replies = {{200,"wrong hash"}};
    strict.download();
    waitFor(strict,"downloadFailed");
    check(net.urls.last().path().endsWith(".sha256"),"reject malformed digest before package");

    std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)> pair(EVP_PKEY_Q_keygen(nullptr,nullptr,"ED25519"),EVP_PKEY_free);
    std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    unsigned char key[32], signature[64];
    size_t keyLen = sizeof(key), size = sizeof(signature);
    const QByteArray message = "v99.10.0\n"+digest;
    check(pair && ctx && EVP_PKEY_get_raw_public_key(pair.get(),key,&keyLen)==1 &&
          EVP_DigestSignInit(ctx.get(),nullptr,nullptr,nullptr,pair.get())==1 &&
          EVP_DigestSign(ctx.get(),signature,&size,reinterpret_cast<const unsigned char*>(message.constData()),
                         message.size())==1,"sign fixture");
    const QByteArray sig(reinterpret_cast<char*>(signature),size);
    drop::Updates pinned(prefs,opts,{gitee},asset,QByteArray(reinterpret_cast<char*>(key),keyLen),&net);
    net.replies = {release("v99.10.1"),{200,digest},{200,sig}};
    pinned.check();
    waitFor(pinned,"available");
    pinned.download();
    waitFor(pinned,"downloadFailed");
    check(net.urls.last().path().endsWith(".sha256.sig"),"reject replay under another tag");
    net.replies = {release(),{200,digest},{200,sig},{200,package}};
    pinned.check();
    waitFor(pinned,"available");
    pinned.download();
    waitFor(pinned,"ready");
}

#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
#ifdef Q_OS_WIN
const QString appName = "RiwoDrop.exe", helperName = "RiwoUpdater.exe";
#else
const QString appName = "RiwoDrop", helperName = "RiwoUpdater";
#endif

// Use the test executable as an offline stand-in for the installed application.
QProcessEnvironment stagePortable(const QDir& work)
{
    const QDir bin(QCoreApplication::applicationDirPath()), payload(work.filePath("payload/app"));
    check(work.mkpath("payload/app") && work.mkdir("target"),"stage restart test");
    for (const auto& root : {QDir(work.filePath("target")),payload}) {
        check(QFile::copy(bin.filePath(helperName),root.filePath(helperName)) &&
              QFile::copy(QCoreApplication::applicationFilePath(),root.filePath(appName)) &&
              QFile(root.filePath("qt.conf")).open(QIODevice::WriteOnly),"stage offline app");
    }
    check(QFile(payload.filePath("new-version")).open(QIODevice::WriteOnly),"stage version marker");
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("PATH",bin.path()+QDir::listSeparator()+env.value("PATH"));
    return env;
}

void restartModes()
{
    for (bool manual : {true,false}) {
        QTemporaryDir temp;
        check(temp.isValid(),"temporary restart directory");
        const QDir work(temp.path()), target(work.filePath("target")), payload(work.filePath("payload/app"));
        QProcess helper;
        helper.setProcessEnvironment(stagePortable(work));
        QProcess parent;
        parent.start(QCoreApplication::applicationFilePath(),{"--update-parent"});
        check(parent.waitForStarted(),"start simulated app");
        QStringList args{target.path(),QString::number(parent.processId()),"v" DROP_VERSION,work.path()};
        if (manual) args.append("--no-restart");
        helper.start(payload.filePath(helperName),args);
        check(helper.waitForStarted() && parent.waitForFinished() && helper.waitForFinished() &&
              helper.exitStatus()==QProcess::NormalExit && !helper.exitCode() &&
              target.exists("new-version") && work.exists(".complete"),"apply update after parent exit");
        check(QTest::qWaitFor([&]{ return target.exists("relaunched"); },manual ? 500 : 3000)!=manual,
              "only automatic mode relaunches the app");
    }
}
#endif

#ifdef Q_OS_WIN
// Exercise the real download, staging and exit paths with an offline EXE that
// records the NSIS arguments instead of modifying the machine's installation.
const QString setupName = "RiwoDrop-Windows-x64.exe";

drop::nearby::Config installedNetwork()
{
    QStandardPaths::setTestModeEnabled(true);
    const QDir dir(QCoreApplication::applicationDirPath());
    QCoreApplication::setApplicationName(QFileInfo(dir.absoluteFilePath("..")).canonicalFilePath().section('/',-1));
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.filePath("config"));
    drop::nearby::Network wifi;
    wifi.id = "wifi";
    wifi.ip = asio::ip::make_address_v4("127.0.0.2");
    wifi.prefix = 8;
    auto ethernet = wifi;
    ethernet.id = "ethernet";
    ethernet.ip = asio::ip::make_address_v4("127.0.0.3");
    return {[ethernet,wifi] { return QList{ethernet,wifi}; },0};
}

// 0.1.3 launches the *new* portable helper with the old listeners still
// open, then removes both selection keys before the new app can read them.
int legacyClient(const QString& mode)
{
    const auto networks = installedNetwork().interfaces();
    const auto wifi = networks.last();
    asio::io_context io;
    asio::ip::tcp::acceptor web(io,{wifi.ip,0});
    const auto port = web.local_endpoint().port();
    asio::ip::tcp::acceptor lan(io,{networks.first().ip,mode=="ambiguous" ? port : quint16(0)});
    QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    prefs.setValue("test/oldLink","http://"+wifi.address()+":"+QString::number(port)+"/s/old");
    prefs.setValue("test/legacy",mode);
    prefs.setValue("share/port",port);
    // Older releases leave the picker history from another run untouched.
    if (mode=="remembered" || mode=="switched" || mode=="rememberedStopped") {
        const auto& saved = mode=="switched" ? networks.first() : wifi;
        prefs.setValue("share/lastAdapter",saved.id);
        prefs.setValue("share/lastAddress",saved.address());
    }
    if (mode=="stopped" || mode=="rememberedStopped") {
        web.close();
        lan.close();
    } else {
        prefs.setValue("share/address",wifi.address());
        prefs.setValue("share/adapter",wifi.id);
    }
    prefs.sync();
    QDir target(QCoreApplication::applicationDirPath()), work(target);
    check(work.cdUp(),"legacy update directory");
    const QDir payload(work.filePath("payload/app"));
    check(QProcess::startDetached(payload.filePath(helperName),
          {target.path(),QString::number(QCoreApplication::applicationPid()),"v" DROP_VERSION,work.path()},
          payload.path()),"launch portable helper from legacy client");
    prefs.remove("share/adapter");
    prefs.remove("share/address");
    prefs.sync();
    return 0;
}

void checkRelaunch(const QDir& target)
{
    QFile result(target.filePath("relaunched"));
    check(result.open(QIODevice::ReadOnly),"read restart result");
    if (result.size()) throw std::runtime_error(result.readAll().toStdString());
}

void legacyUpgrade(const QString& mode)
{
    QTemporaryDir temp;
    check(temp.isValid(),"temporary legacy upgrade directory");
    const QDir work(temp.path()), target(work.filePath("target"));
    QProcess client;
    client.setProcessEnvironment(stagePortable(work));
    client.start(target.filePath(appName),{"--legacy-client",mode});
    check(client.waitForFinished(5000) && !client.exitCode(),"run legacy client");
    check(QTest::qWaitFor([&]{ return target.exists("relaunched") && work.exists(".complete"); },7000),
          "legacy update restarted");
    check(target.exists("config/Riwo/RiwoDrop.ini"),"legacy settings survive file replacement");
    checkRelaunch(target);
    check(target.entryList({".riwodrop-resume-*"},QDir::Files|QDir::Hidden).isEmpty(),
          "consume the update snapshot exactly once");
}

int installedClient(const QString& mode)
{
    const QDir dir(QCoreApplication::applicationDirPath());
    drop::Controller controller(installedNetwork());
    QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    controller.start("127.0.0.2","wifi");
    check(QTest::qWaitFor([&]{ return !controller.session()["link"].toString().isEmpty(); }),"share before update");
    prefs.setValue("test/oldLink",controller.session()["link"]);
    const bool stopped = mode=="stopped";
    prefs.setValue("test/stopped",stopped);
    prefs.sync();
    if (stopped) {
        controller.setSharing(false);
        check(QTest::qWaitFor([&]{ return !controller.session()["running"].toBool(); }),"stop before update");
    }
    const drop::NetworkOptions opts{"direct"};
    Network net;
    QFile self(QCoreApplication::applicationFilePath());
    check(self.open(QIODevice::ReadOnly),"read mock installer");
    const auto bytes = self.readAll();
    const auto sha = QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();
    net.replies = {release("v99.10.0",false,true,setupName),{200,sha+"  "+setupName.toUtf8()+"\n"},{200,bytes}};
    check(drop::Updates::nativePackage()==setupName,"identify installed Windows app");
    drop::Updates client(prefs,opts,{{false,"one/drop"}},setupName,{},&net);
    client.start();
    client.check();
    waitFor(client,"available");
    client.download();
    waitFor(client,"ready");
    controller.installUpdate(client,false);
    QTimer::singleShot(0,&controller,[&] {
        if (mode=="manual") QCoreApplication::quit();
        else controller.installUpdate(client,true);
    });
    QTimer::singleShot(3000,&controller,[] { QCoreApplication::exit(1); });
    check(!QCoreApplication::exec(),"switch deferred installation to automatic");
    QTest::qSleep(250);
    check(!dir.exists("new-version"),"do not overwrite an app that is still running");
    if (!stopped)
        check(prefs.value("share/adapter")=="wifi" && prefs.value("share/address")=="127.0.0.2",
              "updating preserves the selected adapter");
    return prefs.value("updates/failed").toBool() ? 1 : 0;
}

void checkRestoredWeb(bool legacy)
{
    drop::Controller controller(installedNetwork());
    QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    const auto old = prefs.value("test/oldLink").toUrl();
    const auto mode = prefs.value("test/legacy").toString();
    if (mode=="ambiguous" || mode=="stopped") {
        check(controller.session()["address"].toString().isEmpty() && !controller.session()["running"].toBool() &&
              !controller.session()["busy"].toBool() && !prefs.contains("share/address") &&
              !prefs.contains("share/lastAdapter"),"no legacy restore without a unique active web listener");
        return;
    }
    if (mode=="rememberedStopped" || prefs.value("test/stopped").toBool()) {
        const auto session = controller.session();
        check(!session["busy"].toBool() && !session["running"].toBool() && session["link"].toString().isEmpty() &&
              session["adapterId"]=="wifi" && session["address"]==old.host(),"remember the adapter without sharing");
        return;
    }
    check(QTest::qWaitFor([&]{ return !controller.session()["link"].toString().isEmpty(); },1500),
          "restore sharing on the first launch after updating");
    const auto link = controller.session()["link"].toUrl();
    check(prefs.value("share/adapter")=="wifi" && prefs.value("share/address")==old.host(),
          "save the restored active adapter for subsequent restarts");
    check(link.host()=="127.0.0.2" && (legacy || link.port()==old.port()) && link.path()!=old.path() &&
          controller.session()["adapterId"]=="wifi","new session on the saved endpoint");
    QNetworkAccessManager browser;
    browser.setProxy(QNetworkProxy::NoProxy);
    auto reply = browser.get(QNetworkRequest(link));
    check(QTest::qWaitFor([&]{ return reply->isFinished(); },2000) &&
          reply->attribute(QNetworkRequest::HttpStatusCodeAttribute)==200 &&
          reply->readAll().contains("<title>Riwo Drop"),"open the new web page without a second restart");
    auto staleLink = old;
    staleLink.setPort(link.port());
    auto stale = browser.get(QNetworkRequest(staleLink));
    check(QTest::qWaitFor([&]{ return stale->isFinished(); },2000) &&
          stale->attribute(QNetworkRequest::HttpStatusCodeAttribute)==404,"pre-update link stays invalid");
}

void silentInstall()
{
    const QDir bin(QCoreApplication::applicationDirPath());
    for (const QString mode : {"manual","auto","stopped"}) {
        const bool manual = mode=="manual";
        QTemporaryDir temp;
        const QDir target(temp.filePath("自定义 Riwo Drop"));
        const QDir qt(QLibraryInfo::path(QLibraryInfo::BinariesPath));
        check(temp.isValid() && QDir().mkpath(target.path()) &&
              QFile::copy(bin.filePath(helperName),target.filePath(helperName)) &&
              QFile::copy(QCoreApplication::applicationFilePath(),target.filePath(appName)) &&
              QFile::copy(qt.filePath("Qt6Core.dll"),target.filePath("Qt6Core.dll")) &&
              QFile(target.filePath("qt.conf")).open(QIODevice::WriteOnly) &&
              QFile(target.filePath("Uninstall.exe")).open(QIODevice::WriteOnly),"stage Windows installation");
        QProcess client;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert("PATH",bin.path()+QDir::listSeparator()+env.value("PATH"));
        env.insert("RIWODROP_TEST_TARGET",target.path());
        client.setProcessEnvironment(env);
        client.start(target.filePath(appName),{"--installed-client",mode});
        check(client.waitForFinished(10000),"finish update client");
        if (client.exitCode()) std::cerr << client.readAllStandardError().toStdString();
        check(!client.exitCode(),"start silent installation");
        check(QTest::qWaitFor([&]{return target.exists("checked");},7000),
              "install in place silently, then validate the requested version");
        check(QTest::qWaitFor([&]{return target.exists("relaunched");},manual ? 500 : 6000)!=manual,
              "installed app only restarts in automatic mode");
        if (!manual) checkRelaunch(target);
    }
}
#endif

void replace(const QDir& dir)
{
    auto write = [&](QString name,QByteArray data) {
        QFile file(dir.filePath(name));
        check(file.open(QIODevice::WriteOnly) && file.write(data)==data.size(),"write fixture");
    };
    auto read = [&](QString name) {
        QFile file(dir.filePath(name));
        check(file.open(QIODevice::ReadOnly),"read fixture");
        return file.readAll();
    };
    check(dir.mkpath("old/lib") && dir.mkpath("new/lib") && dir.mkdir("backup") && dir.mkdir("retry"),"stage");
    write("old/lib/one","old");
    write("old/user","user");
    write("new/lib/one","new");
    write("new/lib/two","second");
    write("new/lib/same","identical");
    write("old/lib/same","identical");
    const QDir from(dir.filePath("new")), to(dir.filePath("old"));
    const auto installed = [&](const QDir& root) {
        return read(root.filePath("lib/one"))=="new" && read(root.filePath("lib/two"))=="second";
    };
    check(dir.mkpath("old/translations"),"translation directory");
    write("old/translations/qt_zh_CN.qm","old translation");
    int checks = 0;
    check(drop::replaceFiles(from,to,QDir(dir.filePath("backup")),[&](const QDir& root) {
        ++checks;
        return root.exists("translations/qt_zh_CN.qm");
    })==drop::InstallResult::Restored && checks==1 && read("old/lib/one")=="old" &&
          !dir.exists("backup/lib/one") && !dir.exists("old/lib/two") &&
          read("old/translations/qt_zh_CN.qm")=="old translation",
          "an old translation cannot mask an incomplete update before installation");
    bool tested = false;
    check(drop::replaceFiles(from,to,QDir(dir.filePath("backup")),[&](const QDir& root) {
        if (root==from) return installed(root);
        tested = root==to && installed(root);
        return false;
    })==drop::InstallResult::Restored && tested && read("old/lib/one")=="old" &&
       !dir.exists("old/lib/two") && read("old/user")=="user","rollback after runtime check failure");
    check(drop::replaceFiles(from,to,QDir(dir.filePath("retry")),installed)==drop::InstallResult::Installed &&
          installed(to) && read("old/user")=="user" && !dir.exists("retry/lib/same"),
          "upgrade preserves unrelated files and skips identical files");
    check(dir.mkdir("new/user"),"conflicting payload directory");
    QString failedFile;
    check(drop::replaceFiles(from,to,QDir(dir.filePath("retry")),installed,&failedFile)==drop::InstallResult::Restored &&
          failedFile=="user","failed path for installation diagnostics");
}

#ifdef Q_OS_LINUX
void linuxLibraries()
{
    namespace fs = std::filesystem;
    const QString soname = "lib/libriwo.core.so.2";
    const auto write = [](const QString& path,const QByteArray& bytes) {
        QFile file(path);
        check(file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size(),"library fixture");
    };
    const auto link = [](const QString& path,const QString& target) {
        fs::create_symlink(target.toStdString(),QFileInfo(path).filesystemFilePath());
    };
    const auto matches = [](const QString& path,const QByteArray& bytes,const QString& target) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly) || file.readAll()!=bytes) return false;
        if (target.isEmpty()) return !QFileInfo(path).isSymLink();
        return QFileInfo(path).isSymLink() &&
               fs::read_symlink(QFileInfo(path).filesystemFilePath())==target.toStdString();
    };
    for (const bool oldLink : {false,true}) for (const bool newLink : {false,true}) {
        QTemporaryDir tmp;
        QDir dir(tmp.path());
        check(tmp.isValid() && dir.mkpath("old/lib") && dir.mkpath("new/lib"),"library directories");
        const QDir from(dir.filePath("new")), to(dir.filePath("old"));
        const QString oldName = oldLink ? "libriwo.core.so.2.0.0" : "";
        const QString newName = newLink ? "libriwo.core.so.2.1.0" : "";
        const auto dest = to.filePath(soname);
        write(to.filePath(soname+".0.0"),"old");
        write(from.filePath(soname+".1.0"),"new");
        if (oldLink) link(dest,oldName);
        else write(dest,"old");
        if (newLink) link(from.filePath(soname),newName);
        else write(from.filePath(soname),"new");
        // A versioned library can also change while its SONAME link stays the same.
        const QString http = "lib/libriwo.http.so.2";
        for (const auto& root : {from,to}) link(root.filePath(http),"libriwo.http.so.2.0.0");
        write(from.filePath(http+".0.0"),"http-new");
        write(to.filePath(http+".0.0"),"http-old");
        for (const bool commit : {false,true}) {
            bool validated = false;
            const QDir backup(dir.filePath(commit ? "retry" : "backup"));
            const auto result = drop::replaceFiles(from,to,backup,[&](const QDir& root) {
                if (root==from) return matches(from.filePath(soname),"new",newName);
                validated = matches(dest,"new",newName) &&
                            matches(to.filePath(http),"http-new","libriwo.http.so.2.0.0") &&
                            matches(to.filePath(soname+".0.0"),"old",{});
                return commit;
            });
            check(validated,"install library entries without writing through old links");
            if (commit)
                check(result==drop::InstallResult::Installed,"commit library upgrade");
            else
                check(result==drop::InstallResult::Restored && matches(dest,"old",oldName) &&
                      matches(to.filePath(http),"http-old","libriwo.http.so.2.0.0") &&
                      !to.exists(soname+".1.0"),"restore link and files after failed validation");
        }
    }

    for (const QString alias : {"libssl.so","libcrypto.so"}) {
        for (const auto& target : {alias+".3",alias+".1.1","./"+alias+".3","../"+alias+".3"}) {
            QTemporaryDir tmp;
            const QDir dir(tmp.path());
            check(tmp.isValid() && dir.mkpath("old/lib") && dir.mkpath("new/lib"),"TLS directories");
            const QDir from(dir.filePath("new")), to(dir.filePath("old"));
            write(from.filePath("lib/"+alias+".3"),"tls3");
            write(from.filePath("lib/"+alias+".1.1"),"tls1");
            write(from.filePath(alias+".3"),"outside lib");
            link(from.filePath("lib/"+alias),target);
            const auto result = drop::replaceFiles(from,to,QDir(dir.filePath("backup")),
                                                   [](const QDir&) { return true; });
            if (target==alias+".3")
                check(result==drop::InstallResult::Installed &&
                      matches(to.filePath("lib/"+alias),"tls3",target),"install exact TLS alias");
            else
                check(result==drop::InstallResult::Restored && !to.exists("lib/"+alias+".3"),
                      "reject noncanonical TLS links before writing");
        }
    }
    for (const bool inPayload : {false,true}) {
        for (const auto& target : {"../other","libriwo.http.so.2.0.0","libriwo.core.so.2.9.9",
                                  "libriwo.core.so.2.3.0","./libriwo.core.so.2.0.0"}) {
            QTemporaryDir tmp;
            QDir dir(tmp.path());
            check(tmp.isValid() && dir.mkpath("old/lib") && dir.mkpath("new/lib"),"invalid link fixture");
            const QDir from(dir.filePath("new")), to(dir.filePath("old"));
            const auto& root = inPayload ? from : to;
            write(root.filePath("other"),"unrelated");
            write(root.filePath("lib/libriwo.http.so.2.0.0"),"other library");
            write(root.filePath(soname+".0.0"),"core");
            if (QString(target)=="libriwo.core.so.2.3.0")
                link(root.filePath(soname+".3.0"),"libriwo.core.so.2.0.0");
            link(root.filePath(soname),target);
            write((inPayload ? to : from).filePath(soname),"regular");
            bool validated = false;
            QString failed;
            const auto result = drop::replaceFiles(from,to,QDir(dir.filePath("backup")),[&](const QDir&) {
                validated = true;
                return true;
            },&failed);
            check(result==drop::InstallResult::Restored && !validated && !failed.isEmpty() &&
                  !dir.exists("backup"),"reject unsafe or broken links before writes");
        }
    }
}
#endif
}

int main(int argc,char** argv)
try {
    QCoreApplication app(argc,argv);
#ifdef Q_OS_WIN
    if (app.arguments().contains("--legacy-client")) return legacyClient(app.arguments().last());
    if (app.arguments().contains("--installed-client")) return installedClient(app.arguments().last());
    if (QFileInfo(app.applicationFilePath()).fileName()==setupName) {
        const QDir target(qEnvironmentVariable("RIWODROP_TEST_TARGET"));
        if (target.isRoot() || !target.exists("Uninstall.exe") ||
            app.arguments().mid(1).join(' ')!="/S /D="+QDir::toNativeSeparators(target.path())) return 2;
        return QFile(target.filePath("new-version")).open(QIODevice::WriteOnly | QIODevice::NewOnly) ? 0 : 3;
    }
#endif
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    if (app.arguments().contains("--update-parent")) {
        QTest::qSleep(250);
        return 0;
    }
    if (QFileInfo(app.applicationFilePath()).fileName()==appName) {
        const QDir dir(app.applicationDirPath());
        if (app.arguments().contains("--check-runtime")) {
            if (argc==3 && (app.arguments().last()!="--expect-version=99.10.0" || !dir.exists("new-version") ||
                            !QFile(dir.filePath("checked")).open(QIODevice::WriteOnly))) return 9;
            return dir.exists("new-version") ? 0 : 1;
        }
        QSaveFile result(dir.filePath("relaunched"));
        if (!result.open(QIODevice::WriteOnly)) return 1;
#ifdef Q_OS_WIN
        if (dir.exists("config") || dir.exists("Uninstall.exe")) {
            try { checkRestoredWeb(!dir.exists("Uninstall.exe")); }
            catch (const std::exception& e) { result.write(e.what()); }
        }
#endif
        return result.commit() ? 0 : 1;
    }
#endif
#ifdef Q_OS_WIN
    if (app.arguments().contains("--hold")) {
        QTimer::singleShot(1500,&app,&QCoreApplication::quit);
        return app.exec();
    }
    QProcess second;
    second.start(app.applicationFilePath(),{"--hold"});
    check(second.waitForStarted() && QTest::qWaitFor([&]{
        return drop::Updates::otherInstance()==second.processId();
    },1200),"detect instance in the same installation");
    check(second.waitForFinished() && !drop::Updates::otherInstance(),"retry after instance exits");
    for (const auto mode : {"wifi","remembered","switched","stopped","rememberedStopped","ambiguous"})
        legacyUpgrade(mode);
    silentInstall();
#endif
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir temp;
    check(temp.isValid(),"temp dir");
    QSettings prefs(temp.filePath("prefs.ini"),QSettings::IniFormat);
    polling(prefs);
    previewChecks(prefs);
    requests(prefs);
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    restartModes();
#endif
    replace(QDir(temp.path()));
#ifdef Q_OS_LINUX
    linuxLibraries();
#endif
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}

#include "update_test.moc"
