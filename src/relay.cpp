#include "relay.h"
#include "qr.h"
#include "tls.h"
#include <riwo/core/execution.h>
#include <riwo/core/percent_encoding.h>
#include <riwo/crypto.h>
#include <riwo/http/protocol/range.h>
#include <riwo/system/temporary.h>
#include <riwo/websocket/server.h>
#include <QBuffer>
#include <QDateTime>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QCryptographicHash>
#include <QScopeGuard>
#include <algorithm>
#include <atomic>
#include <QDir>
#include <QStandardPaths>
#include <QStringDecoder>
#include <QFile>
#include <QSaveFile>
#include <QUrl>
#include <QtEndian>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string_view>
#include <system_error>
#include <thread>

namespace drop {
namespace {
namespace http = riwo::http;
static_assert(http::http2_available_v,"Riwo Drop requires Riwo built with RIWO_HTTP2_SUPPORT=ON");
namespace ws = riwo::websocket;
using riwo::awaitable;
using riwo::use_awaitable;
using Status = http::status;
using Exchange = http::server_exchange;
using Clock = std::chrono::steady_clock;
using File = std::shared_ptr<riwo::system::temp_file>;
constexpr int chunkSize = 128 * 1024;
constexpr int webBlock = 512 * 1024;

awaitable<QJsonObject> readObject(Exchange& e, int limit)
{
    const auto size = e.request().content_length();
    if (!size || !*size || *size>uint64_t(limit)) co_return QJsonObject{};
    QByteArray bytes(*size,Qt::Uninitialized);
    size_t received = 0;
    while (received<*size) {
        auto read = co_await e.request_body().read_some(
            riwo::buffer(bytes.data()+received,*size-received),use_awaitable);
        received += read.bytes;
        if (read.eof || !read.bytes) break;
    }
    if (received!=*size) co_return QJsonObject{};
    co_return QJsonDocument::fromJson(bytes).object();
}

bool imageHeader(QByteArrayView bytes, qint64 size)
{
    using namespace std::string_view_literals;
    const std::string_view header(bytes.data(),bytes.size());
    return header.starts_with("\x89PNG\r\n\x1a\n"sv) || header.starts_with("\xff\xd8\xff"sv) ||
        header.starts_with("GIF87a") || header.starts_with("GIF89a") ||
        (header.starts_with("BM") && bytes.size()>=26 && qFromLittleEndian<quint32>(bytes.data()+2)==size) ||
        (header.starts_with("RIFF") && bytes.size()>=12 && header.substr(8,4)=="WEBP") ||
        header.starts_with("\0\0\x01\0"sv) || header.starts_with("II*\0"sv) || header.starts_with("MM\0*"sv);
}

QString videoHeader(const QByteArray& bytes, const QString& name)
{
    // Some containers also carry audio or still images. Use the suffix to
    // disambiguate those, and never treat a playlist as a playable source.
    const auto type = videoTypeForName(name);
    if (bytes.size()>=12 && bytes.mid(4,4)=="ftyp") {
        const auto brand = bytes.mid(8,4);
        if (brand.startsWith("M4A") || brand.startsWith("M4B") || brand.startsWith("avif") ||
            brand.startsWith("heic") || brand.startsWith("mif1")) return {};
        if (brand=="qt  ") return "video/quicktime";
        if (brand.startsWith("3gp")) return "video/3gpp";
        if (brand=="M4V " || brand=="mp41" || brand=="mp42" ||
            (brand.startsWith("iso") && QFileInfo(name).suffix().isEmpty())) return "video/mp4";
        return type;
    }
    if (bytes.startsWith("RIFF") && bytes.mid(8,4)=="AVI ") return "video/x-msvideo";
    if (bytes.startsWith("\x1a\x45\xdf\xa3"))
        return type.isEmpty() ? QString{} : bytes.contains("webm") ? "video/webm" : "video/x-matroska";
    if (bytes.startsWith("FLV") && bytes.size()>4 && (bytes[4]&1)) return "video/x-flv";
    if (type=="video/quicktime" && (bytes.mid(4,4)=="moov" || bytes.mid(4,4)=="mdat" || bytes.mid(4,4)=="wide")) return type;
    if (type=="video/x-ms-wmv" && bytes.startsWith("\x30\x26\xb2\x75")) return type;
    if (type=="video/ogg" && bytes.startsWith("OggS")) return type;
    if (type=="video/mpeg" && bytes.startsWith(QByteArrayView("\0\0\1",3))) return type;
    // A .ts file may also be TypeScript. Check the transport stream sync bytes.
    if (type=="video/mp2t" && bytes.size()>=189 && bytes[0]==0x47 && bytes[188]==0x47) return type;
    if (type=="video/mp2t" && bytes.size()>=8 && bytes[4]==0x47 && bytes.left(4).contains('\0')) return type;
    return {};
}

// Inspect the stream already being copied. Keep only the header and carry
// incomplete characters between blocks, even when the BOM arrives in pieces.
class FileProbe {
    QByteArray prefix;
    QStringDecoder decoder;
    bool plain = true;
    qint64 checked = 0;

    void checkText(QByteArrayView bytes)
    {
        const QString text = decoder(bytes);
        plain = !decoder.hasError() && std::ranges::none_of(text,[](QChar c) {
            return c.category()==QChar::Other_Control && !c.isSpace();
        });
    }
public:
    void append(QByteArrayView bytes)
    {
        // Only classification samples a prefix. Preview reads have no file-size cutoff.
        if (!plain || checked>=32*1024*1024) return;
        checked += bytes.size();
        if (!decoder.isValid()) {
            const auto n = std::min(bytes.size(),noteLimit-prefix.size());
            prefix.append(bytes.data(),n);
            if (prefix.size()<noteLimit) return;
            decoder = QStringDecoder(QStringConverter::encodingForData(prefix).value_or(QStringConverter::Utf8));
            checkText(prefix);
            bytes = bytes.sliced(n);
        }
        if (plain && !bytes.isEmpty()) checkText(bytes);
    }

    void classify(Item& item, bool browserNote = false)
    {
        if (prefix.isEmpty()) {
            item.textFile = hasTextSuffix(item.name);
            return;
        }
        item.imageFile = imageHeader(prefix,item.bytes);
        if (item.imageFile) return;
        item.videoType = videoHeader(prefix,item.name);
        if (!item.videoType.isEmpty()) return;
        if (!decoder.isValid()) {
            decoder = QStringDecoder(QStringConverter::encodingForData(prefix).value_or(QStringConverter::Utf8),
                                     QStringConverter::Flag::Stateless);
            checkText(prefix);
        }
        if (browserNote && plain) item.note = noteExcerpt(prefix);
        item.textFile = plain && (!item.note.isEmpty() || !prefix.startsWith("%PDF-"));
    }
};

constexpr auto reconnectGrace = std::chrono::seconds(2);
constexpr auto pollingGrace = std::chrono::seconds(20);

QString newId()
{
    std::array<std::byte, 18> random{};
    auto result = riwo::crypto::secure_random_bytes(riwo::buffer(random));
    riwo::sys_expected_loc_throw(result, "secure_random_bytes");
    return QString::fromStdString(riwo::crypto::base64url_encode(random));
}

File scratch()
{
    auto file = riwo::system::temp_file::create();
    riwo::sys_expected_loc_throw(file, "temp_file");
    return std::make_shared<riwo::system::temp_file>(std::move(*file));
}

} // namespace

// Older manifests and download records may have no classification.
bool hasImageSuffix(const QString& name)
{
    static const QRegularExpression pattern(R"(\.(png|jpe?g|gif|bmp|webp|ico|tiff?)$)",QRegularExpression::CaseInsensitiveOption);
    return pattern.match(name).hasMatch();
}

bool hasTextSuffix(const QString& name)
{
    static const QRegularExpression pattern(R"(\.(txt|log|csv|json|xml|ini)$)",QRegularExpression::CaseInsensitiveOption);
    return pattern.match(name).hasMatch() || !markupType(name).isEmpty();
}

QString markupType(const QString& name)
{
    const auto ext = QFileInfo(name).suffix().toLower();
    if (ext=="md" || ext=="markdown" || ext=="mdown" || ext=="mkd") return "markdown";
    if (ext=="html" || ext=="htm" || ext=="xhtml") return "html";
    if (ext=="svg") return "svg";
    return {};
}

QString videoTypeForName(const QString& name)
{
    static const QHash<QString,QString> types{
        {"mp4","video/mp4"},{"m4v","video/mp4"},{"mov","video/quicktime"},{"3gp","video/3gpp"},
        {"webm","video/webm"},{"mkv","video/x-matroska"},{"avi","video/x-msvideo"},
        {"wmv","video/x-ms-wmv"},{"flv","video/x-flv"},{"ogv","video/ogg"},
        {"mpg","video/mpeg"},{"mpeg","video/mpeg"},{"ts","video/mp2t"},
        {"mts","video/mp2t"},{"m2ts","video/mp2t"}
    };
    return types.value(QFileInfo(name).suffix().toLower());
}

QString noteExcerpt(QByteArrayView bytes)
{
    // Stateful decoding leaves any partial final character out of the excerpt.
    QStringDecoder decoder(QStringDecoder::Utf8);
    const QString text = decoder(bytes.first(std::min(bytes.size(),noteLimit)));
    return decoder.hasError() || text.contains(QChar::Null) ? QString{} : text;
}

QString pathKey(const QString& path)
{
#ifdef Q_OS_WIN
    return QDir::cleanPath(path).toCaseFolded();
#else
    return QDir::cleanPath(path);
#endif
}

QString safeName(QString name)
{
    static const QRegularExpression illegal(R"([\\/:*?"<>|\p{Cc}\p{Cf}])");
    static const QRegularExpression reserved(R"(^(?:con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|$))",
                                            QRegularExpression::CaseInsensitiveOption);
    name = name.replace(illegal, "_").trimmed().left(160);
    while (name.endsWith('.') || name.endsWith(' ')) name.chop(1);
    if (name.isEmpty()) return "file";
    if (name.startsWith('.') || reserved.match(name).hasMatch()) name.prepend('_');
    return name;
}

