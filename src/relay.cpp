#include "relay.h"
#include "qr.h"
#include "tls.h"
#include <riwo/core/execution.h>
#include <riwo/core/percent_encoding.h>
#include <riwo/crypto.h>
#include <riwo/http/protocol/range.h>
#include <riwo/http/protocol/conditional.h>
#include <riwo/system/temporary.h>
#include <riwo/system/filesystem_watcher.h>
#include <riwo/websocket/server.h>
#include <QBuffer>
#include <QDateTime>
#include <QFileInfo>
#include <QHash>
#include <QImage>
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
#include <QStringEncoder>
#include <QFile>
#include <QSaveFile>
#include <QUrl>
#include <QtEndian>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <string_view>
#include <system_error>
#include <thread>
#include "fileidentity.h"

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

QString audioHeader(const QByteArray& bytes, const QString& name)
{
    const auto type = audioTypeForName(name);
    if (bytes.startsWith("RIFF") && bytes.mid(8,4)=="WAVE") return "audio/wav";
    if (bytes.startsWith("fLaC")) return "audio/flac";
    if (bytes.startsWith("OggS") && (bytes.contains("OpusHead") || bytes.contains("vorbis") ||
                                     type=="audio/ogg")) return "audio/ogg";
    if (bytes.mid(4,4)=="ftyp" && (type=="audio/mp4" || bytes.mid(8,3)=="M4A" ||
                                   bytes.mid(8,3)=="M4B")) return "audio/mp4";
    if (bytes.size()>=10 && bytes.startsWith("ID3") && uchar(bytes[3])>=2 && uchar(bytes[3])<=4)
        return type.isEmpty() ? "audio/mpeg" : type;
    if (bytes.size()>=4 && uchar(bytes[0])==0xff && (uchar(bytes[1])&0xe0)==0xe0) {
        if ((uchar(bytes[1])&0xf6)==0xf0) return "audio/aac";
        if ((uchar(bytes[1])&6)==2 && (uchar(bytes[1])&0x18)!=8 &&
            (uchar(bytes[2])&0xf0)!=0xf0 && (uchar(bytes[2])&12)!=12) return "audio/mpeg";
    }
    return {};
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
        item.pdfFile = !browserNote && item.note.isEmpty() && (prefix.startsWith("%PDF-") || prefix.startsWith("\n%PDF-"));
        if (item.pdfFile) return;
        if (!browserNote && item.note.isEmpty()) item.audioType = audioHeader(prefix,item.name);
        if (!item.audioType.isEmpty()) return;
        item.videoType = videoHeader(prefix,item.name);
        if (!item.videoType.isEmpty()) return;
        if (!decoder.isValid()) {
            decoder = QStringDecoder(QStringConverter::encodingForData(prefix).value_or(QStringConverter::Utf8),
                                     QStringConverter::Flag::Stateless);
            checkText(prefix);
        }
        if (browserNote && plain) item.note = noteExcerpt(prefix);
        item.textFile = plain;
    }
};

struct Stamp {
    qint64 bytes = -1;
    std::filesystem::file_time_type modified{};
    FileIdentity identity;
    bool operator==(const Stamp&) const = default;
};

Stamp stamp(const QString& path)
{
    const auto native = QFileInfo(path).filesystemFilePath();
    std::error_code ec;
    if (!std::filesystem::is_regular_file(native,ec)) return {};
    const auto size = std::filesystem::file_size(native,ec);
    if (ec) return {};
    const auto modified = std::filesystem::last_write_time(native,ec);
    if (ec) return {};
    return {qint64(size),modified,fileIdentity(path)};
}

QString diskDigest(const QString& path)
{
    if (!QFileInfo::exists(path)) return "missing";
    QFile input(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!input.open(QIODevice::ReadOnly) || !hash.addData(&input) || input.error()!=QFile::NoError)
        throw std::runtime_error("read");
    return QString::fromLatin1(hash.result().toHex());
}

QByteArray editedBytes(const Item& item, const FileEdit& edit)
{
    const auto& text = edit.text;
    auto original = edit.original;
    auto prefix = edit.prefix;
    if (prefix.isNull()) {
        QFile input(item.path);
        if (!input.open(QIODevice::ReadOnly)) throw std::runtime_error("open");
        const auto bytes = input.readAll();
        if (input.error()!=QFile::NoError) throw std::runtime_error("read");
        prefix = bytes.left(4);
        QStringDecoder decoder(QStringConverter::encodingForData(prefix).value_or(QStringConverter::Utf8),
                               QStringConverter::Flag::Stateless);
        original = decoder(bytes);
        if (decoder.hasError()) throw std::runtime_error("decode");
    }
    const auto encoding = QStringConverter::encodingForData(prefix).value_or(QStringConverter::Utf8);

    // TextArea normalizes newlines. Reuse the original line endings by line,
    // including mixed CRLF/LF files, and extend the last style for added lines.
    QString restored;
    restored.reserve(text.size()+1);
    if (encoding!=QStringConverter::Utf8 || prefix.startsWith("\xef\xbb\xbf"))
        restored += QChar::ByteOrderMark;
    qsizetype cursor = 0;
    QString ending = "\n";
    for (qsizetype i=0; i<text.size(); ++i) {
        auto ch = text[i];
        if (ch!='\r' && ch!='\n') {
            restored += ch;
            continue;
        }
        if (ch=='\r' && i+1<text.size() && text[i+1]=='\n') ++i;
        while (cursor<original.size() && original[cursor]!='\r' && original[cursor]!='\n') ++cursor;
        if (cursor<original.size()) {
            ending = original[cursor++];
            if (ending=="\r" && cursor<original.size() && original[cursor]=='\n') {
                ending += '\n';
                ++cursor;
            }
        }
        restored += ending;
    }
    QStringEncoder encoder(encoding,QStringConverter::Flag::Stateless);
    QByteArray result = encoder(restored);
    if (encoder.hasError()) throw std::runtime_error("encode");
    return result;
}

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
    static const QRegularExpression pattern(
        R"(\.(txt|log|json|jsonl|ndjson|jsonc|json5|xml|xsd|xsl|vue|svelte|ya?ml|toml|ini|conf|cfg|properties|env|)"
        R"(pyw?|rb|sh|bash|zsh|ps1|r|pl|cmake|sql|lua|[mc]?js|jsx|tsx?|css|scss|less|c|cc|cpp|cxx|h|hh|hpp|hxx|)"
        R"(cs|java|go|rs|php|swift|kts?|scala|dart|qml|gradle|proto)$)",QRegularExpression::CaseInsensitiveOption);
    return pattern.match(name).hasMatch() || !markupType(name).isEmpty();
}

