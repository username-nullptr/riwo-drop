#include "updates.h"
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QVersionNumber>
#include <openssl/evp.h>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace drop {
namespace {
constexpr int day = 24*60*60;
constexpr qint64 maxPackage = 512LL*1024*1024;

QString cacheRoot()
{
    const auto base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    return base.isEmpty() ? QString() : base+"/updates";
}

bool portable(const QString& name)
{
    return name.endsWith(".zip") || name.endsWith(".tar.gz");
}

QString payloadPath(const QString& work, const QString& package)
{
    const auto root = work+"/payload/"+package.chopped(package.endsWith(".zip") ? 4 : 7);
    return package.endsWith(".zip") ? root : root+"/lib/riwodrop";
}

QString helperName()
{
#ifdef Q_OS_WIN
    return "RiwoUpdater.exe";
#else
    return "RiwoUpdater";
#endif
}

bool validSignature(const QByteArray& key, const QByteArray& signature, const QByteArray& message)
{
    if (key.size()!=32 || signature.size()!=64) return false;
    using Key = std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)>;
    using Context = std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)>;
    Key pub(EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519,nullptr,
            reinterpret_cast<const unsigned char*>(key.constData()),key.size()),EVP_PKEY_free);
    Context ctx(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    return pub && ctx && EVP_DigestVerifyInit(ctx.get(),nullptr,nullptr,nullptr,pub.get())==1 &&
        EVP_DigestVerify(ctx.get(),reinterpret_cast<const unsigned char*>(signature.constData()),signature.size(),
                         reinterpret_cast<const unsigned char*>(message.constData()),message.size())==1;
}
} // namespace

QString ReleaseSource::site() const
{
    return (github ? "https://github.com/" : "https://gitee.com/")+repo+"/releases";
}

QUrl ReleaseSource::latest() const
{
    return QUrl((github ? "https://api.github.com/repos/" : "https://gitee.com/api/v5/repos/")+repo+"/releases/latest");
}

QUrl ReleaseSource::asset(const QString& tag, const QString& name) const
{
    return QUrl(site()+"/download/"+tag+"/"+name);
}

bool ReleaseSource::allows(const QUrl& url) const
{
    if (!url.isValid() || url.scheme()!="https" || !url.userInfo().isEmpty() || url.port(443)!=443) return false;
    const auto host = url.host();
    return github ? host=="github.com" || host=="release-assets.githubusercontent.com" ||
                    host=="objects.githubusercontent.com" :
                    host=="gitee.com" || host=="foruda.gitee.com";
}

QList<ReleaseSource> Updates::repositories()
{
    QList<ReleaseSource> result;
    if (QStringLiteral(DROP_GITEE).size()) result.append({false,QStringLiteral(DROP_GITEE)});
    if (QStringLiteral(DROP_GITHUB).size()) result.append({true,QStringLiteral(DROP_GITHUB)});
    return result;
}

QByteArray Updates::signingKey()
{
    return QByteArray::fromHex(DROP_UPDATE_KEY);
}

QString Updates::nativePackage()
{
#ifdef Q_OS_WIN
    if (QFileInfo::exists(QCoreApplication::applicationDirPath()+"/Uninstall.exe"))
        return "RiwoDrop-Windows-x64.exe";
    return "RiwoDrop-Windows-x64.zip";
#elif defined(Q_OS_LINUX)
    if (QCoreApplication::applicationDirPath()=="/usr/lib/riwodrop") {
        QString arch = QStringLiteral(DROP_PROCESSOR);
        if (arch=="x86_64") arch = "amd64";
        if (arch=="aarch64") arch = "arm64";
        return "riwodrop_%1_"+arch+".deb";
    }
    return "RiwoDrop-Linux-" DROP_PROCESSOR ".tar.gz";
#elif defined(Q_OS_MACOS)
    return "RiwoDrop-macOS-" DROP_PROCESSOR ".dmg";
#else
    return {};
#endif
}

