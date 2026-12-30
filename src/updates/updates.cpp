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
#include <tlhelp32.h>
#endif

namespace drop {
namespace {
constexpr std::chrono::minutes firstCheck{1}, checkInterval{30};
constexpr qint64 maxPackage = 512LL*1024*1024;
constexpr qsizetype maxReleaseData = 4*1024*1024;

// A repository can mark a plain numeric tag as a preview, or publish a
// version such as v1.2.0-rc.2. The latter sorts before the final release.
struct Version {
    QString text;
    QVersionNumber core;
    QStringList suffix;

    static Version parse(const QString& tag)
    {
        static const QRegularExpression pattern(
            R"(^v?([0-9]{1,9}\.[0-9]{1,9}\.[0-9]{1,9})(?:-([A-Za-z0-9-]+(?:\.[A-Za-z0-9-]+)*))?\z)");
        if (tag.size()>128) return {};
        const auto match = pattern.match(tag);
        if (!match.hasMatch()) return {};
        return {tag.mid(match.capturedStart(1)),QVersionNumber::fromString(match.captured(1)),
                match.captured(2).split('.',Qt::SkipEmptyParts)};
    }

    bool operator<(const Version& other) const
    {
        if (core!=other.core) return core<other.core;
        if (suffix.isEmpty() || other.suffix.isEmpty()) return !suffix.isEmpty();
        static const QRegularExpression number("^[0-9]+$");
        for (qsizetype i=0;i<qMin(suffix.size(),other.suffix.size());++i) {
            const auto& a = suffix.at(i);
            const auto& b = other.suffix.at(i);
            if (a==b) continue;
            const bool numeric = number.match(a).hasMatch();
            if (numeric!=number.match(b).hasMatch()) return numeric;
            if (numeric && a.size()!=b.size()) return a.size()<b.size();
            return a<b;
        }
        return suffix.size()<other.suffix.size();
    }
};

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

QUrl ReleaseSource::latest(bool list) const
{
    return QUrl((github ? "https://api.github.com/repos/" : "https://gitee.com/api/v5/repos/")+repo+
                (list ? "/releases?per_page=30" : "/releases/latest"));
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
    timer.setObjectName("automaticUpdateCheck");
    connect(&timer,&QTimer::timeout,this,[this] {
        // Switch the repeating timer to its normal cadence before checking.
        // No network callback or manual check controls the next timeout.
        if (timer.intervalAsDuration()!=checkInterval) timer.setInterval(checkInterval);
        checkAutomatically();
    });
    speedTimer.setInterval(500);
    connect(&speedTimer,&QTimer::timeout,this,&Updates::sampleSpeed);
    connect(&extract,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error) {
        if (error==QProcess::FailedToStart) prepareFailed("extract",extract.errorString());
    });
    connect(&extract,&QProcess::finished,this,[this](int code,QProcess::ExitStatus status) {
        const auto root = payloadPath(work->path(),this->package);
        const bool ok = !code && status==QProcess::NormalExit && QFileInfo(root+"/"+helperName()).isExecutable()
            && QFileInfo(root+"/"+QFileInfo(QCoreApplication::applicationFilePath()).fileName()).isExecutable()
            && QFileInfo::exists(root+"/qt.conf");
        if (ok) setPhase("ready");
        else prepareFailed("extract",code ? QString::number(code) : QString{});
    });
}

void Updates::start()
{
    // Only a normal launch schedules requests. Runtime checks and QML tests stay offline.
    if (started) return;
    started = true;
    schedule();
    connect(QCoreApplication::instance(),&QCoreApplication::aboutToQuit,this,[this] {
        if (!deferred || launching || phase!="ready") return;
        if (!launch(false)) {
            const auto problem = problems.value(0).toMap();
            settings.setValue("updates/failed",true);
            settings.setValue("updates/failureReason",problem.value("reason"));
            settings.setValue("updates/failureDetail",problem.value("detail"));
            settings.sync();
        }
    });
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

bool Updates::previews() const
{
    return settings.value("updates/previews",false).toBool();
}

void Updates::setPreviews(bool enabled)
{
    if (enabled==previews() || phase=="downloading" || phase=="preparing") return;
    settings.setValue("updates/previews",enabled);
    settings.sync();
    if (phase=="checking") cancel();
    // A cached offer must not bypass the newly selected channel.
    if (phase!="ready" || (preview && !enabled)) {
        work.reset();
        preview = false;
        tag.clear();
        notes.clear();
        page.clear();
        setPhase("idle");
    }
    if (timer.isActive()) schedule();
    Q_EMIT previewsChanged();
}

void Updates::schedule()
{
    timer.stop();
    if (started && automatic()) timer.start(firstCheck);
    else if (silent && phase=="checking") cancel();
}

void Updates::setPhase(QString value)
{
    if (value!="ready") deferred = false;
    if (value!="downloading") resetProgress();
    if (value!="checkFailed" && value!="downloadFailed" && value!="prepareFailed") problems.clear();
    phase = std::move(value);
    Q_EMIT changed();
}

QVariantMap Updates::info() const
{
    const int percent = total>0 ? int(qMin<qint64>(100,received*100/total)) : -1;
    return {{"phase",phase},{"version",tag},{"notes",notes},{"page",page},{"percent",percent},
            {"published",published},{"problems",problems},
            {"preview",preview && !tag.isEmpty()},{"received",received},{"total",total},
            {"amount",formatSize(received)+(total>0 ? " / "+formatSize(total) : QString{})},
            {"speed",formatSize(bytesPerSecond)+"/s"},
            {"source",sources.value(source).github ? "GitHub" : "Gitee"},
            {"portable",portable(package)},{"configured",!sources.isEmpty()}};
}

void Updates::resetProgress()
{
    speedTimer.stop();
    received = sampled = bytesPerSecond = 0;
    total = -1;
}

void Updates::sampleSpeed()
{
    const auto elapsed = sampleTime.restart();
    if (elapsed<=0) return;
    bytesPerSecond = (received-sampled)*1000/elapsed;
    sampled = received;
    Q_EMIT changed();
}

void Updates::check()
{
    // A manual check can reuse a background request, even for a skipped release.
    if (phase=="checking") {
        silent = false;
        return;
    }
    checkNow(false);
}

void Updates::checkAutomatically()
{
    if (!automatic()) return;
    checkNow(true);
}

void Updates::checkNow(bool background)
{
    if (sources.isEmpty() || active || phase=="checking" || phase=="downloading" ||
        phase=="preparing" || phase=="ready") return;
    silent = background;
    includePreviews = previews();
    listing = includePreviews;
    published.clear();
    preview = false;
    source = 0;
    partialTag.clear();
    tag.clear();
    notes.clear();
    page.clear();
    configureProxy(*manager,options);
    request(Request::Release);
    setPhase("checking");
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
    if (folder.isEmpty() || !QDir().mkpath(folder)) return prepareFailed("disk");
    work = std::make_unique<QTemporaryDir>(folder+"/update-XXXXXX");
    if (!work->isValid()) return prepareFailed("disk",work->errorString());
    file.setFileName(work->filePath(package.contains("%1") ? package.arg(tag.startsWith('v') ? tag.mid(1) : tag) : package));
    configureProxy(*manager,options);
    checksum.clear();
    resetProgress();
    request(Request::Checksum);
    setPhase("downloading");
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
        if (kind==Request::Release) url = origin.latest(listing);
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
    if (kind==Request::Package) req.setRawHeader("Accept-Encoding","identity");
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
            const bool tooLarge = file.pos()+data.size()>maxPackage;
            if (tooLarge || file.write(data)!=data.size()) {
                reply->setProperty("updateError",tooLarge ? "size" : "disk");
                reply->abort();
                return;
            }
            hash.addData(data);
            received = file.pos();
        } else {
            buffer += data;
            if (buffer.size()>(kind==Request::Release ? maxReleaseData : 4096)) {
                reply->setProperty("updateError","size");
                reply->abort();
            }
        }
    };
    connect(reply,&QIODevice::readyRead,this,read);
    if (kind==Request::Package) {
        sampleTime.start();
        speedTimer.start();
        connect(reply,&QNetworkReply::downloadProgress,this,[this,reply](qint64,qint64 size) {
            if (active!=reply || reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()!=200) return;
            if (size>0) total = size;
            Q_EMIT changed();
        });
    }
    connect(reply,&QNetworkReply::finished,this,[this,reply,kind,redirects,read] {
        reply->deleteLater();
        if (reply!=active) return;
        read();
        if (reply!=active) return;
        active = nullptr;
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto issue = reply->property("updateError").toString();
        if (issue=="disk") return prepareFailed(issue,file.errorString());
        if (!issue.isEmpty()) return failed(kind,issue);
        if (status>=400) {
            const auto reason = status==404 && kind==Request::Release ? "notFound" :
                                status==429 || (status==403 && reply->rawHeader("X-RateLimit-Remaining")=="0") ?
                                "limit" : "http";
            return failed(kind,reason,QString::number(status));
        }
        if (reply->error()==QNetworkReply::TimeoutError || reply->error()==QNetworkReply::OperationCanceledError)
            return failed(kind,"timeout");
        if (reply->error()!=QNetworkReply::NoError)
            return failed(kind,"network",reply->errorString().left(120));
        if (status>=300 && status<400 && kind!=Request::Release && redirects<5) {
            const auto to = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
            const auto resolved = reply->url().resolved(to);
            if (!to.isEmpty() && sources.at(source).allows(resolved))
                return request(kind,resolved,redirects+1);
        }
        if (status!=200) return failed(kind,"http",QString::number(status));
        finish(kind);
    });
}