namespace {
// Delay the asynchronous read instead of sleeping on the relay event loop.
class PacedFile : public http::file_response_source {
    asio::steady_timer timer;
    std::shared_ptr<Bandwidth> limit;
public:
    PacedFile(http::file_response_source&& source, riwo::io_context_t& io, std::shared_ptr<Bandwidth> limit)
        : file_response_source(std::move(source)), timer(io), limit(std::move(limit)) {}
    void read_some(const riwo::mutable_buffer& buffer,
                   asio::any_completion_handler<void(riwo::error_code,size_t)> done)
    {
        const auto read = limit->reserve(buffer.size());
        if (read.wait<=Clock::duration::zero()) return file_response_source::read_some(buffer,std::move(done));
        timer.expires_after(read.wait);
        timer.async_wait([this,buffer,read,done=std::move(done)](riwo::error_code error) mutable {
            if (error) return std::move(done)(error,0);
            file_response_source::read_some(riwo::buffer(buffer.data(),size_t(read.bytes)),std::move(done));
        });
    }
    void cancel() noexcept
    {
        file_response_source::cancel();
        timer.cancel();
    }
};

// Keep the response storage in the coroutine frame until Riwo finishes writing.
awaitable<void> respond(Exchange& e, Status status, QByteArray body,
                        std::string type = "text/plain; charset=utf-8")
{
    http::response_head head{status};
    head.headers.add("Content-Type", type);
    head.headers.add("Cache-Control", "no-store");
    head.headers.add("Referrer-Policy", "same-origin");
    head.headers.add("X-Content-Type-Options", "nosniff");
    head.headers.add("X-Frame-Options", "DENY");
    co_await e.respond(std::move(head), riwo::buffer(body.constData(), body.size()), use_awaitable);
}

QString parameter(Exchange& e, const char* name)
{
    auto value = e.path_parameter(std::string_view(name));
    // Avoid conditional QString temporaries when MSVC inlines this into a coroutine.
    if (!value) return {};
    return QString::fromStdString(value->to_string());
}

awaitable<void> missing(Exchange& e)
{
    return respond(e, Status::not_found, "链接不存在或已失效，请向发送方获取新链接。");
}
} // namespace

struct Relay::Impl {
    Observer update;
    State state;
    QString hostId = newId(), hostName;
    QJsonArray external;
    int maxTransfers = defaultTransfers;
    struct WebShare {
        QString owner;
        Clock::time_point expires;
    };
    std::map<QString, WebShare> owners;
    std::map<QString, std::set<Exchange*>> transfers;

    QJsonObject theme;
    std::map<QString, File> storage;
    std::set<QString> preparingPaths;
    std::map<QString,std::shared_ptr<std::atomic_bool>> restoring;
    std::set<QString> saving;
    using Peer = std::shared_ptr<ws::stream>;
    std::map<Peer, QString> peers;
    std::map<Peer, std::set<QString>> serving;
    struct Request {
        Peer peer;
        QString id;
        asio::steady_timer timer;
        QByteArray data;
    };
    std::map<QString,Request*> requests;
    QString token;
    struct Partial {
        File file = scratch();
        QString name;
        qint64 offset = 0, total = 0;
        bool writing = false;
        Clock::time_point touched = Clock::now();
        riwo::crypto::sha256 hash;
        FileProbe probe;
    };
    std::map<QString,std::shared_ptr<Partial>> partials;
    unsigned uploadGeneration = 0;
    std::atomic_bool closing = false;
    riwo::io_context_t io;
    asio::executor_work_guard<riwo::io_executor_t> work{io.get_executor()};
    asio::thread_pool disk{1};
    http::server_tls_context_ptr tls;
    std::shared_ptr<Bandwidth> incoming = std::make_shared<Bandwidth>();
    std::shared_ptr<Bandwidth> outgoing = std::make_shared<Bandwidth>();
    std::unique_ptr<http::server> server;
    std::map<QString,std::unique_ptr<http::server>> lanServers;
    bool secure = false;
    http::server_config config;
    quint16 sessionPort = 0;
    quint64 binding = 0;
    riwo::work_canceller_t expiry, webExpiry;
    std::thread thread;

    explicit Impl(Observer observer) : update(std::move(observer)), thread([this] { io.run(); }) {}

    ~Impl()
    {
        closing = true;
        disk.stop();
        disk.join();
        riwo::post(io, [this] {
            close();
            work.reset();
        });
        thread.join();
    }

    // A temporary loss of the selected adapter must not reset the session or its deadline.
    void detach()
    {
        for (const auto& [key,pending] : requests) pending->timer.cancel();
        serving.clear();
        ++binding;
        ++uploadGeneration;
        state.link.clear();
        for (const auto& [peer, owner] : std::exchange(peers, {})) {
            riwo::error_code ignored;
            peer->cancel(ignored);
        }
        for (auto& [id,share] : owners) share.expires = Clock::now()+reconnectGrace;
        state.clients = 0;
        if (server) server->stop();
        server.reset();
    }

    void close()
    {
        if (expiry) {
            expiry();
            expiry = {};
        }
        if (webExpiry) {
            webExpiry();
            webExpiry = {};
        }
        // A new session must never publish uploads from the previous link.
        for (const auto& [id, owner] : owners) storage.erase(id);
        owners.clear();
        state.items.removeIf([](const Item& item) { return !item.source.isEmpty(); });
        for (auto& [ip,listener] : lanServers) listener->stop();
        lanServers.clear();
        state.lan.clear();
        state.discoveryId.clear();
        state.fingerprint.clear();
        state.receiverTls.reset();
        detach();
        tls.reset();
        token.clear();
        partials.clear();
        state.uploads = false;
    }

    void publish(const QString& message)
    {
        update(state, message, false);
        notify("refresh");
    }

    void notify(std::string_view event)
    {
        for (const auto& [peer, owner] : peers) {
            peer->write_text(event, [peer](riwo::error_code error, size_t) {
                if (error) {
                    riwo::error_code ignored;
                    peer->cancel(ignored);
                }
            });
        }
    }