Updates::Updates(QSettings& settings, const NetworkOptions& options, QList<ReleaseSource> sources,
                 QString package, QByteArray key, QNetworkAccessManager* transport)
    : settings(settings), options(options), sources(std::move(sources)), package(std::move(package)),
      key(std::move(key)), manager(transport ? transport : new QNetworkAccessManager(this))
{
    timer.setSingleShot(true);
    connect(&timer,&QTimer::timeout,this,&Updates::checkAutomatically);
    connect(&extract,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error) {
        if (error==QProcess::FailedToStart) setPhase("prepareFailed");
    });
    connect(&extract,&QProcess::finished,this,[this](int code,QProcess::ExitStatus status) {
        const auto root = payloadPath(work->path(),this->package);
        const bool ok = !code && status==QProcess::NormalExit && QFileInfo(root+"/"+helperName()).isExecutable()
            && QFileInfo(root+"/"+QFileInfo(QCoreApplication::applicationFilePath()).fileName()).isExecutable()
            && QFileInfo::exists(root+"/qt.conf");
        setPhase(ok ? "ready" : "prepareFailed");
    });
}

void Updates::start()
{
    // Only a normal launch schedules requests. Runtime checks and QML tests stay offline.
    schedule();
    QTimer::singleShot(5000,this,[] {
        if (cacheRoot().isEmpty()) return;
        const QDir root(cacheRoot());
        for (const auto& name : root.entryList({"update-??????"},QDir::Dirs|QDir::NoSymLinks)) {
            QDir dir(root.filePath(name));
            if (dir.exists(".complete")) dir.removeRecursively();
        }
    });
}

bool Updates::automatic() const
{
    return !sources.isEmpty() && settings.value("updates/automatic",true).toBool();
}

void Updates::setAutomatic(bool enabled)
{
    if (enabled==automatic()) return;
    settings.setValue("updates/automatic",enabled);
    settings.sync();
    schedule();
    Q_EMIT automaticChanged();
}

void Updates::schedule()
{
    timer.stop();
    if (automatic()) timer.start(60000);
    else if (silent && phase=="checking") cancel();
}

void Updates::setPhase(QString value)
{
    phase = std::move(value);
    Q_EMIT changed();
}

QVariantMap Updates::info() const
{
    return {{"phase",phase},{"version",tag},{"notes",notes},{"page",page},{"percent",percent},
            {"source",sources.value(source).github ? "GitHub" : "Gitee"},
            {"portable",portable(package)},{"configured",!sources.isEmpty()}};
}

void Updates::check()
{
    checkNow(false);
}

void Updates::checkAutomatically()
{
    if (!automatic()) return;
    timer.start(day*1000);
    checkNow(true);
}

void Updates::checkNow(bool background)
{
    if (sources.isEmpty() || active || phase=="preparing" || phase=="ready") return;
    if (!background && timer.isActive()) timer.start(day*1000);
    silent = background;
    source = 0;
    partialTag.clear();
    tag.clear();
    notes.clear();
    page.clear();
    configureProxy(*manager,options);
    setPhase("checking");
    request(Request::Release);
}

void Updates::skip()
{
    if (tag.isEmpty() || active || phase=="preparing") return;
    settings.setValue("updates/skip",tag);
    settings.sync();
    work.reset();
    tag.clear();
    page.clear();
    notes.clear();
    setPhase("idle");
}

void Updates::download()
{
    if (tag.isEmpty() || active || (phase!="available" && phase!="downloadFailed" && phase!="prepareFailed")) return;
    const auto folder = cacheRoot();
    if (folder.isEmpty() || !QDir().mkpath(folder)) return setPhase("prepareFailed");
    work = std::make_unique<QTemporaryDir>(folder+"/update-XXXXXX");
    if (!work->isValid()) return setPhase("prepareFailed");
    file.setFileName(work->filePath(package.contains("%1") ? package.arg(tag.startsWith('v') ? tag.mid(1) : tag) : package));
    configureProxy(*manager,options);
    checksum.clear();
    percent = -1;
    setPhase("downloading");
    request(Request::Checksum);
}

void Updates::cancel()
{
    if (!active || (phase!="downloading" && phase!="checking")) return;
    auto* reply = active;
    active = nullptr;
    reply->abort();
    file.close();
    work.reset();
    setPhase(tag.isEmpty() ? "idle" : "available");
}