void Updates::prepareFailed(const QString& reason, const QString& detail)
{
    file.close();
    problems = {QVariantMap{{"reason",reason},{"detail",detail}}};
    setPhase("prepareFailed");
}

bool Updates::launchFailed(const QString& reason, const QString& detail)
{
    // Keep the verified payload for another attempt after the user has fixed the problem.
    launching = false;
    problems = {QVariantMap{{"reason",reason},{"detail",detail}}};
    Q_EMIT changed();
    return false;
}

void Updates::failed(Request kind, const QString& reason, const QString& detail)
{
    file.close();
    problems.append(QVariantMap{{"source",sources.at(source).github ? "GitHub" : "Gitee"},
                                {"reason",reason},{"detail",detail}});
    // Keep the original tag and digest when retrying a package on the mirror.
    if (source+1<sources.size()) {
        ++source;
        listing = includePreviews;
        resetProgress();
        if (kind==Request::Package) {
            hash.reset();
            if (!file.open(QIODevice::WriteOnly)) return prepareFailed("disk",file.errorString());
        }
        request(kind);
        Q_EMIT changed();
        return;
    }
    if (kind==Request::Release) {
        if (partialTag.isEmpty()) return setPhase("checkFailed");
        source = 0;
        tag = partialTag;
        preview = partialPreview;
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
        if (buffer.size()>maxReleaseData) return failed(kind,"size");
        const auto document = QJsonDocument::fromJson(buffer);
        if (listing ? !document.isArray() : !document.isObject()) return failed(kind,"invalid");
        const auto releases = listing ? document.array() : QJsonArray{document.object()};
        Version best;
        QJsonObject json;
        QString excluded, invalidTag;
        bool malformed = false;
        for (const auto& entry : releases) {
            const auto item = entry.toObject();
            const auto label = item["tag_name"].toString();
            if (item["draft"].toBool() || (!partialTag.isEmpty() && label!=partialTag)) continue;
            if (label.isEmpty() || (item.contains("draft") && !item["draft"].isBool()) ||
                (item.contains("prerelease") && !item["prerelease"].isBool())) {
                malformed = true;
                continue;
            }
            const auto version = Version::parse(label);
            if (version.text.isEmpty()) {
                if (invalidTag.isEmpty()) invalidTag = label.simplified().left(48);
                continue;
            }
            const bool isPreview = item["prerelease"].toBool() || !version.suffix.isEmpty();
            if (isPreview && !includePreviews) {
                if (excluded.isEmpty()) excluded = label;
                continue;
            }
            if (!json.isEmpty() && !(best<version)) continue;
            json = item;
            best = version;
            preview = isPreview;
        }
        if (json.isEmpty()) {
            // Gitee /latest can be a preview even when a stable release exists.
            if (!listing && !sources.at(source).github && (!excluded.isEmpty() || !invalidTag.isEmpty())) {
                listing = true;
                return request(kind);
            }
            if (!excluded.isEmpty()) return failed(kind,"preview",excluded);
            if (!invalidTag.isEmpty()) return failed(kind,"tag",invalidTag);
            return failed(kind,malformed ? "invalid" : "empty");
        }
        const auto candidate = json["tag_name"].toString();
        const auto current = Version::parse(QStringLiteral(DROP_VERSION));
        const auto name = package.contains("%1") ? package.arg(best.text) : package;
        bool binary = false, digest = false, signature = key.isEmpty();
        for (const auto& item : json["assets"].toArray()) {
            const auto asset = item.toObject()["name"].toString();
            if (asset==name) binary = true;
            if (asset==name+".sha256") digest = true;
            if (asset==name+".sha256.sig") signature = true;
        }
        const bool complete = binary && digest && signature;
        if (!partialTag.isEmpty() && (candidate!=partialTag || !complete)) return failed(kind,"missing");
        if (!(current<best)) {
            published = candidate;
            return setPhase(best<current ? "ahead" : "current");
        }
        if (!complete && source+1<sources.size()) {
            partialTag = candidate;
            partialPreview = preview;
            partialNotes = json["body"].toString().trimmed().left(8192);
            return failed(kind,"missing");
        }
        tag = candidate;
        notes = json["body"].toString().trimmed().left(8192);
        return offer(complete);
    }
    if (kind==Request::Checksum) {
        const auto name = QFileInfo(file).fileName().toUtf8();
        if (buffer.size()>4096 || buffer.size()<65 || buffer[64]!=' ' ||
            QByteArray::fromHex(buffer.left(64)).toHex()!=buffer.left(64).toLower() ||
            buffer.mid(64).trimmed()!=name) return failed(kind,"checksum");
        checksum = buffer;
        if (!key.isEmpty()) return request(Request::Signature);
    }
    if (kind==Request::Signature && !validSignature(key,buffer,tag.toUtf8()+'\n'+checksum))
        return failed(kind,"signature");
    if (kind==Request::Package) {
        if (!file.flush()) return prepareFailed("disk",file.errorString());
        const bool ok = file.pos()>0 && hash.result().toHex()==checksum.left(64).toLower();
        file.close();
        if (!ok) return failed(kind,"checksum");
        return prepare();
    }
    hash.reset();
    if (!file.open(QIODevice::WriteOnly)) return prepareFailed("disk",file.errorString());
    request(Request::Package);
}