    bool valid(Exchange& e) const
    {
        if (state.link.isEmpty() || token.isEmpty() || parameter(e,"key")!=token || Clock::now()>=state.expires) return false;
        const auto from = e.request().header("Origin");
        if (!from) return true;
        const auto local = e.local_endpoint();
        return local && *from==std::string(tls ? "https://" : "http://")+local->address().to_string()+":"+std::to_string(local->port());
    }

    static QString clientId(std::string_view value)
    {
        if (value.size()!=32) return {};
        const auto id = QString::fromLatin1(value.data(),value.size());
        static const QRegularExpression valid("^[0-9a-f]{32}$");
        return valid.match(id).hasMatch() ? id : QString{};
    }

    static QString client(Exchange& e)
    {
        const auto value = e.request().header("X-Riwo-Client");
        return value ? clientId(*value) : QString{};
    }

    void expireWebShares()
    {
        const auto now = Clock::now();
        std::erase_if(partials,[now](const auto& entry) {
            return !entry.second->writing && now-entry.second->touched>std::chrono::minutes(30);
        });
        QList<QString> expired;
        for (const auto& [id, share] : owners) {
            if (share.expires<=now && std::ranges::none_of(peers,[&](const auto& peer) {
                return peer.second==share.owner && (storage.contains(id) ||
                       (serving.contains(peer.first) && serving.at(peer.first).contains(id)));
            })) expired.append(id);
        }
        if (expired.isEmpty()) return;
        for (const auto& id : expired) discard(id);
        publish({});
    }

    bool validPeer(Exchange& e) const
    {
        return state.running() && parameter(e,"peer")==state.discoveryId &&
               Clock::now()<state.expires;
    }

    awaitable<void> manifest(Exchange& e, bool lan)
    {
        if (lan ? !validPeer(e) || e.request().header("Origin") : !valid(e)) return missing(e);
        const auto viewer = lan ? QString{} : client(e);
        const auto local = e.local_endpoint();
        const auto ip = local ? QString::fromStdString(local->address().to_string()) : QUrl(state.link).host();
        QJsonArray list;
        for (const auto& item : std::as_const(state.items)) {
            const bool mine = !viewer.isEmpty() && owners.contains(item.id) && owners.at(item.id).owner==viewer;
            // HTTP-only pages renew their shares when polling their own manifest.
            if (mine && !item.onDemand) owners.at(item.id).expires = Clock::now()+pollingGrace;
            list.append(QJsonObject{{"id",item.id},{"name",item.name},{"size",item.bytes},
                {"sha256",item.sha},{"note",item.note},{"textFile",item.textFile},{"imageFile",item.imageFile},
                {"videoType",item.videoType},
                {"web",item.source},{"mine",mine},{"host",hostId},{"onDemand",item.onDemand},
                {"source",item.source.isEmpty() ? hostName+" · "+ip : "网页 · "+item.source}});
        }
        // LAN manifests are deliberately one hop. Never re-advertise another host's files.
        if (!lan) for (const auto& file : std::as_const(external)) list.append(file);
        QJsonObject data{{"files",list},{"host",hostId}};
        if (!lan) {
            data.insert("theme",theme);
            data.insert("uploads",state.uploads);
            data.insert("onDemand",true);
            data.insert("maxTransfers",maxTransfers);
        }
        return respond(e,Status::ok,QJsonDocument(data).toJson(QJsonDocument::Compact),"application/json");
    }

    std::unique_ptr<http::server> bindServer(const QString& address, quint16 port,
                                             const http::server_tls_context_ptr& context)
    {
        if (port<1024) port = 0;
        for (;;) {
            http::acceptor_wrap acceptor{http::acceptor_wrap::acceptor_t(io)};
            if (context) acceptor = http::make_tls_acceptor(std::move(acceptor),context);
            auto candidate = std::make_unique<http::server>(std::move(acceptor),config);
            riwo::error_code error;
            candidate->bind({address.toStdString(),port},error);
            if (!error) return candidate;
            if (!port) throw std::system_error(error);
            port = 0;
        }
    }

    void syncLan(const QStringList& addresses)
    {
        // Keep healthy listeners (and their transfers) running during hotplug or web changes.
        std::erase_if(lanServers,[&](const auto& entry) {
            if (addresses.contains(entry.first)) return false;
            entry.second->stop();
            state.lan.remove(entry.first);
            return true;
        });
        for (const auto& ip : addresses) {
            if (lanServers.contains(ip)) continue;
            try {
                LanEndpoint endpoint{};
                http::server_tls_context_ptr context;
                if (secure) context = sessionCertificate(ip,endpoint.fingerprint,config.protocols);
                auto listener = bindServer(ip,0,context);
                endpoint.port = listener->acceptor().local_endpoint().port();
                // LAN peers can negotiate a download but cannot publish or withdraw files.
                listener->on_request<http::method::get>("/lan/{peer}/files",
                    [this](Exchange& e) { return manifest(e,true); });
                listener->on_request<http::method::get, http::method::head>("/lan/{peer}/get/{id}",
                    [this](Exchange& e) { return download(e,true); });
                listener->on_request<http::method::post>("/lan/{peer}/connect/{id}",
                    [this](Exchange& e) { return negotiate(e,true); });
                listener->on_default(missing).start();
                lanServers.emplace(ip,std::move(listener));
                state.lan.insert(ip,endpoint);
            } catch (const std::exception&) {
                // A pending DHCP address can fail independently. Retry on the next scan.
            }
        }
    }

    void attach(const QString& address)
    {
        auto context = tls;
        auto fingerprint = state.fingerprint;
        auto receiver = state.receiverTls;
        if (secure && (!tls || state.address!=address))
            context = sessionCertificate(address,fingerprint,config.protocols,&receiver);
        server = bindServer(address,sessionPort,context);
        sessionPort = server->acceptor().local_endpoint().port();
        tls = std::move(context);
        state.fingerprint = fingerprint;
        state.receiverTls = std::move(receiver);
        state.address = address;
        state.link = (tls ? "https://" : "http://")+address+":"+QString::number(sessionPort)+"/s/"+token;
        // Encode once per binding, using the same link and pixels as the desktop.
        QBuffer png;
        png.open(QIODevice::WriteOnly);
        qrCode(state.link).save(&png,"PNG");
        server->on_request<http::method::get>("/s/{key}", [this,qr=png.data().toBase64()](Exchange& e) {
            if (!valid(e)) return missing(e);
            QFile page(":/receive.html");
            if (!page.open(QIODevice::ReadOnly))
                return respond(e, Status::internal_server_error, "页面加载失败");
            // Set the palette before the browser paints, even on a slow connection.
            auto html = page.readAll();
            QFile client(":/browser-share.js"), hash(":/vendor/sha256.umd.min.js"), license(":/licenses/hash-wasm.txt");
            QFile marked(":/vendor/marked.umd.js"), markedLicense(":/licenses/marked.txt");
            if (!client.open(QIODevice::ReadOnly) || !hash.open(QIODevice::ReadOnly) || !license.open(QIODevice::ReadOnly) ||
                !marked.open(QIODevice::ReadOnly) || !markedLicense.open(QIODevice::ReadOnly))
                return respond(e,Status::internal_server_error,"页面加载失败");
            html.replace("/*browser-share*/",client.readAll());
            html.replace("/*sha256*/","// "+license.readAll().replace("\n","\n// ")+"\n"+hash.readAll());
            html.replace("/*marked*/","// "+markedLicense.readAll().replace("\n","\n// ")+"\n"+marked.readAll());
            html.replace("{{share-qr}}",qr);
            auto initial = QJsonDocument(theme).toJson(QJsonDocument::Compact);
            html.replace("/*initial-theme*/",initial.replace("<","\\u003c"));
            return respond(e, Status::ok, std::move(html), "text/html; charset=utf-8");
        });
        server->on_request<http::method::get>("/s/{key}/files", [this](Exchange& e) {
            return manifest(e,false);
        });
        server->on_request<http::method::post>("/s/{key}/remove/{id}", [this](Exchange& e) {
            const auto id = parameter(e,"id");
            if (!valid(e) || !owners.contains(id) || owners.at(id).owner!=client(e)) return missing(e);
            remove(id);
            return respond(e,Status::ok,"OK");
        });
        server->on_request<http::method::get, http::method::head>("/s/{key}/get/{id}",
            [this](Exchange& e) { return download(e); });
        server->on_request<http::method::post>("/s/{key}/publish",
            [this](Exchange& e) { return publishBrowser(e); });
        server->on_request<http::method::post>("/s/{key}/connect/{id}",
            [this](Exchange& e) { return negotiate(e,false); });
        server->on_request<http::method::get>("/s/{key}/upload", [this](Exchange& e) {
            const auto owner = client(e);
            const auto id = uploadId(e,owner);
            if (!valid(e) || !state.uploads || owner.isEmpty() || id.isEmpty()) return missing(e);
            const auto it = partials.find(id);
            const auto offset = it==partials.end() ? 0 : it->second->offset;
            QJsonObject status{{"offset",offset}};
            if (owners.contains(id) && owners.at(id).owner==owner) status.insert("id",id);
            return respond(e,Status::ok,QJsonDocument(status).toJson(QJsonDocument::Compact),"application/json");
        });
        server->on_request<http::method::post>("/s/{key}/upload",
            [this](Exchange& e) { return upload(e); });
        server->on_request<http::method::get>("/s/{key}/live",
            [this](Exchange& e) { return watch(e); });
        server->on_default(missing).start();
    }