void Updates::request(Request kind, QUrl url, int redirects)
{
    const auto& origin = sources.at(source);
    if (url.isEmpty()) {
        if (kind==Request::Release) url = origin.latest();
        else {
            auto name = QFileInfo(file).fileName();
            if (kind==Request::Checksum) name += ".sha256";
            if (kind==Request::Signature) name += ".sha256.sig";
            url = origin.asset(tag,name);
        }
    }
    QNetworkRequest req(url);
    req.setRawHeader("User-Agent","RiwoDrop/" DROP_VERSION);
    req.setRawHeader("Accept",kind==Request::Release ? "application/json" : "application/octet-stream");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute,QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute,QNetworkRequest::Manual);
    req.setTransferTimeout(kind==Request::Package ? 30000 : 10000);
    buffer.clear();
    auto* reply = manager->get(req);
    active = reply;
    reply->setReadBufferSize(256*1024);
    QTimer::singleShot(kind==Request::Package ? 900000 : 15000,reply,[reply] {
        if (!reply->isFinished()) reply->abort();
    });
    const auto read = [this,reply,kind] {
        if (reply!=active || !reply->bytesAvailable()) return;
        const auto data = reply->readAll();
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()!=200) return;
        if (kind==Request::Package) {
            if (file.pos()+data.size()>maxPackage || file.write(data)!=data.size()) {
                reply->abort();
                return;
            }
            hash.addData(data);
        } else {
            buffer += data;
            if (buffer.size()>(kind==Request::Release ? 1024*1024 : 4096)) reply->abort();
        }
    };
    connect(reply,&QIODevice::readyRead,this,read);
    if (kind==Request::Package) {
        connect(reply,&QNetworkReply::downloadProgress,this,[this,reply](qint64 count,qint64 total) {
            if (active!=reply || total<=0) return;
            int value = int(100.0*count/total);
            if (value!=percent) {
                percent = value;
                Q_EMIT changed();
            }
        });
    }
    connect(reply,&QNetworkReply::finished,this,[this,reply,kind,redirects,read] {
        reply->deleteLater();
        if (reply!=active) return;
        read();
        active = nullptr;
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error()!=QNetworkReply::NoError) return failed(kind);
        if (status>=300 && status<400 && kind!=Request::Release && redirects<5) {
            const auto to = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
            const auto resolved = reply->url().resolved(to);
            if (!to.isEmpty() && sources.at(source).allows(resolved))
                return request(kind,resolved,redirects+1);
        }
        if (status!=200) return failed(kind);
        finish(kind);
    });
}

void Updates::failed(Request kind)
{
    file.close();
    // Keep the original tag and digest when retrying a package on the mirror.
    if (source+1<sources.size()) {
        ++source;
        percent = -1;
        Q_EMIT changed();
        if (kind==Request::Package) {
            hash.reset();
            if (!file.open(QIODevice::WriteOnly)) return setPhase("prepareFailed");
        }
        return request(kind);
    }
    if (kind==Request::Release) {
        if (partialTag.isEmpty()) return setPhase("checkFailed");
        source = 0;
        tag = partialTag;
        notes = partialNotes;
        return offer(false);
    }
    work.reset();
    setPhase("downloadFailed");
}

void Updates::offer(bool complete)
{
    if (silent && settings.value("updates/skip").toString()==tag) {
        tag.clear();
        notes.clear();
        return setPhase("idle");
    }
    page = QUrl(sources.at(source).site()+"/tag/"+tag);
    const bool announce = silent && tag!=lastOffered;
    lastOffered = tag;
    setPhase(complete ? "available" : "manual");
    if (announce) Q_EMIT newVersion(tag);
}

