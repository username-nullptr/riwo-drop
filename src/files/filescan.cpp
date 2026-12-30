#include "filescan.h"
#include <riwo/crypto/sha256.h>
#include <QCryptographicHash>
#include <QtEndian>
#include <algorithm>
#include <stdexcept>
#include <string_view>

namespace drop {
namespace {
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

} // namespace

void FileProbe::checkText(QByteArrayView bytes)
{
    const QString text = decoder(bytes);
    plain = !decoder.hasError() && std::ranges::none_of(text,[](QChar c) {
        return c.category()==QChar::Other_Control && !c.isSpace();
    });
}

void FileProbe::append(QByteArrayView bytes)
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

void FileProbe::classify(Item& item, bool browserNote)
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

// Hash and identify the source without making a second copy.
void scanFile(const std::atomic_bool& closing, Item& item, Stamp& observed, QByteArray& blocks, bool note, const std::shared_ptr<std::atomic_bool>& cancelled)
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

} // namespace drop