    void start(const Bindings& bindings, std::chrono::seconds duration, bool uploads, quint16 preferredPort,
               bool https, bool http2)
    {
        close();
        state.address = bindings.web;
        state.adapterId = bindings.adapterId;
        try {
            token = newId();
            state.discoveryId = newId();
            config = http::server_config{};
            if (!http2) config.protocols.requirement = http::protocol_requirement::v1;
            secure = https;
            sessionPort = preferredPort;
            syncLan(bindings.lan);
            if (!bindings.web.isEmpty()) {
                try {
                    attach(bindings.web);
                } catch (const std::exception&) {
                    if (state.lan.isEmpty()) throw;
                    // The selected address may disappear between enumeration and bind.
                    detach();
                }
            }
            state.uploads = uploads;
            const bool permanent = duration==std::chrono::seconds::zero();
            state.expires = permanent ? Clock::time_point::max() : Clock::now()+duration;
            webExpiry = riwo::start_timer(io,std::chrono::seconds(1),[this] { expireWebShares(); });
            if (!permanent) expiry = riwo::post(io, duration, [this, id = state.discoveryId] {
                if (state.discoveryId != id) return;
                close();
                update(state, QT_TRANSLATE_NOOP("Relay","链接已到期，分享已停止"), false);
            });
            const auto suffix = state.lan.isEmpty() ? QString{} : " · "+state.lan.keys().join(", ");
            update(state, QT_TRANSLATE_NOOP("Relay","已开启分享") + suffix, false);
        } catch (const std::exception& ex) {
            close();
            update(state, QT_TRANSLATE_NOOP("Relay","开启分享失败") " · " + QString::fromUtf8(ex.what()), true);
        }
    }

    void rebind(const Bindings& bindings, bool acknowledge)
    {
        const auto previous = state.lan;
        syncLan(bindings.lan);
        const bool switched = state.adapterId!=bindings.adapterId;
        if (!switched && (server ? state.address==bindings.web : bindings.web.isEmpty())) {
            if (acknowledge || previous!=state.lan) update(state,{},false);
            return;
        }
        detach();
        if (switched) {
            token = newId();
            state.adapterId = bindings.adapterId;
        }
        if (!bindings.web.isEmpty()) {
            try {
                attach(bindings.web);
            } catch (const std::exception&) {
                // Desktop sharing continues while the web adapter is unavailable.
                detach();
            }
        }
        update(state,{},false);
    }

    awaitable<void> watch(Exchange& e)
    {
        if (!valid(e) || !ws::is_upgrade_request(e) || peers.size() >= 32) {
            co_await missing(e);
            co_return;
        }
        auto key = token;
        const auto generation = binding;
        ws::upgrade_options options;
        options.stream.max_message_size = options.stream.max_frame_size = webBlock+24;
        auto [error, result] = co_await ws::upgrade(e, std::move(options), asio::as_tuple(use_awaitable));
        if (error || key != token || generation!=binding) co_return;
        auto peer = std::make_shared<ws::stream>(std::move(result.stream));
        peers.emplace(peer,QString{});
        state.clients = int(peers.size());
        update(state, QT_TRANSLATE_NOOP("Relay","接收页已连接") " · " + QString::fromStdString(e.remote_address()), false);
        // Bind this tab to its private browser identity without putting it in a URL.
        auto [readError,hello] = co_await peer->read<std::string>(asio::as_tuple(use_awaitable));
        if (key!=token || generation!=binding) co_return;
        QString owner;
        if (!readError && hello.type==ws::message_type::text) owner = clientId(hello.body);
        if (!owner.isEmpty()) {
            peers.at(peer) = owner;
            while (true) {
                auto [error,message] = co_await peer->read<std::string>(asio::as_tuple(use_awaitable));
                if (error || key!=token || generation!=binding) break;
                const auto& body = message.body;
                if (message.type==ws::message_type::text && body.size()<16384) {
                    auto& ids = serving[peer];
                    ids.clear();
                    for (const auto& value : QJsonDocument::fromJson(QByteArray::fromStdString(body)).array()) {
                        const auto id = value.toString();
                        if (owners.contains(id) && owners.at(id).owner==owner) ids.insert(id);
                    }
                    for (auto& [ticket,pending] : requests) {
                        if (!pending->peer && ids.contains(pending->id)) {
                            pending->peer = peer;
                            pending->timer.cancel();
                        }
                    }
                } else if (message.type==ws::message_type::binary && body.size()>=24) {
                    const auto it = requests.find(QString::fromLatin1(body.data(),24));
                    if (it==requests.end() || it->second->peer!=peer) continue;
                    auto& pending = *it->second;
                    pending.data = QByteArray(body.data()+24,body.size()-24);
                    pending.timer.cancel();
                }
            }
        }
        serving.erase(peer);
        for (auto& [ticket,pending] : requests)
            if (pending->peer==peer) pending->timer.cancel();
        if (peers.erase(peer)) {
            // A reload can reconnect before the grace period elapses. Other tabs
            // with the same identity keep all of this browser's shares alive.
            for (auto& [id,share] : owners)
                if (share.owner==owner) share.expires = Clock::now()+reconnectGrace;
            state.clients = int(peers.size());
            update(state, QT_TRANSLATE_NOOP("Relay","接收页已断开"), false);
        }
    }

    awaitable<void> publishBrowser(Exchange& e)
    {
        const auto owner = client(e);
        const auto id = uploadId(e,owner);
        const auto generation = uploadGeneration;
        if (!valid(e) || !state.uploads || owner.isEmpty() || id.isEmpty()) {
            co_await rejectUpload(e,Status::forbidden,"网页分享不可用");
            co_return;
        }
        const auto data = co_await readObject(e,8192);
        if (!valid(e) || generation!=uploadGeneration) {
            co_await missing(e);
            co_return;
        }
        Item item{id,safeName(data["name"].toString()),data["sha256"].toString(),data["size"].toInteger(-1)};
        static const QRegularExpression digest("\\A[a-f0-9]{64}\\z");
        if (!digest.match(item.sha).hasMatch() || item.bytes<0 || item.bytes>=(1LL<<53) ||
            data["name"].toString().isEmpty() || partials.contains(id)) {
            co_await respond(e,Status::bad_request,"文件信息无效");
            co_return;
        }
        item.onDemand = true;
        item.note = noteExcerpt(data["note"].toString().toUtf8());
        if (item.note.toUtf8().size()>item.bytes || !item.name.endsWith(".txt")) item.note.clear();
        item.textFile = !item.note.isEmpty() || data["text"].toBool();
        item.imageFile = !item.textFile && data["image"].toBool();
        if (!item.textFile && !item.imageFile) item.videoType = videoTypeForName(item.name);
        const auto publisher = QCryptographicHash::hash(owner.toLatin1(),QCryptographicHash::Sha256).toHex();
        item.source = QString::fromStdString(e.remote_address())+" · "+QString::fromLatin1(publisher.left(6));
        auto previous = std::ranges::find(state.items,id,&Item::id);
        const auto replace = data["replace"].toString();
        if (previous!=state.items.end()) {
            if (!previous->onDemand || owners.at(id).owner!=owner ||
                (previous->sha!=item.sha && (previous->note.isEmpty() || item.note.isEmpty() || previous->sha!=replace))) {
                co_await respond(e,Status::conflict,"分享已更改");
                co_return;
            }
            if (*previous==item) {
                // A retry after a lost acknowledgement must not publish a second event.
                owners.at(id).expires = Clock::now()+reconnectGrace;
                co_await respond(e,Status::created,id.toLatin1());
                co_return;
            }
            *previous = item;
        } else {
            if (!replace.isEmpty() || state.items.size()+state.receiving+state.preparing>=maxFiles) {
                co_await respond(e,replace.isEmpty() ? Status::content_too_large : Status::conflict,"无法添加分享");
                co_return;
            }
            state.items.prepend(item);
        }
        owners[id] = WebShare{owner,Clock::now()+reconnectGrace};
        publish(QT_TRANSLATE_NOOP("Relay","网页分享") " · " + item.name);
        co_await respond(e,Status::created,id.toLatin1());
    }