QString markupType(const QString& name)
{
    const auto ext = QFileInfo(name).suffix().toLower();
    if (ext=="md" || ext=="markdown" || ext=="mdown" || ext=="mkd") return "markdown";
    if (ext=="html" || ext=="htm" || ext=="xhtml") return "html";
    if (ext=="svg") return "svg";
    if (ext=="csv" || ext=="tsv") return ext;
    return {};
}

QString audioTypeForName(const QString& name)
{
    static const QHash<QString,QString> types{
        {"mp3","audio/mpeg"},{"wav","audio/wav"},{"flac","audio/flac"},
        {"m4a","audio/mp4"},{"m4b","audio/mp4"},{"aac","audio/aac"},
        {"ogg","audio/ogg"},{"oga","audio/ogg"},{"opus","audio/ogg"}
    };
    return types.value(QFileInfo(name).suffix().toLower());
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
                        std::string type = "text/plain; charset=utf-8", bool lanFile = false)
{
    http::response_head head{status};
    head.headers.add("Content-Type", type);
    if (lanFile) head.headers.add("Access-Control-Allow-Origin","*");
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
    QJsonArray external, externalRemoved;
    int maxTransfers = defaultTransfers;
    struct WebShare {
        QString owner;
        Clock::time_point expires;
    };
    std::map<QString, WebShare> owners;
    std::map<QString, std::set<Exchange*>> transfers;
    struct Reader {
        QString ip, mode, client, node;
        quint16 port = 0;
        qint64 since = 0;
        QString key() const { return ip+"/"+client+"/"+node; }
    };
    std::map<Exchange*,Reader> reading;
    std::set<QString> versionRequired;
    riwo::work_canceller_t readerFlush;

    QJsonObject theme;
    // Only uploads from HTTP-only browsers need server-side temporary storage.
    std::map<QString, File> storage;
    struct Local {
        Stamp stamp;
        QByteArray blocks; // SHA-256 per 512 KiB, computed during the publication scan.
        bool stale = false, scanning = false;
        std::mutex gate; // Keep short text reads out of QSaveFile::commit on Windows.
    };
    using Source = std::shared_ptr<Local>;
    std::map<QString,Source> local;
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
    asio::thread_pool blockReads{2};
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
    using Watcher = riwo::system::filesystem_watcher;
    Watcher watcher = Watcher::open(io).value();
    std::map<QString,riwo::work_canceller_t> pendingChanges;
    std::thread thread;

    explicit Impl(Observer observer) : update(std::move(observer)), thread([this] { io.run(); })
    {
        riwo::post(io,[this] { watch(); });
    }

    ~Impl()
    {
        closing = true;
        disk.stop();
        disk.join();
        riwo::post(io, [this] {
            watcher.cancel();
            for (auto& [id,cancel] : pendingChanges) cancel();
            pendingChanges.clear();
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
        if (readerFlush) { readerFlush(); readerFlush = {}; }
        const auto active = transfers;
        for (const auto& [id,exchanges] : active)
            for (auto exchange : exchanges) exchange->cancel();
        reading.clear();
        activity.clear();
        state.readers.clear();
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
        QJsonArray list, removed = lan ? QJsonArray{} : externalRemoved;
        for (const auto& item : std::as_const(state.items)) {
            if (item.missing || item.review) {
                removed.append(QJsonObject{{"id",item.id},{"host",hostId},{"reason",item.missing ? "deleted" : "replaced"}});
                continue;
            }
            const bool mine = !viewer.isEmpty() && owners.contains(item.id) && owners.at(item.id).owner==viewer;
            // HTTP-only pages renew their shares when polling their own manifest.
            if (mine && !item.onDemand) owners.at(item.id).expires = Clock::now()+pollingGrace;
            list.append(QJsonObject{{"id",item.id},{"name",item.name},{"size",item.bytes},
                {"sha256",item.sha},{"note",item.note},{"imageNote",item.imageNote},{"textFile",item.textFile},{"imageFile",item.imageFile},
                {"videoType",item.videoType},{"audioType",item.audioType},{"pdfFile",item.pdfFile},
                {"web",item.source},{"mine",mine},{"host",hostId},{"versioned",true},{"onDemand",item.onDemand},
                {"source",item.source.isEmpty() ? hostName+" · "+ip : "网页 · "+item.source}});
        }
        // LAN manifests are deliberately one hop. Never re-advertise another host's files.
        if (!lan) for (const auto& file : std::as_const(external)) list.append(file);
        QJsonObject data{{"files",list},{"host",hostId},{"removed",removed}};
        if (state.expires!=Clock::time_point::max())
            data.insert("remainingMs",qint64(std::chrono::duration_cast<std::chrono::milliseconds>(
                state.expires-Clock::now()).count()));
        if (!lan && !viewer.isEmpty()) {
            QJsonObject active;
            for (auto i=state.readers.cbegin(); i!=state.readers.cend(); ++i)
                if (owners.contains(i.key()) && owners.at(i.key()).owner==viewer) active.insert(i.key(),i.value());
            data.insert("readers",active);
        }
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

    enum class Resource { File, View };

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
                listener->on_request<http::method::get>("/lan/{peer}/get/{id}/view",
                    [this](Exchange& e) { return download(e,true,Resource::View); });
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
            QFile structured(":/structured-preview.js");
            if (!client.open(QIODevice::ReadOnly) || !hash.open(QIODevice::ReadOnly) || !license.open(QIODevice::ReadOnly) ||
                !marked.open(QIODevice::ReadOnly) || !markedLicense.open(QIODevice::ReadOnly) ||
                !structured.open(QIODevice::ReadOnly))
                return respond(e,Status::internal_server_error,"页面加载失败");
            html.replace("/*browser-share*/",client.readAll());
            html.replace("/*structured-preview*/",structured.readAll());
            html.replace("/*sha256*/","// "+license.readAll().replace("\n","\n// ")+"\n"+hash.readAll());
            html.replace("/*marked*/","// "+markedLicense.readAll().replace("\n","\n// ")+"\n"+marked.readAll());
            html.replace("{{share-qr}}",qr);
            auto initial = QJsonDocument(theme).toJson(QJsonDocument::Compact);
            html.replace("/*initial-theme*/",initial.replace("<","\\u003c"));
            return respond(e, Status::ok, std::move(html), "text/html; charset=utf-8");
        });
        server->on_request<http::method::get>("/s/{key}/preview/{module}", [this](Exchange& e) {
            const auto module = parameter(e,"module");
            if (!valid(e) || (module!="pdf.min.mjs" && module!="pdf.worker.min.mjs" && module!="tiff.min.mjs"))
                return missing(e);
            QFile source(":/vendor/"+module);
            if (!source.open(QIODevice::ReadOnly)) return missing(e);
            return respond(e,Status::ok,source.readAll(),"text/javascript; charset=utf-8");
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
        server->on_request<http::method::get>("/s/{key}/get/{id}/view",
            [this](Exchange& e) { return download(e,false,Resource::View); });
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
        if (!item.textFile && !item.imageFile) {
            item.pdfFile = data["pdf"].toBool(item.name.endsWith(".pdf",Qt::CaseInsensitive));
            if (!item.pdfFile) {
                item.audioType = audioTypeForName(data.contains("audio") ? "file."+data["audio"].toString() : item.name);
                if (item.audioType.isEmpty()) item.videoType = videoTypeForName(item.name);
            }
        }
        const auto publisher = QCryptographicHash::hash(owner.toLatin1(),QCryptographicHash::Sha256).toHex();
        item.source = QString::fromStdString(e.remote_address())+" · "+QString::fromLatin1(publisher.left(6));
        auto previous = std::ranges::find(state.items,id,&Item::id);
        const auto replace = data["replace"].toString();
        if (previous!=state.items.end()) {
            if (!previous->onDemand || owners.at(id).owner!=owner ||
                (previous->sha!=item.sha && (!previous->textFile || !item.textFile ||
                    previous->note.isEmpty()!=item.note.isEmpty() || previous->sha!=replace))) {
                co_await respond(e,Status::conflict,"分享已更改");
                co_return;
            }
            if (*previous==item) {
                // A retry after a lost acknowledgement must not publish a second event.
                owners.at(id).expires = Clock::now()+reconnectGrace;
                co_await respond(e,Status::created,id.toLatin1());
                co_return;
            }
            if (previous->sha!=item.sha) invalidateReads(item.id);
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

    // An access node is only a grouping hint, never a publisher credential.
    // Older clients without this hint can only be distinguished by endpoint.
    static QString accessNode(Exchange& e, std::string_view value)
    {
        const auto id = clientId(value);
        return id.isEmpty() ? QString::number(e.remote_port()) : id;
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
            command = {{"type","offer"},{"sdp",sdp},{"preview",data["preview"].toBool()}};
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
        command.insert("ip",QString::fromStdString(e.remote_address()));
        command.insert("node",accessNode(e,data["node"].toString().toStdString()));
        auto result = co_await askBrowser(item,std::move(command),4);
        http::response_head head{result.isEmpty() ? Status::service_unavailable : Status::ok};
        if (lan) head.headers.add("Access-Control-Allow-Origin","*");
        head.headers.add("Cache-Control","no-store");
        head.headers.add("Content-Type","text/plain; charset=utf-8");
        co_await e.respond(std::move(head),riwo::buffer(result.constData(),result.size()),use_awaitable);
    }

    // Different tabs can share a socket, and a single node can open several.
    // Keep the port once per active request (including HTTP/2 streams).
    struct Activity {
        Reader reader;
        std::multiset<quint16> ports;
        Clock::time_point until;
    };
    QMap<QString,QMap<QString,Activity>> activity;

    void updateReaders()
    {
        if (readerFlush || closing) return;
        readerFlush = riwo::post(io,std::chrono::milliseconds(100),[this] {
            readerFlush = {};
            QMap<QString,QJsonArray> next;
            bool cooling = false;
            for (auto f=activity.begin(); f!=activity.end();) {
                auto& nodes = f.value();
                for (auto i=nodes.begin(); i!=nodes.end();) {
                    const auto& a = i.value();
                    if (a.ports.empty() && a.until<=Clock::now()) { i=nodes.erase(i); continue; }
                    cooling |= a.ports.empty();
                    QJsonArray ports;
                    for (auto port : a.ports)
                        if (ports.isEmpty() || ports.last().toInt()!=port) ports.append(port);
                    if (ports.isEmpty()) ports.append(a.reader.port);
                    next[f.key()].append(QJsonObject{{"ip",a.reader.ip},{"ports",ports},{"node",a.reader.node},
                        {"mode",a.reader.mode},{"client",a.reader.client},{"since",a.reader.since},
                        {"connections",int(a.ports.size())}});
                    ++i;
                }
                if (nodes.isEmpty()) f=activity.erase(f);
                else ++f;
            }
            if (next!=state.readers) {
                auto previous = std::exchange(state.readers,next);
                update(state,{},false);
                // Send private changes only to the tab(s) owning this web share.
                for (const auto& [id,share] : owners) {
                    if (previous.value(id)==next.value(id)) continue;
                    const auto bytes = QJsonDocument(QJsonObject{{"type","readers"},{"id",id},
                        {"rows",next.value(id)}}).toJson(QJsonDocument::Compact);
                    for (const auto& [peer,owner] : peers) {
                        if (owner==share.owner)
                            peer->write_text(std::string_view(bytes.constData(),bytes.size()),
                                [peer,bytes](riwo::error_code,size_t) {});
                    }
                }
            }
            if (cooling) updateReaders();
        });
    }

    void beginRead(Exchange& e, const QString& id, bool lan, const QString& mode)
    {
        const auto parameter = e.query_parameter("node");
        const auto node = accessNode(e,parameter ? std::string_view(parameter->to_string()) : std::string_view{});
        const bool app = e.query_parameter("app").has_value() ||
                         (!parameter && lan && !e.request().header("Origin"));
        Reader reader{QString::fromStdString(e.remote_address()),mode,app ? "app" : "web",node,e.remote_port()};
        auto& a = activity[id][reader.key()];
        reader.since = a.reader.since ? a.reader.since : QDateTime::currentMSecsSinceEpoch();
        a.reader = reader;
        a.ports.insert(reader.port);
        reading[&e] = reader;
        updateReaders();
    }

    void endRead(Exchange& e,const QString& id)
    {
        auto it = reading.find(&e);
        if (it==reading.end()) return;
        const auto key = it->second.key();
        auto& a = activity[id][key];
        a.ports.erase(a.ports.find(it->second.port));
        reading.erase(it);
        if (a.ports.empty()) a.until = Clock::now()+std::chrono::milliseconds(1400);
        else {
            for (auto other : transfers.at(id))
                if (auto r=reading.find(other); r!=reading.end() && r->second.key()==key) {
                    a.reader = r->second;
                    break;
                }
        }
        updateReaders();
    }

    void invalidateReads(const QString& id)
    {
        versionRequired.insert(id);
        for (auto& [key,pending] : requests) if (pending->id==id) pending->timer.cancel();
        if (auto active = transfers.find(id); active!=transfers.end()) {
            const auto pending = active->second;
            for (auto exchange : pending) {
                reading.erase(exchange);
                exchange->cancel();
            }
        }
        activity.remove(id);
        updateReaders();
    }

    // Validate the exact bytes before releasing them to the socket. Metadata
    // alone cannot detect a same-size write with a restored timestamp.
    static awaitable<QByteArray> readLocalBlock(Item item, Source source, qint64 start, int length)
    {
        std::lock_guard lock(source->gate);
        const auto offset = start%webBlock;
        if (stamp(item.path)!=source->stamp) co_return QByteArray{};
        QFile file(item.path);
        if (!file.open(QIODevice::ReadOnly) || !file.seek(start-offset)) co_return QByteArray{};
        const auto bytes = file.read(webBlock);
        if (bytes.size()!=std::min<qint64>(webBlock,item.bytes-start+offset) ||
            QCryptographicHash::hash(bytes,QCryptographicHash::Sha256)!=source->blocks.mid(start/webBlock*32,32))
            co_return QByteArray{};
        co_return bytes.mid(offset,length);
    }

    awaitable<void> streamBlocks(Exchange& e,const Item& item,http::response_head head,Source direct,bool lan,const QString& mode)
    {
        const auto size = uint64_t(item.bytes);
        http::resolved_byte_range range{0,size};
        const auto etag = "\""+item.sha.toStdString()+"\"";
        head.headers.add("ETag",etag);
        const auto condition = http::evaluate_preconditions(e.request().method,e.request().headers,head.headers);
        if (condition!=http::precondition_result::proceed) {
            head.status = condition==http::precondition_result::not_modified ?
                Status::not_modified : Status::precondition_failed;
            co_await e.respond(std::move(head),http::body_spec::empty(),use_awaitable);
            co_return;
        }
        head.headers.add("Accept-Ranges","bytes");
        const auto ifRange = e.request().header("If-Range");
        if (auto header = e.request().header("Range"); header && (!ifRange || *ifRange==etag)) {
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
        beginRead(e,item.id,lan,mode);
        asio::steady_timer pace(io);
        bool started = false;
        // A 512 KiB web block exceeds the default 256 KiB HTTP/2 stream
        // buffer. Each individual write must fit, even without a speed limit.
        const auto writeLimit = e.selected_protocol()==http::protocol::v2 ?
            int(std::min<size_t>(webBlock,config.v2.outbound_stream_buffer)) : webBlock;
        while (range.length) {
            const auto length = int(std::min<uint64_t>(range.length,direct ? webBlock-range.offset%webBlock : webBlock));
            QByteArray block;
            if (direct) block = co_await asio::co_spawn(blockReads,
                readLocalBlock(item,direct,qint64(range.offset),length),use_awaitable);
            else {
                QJsonObject request{{"type","read"},{"start",qint64(range.offset)},{"length",length}};
                block = co_await askBrowser(item,std::move(request),10);
            }
            if (!reading.contains(&e)) co_return;
            if (block.size()!=length) {
                if (direct && local.contains(item.id) && local.at(item.id)==direct) {
                    direct->stale = true;
                    riwo::post(io,[this,id=item.id,direct] {
                        if (local.contains(id) && local.at(id)==direct) {
                            invalidateReads(id);
                            checkSource(id);
                        }
                    });
                }
                if (started) e.cancel();
                else if (direct) co_await respond(e,Status::conflict,"源文件正在更新","text/plain; charset=utf-8",lan);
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
                if (!reading.contains(&e) || (direct ? direct->stale || !local.contains(item.id) ||
                    local.at(item.id)!=direct : !owners.contains(item.id))) { e.cancel(); co_return; }
                auto [error,written] = co_await e.response_body().write(
                    riwo::buffer(block.constData()+pos,budget.bytes),asio::as_tuple(use_awaitable));
                if (error || !written) { e.cancel(); co_return; }
                pos += int(written);
            }
            range.offset += length;
            range.length -= length;
        }
        co_await e.response_body().finish({},use_awaitable);
        if (direct && mode=="download") {
            const auto message = e.request().header("Range") ? QT_TRANSLATE_NOOP("Relay","已发送片段") :
                QT_TRANSLATE_NOOP("Relay","已发送");
            update(state,QString::fromUtf8(message)+" · "+item.name,false);
        }
    }

    // A preview can outlive every byte range, including when the browser serves
    // the file directly. The viewer cancels this stream when its sheet closes.
    awaitable<void> holdPreview(Exchange& e, bool lan)
    {
        http::response_head head{Status::ok};
        head.headers.add("Cache-Control","no-store");
        head.headers.add("Content-Type","application/octet-stream");
        if (lan) head.headers.add("Access-Control-Allow-Origin","*");
        co_await e.respond(std::move(head),http::body_spec::streaming(),use_awaitable);
        asio::steady_timer pulse(io);
        while (reading.contains(&e)) {
            // Periodic writes detect an abandoned HTTP/1 connection even when
            // the viewer hasn't requested another page.
            auto [error,written] = co_await e.response_body().write(
                riwo::buffer("\n",1),asio::as_tuple(use_awaitable));
            if (error || !written) co_return;
            pulse.expires_after(std::chrono::seconds(1));
            co_await pulse.async_wait(use_awaitable);
        }
    }

    awaitable<void> download(Exchange& e, bool lan = false, Resource resource = Resource::File)
    {
        QString id = parameter(e, "id");
        auto it = std::ranges::find(state.items, id, &Item::id);
        if (!(lan ? validPeer(e) : valid(e)) || it == state.items.end()) {
            co_await respond(e,Status::not_found,"分享已失效","text/plain; charset=utf-8",lan);
            co_return;
        }
        const Item item = *it;
        const bool viewing = resource==Resource::View;
        const auto direct = item.path.isEmpty() ? Source{} : local.at(id);
        const auto version = e.query_parameter("v");
        if (item.missing || item.review) {
            if (version) co_await respond(e,Status::gone,"源文件已删除或替换","text/plain; charset=utf-8",lan);
            else co_await missing(e);
            co_return;
        }
        if (version ? *version!=item.sha.toStdString() : viewing || versionRequired.contains(id)) {
            co_await respond(e,Status::precondition_failed,"文件已更新，请刷新后重试","text/plain; charset=utf-8",lan);
            co_return;
        }
        if (direct && (direct->stale || stamp(item.path)!=direct->stamp)) {
            if (!direct->stale) checkSource(id);
            co_await respond(e,Status::conflict,"源文件正在更新","text/plain; charset=utf-8",lan);
            co_return;
        }
        transfers[id].insert(&e);
        auto detach = qScopeGuard([&] {
            endRead(e,id);
            auto& active = transfers.at(id);
            active.erase(&e);
            if (active.empty()) transfers.erase(id);
        });
        const auto media = item.playbackType();
        const bool playing = !media.isEmpty() && (viewing || e.query_parameter("play"));
        const QString mode = playing ? "play" : (viewing || e.query_parameter("preview")) ? "preview" : "download";
        if (viewing) {
            beginRead(e,id,lan,mode);
            co_await holdPreview(e,lan);
            co_return;
        }
        http::file_response_options options;
        options.cache_control = "no-store";
        options.content_type = playing ? media.toStdString() : "application/octet-stream";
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
        const bool blocks = item.onDemand || direct;
        if (blocks) {
            head.headers.add("Content-Type",*options.content_type);
            head.headers.add("Content-Disposition",*options.content_disposition);
            head.headers.add("Cache-Control","no-store");
        } else {
            file = storage.at(id);
            try {
                source.emplace(file->path(),
                               e.request(),std::move(options));
            } catch (const std::exception&) {}
            if (!source) {
                co_await missing(e);
                co_return;
            }
            head = source->response();
        }
        head.headers.add("X-Content-Type-Options", "nosniff");
        head.headers.add("X-File-SHA256", item.sha.toStdString());
        // Other Riwo servers supply the UI. Only these read-only file URLs are cross-origin.
        if (lan) {
            head.headers.add("Access-Control-Allow-Origin","*");
            head.headers.add("Access-Control-Expose-Headers","Content-Range, X-File-SHA256");
        }
        if (blocks) {
            co_await streamBlocks(e,item,std::move(head),direct,lan,mode);
            co_return;
        }
        if (!source->has_body()) {
            co_await e.respond(std::move(head), http::body_spec::empty(), use_awaitable);
            co_return;
        }
        beginRead(e,id,lan,mode);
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
            if (!item.textFile || previous==state.items.end() || !previous->textFile ||
                previous->note.isEmpty()!=item.note.isEmpty() || !owners.contains(item.id) ||
                owners.at(item.id).owner!=owner) {
                co_await respond(e,Status::conflict,"分享已更改或已取消");
                co_return;
            }
            if (*previous==item) {
                co_await respond(e,Status::created,item.id.toLatin1());
                co_return;
            }
            if (previous->sha.toStdString()!=*replace) {
                co_await respond(e,Status::conflict,"分享已更改或已取消");
                co_return;
            }
            if (previous->sha!=item.sha) invalidateReads(item.id);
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
        // Reserve the path before queuing a disk scan. Notes without a path are new items.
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
                local.contains(file.id) || storage.contains(file.id) || !reserveShare(file.path)) continue;
            auto cancelled = std::make_shared<std::atomic_bool>(false);
            restoring.emplace(file.id,cancelled);
            state.localShares.append(file);
            jobs.append({file,cancelled});
        }
        update(state,{},false);
        // Stat and hash on the disk worker. Small files need not wait for a
        // large video, and the UI and manifest keep the original ordering.
        riwo::post(disk,[this,jobs=std::move(jobs)]() mutable {
            for (auto& job : jobs) {
                if (closing) return;
                if (!*job.cancelled) job.bytes = QFileInfo(job.file.path).size();
            }
            std::ranges::stable_sort(jobs,{},&Job::bytes);
            for (const auto& job : std::as_const(jobs)) {
                if (closing) return;
                prepareFile(job.file.path,{},job.file.id,job.cancelled);
            }
        });
    }

    struct Note {
        QString title;
        QByteArray text;
        QImage image;
    };

    void prepare(QString path, Note note = {})
    {
        if (!reserveShare(path)) return;
        update(state,{},false);
        riwo::post(disk,[this,path,note] { prepareFile(path,note); });
    }

    // Hash and identify the source without making a second copy.
    void scan(Item& item, Stamp& observed, QByteArray& blocks, bool note, const std::shared_ptr<std::atomic_bool>& cancelled = {})
    {
        observed = stamp(item.path);
        QFile input(item.path);
        if (observed.bytes<0 || !input.open(QIODevice::ReadOnly))
            throw std::runtime_error(QT_TRANSLATE_NOOP("Relay","无法读取文件"));
        QByteArray block(webBlock,Qt::Uninitialized);
        FileProbe probe;
        riwo::crypto::sha256 hash;
        while (!closing && !(cancelled && *cancelled)) {
            const auto n = input.read(block.data(),block.size());
            if (n<0) throw std::runtime_error(QT_TRANSLATE_NOOP("Relay","读取中断"));
            if (!n) break;
            if (n!=std::min<qint64>(webBlock,observed.bytes-item.bytes))
                throw std::runtime_error("source changed");
            blocks += QCryptographicHash::hash(QByteArrayView(block.constData(),n),QCryptographicHash::Sha256);
            probe.append(QByteArrayView(block.constData(),n));
            hash.append(block.constData(),size_t(n));
            item.bytes += n;
        }
        if (closing || (cancelled && *cancelled)) return;
        if (item.bytes!=observed.bytes || stamp(item.path)!=observed)
            throw std::runtime_error(QT_TRANSLATE_NOOP("Relay","源文件已更改"));
        probe.classify(item,note);
        item.sha = QString::fromStdString(hash.finalize().hex(false));
    }

    static std::filesystem::path watchPath(const QString& path)
    {
        return QFileInfo(path).filesystemFilePath().lexically_normal();
    }

    void watch()
    {
        if (closing) return;
        watcher.wait([this](riwo::error_code error, Watcher::changes_t changes) {
            if (closing) return;
            if (error) {
                riwo::post(io,std::chrono::seconds(1),[this] { watch(); });
                return;
            }
            for (const auto& item : std::as_const(state.items)) {
                if (item.path.isEmpty()) continue;
                const auto path = watchPath(item.path);
                if (std::ranges::any_of(changes,[&](const auto& c) {
                    return path==c.path || path==c.old_path;
                })) checkSource(item.id);
            }
            watch();
        });
    }

    void checkSource(const QString& id, int attempt = 0)
    {
        if (closing || !local.contains(id)) return;
        const auto row = std::ranges::find(state.items,id,&Item::id);
        if (row==state.items.end()) return;
        const auto& original = local.at(id);
        if (!original->stale && stamp(row->path)==original->stamp) return;
        if (!original->stale) {
            original->stale = true;
            invalidateReads(id);
        }
        auto& pending = pendingChanges[id];
        if (pending) pending();
        pending = riwo::post(io,std::chrono::milliseconds(!attempt ? 350 : attempt<5 ? 1500 : 10000),[this,id,attempt] {
            pendingChanges.erase(id);
            const auto row = std::ranges::find(state.items,id,&Item::id);
            if (closing || row==state.items.end() || !local.contains(id)) return;
            if (saving.contains(id)) return checkSource(id);
            const auto source = local.at(id);
            const auto now = stamp(row->path);
            if (source->scanning || (!source->stale && now==source->stamp)) return;
            source->scanning = true;
            riwo::post(disk,[this,old=*row,source,now,attempt] {
                Item next{old.id,old.name,{},0,old.path};
                Stamp observed = now;
                QByteArray blocks;
                bool failed = false;
                try {
                    if (now.bytes<0) {
                        next = old;
                        next.missing = true;
                    } else {
                        scan(next,observed,blocks,!old.note.isEmpty());
                        next.imageNote = old.imageNote && next.imageFile;
                    }
                } catch (const std::exception&) { failed = true; }
                riwo::post(io,[this,id=old.id,next,source,observed,blocks,failed,attempt]() mutable {
                    if (closing || !local.contains(id) || local.at(id)!=source) return;
                    source->scanning = false;
                    if (saving.contains(id)) return checkSource(id);
                    if (failed || stamp(next.path)!=observed) {
                        checkSource(id,std::min(attempt+1,5));
                        return;
                    }
                    auto row = std::ranges::find(state.items,id,&Item::id);
                    if (row==state.items.end()) return;
                    local[id] = std::make_shared<Local>();
                    local[id]->stamp = observed;
                    local[id]->blocks = blocks;
                    auto file = std::ranges::find(state.localShares,id,&LocalShare::id);
                    if (next.missing) next.review = false;
                    else {
                        next.review = file->approvedSha!=next.sha && (row->missing || row->review ||
                            !source->stamp.identity.sameFile(observed.identity));
                        if (!next.review) file->approvedSha = next.sha;
                    }
                    if (*row==next) return;
                    *row = next;
                    publish({});
                });
            });
        });
    }

    void prepareFile(const QString& path, const Note& note,
                     const QString& id = {}, const std::shared_ptr<std::atomic_bool>& cancelled = {})
    {
        if (closing || (cancelled && *cancelled)) return;
        const auto key = path.isEmpty() ? QString{} : pathKey(path);
        Stamp observed;
        QByteArray blocks;
        Item item;
        QString error;
        bool missing = false;
        try {
            item.name = path.isEmpty() ? safeName(note.title) + QDateTime::currentDateTime().toString("-hhmmss") +
                                         (note.image.isNull() ? ".txt" : ".png")
                                       : QFileInfo(path).fileName();
            missing = !path.isEmpty() && !QFileInfo(path).isFile();
            item.id = id.isEmpty() ? newId() : id;
            item.path = path;
            const auto notes = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)+"/notes";
            if (path.isEmpty()) {
                item.path = QDir(notes).filePath(item.id+"-"+item.name);
                QFile file(item.path);
                if (!QDir().mkpath(notes) || !file.open(QIODevice::NewOnly|QIODevice::WriteOnly))
                    throw std::runtime_error(QT_TRANSLATE_NOOP("Relay","保存失败"));
                const bool written = note.image.isNull() ? file.write(note.text)==note.text.size()
                                                         : note.image.save(&file,"PNG");
                if (!written || !file.flush()) {
                    file.remove();
                    throw std::runtime_error(QT_TRANSLATE_NOOP("Relay","保存失败"));
                }
            }
            const bool restoredNote = !id.isEmpty() && item.name.startsWith(id+"-") &&
                QFileInfo(path).absolutePath()==notes && (item.name.endsWith(".txt") || item.name.endsWith(".png"));
            if (restoredNote) item.name.remove(0,id.size()+1);
            const bool managed = path.isEmpty() || restoredNote;
            scan(item,observed,blocks,managed && item.name.endsWith(".txt"),cancelled);
            item.imageNote = managed && item.imageFile && item.name.endsWith(".png");
            if (closing || (cancelled && *cancelled)) return;
        } catch (const std::exception& ex) {
            error = QString::fromUtf8(ex.what());
        }
        riwo::post(io, [this, item, observed, blocks, error, key, id, cancelled, missing]() mutable {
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
            local[item.id] = std::make_shared<Local>();
            local[item.id]->stamp = observed;
            local[item.id]->blocks = blocks;
            if (!id.isEmpty()) {
                auto file = std::ranges::find(state.localShares,id,&LocalShare::id);
                if (file==state.localShares.end()) return;
                item.review = !file->approvedSha.isEmpty() && file->approvedSha!=item.sha;
                if (!item.review) file->approvedSha = item.sha;
            }
            (void)watcher.add_file(watchPath(item.path));
            if (stamp(item.path)!=observed) checkSource(item.id);
            if (id.isEmpty()) {
                state.localShares.prepend({item.id,item.path,item.sha});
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

    void saveEdit(const FileEdit& edit, std::function<void(EditResult)> done)
    {
        const auto current = std::ranges::find(state.items,edit.id,&Item::id);
        const bool exporting = !edit.destination.isEmpty();
        const QFileInfo target(edit.destination);
        const bool imageEdit = !edit.image.isNull();
        if (current==state.items.end() || current->path.isEmpty() ||
            (imageEdit && (!current->imageNote || edit.copyNote)) ||
            (!imageEdit && !edit.copyNote && !current->textFile && edit.prefix.isNull()) ||
            saving.contains(edit.id) ||
            (edit.copyNote && ((current->note.isEmpty() && !current->imageNote) || !exporting ||
                               current->missing || current->review || current->sha!=edit.sha)) ||
            (!current->note.isEmpty() && !edit.reload && !edit.copyNote && edit.text.trimmed().isEmpty()) ||
            (exporting && (edit.reload || !target.isAbsolute() ||
                std::ranges::any_of(state.items,[&](const Item& entry) {
                    return pathKey(entry.path)==pathKey(edit.destination) ||
                           (!entry.path.isEmpty() && target.exists() && QFileInfo(entry.path)==target);
                })))) {
            done({});
            return;
        }
        // Explicit reload/force-save confirms the exact replacement digest in
        // the editor. An ordinary save cannot publish a replacement by accident.
        if (!exporting && current->review && edit.expected!=current->sha) {
            done({"conflict",current->sha});
            return;
        }
        if (!exporting && edit.expected.isEmpty() && (current->missing || current->sha!=edit.sha)) {
            done({"conflict",current->missing ? QStringLiteral("missing") : current->sha});
            return;
        }
        saving.insert(edit.id);
        ++state.preparing;
        update(state,{},false);
        riwo::post(disk,[this,item=*current,source=local.at(edit.id),edit,exporting,imageEdit,done]() mutable {
            const auto old = item;
            Stamp observed;
            QByteArray blocks;
            auto write = [&]() -> EditResult {
                if (edit.copyNote) {
                    QFile source(item.path);
                    QSaveFile output(edit.destination);
                    QCryptographicHash hash(QCryptographicHash::Sha256);
                    if (!source.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly)) return {};
                    while (!source.atEnd()) {
                        const auto bytes = source.read(chunkSize);
                        if (bytes.isEmpty() || output.write(bytes)!=bytes.size()) return {};
                        hash.addData(bytes);
                    }
                    if (output.pos()!=item.bytes || hash.result().toHex()!=item.sha.toLatin1() || !output.commit()) return {};
                    return {"exported"};
                }
                const auto expected = edit.expected.isEmpty() ? edit.sha : edit.expected;
                QByteArray bytes;
                const auto before = stamp(old.path);
                if (edit.reload) {
                    QFile source(item.path);
                    if (!source.open(QIODevice::ReadOnly)) return {};
                    bytes = source.readAll();
                    if (source.error()!=QFile::NoError) return {};
                    if (imageEdit) {
                        if (QImage::fromData(bytes,"PNG").isNull()) return {};
                    } else {
                        QStringDecoder decoder(QStringConverter::encodingForData(bytes).value_or(QStringConverter::Utf8),
                                               QStringConverter::Flag::Stateless);
                        const QString decoded = decoder(bytes);
                        if (decoder.hasError() || decoded.contains(QChar::Null)) return {};
                    }
                } else if (imageEdit) {
                    QBuffer output(&bytes);
                    if (!output.open(QIODevice::WriteOnly) || !edit.image.save(&output,"PNG")) return {};
                } else {
                    bytes = editedBytes(item,edit);
                }
                QSaveFile output(exporting ? edit.destination : item.path);
                if (!edit.reload && (!output.open(QIODevice::WriteOnly) || output.write(bytes)!=bytes.size())) return {};
                if (exporting) return output.commit() ? EditResult{"exported"} : EditResult{};

                item = Item{old.id,old.name,{},bytes.size(),old.path};
                item.textFile = !imageEdit;
                item.imageNote = item.imageFile = imageEdit;
                item.sha = QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());
                for (qsizetype pos=0;pos<bytes.size();pos+=webBlock)
                    blocks += QCryptographicHash::hash(QByteArrayView(bytes).sliced(pos,std::min<qsizetype>(webBlock,bytes.size()-pos)),QCryptographicHash::Sha256);
                if (!old.note.isEmpty()) item.note = noteExcerpt(bytes);
                // A force-save only confirms the disk contents shown in the dialog.
                // A second external edit must prompt again before replacing the file.
                const auto actual = edit.reload ? item.sha : diskDigest(old.path);
                if (actual!=expected) return {"conflict",actual};
                std::lock_guard lock(source->gate);
                if (stamp(old.path)!=before) return {"conflict",actual};
                if (!edit.reload && !output.commit()) return {};
                observed = stamp(old.path);
                return {edit.reload ? "reloaded" : "saved",item.sha};
            };
            EditResult result;
            try { result = write(); } catch (const std::exception&) {}
            riwo::post(io,[this,item,source,observed,blocks,done,result]() mutable {
                saving.erase(item.id);
                --state.preparing;
                if (result.status=="saved" || result.status=="reloaded") {
                    auto row = std::ranges::find(state.items,item.id,&Item::id);
                    if (row!=state.items.end() && local.at(item.id)==source) {
                        if (row->sha!=item.sha) invalidateReads(item.id);
                        *row = item;
                        std::ranges::find(state.localShares,item.id,&LocalShare::id)->approvedSha = item.sha;
                        local[item.id] = std::make_shared<Local>();
                        local[item.id]->stamp = observed;
                        local[item.id]->blocks = blocks;
                        if (stamp(item.path)!=observed) checkSource(item.id);
                        publish(QT_TRANSLATE_NOOP("Relay","已保存") " · " + item.name);
                        done(result);
                        return;
                    }
                    result = {};
                }
                update(state,{},false);
                done(result);
            });
        });
    }

    void discard(const QString& id)
    {
        invalidateReads(id);
        versionRequired.erase(id);
        for (auto& [peer,ids] : serving) ids.erase(id);
        if (local.erase(id)) {
            const auto row = std::ranges::find(state.items,id,&Item::id);
            if (row!=state.items.end()) (void)watcher.remove(watchPath(row->path));
            if (auto it=pendingChanges.find(id); it!=pendingChanges.end()) {
                it->second();
                pendingChanges.erase(it);
            }
        }
        state.items.removeIf([&](const Item& item) { return item.id==id; });
        state.localShares.removeIf([&](const LocalShare& file) { return file.id==id; });
        owners.erase(id);
        storage.erase(id);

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

void Relay::setExternal(QJsonArray files,QJsonArray removed)
{
    riwo::post(impl->io, [p = impl.get(), files, removed] {
        if (p->external==files && p->externalRemoved==removed) return;
        p->externalRemoved = removed;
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
    riwo::post(impl->io, [p = impl.get(), text, title] { p->prepare({}, {title,text.toUtf8(),{}}); });
}

void Relay::imageNote(QImage image, QString title)
{
    if (image.isNull()) return;
    riwo::post(impl->io, [p = impl.get(), image, title] { p->prepare({}, {title,{},image}); });
}

void Relay::saveNote(QString id, QString sha, QString text, QString destination, std::function<void(bool)> done)
{
    saveEdit({id,sha,text,destination,{},false,!destination.isEmpty()},[done](const EditResult& result) {
        done(result.status=="saved" || result.status=="exported");
    });
}

void Relay::saveEdit(FileEdit edit, std::function<void(EditResult)> done)
{
    riwo::post(impl->io,[p=impl.get(),edit,done] {
        p->saveEdit(edit,done);
    });
}

void Relay::approve(QString id,QString sha)
{
    riwo::post(impl->io,[p=impl.get(),id,sha] {
        auto row = std::ranges::find(p->state.items,id,&Item::id);
        if (row==p->state.items.end() || !row->review || row->sha!=sha || !p->local.contains(id)) return;
        const auto& source = p->local.at(id);
        if (source->stale || stamp(row->path)!=source->stamp) return p->checkSource(id);
        std::ranges::find(p->state.localShares,id,&LocalShare::id)->approvedSha = sha;
        row->review = false;
        p->publish({});
    });
}

void Relay::remove(QString id)
{
    riwo::post(impl->io, [p = impl.get(), id] {
        if (!p->owners.contains(id)) p->remove(id);
    });
}
} // namespace drop