void Updates::prepare()
{
    if (!portable(package)) return setPhase("ready");
    const auto dir = work->filePath("payload");
    if (!QDir().mkdir(dir)) return prepareFailed("disk");
#ifdef Q_OS_WIN
    wchar_t system[MAX_PATH];
    const auto n = GetSystemDirectoryW(system,MAX_PATH);
    if (!n || n>=MAX_PATH) return prepareFailed("extract");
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

qint64 Updates::otherInstance()
{
#ifdef Q_OS_WIN
    // Older versions have no shared instance lock. Check the image path too:
    // an instance from a separate installation does not hold our binaries.
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if (snapshot==INVALID_HANDLE_VALUE) return 0;
    const QFileInfo app(QCoreApplication::applicationFilePath());
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    qint64 found = 0;
    for (BOOL ok=Process32FirstW(snapshot,&entry);ok;ok=Process32NextW(snapshot,&entry)) {
        if (entry.th32ProcessID==GetCurrentProcessId() ||
            app.fileName().compare(QString::fromWCharArray(entry.szExeFile),Qt::CaseInsensitive)) continue;
        const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,entry.th32ProcessID);
        if (!process) continue;
        wchar_t path[32768];
        DWORD length = DWORD(std::size(path));
        const bool match = QueryFullProcessImageNameW(process,0,path,&length) &&
            QFileInfo(QString::fromWCharArray(path,length))==app;
        CloseHandle(process);
        if (match) {
            found = entry.th32ProcessID;
            break;
        }
    }
    CloseHandle(snapshot);
    return found;
#else
    return 0;
#endif
}