    // One outstanding block per HTTP response. The private tab connection and
    // a fresh ticket bind each binary reply to the request that initiated it.
    awaitable<QByteArray> askBrowser(const Item& item, QJsonObject command, int seconds)
    {
        if (requests.size()>=128 || !owners.contains(item.id)) co_return QByteArray{};
        const auto owner = owners.at(item.id).owner;
        const auto it = std::ranges::find_if(serving,[&](const auto& entry) {
            return entry.second.contains(item.id) && peers.at(entry.first)==owner;
        });
        const auto ticket = newId();
        Request pending{it==serving.end() ? Peer{} : it->first,item.id,asio::steady_timer(io)};
        requests.emplace(ticket,&pending);
        auto cleanup = qScopeGuard([&] { requests.erase(ticket); });
        // A download can race the publishing tab's acknowledgement of its new ID.
        if (!pending.peer) {
            pending.timer.expires_after(std::chrono::seconds(1));
            co_await pending.timer.async_wait(asio::as_tuple(use_awaitable));
            if (!serving.contains(pending.peer) || !serving.at(pending.peer).contains(item.id)) co_return QByteArray{};
        }
        command.insert("request",ticket);
        command.insert("id",item.id);
        command.insert("sha256",item.sha);
        const auto text = QJsonDocument(command).toJson(QJsonDocument::Compact);
        pending.timer.expires_after(std::chrono::seconds(seconds));
        pending.peer->write_text(std::string_view(text.constData(),text.size()),[peer=pending.peer,text](riwo::error_code error,size_t) {
            if (error) {
                riwo::error_code ignored;
                peer->cancel(ignored);
            }
        });
        co_await pending.timer.async_wait(asio::as_tuple(use_awaitable));
        co_return std::move(pending.data);
    }

    awaitable<void> negotiate(Exchange& e,bool lan)
    {
        if (!(lan ? validPeer(e) : valid(e))) {
            co_await missing(e);
            co_return;
        }
        const auto data = co_await readObject(e,32768);
        auto row = std::ranges::find(state.items,parameter(e,"id"),&Item::id);
        if (!(lan ? validPeer(e) : valid(e)) || row==state.items.end() || !row->onDemand ||
            row->sha!=data["sha256"].toString()) {
            co_await missing(e);
            co_return;
        }
        const Item item = *row;
        QJsonObject command;
        const auto sdp = data["sdp"].toString();
        if (sdp.startsWith("v=0") && sdp.contains("m=application") && !sdp.contains("m=audio") && !sdp.contains("m=video")) {
            command = {{"type","offer"},{"sdp",sdp}};
        } else {
            const int port = data["port"].toInt();
            const auto nonce = clientId(data["nonce"].toString().toStdString());
            const auto start = data["start"].toInteger(-1);
            // A native receiver can only request a connection back to its own address.
            if (!lan || secure!=data["secure"].toBool() || e.request().header("Origin") || port<1024 || port>65535 ||
                nonce.isEmpty() || start<0 || start>=item.bytes) {
                co_await missing(e);
                co_return;
            }
            command = {{"type","desktop"},{"ip",QString::fromStdString(e.remote_address())},
                       {"port",port},{"nonce",nonce},{"start",start},{"secure",secure}};
        }
        auto result = co_await askBrowser(item,std::move(command),4);
        http::response_head head{result.isEmpty() ? Status::service_unavailable : Status::ok};
        if (lan) head.headers.add("Access-Control-Allow-Origin","*");
        head.headers.add("Cache-Control","no-store");
        head.headers.add("Content-Type","text/plain; charset=utf-8");
        co_await e.respond(std::move(head),riwo::buffer(result.constData(),result.size()),use_awaitable);
    }

    awaitable<void> streamBrowser(Exchange& e,const Item& item,http::response_head head)
    {
        const auto size = uint64_t(item.bytes);
        http::resolved_byte_range range{0,size};
        head.headers.add("Accept-Ranges","bytes");
        if (auto header = e.request().header("Range")) {
            const auto parsed = http::parse_range_header(*header);
            if (parsed && parsed->unit=="bytes" && parsed->ranges.size()==1) {
                const auto resolved = http::resolve_byte_ranges(*parsed,size);
                if (resolved.empty()) {
                    head.status = Status::range_not_satisfiable;
                    head.headers.add("Content-Range",http::format_unsatisfied_content_range(size));
                    co_await e.respond(std::move(head),http::body_spec::empty(),use_awaitable);
                    co_return;
                }
                range = resolved.front();
                head.status = Status::partial_content;
                head.headers.add("Content-Range",http::format_content_range(range,size));
            }
        }
        if (e.request().method.known()==http::method::head || !range.length) {
            co_await e.respond(std::move(head),range.length ? http::body_spec::head(range.length) :
                               http::body_spec::empty(),use_awaitable);
            co_return;
        }
        asio::steady_timer pace(io);
        bool started = false;
        // A 512 KiB web block exceeds the default 256 KiB HTTP/2 stream
        // buffer. Each individual write must fit, even without a speed limit.
        const auto writeLimit = e.selected_protocol()==http::protocol::v2 ?
            int(std::min<size_t>(webBlock,config.v2.outbound_stream_buffer)) : webBlock;
        while (range.length) {
            const auto length = int(std::min<uint64_t>(range.length,webBlock));
            QJsonObject request{{"type","read"},{"start",qint64(range.offset)},{"length",length}};
            const auto block = co_await askBrowser(item,std::move(request),10);
            if (block.size()!=length) {
                if (started) e.cancel();
                else co_await respond(e,Status::service_unavailable,"等待分享网页响应");
                co_return;
            }
            if (!started) {
                co_await e.respond(std::move(head),http::body_spec::known(range.length),use_awaitable);
                started = true;
            }
            for (int pos=0; pos<length;) {
                const auto budget = outgoing->reserve(std::min(length-pos,writeLimit));
                if (budget.wait>Clock::duration::zero()) {
                    pace.expires_after(budget.wait);
                    co_await pace.async_wait(use_awaitable);
                }
                if (!owners.contains(item.id)) { e.cancel(); co_return; }
                auto [error,written] = co_await e.response_body().write(
                    riwo::buffer(block.constData()+pos,budget.bytes),asio::as_tuple(use_awaitable));
                if (error || !written) { e.cancel(); co_return; }
                pos += int(written);
            }
            range.offset += length;
            range.length -= length;
        }
        co_await e.response_body().finish({},use_awaitable);
    }

