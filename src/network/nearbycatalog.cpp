#include "nearbycatalog.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <optional>
#include <utility>
#ifdef Q_OS_WIN
#include <ws2tcpip.h>
#include <iphlpapi.h>
#endif

namespace drop {
namespace {
#ifdef Q_OS_WIN
void CALLBACK addressChanged(void* context, PMIB_UNICASTIPADDRESS_ROW, MIB_NOTIFICATION_TYPE)
{
    auto timer = static_cast<QTimer*>(context);
    QMetaObject::invokeMethod(timer,[timer] { timer->start(); },Qt::QueuedConnection);
}
#endif

constexpr int manifestLimit = 512*1024;

// An invalid response must never be treated as an authoritative empty list.
std::optional<QList<Remote>> parseManifest(const QJsonObject& root, const nearby::Device& device)
{
    const auto host = root["host"].toString();
    if (!root["files"].isArray()) return std::nullopt;
    const auto files = root["files"].toArray();
    static const QRegularExpression hostPattern(R"(\A[a-zA-Z0-9_-]{24,32}\z)");
    static const QRegularExpression idPattern(R"(\A[a-zA-Z0-9_-]{24}\z)");
    static const QRegularExpression digestPattern(R"(\A[0-9a-f]{64}\z)");
    if (!hostPattern.match(host).hasMatch() || files.size()>256) return std::nullopt;
    QSet<QString> ids;
    QList<Remote> result;
    const auto ip = QString::fromStdString(device.ip.to_string());
    for (const auto& value : files) {
        const auto row = value.toObject();
        Item file{row["id"].toString(),safeName(row["name"].toString()),
                  row["sha256"].toString().toLower(),row["size"].toInteger(-1)};
        if (!idPattern.match(file.id).hasMatch() || ids.contains(file.id) ||
            !digestPattern.match(file.sha).hasMatch() || file.bytes<0 || file.bytes>(1LL<<53) ||
            row["name"].toString().isEmpty()) return std::nullopt;
        const auto excerpt = row["note"].toString().toUtf8();
        file.textFile = row["textFile"].toBool(hasTextSuffix(file.name));
        file.imageFile = row["imageFile"].toBool(hasImageSuffix(file.name));
        if (!file.textFile && !file.imageFile && excerpt.isEmpty()) {
            file.videoType = row["videoType"].toString(videoTypeForName(file.name));
            file.audioType = row["audioType"].toString(audioTypeForName(file.name));
            file.pdfFile = row["pdfFile"].toBool(file.name.endsWith(".pdf",Qt::CaseInsensitive));
        }
        if (excerpt.size()<=file.bytes && excerpt.size()<=noteLimit)
            file.note = noteExcerpt(excerpt);
        file.imageNote = file.imageFile && !file.textFile && file.note.isEmpty() &&
                         file.name.endsWith(".png") && row["imageNote"].toBool();
        ids.insert(file.id);
        const auto web = row["web"].toString();
        file.versioned = row["versioned"].toBool();
        file.onDemand = !web.isEmpty() && row["onDemand"].toBool();
        file.source = web.isEmpty() ? (device.name.isEmpty() ? ip : device.name+" · "+ip) :
            QCoreApplication::translate("Relay","网页分享")+" · "+safeName(web.left(64))+" @ "+ip;
        result.append({file,device.endpoint(),host,device.fingerprint});
    }
    return result;
}
} // namespace

NearbyCatalog::NearbyCatalog(nearby::Config config) : config(std::move(config))
{
    connect(&refresh,&QTimer::timeout,this,&NearbyCatalog::scan);
#ifdef Q_OS_WIN
    // Coalesce address changes during DHCP. The regular scan remains a fallback.
    interfaceChange.setSingleShot(true);
    interfaceChange.setInterval(180);
    connect(&interfaceChange,&QTimer::timeout,this,&NearbyCatalog::scan);
    NotifyUnicastIpAddressChange(AF_INET,addressChanged,&interfaceChange,FALSE,&notification);
#endif
}

NearbyCatalog::~NearbyCatalog()
{
#ifdef Q_OS_WIN
    if (notification) CancelMibChangeNotify2(notification);
#endif
}

void NearbyCatalog::setNetwork(const NetworkOptions& next)
{
    const bool changed = options.encryptedOnly!=next.encryptedOnly;
    options = next;
    if (changed) {
        finder.reset();
        responders.clear();
        // A legacy plaintext announcement could have supplied a TLS pin.
        // Require fresh encrypted discovery before trusting any endpoint.
        if (options.encryptedOnly) {
            for (const auto& peer : std::as_const(peers)) {
                for (const auto& file : peer.files) lost[file.identity()] = "offline";
                delete peer.pending;
            }
            peers.clear();
        }
        rebuild(CatalogChange::Offline);
        if (refresh.isActive()) scan();
    }
    for (const auto& endpoint : peers.keys()) invalidate(endpoint);
}

void NearbyCatalog::start(const QString& hostId)
{
    localHost = hostId;
    refresh.start(config.discoveryIntervalMs);
    scan();
}

void NearbyCatalog::advertise(const State& state)
{
    if (localId!=state.discoveryId) {
        responders.clear();
        revision = 1;
        localId = state.discoveryId;
    }
    if (!state.running()) return;
    // Keep the other networks' UDP sockets open, including queued discovery queries.
    std::erase_if(responders,[&](const auto& ad) {
        const auto endpoint = state.lan.constFind(ad.network.address());
        return !interfaces.contains(ad.network) || endpoint==state.lan.cend() || *endpoint!=ad.endpoint;
    });
    for (const auto& net : std::as_const(interfaces)) {
        const auto endpoint = state.lan.constFind(net.address());
        if (endpoint==state.lan.cend() || options.encryptedOnly==endpoint->fingerprint.isEmpty() ||
            std::ranges::any_of(responders,[&](const auto& ad) {
            return ad.network==net;
        })) continue;
        auto responder = std::make_unique<nearby::Responder>();
        if (responder->start(net,endpoint->port,localId,config.udpPort,endpoint->fingerprint,revision))
            responders.push_back({net,*endpoint,std::move(responder)});
    }
}

void NearbyCatalog::manifestChanged()
{
    ++revision;
    for (auto& ad : responders) ad.responder->manifestChanged();
}

void NearbyCatalog::remember(const nearby::Device& device)
{
    if (device.id==localId || (options.encryptedOnly && device.fingerprint.isEmpty())) return;
    for (const auto& net : interfaces)
        if (device.ip==net.ip) return;
    const auto base = device.endpoint();
    if (auto it=peers.find(base); it!=peers.end()) {
        it->age.restart();
        // Broadcast and multicast can deliver the same reply, or an older one.
        if (device.revision<=it->device.revision) return;
        it->device.revision = device.revision;
    } else {
        if (peers.size()>=64) return;
        // Renewing a link can reuse the same listener and stable file IDs.
        // Recheck the old URL so it cannot mask the new one until peer expiry.
        for (auto old=peers.cbegin(); old!=peers.cend(); ++old) {
            if (old->device.ip==device.ip && old->device.port==device.port &&
                (!old->files.isEmpty() || old->pending))
                invalidate(old.key());
        }
        auto& peer = peers[base];
        peer.device = device;
        peer.age.start();
    }
    invalidate(base);
}

void NearbyCatalog::refreshInterfaces()
{
    auto current = config.interfaces();
    for (auto& net : current)
        if (net.id.isEmpty()) net.id = net.address();
    const bool changed = interfaces!=current;
    if (changed) interfaces = std::move(current);
    // Discover peers on every connected network, regardless of our publishing address.
    // Retry transient socket failures even if the interface list has not changed.
    if (changed || !finder || finder->channelCount()!=interfaces.size()) {
        finder = std::make_unique<nearby::Search>(interfaces,[this](const auto& device) {
            remember(device);
        },config.udpPort,options.encryptedOnly);
    }
    Q_EMIT interfacesChecked(changed);
}

void NearbyCatalog::scan()
{
    refreshInterfaces();
    bool changed = false;
    for (auto it=peers.begin(); it!=peers.end();) {
        const bool reachable = std::ranges::any_of(interfaces,[&](const auto& net) {
            return net.accepts(it->device.ip);
        });
        const bool expired = it->expires.hasExpired();
        if (expired || !reachable || it->age.elapsed()>=config.peerTimeoutMs) {
            for (const auto& file : std::as_const(it->files))
                lost[file.identity()] = expired ? "expired" : "offline";
            delete it->pending;
            it = peers.erase(it);
            changed = true;
            continue;
        }
        // A live UDP responder alone cannot keep an unreachable HTTP catalog forever.
        if (it->failingSince.isValid() && it->failingSince.elapsed()>=config.peerTimeoutMs &&
            !it->files.isEmpty()) {
            for (const auto& file : std::as_const(it->files)) lost[file.identity()] = "offline";
            it->files.clear();
            it->removed.clear();
            changed = true;
        }
        if (!it->pending && (!it->device.revision || it->failingSince.isValid() ||
            !it->lastSuccess.isValid() || it->lastSuccess.elapsed()>=config.recheckIntervalMs))
            invalidate(it.key());
        ++it;
    }
    if (changed) rebuild(CatalogChange::Offline);
    finder->query();
}

void NearbyCatalog::invalidate(const QUrl& base)
{
    auto it = peers.find(base);
    if (it==peers.end()) return;
    if (it->pending) {
        it->refreshAgain = true;
        return;
    }
    // Isolate an in-flight manifest so dropping a peer closes the socket
    // immediately, even when the server has not yet sent response headers.
    auto client = it->pending = new HttpClient(options,this);
    HttpRequest request{QUrl(base.toString()+"/files"),4000};
    auto reply = client->get(request,it->device.fingerprint);
    connect(reply,&HttpReply::readyRead,this,[reply] {
        if (reply->bytesAvailable()>manifestLimit) reply->abort();
    });
    connect(reply,&HttpReply::finished,this,[this,client,reply,base] {
        client->deleteLater();
        auto it = peers.find(base);
        if (it==peers.end() || it->pending!=client) return;
        it->pending = nullptr;
        // A newer hint arrived in flight. Never apply a superseded withdrawal.
        if (std::exchange(it->refreshAgain,false)) {
            invalidate(base);
            return;
        }
        const int status = reply->status;
        std::optional<QList<Remote>> files;
        QMap<QString,QString> removed;
        if (status==404 || status==410) {
            files.emplace();
        } else if (status==200 && reply->error==HttpReply::NoError &&
                   reply->bytesAvailable()<=manifestLimit) {
            const auto root = QJsonDocument::fromJson(reply->readAll()).object();
            files = parseManifest(root,it->device);
            if (files) {
                const auto ttl = root["remainingMs"].toInteger(-1);
                it->expires = ttl<0 ? QDeadlineTimer(QDeadlineTimer::Forever) : QDeadlineTimer(std::min<qint64>(ttl,86400000000LL));
                const auto host = root["host"].toString();
                // A fresh manifest is authoritative even after an offline gap.
                for (auto i=lost.begin(); i!=lost.end(); ++i)
                    if (i.key().startsWith(host+"/")) i.value() = "revoked";
                const auto rows = root["removed"].toArray();
                for (const auto& value : rows) {
                    const auto entry = value.toObject();
                    const auto id = entry["id"].toString(), reason = entry["reason"].toString();
                    if (removed.size()>=maxFiles) break;
                    if (id.size()==24 && !id.contains('/') && (reason=="deleted" || reason=="replaced"))
                        removed.insert(host+"/"+id,reason);
                }
            }
        }
        if (!files) {
            if (!it->failingSince.isValid()) it->failingSince.start();
            return;
        }
        it->lastSuccess.start();
        it->failingSince.invalidate();
        for (const auto& old : std::as_const(it->files))
            if (std::ranges::none_of(*files,[&](const Remote& f) { return old.identity()==f.identity(); }))
                lost[old.identity()] = status==410 ? "expired" : "revoked";
        it->removed = std::move(removed);
        it->files = std::move(*files);
        rebuild(CatalogChange::Manifest);
    });
}

void NearbyCatalog::rebuild(CatalogChange change)
{
    QSet<QString> keys;
    QList<Remote> list;
    while (lost.size()>1024) lost.erase(lost.begin());
    QMap<QString,QString> removed = lost;
    for (const auto& peer : std::as_const(peers)) {
        removed.insert(peer.removed);
        for (const auto& remote : peer.files) {
            if (remote.host==localHost || keys.contains(remote.key())) continue;
            keys.insert(remote.key());
            list.append(remote);
        }
    }
    for (const auto& remote : list) {
        lost.remove(remote.identity());
        removed.remove(remote.identity());
    }
    if (combined==list && withdrawn==removed) return;
    withdrawn = std::move(removed);
    combined = std::move(list);
    Q_EMIT filesChanged(change);
}
} // namespace drop