void Updates::installOnExit()
{
    if (phase=="ready" && !launching) deferred = true;
}

bool Updates::launch(bool restart)
{
    if (phase!="ready" || launching) return false;
    launching = true;
    if (const auto pid = otherInstance()) return launchFailed("busy",QString::number(pid));
    if (portable(package)) {
        const auto root = payloadPath(work->path(),package);
        const auto app = QCoreApplication::applicationDirPath();
        QTemporaryFile writable(app+"/.update-XXXXXX");
        if (!QFileInfo::exists(app+"/qt.conf") || !QFileInfo::exists(app+"/"+helperName()))
            return launchFailed("missing");
        if (!writable.open()) return launchFailed("disk",writable.errorString());
        QProcess helper;
        helper.setProgram(root+"/"+helperName());
        QStringList args{app,QString::number(QCoreApplication::applicationPid()),tag,work->path()};
        if (!restart) args.append("--no-restart");
        helper.setArguments(args);
        helper.setWorkingDirectory(root);
        if (!helper.startDetached()) return launchFailed("start",helper.errorString());
    }
#ifdef Q_OS_WIN
    else if (package=="RiwoDrop-Windows-x64.exe") {
        // Both restart choices must release the installed EXE, helper and DLLs
        // before the silent installer starts writing to the existing directory.
        const QDir app(QCoreApplication::applicationDirPath());
        if (!app.exists("Uninstall.exe") || !app.exists("qt.conf") ||
            !app.exists(helperName()) || !app.exists("Qt6Core.dll")) return launchFailed("missing");
        QTemporaryDir stage(work->filePath("install-XXXXXX"));
        if (!stage.isValid()) return launchFailed("disk",stage.errorString());
        for (const auto& name : app.entryList({helperName(),"Qt6Core.dll","msvcp140*.dll","vcruntime140*.dll"},QDir::Files)) {
            if (!QFile::copy(app.filePath(name),stage.filePath(name))) return launchFailed("disk",name);
        }
        QStringList args{"--install",app.path(),QString::number(QCoreApplication::applicationPid()),
                         Version::parse(tag).text,QString::fromLatin1(checksum.left(64).toLower())};
        if (!restart) args.append("--no-restart");
        QProcess helper;
        helper.setProgram(stage.filePath(helperName()));
        helper.setArguments(args);
        helper.setWorkingDirectory(stage.path());
        if (!helper.startDetached()) return launchFailed("start",helper.errorString());
        stage.setAutoRemove(false);
    }
#endif
    else {
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(file.fileName()))) return launchFailed("start");
#ifdef Q_OS_LINUX
        const QDir app(QCoreApplication::applicationDirPath());
        const auto helper = app.filePath(helperName());
        const QStringList args{"--restart-installed",app.path(),Version::parse(tag).text};
        if (restart && !QProcess::startDetached(helper,args,QFileInfo(helper).absolutePath()))
            return launchFailed("start");
#endif
        QFile done(work->filePath(".complete"));
        done.open(QIODevice::WriteOnly);
    }
    work->setAutoRemove(false);
    return true;
}
} // namespace drop