    awaitable<void> download(Exchange& e, bool lan = false)
    {
        QString id = parameter(e, "id");
        auto it = std::ranges::find(state.items, id, &Item::id);
        if (!(lan ? validPeer(e) : valid(e)) || it == state.items.end()) {
            co_await missing(e);
            co_return;
        }
        Item item = *it;
        transfers[id].insert(&e);
        auto detach = qScopeGuard([&] {
            auto& active = transfers.at(id);
            active.erase(&e);
            if (active.empty()) transfers.erase(id);
        });
        http::file_response_options options;
        options.cache_control = "no-store";
        const bool playing = !item.videoType.isEmpty() && e.query_parameter("play").has_value();
        options.content_type = playing ? item.videoType.toStdString() : "application/octet-stream";
        // Some mobile download managers only read the ASCII filename parameter.
        static const QRegularExpression nonPortable("[^A-Za-z0-9._-]+");
        auto fallback = safeName(item.name);
        fallback.replace(nonPortable, "_");
        if (fallback == "_" || fallback.startsWith("_.")) fallback.replace(0, 1, "download");
        options.content_disposition = std::string(playing ? "inline" : "attachment") +
                                      "; filename=\"" + fallback.toStdString() + "\"; filename*=UTF-8''" +
                                      riwo::to_percent_encoding(item.name.toStdString());
        http::response_head head{Status::ok};
        File file;
        std::optional<http::file_response_source> source;
        if (item.onDemand) {
            head.headers.add("Content-Type",*options.content_type);
            head.headers.add("Content-Disposition",*options.content_disposition);
            head.headers.add("Cache-Control","no-store");
        } else {
            file = storage.at(id);
            source.emplace(file->path(),e.request(),std::move(options));
            head = source->response();
        }
        head.headers.add("X-Content-Type-Options", "nosniff");
        head.headers.add("X-File-SHA256", item.sha.toStdString());
        // Other Riwo servers supply the UI. Only these read-only file URLs are cross-origin.
        if (lan) {
            head.headers.add("Access-Control-Allow-Origin","*");
            head.headers.add("Access-Control-Expose-Headers","Content-Range, X-File-SHA256");
        }
        if (item.onDemand) {
            co_await streamBrowser(e,item,std::move(head));
            co_return;
        }
        if (!source->has_body()) {
            co_await e.respond(std::move(head), http::body_spec::empty(), use_awaitable);
            co_return;
        }
        const bool part = head.status.code() == 206;
        const bool get = e.request().method.known() == http::method::get;
        auto [error] = co_await e.respond(std::move(head), PacedFile(std::move(*source),io,outgoing), asio::as_tuple(use_awaitable));
        // A receiver can close a GET to pause or cancel. No sender action is needed.
        if (get && !playing && !error) {
            const auto message = part ? QT_TRANSLATE_NOOP("Relay","已发送片段") : QT_TRANSLATE_NOOP("Relay","已发送");
            update(state,QString::fromUtf8(message)+" · "+item.name,false);
        }
    }

    static awaitable<void> rejectUpload(Exchange& e, Status status, QByteArray reason)
    {
        // Drain small requests so a peer still writing the body can read the rejection.
        if (auto length = e.request().content_length(); length && *length <= 1024 * 1024)
            co_await e.request_body().discard(use_awaitable);
        co_await respond(e, status, std::move(reason));
    }

