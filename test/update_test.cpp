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

namespace {
void check(bool ok,const char* what)
{
    if (!ok) throw std::runtime_error(what);
}

struct Response {
    int code;
    QByteArray data;
    QUrl location;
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
        if (!result.location.isEmpty()) setAttribute(QNetworkRequest::RedirectionTargetAttribute,result.location);
        open(ReadOnly);
        QTimer::singleShot(0,this,[this] {
            if (isFinished()) return;
            Q_EMIT readyRead();
            if (isFinished()) return;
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
    net.replies = {release("v" DROP_VERSION)};
    client.check();
    client.check();
    waitFor(client,"current");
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
    net.replies = {release("v100.0.0",true),release("v99.1.0-beta.2")};
    client.check();
    waitFor(client,"checkFailed");
    net.replies = {{200,"<html>login</html>"},release("v0.0.0")};
    client.check();
    waitFor(client,"current");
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
    check(!strict.launch(),"reject corrupt package");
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
    const QDir from(dir.filePath("new")), to(dir.filePath("old"));
    const auto installed = [&] { return read("old/lib/one")=="new" && read("old/lib/two")=="second"; };
    bool tested = false;
    check(drop::replaceFiles(from,to,QDir(dir.filePath("backup")),[&] {
        tested = installed();
        return false;
    })==drop::InstallResult::Restored && tested && read("old/lib/one")=="old" &&
       !dir.exists("old/lib/two") && read("old/user")=="user","rollback after runtime check failure");
    check(drop::replaceFiles(from,to,QDir(dir.filePath("retry")),installed)==drop::InstallResult::Installed &&
          installed() && read("old/user")=="user","upgrade preserves unrelated files");
}
}

int main(int argc,char** argv)
try {
    QCoreApplication app(argc,argv);
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir temp;
    check(temp.isValid(),"temp dir");
    QSettings prefs(temp.filePath("prefs.ini"),QSettings::IniFormat);
    requests(prefs);
    replace(QDir(temp.path()));
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
