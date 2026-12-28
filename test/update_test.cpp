#include "updates.h"
#include "updatefiles.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>
#include <openssl/evp.h>
#include <iostream>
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
    QNetworkReply::NetworkError error = QNetworkReply::NoError;
};

class Reply : public QNetworkReply {
    QByteArray body;
    qsizetype offset = 0;
public:
    Reply(const QNetworkRequest& request,Response result,QObject* parent)
        : QNetworkReply(parent),body(std::move(result.data))
    {
        setRequest(request);
        setUrl(request.url());
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute,result.code);
        if (result.error!=NoError) setError(result.error,"test network error");
        if (!result.location.isEmpty()) setAttribute(QNetworkRequest::RedirectionTargetAttribute,result.location);
        open(ReadOnly);
        QTimer::singleShot(0,this,[this,total=result.pendingTotal] {
            if (isFinished()) return;
            Q_EMIT readyRead();
            if (isFinished()) return;
            if (total) {
                Q_EMIT downloadProgress(body.size(),total);
                return;
            }
            setFinished(true);
            Q_EMIT finished();
        });
    }
    void abort() override
    {
        setError(OperationCanceledError,"cancelled");
        setFinished(true);
        Q_EMIT finished();
    }
    qint64 bytesAvailable() const override { return body.size()-offset+QNetworkReply::bytesAvailable(); }
    qint64 readData(char* data,qint64 size) override
    {
        const auto n = qMin<qint64>(size,body.size()-offset);
        if (!n) return -1;
        memcpy(data,body.constData()+offset,n);
        offset += n;
        return n;
    }
};

class Network : public QNetworkAccessManager {
public:
    QList<Response> replies;
    QList<QUrl> urls;
    QNetworkReply* createRequest(Operation op,const QNetworkRequest& req,QIODevice*) override
    {
        check(op==GetOperation && !req.hasRawHeader("Authorization") &&
              req.attribute(QNetworkRequest::CookieLoadControlAttribute)==QNetworkRequest::Manual,
              "anonymous GET");
        urls.append(req.url());
        return new Reply(req,replies.empty() ? Response{500} : replies.takeFirst(),this);
    }
};

const QString asset = "RiwoDrop-Windows-x64.exe";
const QByteArray package("test payload");
const QByteArray digest = QCryptographicHash::hash(package,QCryptographicHash::Sha256).toHex()
                          +"  "+asset.toUtf8()+"\n";
Response release(QString version="v99.10.0",bool preview=false,bool complete=true)
{
    QJsonArray assets{QJsonObject{{"name",asset},{"browser_download_url","https://example.org/unsafe"}},
                      QJsonObject{{"name",asset+".sha256.sig"}}};
    if (complete) assets.append(QJsonObject{{"name",asset+".sha256"}});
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
    net.replies = {{0,{},{},0,QNetworkReply::HostNotFoundError},{0,{},{},0,QNetworkReply::TimeoutError}};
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
    const auto installed = [&] { return read("old/lib/one")=="new" && read("old/lib/two")=="second"; };
    bool tested = false;
    check(drop::replaceFiles(from,to,QDir(dir.filePath("backup")),[&] {
        tested = installed();
        return false;
    })==drop::InstallResult::Restored && tested && read("old/lib/one")=="old" &&
       !dir.exists("old/lib/two") && read("old/user")=="user","rollback after runtime check failure");
    check(drop::replaceFiles(from,to,QDir(dir.filePath("retry")),installed)==drop::InstallResult::Installed &&
          installed() && read("old/user")=="user" && !dir.exists("retry/lib/same"),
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
            const auto result = drop::replaceFiles(from,to,backup,[&] {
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
            const auto result = drop::replaceFiles(from,to,QDir(dir.filePath("backup")),[&] {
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
#endif
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir temp;
    check(temp.isValid(),"temp dir");
    QSettings prefs(temp.filePath("prefs.ini"),QSettings::IniFormat);
    polling(prefs);
    previewChecks(prefs);
    requests(prefs);
    replace(QDir(temp.path()));
#ifdef Q_OS_LINUX
    linuxLibraries();
#endif
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