    static QString uploadId(Exchange& e, const QString& owner)
    {
        const auto local = e.request().header("X-Riwo-Item");
        if (!local || local->size()!=32) return {};
        const auto bytes = owner.toLatin1()+QByteArray(local->data(),local->size());
        return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256)
            .toBase64(QByteArray::Base64UrlEncoding).left(24));
    }

    awaitable<void> upload(Exchange& e)
    {
        const auto owner = client(e);
        if (!valid(e) || !state.uploads || owner.isEmpty()) {
            co_await rejectUpload(e, Status::forbidden, "网页分享不可用");
            co_return;
        }
        auto size = e.request().content_length();
        auto name = e.query_parameter("name");
        if (!size || !name) {
            co_await rejectUpload(e, Status::bad_request, "缺少文件名或长度");
            co_return;
        }
        const auto replace = e.request().header("X-Riwo-Replace");
        if ((!replace && state.items.size() + state.receiving + state.preparing >= maxFiles) || state.receiving >= 4) {
            co_await rejectUpload(e, Status::content_too_large, "分享项数已满或同时上传的文件过多");
            co_return;
        }
        const auto generation = uploadGeneration;
        QString filename = safeName(QString::fromStdString(name->to_string()));
        const auto id = uploadId(e,owner);
        const auto range = e.request().header("Content-Range");
        auto part = std::shared_ptr<Partial>{};
        if (range) {
            static const QRegularExpression pattern(R"(\Abytes ([0-9]{1,16})-([0-9]{1,16})/([0-9]{1,16})\z)");
            const auto match = pattern.match(QString::fromLatin1(range->data(),range->size()));
            const auto first = match.captured(1).toLongLong();
            const auto last = match.captured(2).toLongLong();
            const auto total = match.captured(3).toLongLong();
            if (!match.hasMatch() || id.isEmpty() || replace || *size>1024*1024 || !*size ||
                last<first || last>=total || last-first+1!=*size || total>(1LL<<53)) {
                co_await rejectUpload(e,Status::bad_request,"分片范围无效");
                co_return;
            }
            if (storage.contains(id)) {
                co_await rejectUpload(e,Status::created,id.toLatin1());
                co_return;
            }
            if (!partials.contains(id) && !first && partials.size()<32) {
                part = std::make_shared<Partial>();
                part->name = filename;
                part->total = total;
                partials.emplace(id,part);
            }
            if (!partials.contains(id)) {
                co_await rejectUpload(e,first ? Status::conflict : Status::content_too_large,"无法继续上传");
                co_return;
            }
            part = partials.at(id);
            if (part->writing || first!=part->offset || total!=part->total || part->name!=filename) {
                co_await rejectUpload(e,Status::conflict,"请重新同步上传进度");
                co_return;
            }
        } else {
            if (!id.isEmpty() && partials.contains(id)) {
                co_await rejectUpload(e,Status::conflict,"已有分片上传");
                co_return;
            }
            part = std::make_shared<Partial>();
            part->total = *size;
        }
        part->writing = true;
        ++state.receiving;
        auto cleanup = qScopeGuard([&] {
            part->writing = false;
            part->touched = Clock::now();
            --state.receiving;
            update(state, {}, false);
        });
        update(state, {}, false);
        File file = part->file;
        std::ofstream out(file->path(),std::ios::binary|std::ios::app);
        QByteArray buffer(chunkSize, Qt::Uninitialized), staged;
        const bool isNote = e.request().header("X-Riwo-Note")=="1" && filename.endsWith(".txt");
        auto append = [&](const char* data, qsizetype n) {
            out.write(data,n);
            part->hash.append(data,size_t(n));
            part->probe.append(QByteArrayView(data,n));
        };
        uint64_t count = 0;
        asio::steady_timer pace(io);
        while (out && count<*size && generation==uploadGeneration) {
            auto read = co_await e.request_body().read_some(riwo::buffer(buffer.data(),chunkSize),use_awaitable);
            // A socket often returns less than the requested capacity. Charge
            // the payload once, in short waits that do not block the I/O loop.
            for (qint64 remaining = read.bytes; remaining>0 && generation==uploadGeneration;) {
                const auto budget = incoming->reserve(remaining);
                remaining -= budget.bytes;
                if (budget.wait>Clock::duration::zero()) {
                    pace.expires_after(budget.wait);
                    co_await pace.async_wait(use_awaitable);
                }
            }
            count += read.bytes;
            if (count>*size) break;
            // Advance the hash and committed offset only after the entire chunk arrives.
            if (range) staged.append(buffer.constData(),read.bytes);
            else append(buffer.constData(),read.bytes);
            if (read.eof) break;
        }
        if (range && count==*size) append(staged.constData(),staged.size());
        out.close();
        if (generation != uploadGeneration || !valid(e)) {
            co_await respond(e, Status::forbidden, "接收已关闭");
            co_return;
        }
        if (!out || count != *size) {
            if (range && !out) partials.erase(id);
            co_await respond(e, Status::insufficient_storage, "未能完整保存文件");
            co_return;
        }
        part->offset += count;
        if (range && part->offset<part->total) {
            co_await respond(e,Status::accepted,QByteArray::number(part->offset));
            co_return;
        }
        if (range) partials.erase(id);
        Item item{id.isEmpty() ? newId() : id, filename,
                  QString::fromStdString(part->hash.finalize().hex(false)),part->total};
        part->probe.classify(item,isNote);
        // A browser restores its own copy after the link changes. Scope its
        // stable item ID to the private owner so two clients cannot collide.
        const auto publisher = QCryptographicHash::hash(owner.toLatin1(),QCryptographicHash::Sha256).toHex();
        item.source = QString::fromStdString(e.remote_address())+" · "+QString::fromLatin1(publisher.left(6));
        if (owners.contains(item.id) && !storage.contains(item.id)) {
            co_await respond(e,Status::conflict,"分享已更改");
            co_return;
        }
        if (!replace && storage.contains(item.id)) {
            co_await respond(e,Status::created,item.id.toLatin1());
            co_return;
        }
        if (replace) {
            // Recheck ownership and the version after the asynchronous upload.
            auto previous = std::ranges::find(state.items,item.id,&Item::id);
            if (item.note.isEmpty() || previous==state.items.end() || previous->note.isEmpty() || !owners.contains(item.id) ||
                owners.at(item.id).owner!=owner) {
                co_await respond(e,Status::conflict,"便签已更改或已取消分享");
                co_return;
            }
            if (*previous==item) {
                co_await respond(e,Status::created,item.id.toLatin1());
                co_return;
            }
            if (previous->sha.toStdString()!=*replace) {
                co_await respond(e,Status::conflict,"便签已更改或已取消分享");
                co_return;
            }
            *previous = item;
            storage[item.id] = std::move(file);
        } else {
            owners.emplace(item.id,WebShare{owner,Clock::now()+pollingGrace});
            storage.emplace(item.id, std::move(file));
            state.items.prepend(item);
        }
        publish(QT_TRANSLATE_NOOP("Relay","网页分享") " · " + item.name);
        co_await respond(e, Status::created, item.id.toLatin1());
    }

    bool reserveShare(const QString& path)
    {
        // Reserve the path before queuing a disk copy. Notes without a path are new items.
        const auto key = path.isEmpty() ? QString{} : pathKey(path);
        if (!key.isEmpty() && (preparingPaths.contains(key) ||
            std::ranges::any_of(state.items,[&](const Item& item) {
                return !item.path.isEmpty() && pathKey(item.path)==key;
            }))) return false;
        if (state.items.size() + state.receiving + state.preparing >= maxFiles) {
            update(state, QT_TRANSLATE_NOOP("Relay","已达到 256 个文件的上限"), true);
            return false;
        }
        if (!key.isEmpty()) preparingPaths.insert(key);
        ++state.preparing;
        return true;
    }

    void restore(const QList<LocalShare>& files)
    {
        struct Job {
            LocalShare file;
            std::shared_ptr<std::atomic_bool> cancelled;
            qint64 bytes = 0;
        };
        QList<Job> jobs;
        for (const auto& file : files) {
            if (file.id.isEmpty() || file.path.isEmpty() || restoring.contains(file.id) ||
                storage.contains(file.id) || !reserveShare(file.path)) continue;
            auto cancelled = std::make_shared<std::atomic_bool>(false);
            restoring.emplace(file.id,cancelled);
            state.localShares.append(file);
            jobs.append({file,cancelled});
        }
        update(state,{},false);
        // Stat and copy on the disk worker. Small files need not wait for a
        // large video, and the UI and manifest keep the original ordering.
        riwo::post(disk,[this,jobs=std::move(jobs)]() mutable {
            for (auto& job : jobs) {
                if (closing) return;
                if (!*job.cancelled) job.bytes = QFileInfo(job.file.path).size();
            }
            std::ranges::stable_sort(jobs,{},&Job::bytes);
            for (const auto& job : std::as_const(jobs)) {
                if (closing) return;
                snapshot(job.file.path,{},{},job.file.id,job.cancelled);
            }
        });
    }

    void prepare(QString path, QByteArray text = {}, QString title = {})
    {
        if (!reserveShare(path)) return;
        update(state,{},false);
        riwo::post(disk,[this,path,text,title] { snapshot(path,text,title); });
    }

    // Serialize snapshots on a separate worker, so hashing never runs on the GUI.
    void snapshot(const QString& path, const QByteArray& text, const QString& title,
                  const QString& id = {}, const std::shared_ptr<std::atomic_bool>& cancelled = {})
    {
        if (closing || (cancelled && *cancelled)) return;
        const auto key = path.isEmpty() ? QString{} : pathKey(path);
        File copy;
        Item item;
        QString error;
        bool missing = false;
        try {
            QFile source(path);
            QBuffer note;
            note.setData(text);
            QIODevice& input = path.isEmpty() ? static_cast<QIODevice&>(note) : source;
            item.name = path.isEmpty() ? title + QDateTime::currentDateTime().toString("-hhmmss") + ".txt"
                                       : QFileInfo(path).fileName();
            missing = !path.isEmpty() && !QFileInfo(path).isFile();
            if (missing || !input.open(QIODevice::ReadOnly))
                throw std::runtime_error(QT_TRANSLATE_NOOP("Relay","无法读取文件"));
            item.id = id.isEmpty() ? newId() : id;
            item.path = path;
            const auto notes = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)+"/notes";
            if (path.isEmpty()) {
                item.note = noteExcerpt(text);
                item.path = QDir(notes).filePath(item.id+"-"+item.name);
                QFile file(item.path);
                if (!QDir().mkpath(notes) || !file.open(QIODevice::NewOnly|QIODevice::WriteOnly) ||
                    file.write(text)!=text.size() || !file.flush())
                    throw std::runtime_error(QT_TRANSLATE_NOOP("Relay","保存失败"));
            } else if (!id.isEmpty() && item.name.startsWith(id+"-") &&
                       QFileInfo(path).absolutePath()==notes && item.name.endsWith(".txt")) {
                item.name.remove(0,id.size()+1);
                item.note = noteExcerpt(source.peek(noteLimit));
            }
            copy = scratch();
            item.snapshot = QFileInfo(copy->path()).absoluteFilePath();
            std::ofstream out(copy->path(), std::ios::binary);
            QByteArray block(chunkSize, Qt::Uninitialized);
            FileProbe probe;
            riwo::crypto::sha256 hash;
            while (out && !closing) {
                if (cancelled && *cancelled) return;
                auto n = input.read(block.data(), block.size());
                if (n < 0) throw std::runtime_error(QT_TRANSLATE_NOOP("Relay","读取中断"));
                if (!n) break;
                probe.append(QByteArrayView(block.constData(),n));
                out.write(block.constData(), n);
                item.bytes += n;
                hash.append(block.constData(), size_t(n));
            }
            out.close();
            if (closing) return;
            if (!out) throw std::runtime_error(QT_TRANSLATE_NOOP("Relay","临时磁盘空间不足或无法写入"));
            probe.classify(item);
            item.sha = QString::fromStdString(hash.finalize().hex(false));
        } catch (const std::exception& ex) {
            error = QString::fromUtf8(ex.what());
        }
        riwo::post(io, [this, item, copy, error, key, id, cancelled, missing] {
            if (cancelled && *cancelled) return;
            if (cancelled) restoring.erase(id);
            preparingPaths.erase(key);
            --state.preparing;
            if (!error.isEmpty() || std::ranges::any_of(state.items,[&](const Item& existing) {
                return existing.path==item.path || existing.id==item.id;
            })) {
                if (!id.isEmpty()) state.localShares.removeIf([&](const LocalShare& file) { return file.id==id; });
                if (error.isEmpty() || (missing && cancelled)) update(state,{},false);
                else update(state, error + " · " + item.name, true);
                return;
            }
            storage.emplace(item.id, copy);
            if (id.isEmpty()) {
                state.localShares.prepend({item.id,item.path});
                state.items.prepend(item);
            } else {
                // Insert before the next already published local file.
                const auto& order = state.localShares;
                const auto current = std::ranges::find(order,id,&LocalShare::id);
                const auto next = std::find_if(std::next(current),order.end(),[&](const auto& file) {
                    return !restoring.contains(file.id);
                });
                const auto pos = next==order.end() ? state.items.end()
                    : std::ranges::find(state.items,next->id,&Item::id);
                state.items.insert(pos,item);
            }
            publish(QT_TRANSLATE_NOOP("Relay","已添加") " · " + item.name);
        });
    }

    void saveNote(const QString& id, const QString& sha, const QString& text, const QString& destination,
                  std::function<void(bool)> done)
    {
        const auto current = std::ranges::find(state.items,id,&Item::id);
        const bool exportFile = !destination.isEmpty();
        const QFileInfo target(destination);
        if (current==state.items.end() || current->note.isEmpty() || current->path.isEmpty() ||
            current->sha!=sha || saving.contains(id) || (!exportFile && text.trimmed().isEmpty()) ||
            (exportFile && (!target.isAbsolute() ||
                std::ranges::any_of(state.items,[&](const Item& entry) {
                    // Two missing paths can both have an empty canonical path.
                    return entry.path==destination ||
                           (!entry.path.isEmpty() && target.exists() && QFileInfo(entry.path)==target);
                })))) {
            done(false);
            return;
        }
        saving.insert(id);
        ++state.preparing;
        update(state,{},false);
        // Do not publish partially written edits, or change what a download in
        // progress reads. Save As copies the published bytes without decoding.
        riwo::post(disk,[this,item=*current,copy=storage.at(id),sha,text,destination,exportFile,done]() mutable {
            bool ok = false;
            try {
                QSaveFile output(exportFile ? destination : item.path);
                if (!output.open(QIODevice::WriteOnly)) throw std::runtime_error("open");
                if (exportFile) {
                    QFile source(item.snapshot);
                    if (!source.open(QIODevice::ReadOnly)) throw std::runtime_error("read");
                    while (!source.atEnd()) {
                        const auto bytes = source.read(chunkSize);
                        if (bytes.isEmpty() || output.write(bytes)!=bytes.size()) throw std::runtime_error("copy");
                    }
                    if (output.pos()!=item.bytes) throw std::runtime_error("size");
                } else {
                    const auto bytes = text.toUtf8();
                    copy = scratch();
                    item.snapshot = QFileInfo(copy->path()).absoluteFilePath();
                    QFile snapshot(item.snapshot);
                    if (!snapshot.open(QIODevice::WriteOnly) || snapshot.write(bytes)!=bytes.size() ||
                        !snapshot.flush() || output.write(bytes)!=bytes.size()) throw std::runtime_error("write");
                    item.bytes = bytes.size();
                    item.sha = QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
                    item.note = noteExcerpt(bytes);
                    item.textFile = true;
                }
                ok = output.commit();
            } catch (const std::exception&) {}
            riwo::post(io,[this,item,copy,sha,done,ok,exportFile] {
                saving.erase(item.id);
                --state.preparing;
                if (exportFile) {
                    update(state,{},false);
                    done(ok);
                    return;
                }
                auto row = std::ranges::find(state.items,item.id,&Item::id);
                const bool publishEdit = ok && row!=state.items.end() && row->sha==sha;
                if (publishEdit) {
                    *row = item;
                    storage[item.id] = copy;
                    publish(QT_TRANSLATE_NOOP("Relay","已保存") " · " + item.name);
                } else update(state,{},false);
                done(publishEdit);
            });
        });
    }

    void discard(const QString& id)
    {
        for (auto& [key,pending] : requests) if (pending->id==id) pending->timer.cancel();
        for (auto& [peer,ids] : serving) ids.erase(id);
        state.items.removeIf([&](const Item& item) { return item.id==id; });
        state.localShares.removeIf([&](const LocalShare& file) { return file.id==id; });
        owners.erase(id);
        storage.erase(id);
        if (auto active = transfers.find(id); active!=transfers.end()) {
            const auto pending = active->second;
            for (auto exchange : pending) exchange->cancel();
        }
    }

    void remove(const QString& id)
    {
        if (auto pending = restoring.find(id); pending!=restoring.end()) {
            *pending->second = true;
            restoring.erase(pending);
            const auto file = std::ranges::find(state.localShares,id,&LocalShare::id);
            preparingPaths.erase(pathKey(file->path));
            state.localShares.erase(file);
            --state.preparing;
            update(state,{},false);
            return;
        }
        auto it = std::ranges::find(state.items,id,&Item::id);
        if (it==state.items.end()) return;
        const auto name = it->name;
        discard(id);
        publish(QT_TRANSLATE_NOOP("Relay","已移除") " · " + name);
    }
};