void Updates::finish(Request kind)
{
    if (kind==Request::Release) {
        const auto json = QJsonDocument::fromJson(buffer).object();
        auto candidate = json["tag_name"].toString();
        static const QRegularExpression stable(R"(^v?([0-9]{1,9}\.[0-9]{1,9}\.[0-9]{1,9})\z)");
        const auto match = stable.match(candidate);
        if (buffer.size()>1024*1024 || !match.hasMatch() ||
            (json.contains("prerelease") && json["prerelease"].toBool(true)) ||
            (json.contains("draft") && json["draft"].toBool(true)))
            return failed(kind);
        const auto version = match.captured(1);
        const auto newer = QVersionNumber::fromString(version).normalized() >
                           QVersionNumber::fromString(QStringLiteral(DROP_VERSION)).normalized();
        const auto name = package.contains("%1") ? package.arg(version) : package;
        bool binary = false, digest = false, signature = key.isEmpty();
        for (const auto& item : json["assets"].toArray()) {
            const auto asset = item.toObject()["name"].toString();
            if (asset==name) binary = true;
            if (asset==name+".sha256") digest = true;
            if (asset==name+".sha256.sig") signature = true;
        }
        const bool complete = binary && digest && signature;
        if (!partialTag.isEmpty() && (candidate!=partialTag || !complete)) return failed(kind);
        if (!newer) return setPhase("current");
        if (!complete && source+1<sources.size()) {
            partialTag = candidate;
            partialNotes = json["body"].toString().trimmed().left(8192);
            return failed(kind);
        }
        tag = candidate;
        notes = json["body"].toString().trimmed().left(8192);
        return offer(complete);
    }
    if (kind==Request::Checksum) {
        const auto name = QFileInfo(file).fileName().toUtf8();
        if (buffer.size()>4096 || buffer.size()<65 || buffer[64]!=' ' ||
            QByteArray::fromHex(buffer.left(64)).toHex()!=buffer.left(64).toLower() ||
            buffer.mid(64).trimmed()!=name) return failed(kind);
        checksum = buffer;
        if (!key.isEmpty()) return request(Request::Signature);
    }
    if (kind==Request::Signature && !validSignature(key,buffer,tag.toUtf8()+'\n'+checksum))
        return failed(kind);
    if (kind==Request::Package) {
        const bool ok = file.pos()>0 && file.flush() && hash.result().toHex()==checksum.left(64).toLower();
        file.close();
        if (!ok) return failed(kind);
        return prepare();
    }
    hash.reset();
    if (!file.open(QIODevice::WriteOnly)) return setPhase("prepareFailed");
    request(Request::Package);
}

void Updates::prepare()
{
    if (!portable(package)) return setPhase("ready");
    const auto dir = work->filePath("payload");
    if (!QDir().mkdir(dir)) return setPhase("prepareFailed");
#ifdef Q_OS_WIN
    wchar_t system[MAX_PATH];
    const auto n = GetSystemDirectoryW(system,MAX_PATH);
    if (!n || n>=MAX_PATH) return setPhase("prepareFailed");
    const auto tar = QString::fromWCharArray(system)+"/tar.exe";
    extract.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
        args->flags |= CREATE_NO_WINDOW;
    });
#else
    const QString tar = "/usr/bin/tar";
#endif
    const auto root = QDir(dir).relativeFilePath(payloadPath(work->path(),package));
    setPhase("preparing");
    extract.start(tar,{"-xf",file.fileName(),"-C",dir,"--",root+"/"});
}

bool Updates::launch()
{
    if (phase!="ready") return false;
    if (portable(package)) {
        const auto root = payloadPath(work->path(),package);
        const auto app = QCoreApplication::applicationDirPath();
        QTemporaryFile writable(app+"/.update-XXXXXX");
        if (!QFileInfo::exists(app+"/qt.conf") || !QFileInfo::exists(app+"/"+helperName()) || !writable.open() ||
            !QProcess::startDetached(root+"/"+helperName(),
                {app,QString::number(QCoreApplication::applicationPid()),tag,work->path()},root)) {
            setPhase("prepareFailed");
            return false;
        }
    } else {
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(file.fileName()))) {
            setPhase("prepareFailed");
            return false;
        }
        QFile done(work->filePath(".complete"));
        done.open(QIODevice::WriteOnly);
    }
    work->setAutoRemove(false);
    return true;
}
} // namespace drop