Relay::Relay(Observer observer) : impl(std::make_unique<Impl>(std::move(observer))) {}
Relay::~Relay() = default;

void Relay::listen(QString address, std::chrono::seconds duration, bool uploads, quint16 preferredPort,
                   bool https, bool http2)
{
    listen(Bindings{address,address,{address}},duration,uploads,preferredPort,https,http2);
}

void Relay::listen(Bindings bindings, std::chrono::seconds duration, bool uploads, quint16 preferredPort,
                   bool https, bool http2, quint64 command)
{
    riwo::post(impl->io,[p=impl.get(),bindings,duration,uploads,preferredPort,https,http2,command] {
        p->state.shareCommand = command;
        p->start(bindings,duration,uploads,preferredPort,https,http2);
    });
}

void Relay::rebind(QString discoveryId, Bindings bindings, quint64 command)
{
    riwo::post(impl->io,[p=impl.get(),discoveryId,bindings,command] {
        // Automatic network scans do not acknowledge a user command.
        if (command) p->state.shareCommand = command;
        if (p->state.running() && p->state.discoveryId==discoveryId && Clock::now()<p->state.expires)
            p->rebind(bindings,command!=0);
        else if (command) p->update(p->state,{},false);
    });
}

void Relay::setMaxTransfers(int count)
{
    riwo::post(impl->io,[p=impl.get(),count] {
        if (count==p->maxTransfers || count<1 || count>maxTransferLimit()) return;
        p->maxTransfers = count;
        p->notify("refresh");
    });
}

void Relay::setLimits(std::shared_ptr<Bandwidth> incoming, std::shared_ptr<Bandwidth> outgoing)
{
    riwo::post(impl->io,[p=impl.get(),incoming,outgoing] {
        p->incoming = incoming;
        p->outgoing = outgoing;
    });
}

void Relay::setHost(QString id, QString name)
{
    riwo::post(impl->io, [p = impl.get(), id, name] {
        p->hostId = id;
        p->hostName = name;
    });
}

void Relay::setExternal(QJsonArray files)
{
    riwo::post(impl->io, [p = impl.get(), files] {
        if (p->external==files) return;
        p->external = files;
        p->notify("refresh");
    });
}

void Relay::stop(quint64 command)
{
    riwo::post(impl->io, [p = impl.get(),command] {
        p->state.shareCommand = command;
        p->close();
        p->update(p->state, QT_TRANSLATE_NOOP("Relay","分享已停止"), false);
    });
}

void Relay::setTheme(QJsonObject theme)
{
    riwo::post(impl->io, [p = impl.get(), theme] {
        if (p->theme==theme) return;
        p->theme = theme;
        // Browser clients refresh the palette. Desktop receivers keep their own theme.
        p->notify("theme");
    });
}

void Relay::allowUploads(bool enabled)
{
    riwo::post(impl->io, [p = impl.get(), enabled] {
        if (!p->state.running() || p->state.uploads==enabled) return;
        p->partials.clear();
        ++p->uploadGeneration;
        p->state.uploads = enabled;
        p->publish(enabled ? QT_TRANSLATE_NOOP("Relay","已允许对方上传文件") : QT_TRANSLATE_NOOP("Relay","已关闭接收"));
    });
}

void Relay::restore(QList<LocalShare> files)
{
    riwo::post(impl->io,[p=impl.get(),files] { p->restore(files); });
}

void Relay::share(QString path)
{
    riwo::post(impl->io, [p = impl.get(), path] { p->prepare(path); });
}

void Relay::note(QString text, QString title)
{
    riwo::post(impl->io, [p = impl.get(), text, title] { p->prepare({}, text.toUtf8(), title); });
}

void Relay::saveNote(QString id, QString sha, QString text, QString destination, std::function<void(bool)> done)
{
    riwo::post(impl->io,[p=impl.get(),id,sha,text,destination,done] {
        p->saveNote(id,sha,text,destination,done);
    });
}

void Relay::remove(QString id)
{
    riwo::post(impl->io, [p = impl.get(), id] {
        if (!p->owners.contains(id)) p->remove(id);
    });
}
} // namespace drop
