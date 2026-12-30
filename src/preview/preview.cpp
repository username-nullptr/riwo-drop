#include "preview.h"
#include "app/controller.h"
#include "previewrender.h"
#include <QClipboard>
#include <QGuiApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QTemporaryFile>
#include <QBuffer>
#include <QFileInfo>
#include <QImageReader>
#include <QElapsedTimer>
#include "network/httpclient.h"
#include <optional>
#include <QStringConverter>
#include <QThread>
#include <algorithm>

namespace drop {
namespace {
constexpr qsizetype pageSize = 64*1024;

// The lifetime of this connection follows the sheet, independently of the
// worker fetching the file or prefetching the next text section.
void keepPreviewOpen(HttpClient* manager, const QUrl& url, const QByteArray& fingerprint, int delay = 1000)
{
    auto reply = manager->get({url},fingerprint);
    QObject::connect(reply,&HttpReply::readyRead,reply,[reply] { reply->readAll(); });
    QObject::connect(reply,&HttpReply::finished,manager,[manager,reply,url,fingerprint,delay] {
        reply->deleteLater();
        const int status = reply->status;
        // Older peers and revoked or superseded files have no active view.
        if (status && status!=200 && status!=409 && status<500) return;
        const int wait = status==200 ? 1000 : delay;
        QTimer::singleShot(wait,manager,[manager,url,fingerprint,wait] {
            keepPreviewOpen(manager,url,fingerprint,std::min(30000,wait*2));
        });
    });
}

// A TextArea stays plain text. Formatting its document never changes its
// source, selection or undo stack. Use the receiver's lexer on changed lines.
class CodeHighlighter final : public QSyntaxHighlighter {
    const QString type;
    const QJSValue lexer;
    const bool dark;
public:
    CodeHighlighter(QTextDocument* doc, QString type, QJSValue lexer, bool dark)
        : QSyntaxHighlighter(doc), type(std::move(type)), lexer(std::move(lexer)), dark(dark) {}
    void highlightBlock(const QString& line) override {
        static const QColor colors[][5] = {
            {"#1d4ed8","#116343","#a53c0a","#667085","#8534a6"},
            {"#93c5fd","#86efac","#fdba74","#a0aec0","#d8b4fe"}
        };
        const auto tokens = lexer.call({line,type,previousBlockState()});
        const auto count = tokens.property("length").toUInt();
        if (!count) return;
        setCurrentBlockState(tokens.property(0).toInt());
        // A minified line can generate thousands of QTextLayout ranges. Qt
        // reshapes them on the GUI thread even when hiding the source tab.
        // Limit only the decoration, preserving both the text and lexer state.
        constexpr uint maxSpansPerBlock = 256;
        for (uint i=1; i+2<count && i<1+3*maxSpansPerBlock; i+=3) {
            const uint index = tokens.property(i+2).toUInt();
            if (index<5) setFormat(tokens.property(i).toInt(),tokens.property(i+1).toInt(),colors[dark][index]);
        }
    }
};

// Qt Quick virtualizes the visible cells. Keep the shared parser's object
// alive so a cell scrolled out of view can restore its current draft.
class CellModel final : public QAbstractTableModel {
    QJSValue rows;
    int height = 0, width = 0;
public:
    using QAbstractTableModel::QAbstractTableModel;
    void reset(const QJSValue& grid) {
        beginResetModel();
        rows = grid.isObject() ? grid.property("rows") : QJSValue{};
        height = rows.isArray() ? rows.property("length").toInt() : 0;
        width = height ? grid.property("width").toInt() : 0;
        endResetModel();
    }
    int rowCount(const QModelIndex& parent) const override { return parent.isValid() ? 0 : height; }
    int columnCount(const QModelIndex& parent) const override { return parent.isValid() ? 0 : width; }
    QVariant data(const QModelIndex& index, int role) const override {
        if (!index.isValid() || role!=Qt::DisplayRole) return {};
        const auto cell = rows.property(index.row()).property(index.column());
        return cell.isObject() ? cell.property("value").toString() : QString{};
    }
};

struct Result {
    QString kind;
    QString text;
    QImage image;
    std::shared_ptr<QFile> input;
    QUrl media;
    QList<int> boundaries;
    QByteArray prefix = "";
};

// Bound glyph shaping on long lines and the number of QTextBlocks on dense pages.
QList<int> pageBoundaries(const QString& text)
{
    QList<int> offsets{0};
    int lines = 0, run = 0;
    for (int i=0; i<text.size(); ++i) {
        if (i%65536==0 && QThread::currentThread()->isInterruptionRequested()) return {};
        const auto ch = text[i];
        if (ch==u'\n' || ch==u'\r' || ch==QChar::ParagraphSeparator || ch==QChar::LineSeparator) {
            if (ch==u'\r' && i+1<text.size() && text[i+1]==u'\n') ++i;
            ++lines;
            run = 0;
        } else ++run;
        if (i+1-offsets.last()>=pageSize || lines>=2048 || run>=16384) {
            if (ch.isHighSurrogate() && i+1<text.size() && text[i+1].isLowSurrogate()) ++i;
            offsets.append(i+1);
            run = lines = 0;
        }
    }
    if (offsets.last()!=text.size()) offsets.append(text.size());
    return offsets;
}

constexpr qint64 sectionSize = 128*1024;
constexpr qint64 networkFirst = 16*1024;

struct Section {
    QByteArray bytes;
    QString text;
    QList<int> boundaries;
    QStringConverter::Encoding encoding = QStringConverter::Utf8;
    bool valid = false;
};

bool validText(const QString& text)
{
    return std::ranges::none_of(text,[](QChar c) {
        return c.category()==QChar::Other_Control && !c.isSpace();
    });
}

// Back up to a complete code point. The next range starts at the first
// unconsumed byte, including a CR if its LF could be in the next range.
void finishSection(QByteArray& bytes, QStringConverter::Encoding encoding)
{
    const auto unit = encoding==QStringConverter::Utf8 ? 1 :
        encoding==QStringConverter::Utf16LE || encoding==QStringConverter::Utf16BE ? 2 : 4;
    const bool little = encoding==QStringConverter::Utf16LE || encoding==QStringConverter::Utf32LE;
    auto lastUnit = [&]() {
        uint value = 0;
        for (int i=0; i<unit; ++i)
            value = (value<<8) | uchar(bytes[bytes.size()-(little ? i+1 : unit-i)]);
        return value;
    };
    if (unit==1) {
        auto start = bytes.size()-1;
        while (start>0 && (uchar(bytes[start])&0xc0)==0x80) --start;
        const auto c = uchar(bytes[start]);
        if (bytes.size()-start < (c>=0xf0 ? 4 : c>=0xe0 ? 3 : c>=0xc0 ? 2 : 1)) bytes.truncate(start);
        // Prefer a paragraph, line or complete table row near the boundary.
        for (const QByteArrayView separator : {QByteArrayView("\n\n"),QByteArrayView("\n"),QByteArrayView("</tr>")}) {
            const auto pos = bytes.lastIndexOf(separator);
            if (pos>bytes.size()*3/4) {
                bytes.truncate(pos+separator.size());
                break;
            }
        }
    } else {
        bytes.chop(bytes.size()%unit);
        if (unit==2 && QChar::isHighSurrogate(lastUnit())) bytes.chop(unit);
    }
    if (bytes.size()>=unit && lastUnit()=='\r') bytes.chop(unit);
}

Section readSection(const Remote& source, qint64 first, qint64 end, QStringConverter::Encoding encoding)
{
    Section section;
    auto& bytes = section.bytes;
    if (source.file.path.isEmpty()) {
        QBuffer output(&bytes);
        if (!output.open(QIODevice::WriteOnly) || !fetchPreview(source,output,first,end)) return {};
    } else {
        QFile input(source.file.path);
        if (!input.open(QIODevice::ReadOnly) || input.size()!=source.file.bytes || !input.seek(first)) return {};
        if (source.savedModified>=0 && QFileInfo(input).lastModified().toMSecsSinceEpoch()!=source.savedModified)
            return {};
        bytes = input.read(end-first);
    }
    if (bytes.size()!=end-first || QThread::currentThread()->isInterruptionRequested()) return {};
    if (!first) encoding = QStringConverter::encodingForData(bytes).value_or(QStringConverter::Utf8);
    section.encoding = encoding;
    if (end<source.file.bytes) finishSection(bytes,encoding);
    auto flags = QStringConverter::Flags(QStringConverter::Flag::Stateless);
    if (first) flags |= QStringConverter::Flag::ConvertInitialBom;
    QStringDecoder decoder(encoding,flags);
    section.text = decoder(bytes);
    if (decoder.hasError() || section.text.isEmpty() || !validText(section.text)) return {};
    section.boundaries = pageBoundaries(section.text);
    section.valid = !section.boundaries.isEmpty();
    return section;
}

// The download code writes contiguous ranges in order. Hash and report them as
// they arrive instead of rereading a completed temporary file on a slow disk.
class PreviewOutput final : public QIODevice {
public:
    explicit PreviewOutput(std::function<bool(QByteArrayView)> accept) : accept(std::move(accept))
    {
        open(QIODevice::WriteOnly);
    }
private:
    qint64 readData(char*,qint64) override { return -1; }
    qint64 writeData(const char* data, qint64 size) override
    {
        return accept({data,size}) ? size : -1;
    }
    std::function<bool(QByteArrayView)> accept;
};

using Progress = std::function<void(int,QImage)>;

// Progressive JPEGs can provide a complete low-detail view after their first
// scan. Leave other formats to their decoder, without guessing missing pixels.
QImage firstScan(QByteArray& prefix, QByteArrayView part)
{
    if (prefix.size()>=1024*1024) return {};
    prefix.append(part.first(std::min<qsizetype>(part.size(),1024*1024-prefix.size())));
    if (!prefix.startsWith("\xff\xd8") || !prefix.contains("\xff\xc2")) return {};
    const auto start = prefix.indexOf("\xff\xda");
    if (start<0) return {};
    for (auto i=start+2; i+1<prefix.size(); ++i) {
        if (uchar(prefix[i])!=0xff) continue;
        const auto marker = uchar(prefix[i+1]);
        if (marker!=0xc4 && marker!=0xda) continue;
        auto scan = prefix.left(i)+"\xff\xd9";
        QBuffer buffer(&scan);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer,"jpeg");
        const auto size = reader.size();
        if (size.isEmpty()) return {};
        reader.setAutoTransform(true);
        reader.setScaledSize(size.scaled(1024,1024,Qt::KeepAspectRatio).boundedTo(size).expandedTo({1,1}));
        return reader.read();
    }
    return {};
}

Result readPreview(const Remote& source, bool view, const Progress& progress = {})
{
    const auto& file = source.file;
    if (view && !file.playbackType().isEmpty()) {
        const auto kind = file.audioType.isEmpty() ? "video" : "audio";
        // File metadata can block on removable media and network paths.
        if (!file.path.isEmpty()) {
            const QFileInfo local(file.path);
            if (!local.isFile() || local.size()!=file.bytes || (source.savedModified>=0 &&
                local.lastModified().toMSecsSinceEpoch()!=source.savedModified)) return {"failed"};
            return {kind,{},{},{},QUrl::fromLocalFile(file.path)};
        }
        if ((source.base.scheme()!="http" && source.base.scheme()!="https") || file.id.isEmpty()) return {"failed"};
        const auto url = source.readUrl("play");
        return {kind,{},{},{},url};
    }
    if (file.bytes<0 || file.sha.isEmpty()) return {"failed"};
    // Only image codecs need a seekable file. Text is decoded in the same pass
    // as the checksum for copy, editing and small previews.
    const bool plain = file.textFile || !file.note.isEmpty();
    std::shared_ptr<QFile> input;
    std::optional<QStringDecoder> decoder;
    QByteArray terminator, formatPrefix = "";
    QString text;
    QByteArray prefix;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 received = 0;
    int previous = -1;
    bool thumbnail = view && file.imageFile && file.bytes>sectionSize && bool(progress);
    QElapsedTimer elapsed;
    elapsed.start();
    auto consume = [&](QByteArrayView part) {
        if (QThread::currentThread()->isInterruptionRequested()) return false;
        hash.addData(part);
        received += part.size();
        if (plain) {
            if (!decoder) {
                prefix.append(part);
                if (prefix.size()<4 && received<file.bytes) return true;
                formatPrefix = prefix.left(4);
                const auto encoding = QStringConverter::encodingForData(prefix).value_or(QStringConverter::Utf8);
                decoder.emplace(encoding);
                QStringEncoder encoder(encoding);
                terminator = encoder(QStringLiteral(" "));
                text += (*decoder)(prefix);
                prefix.clear();
            } else text += (*decoder)(part);
            if (decoder->hasError()) return false;
        }
        if (thumbnail && received<file.bytes) {
            auto image = firstScan(prefix,part);
            if (!image.isNull()) progress(int(100.*received/file.bytes),image);
            if (!image.isNull() || prefix.size()>=1024*1024 || (prefix.size()>=2 && !prefix.startsWith("\xff\xd8"))) {
                thumbnail = false;
                prefix.clear();
            }
        }
        // A burst can end in a long stall before the next timed update. Keep
        // the percentage on a provisional image in sync with received bytes.
        if (progress && ((file.imageFile && file.bytes>sectionSize) || elapsed.elapsed()>=120)) {
            const auto percent = int(100.*received/file.bytes);
            if (percent!=previous) {
                previous = percent;
                progress(percent,{});
            }
            elapsed.restart();
        }
        return true;
    };
    if (!file.path.isEmpty()) {
        input = std::make_shared<QFile>(file.path);
        if (!input->open(QIODevice::ReadOnly) || input->size()!=file.bytes) return {"failed"};
        while (received<file.bytes) {
            const auto part = input->read(std::min<qint64>(256*1024,file.bytes-received));
            if (part.isEmpty() || !consume(part)) return {"failed"};
        }
    } else {
        if (!plain) {
            auto temp = std::make_shared<QTemporaryFile>();
            if (!temp->open()) return {"failed"};
            input = std::move(temp);
        }
        PreviewOutput output([&](QByteArrayView part) {
            return (!input || input->write(part.data(),part.size())==part.size()) && consume(part);
        });
        if (!fetchPreview(source,output,0,file.bytes)) return {"failed"};
    }
    if (received!=file.bytes || hash.result().toHex()!=file.sha.toLatin1() ||
        QThread::currentThread()->isInterruptionRequested()) return {"failed"};
    if (plain) {
        if (decoder) {
            // Flushing a split final character must not silently truncate a copy.
            text += (*decoder)(terminator);
            if (decoder->hasError() || !text.endsWith(' ')) return {"unsupported"};
            text.chop(1);
            if (!validText(text)) return {"unsupported"};
        }
        auto offsets = view ? pageBoundaries(text) : QList<int>{};
        return {"text",std::move(text),{},{},{},std::move(offsets),formatPrefix};
    }
    if (!input->seek(0)) return {"failed"};
    if (file.pdfFile) {
        const auto header = input->peek(6);
        if (!header.startsWith("%PDF-") && !header.startsWith("\n%PDF-")) return {"unsupported"};
        input->moveToThread(nullptr);
        return {"pdf",{},{},input};
    }

    // Detect by content. Markup stays plain text until the user selects the rendered tab.
    QImageReader reader(input.get());
    const auto format = reader.format();
    if (format=="png" || format=="jpeg" || format=="bmp" || format=="gif" ||
        format=="webp" || format=="ico" || format=="tiff") {
        const auto size = reader.size();
        if (size.isEmpty()) return {"unsupported"};
        reader.setAutoTransform(true);
        const int edge = format=="gif" ? 2048 : 4096;
        if (!file.imageNote && (size.width()>edge || size.height()>edge))
            reader.setScaledSize(size.scaled(edge,edge,Qt::KeepAspectRatio).expandedTo(QSize(1,1)));
        auto image = reader.read();
        if (image.isNull()) return {"unsupported"};
        if (format=="gif" && reader.canRead()) {
            input->moveToThread(nullptr);
            return {"image",{},std::move(image),input};
        }
        return {"image",{},std::move(image)};
    }

    return {"unsupported"};
}
} // namespace

// The only persistent per-section data is the byte/page index and a digest.
// Keep at most the previous, visible and next decoded sections.
struct PreviewStream {
    struct Entry { qint64 first; int page; QByteArray digest; };
    Remote source;
    QList<Entry> index;
    QHash<int,Section> cache;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    QStringConverter::Encoding encoding = QStringConverter::Utf8;
    qint64 next = 0;
    int pages = 0, current = -1, wanted = 0;
};

void Preview::loadSection(int index)
{
    auto& s = *stream;
    if (active || index<0 || s.cache.contains(index) || index>s.index.size()) return;
    const auto first = index<s.index.size() ? s.index[index].first : s.next;
    if (first>=s.source.file.bytes) return;
    if (findChildren<QThread*>().size()>=6) {
        if (!index && s.current<0) Q_EMIT ready("failed",0);
        else if (s.wanted==index) Q_EMIT sectionFailed();
        return;
    }
    const auto span = !first && s.source.file.path.isEmpty() ? networkFirst : sectionSize;
    const auto end = first + std::min(span,s.source.file.bytes-first);
    auto result = std::make_shared<Section>();
    auto worker = QThread::create([source=s.source,encoding=s.encoding,first,end,result] {
        try { *result = readSection(source,first,end,encoding); }
        catch (const std::exception&) { result->valid = false; }
    });
    active = worker;
    Q_EMIT readingSectionChanged();
    worker->setParent(this);
    connect(worker,&QThread::finished,this,[this,worker,result,index,first] {
        worker->deleteLater();
        if (active!=worker || !stream) return;
        active = nullptr;
        Q_EMIT readingSectionChanged();
        auto& s = *stream;
        const auto fail = [this,&s,index] {
            if (s.current<0) Q_EMIT ready("failed",0);
            else if (s.wanted==index) {
                s.wanted = s.current;
                Q_EMIT sectionFailed();
            }
        };
        if (!result->valid) return fail();
        const auto digest = QCryptographicHash::hash(result->bytes,QCryptographicHash::Sha256);
        if (index==s.index.size()) {
            s.encoding = result->encoding;
            s.hash.addData(result->bytes);
            s.next += result->bytes.size();
            if (s.next==s.source.file.bytes && s.hash.result().toHex()!=s.source.file.sha.toLatin1()) {
                // A partial preview is never proof of integrity. Discard it
                // if the final range reveals a changed or corrupt source.
                clear();
                return Q_EMIT ready("failed",0);
            }
            s.index.append({first,s.pages,digest});
            s.pages += int(result->boundaries.size()-1);
        } else if (digest!=s.index[index].digest) return fail();
        result->bytes.clear();
        s.cache.insert(index,std::move(*result));
        if (s.wanted==index) displaySection(index);
    });
    worker->start(QThread::LowPriority);
}

void Preview::displaySection(int index)
{
    auto& s = *stream;
    const bool backwards = index<s.current;
    const bool first = s.current<0;
    cancelRender();
    s.current = s.wanted = index;
    s.cache.removeIf([index](auto it) { return std::abs(it.key()-index)>1; });
    text = s.cache[index].text;
    boundaries = s.cache[index].boundaries;
    const auto count = int(boundaries.size()-1);
    const bool more = index+1<s.index.size() || s.next<s.source.file.bytes;
    if (first) Q_EMIT ready("text",count);
    Q_EMIT sectionReady(count,s.index[index].page,index,more,backwards);
    if (more) loadSection(index+1);
}

void Preview::advance(int direction)
{
    if (!stream || (direction!=1 && direction!=-1)) return;
    const int target = stream->current+direction;
    if (target<0 || (target>=stream->index.size() && stream->next>=stream->source.file.bytes)) return;
    stream->wanted = target;
    if (active && direction<0) {
        active->requestInterruption();
        active = nullptr;
        Q_EMIT readingSectionChanged();
    }
    if (stream->cache.contains(target)) displaySection(target);
    else loadSection(target);
}

Preview::Preview(Controller& controller)
    : QQuickImageProvider(QQuickImageProvider::Image), controller(controller), table(new CellModel(this))
{
    connect(&controller,&Controller::networkChanged,this,[this] {
        if (plaintext && this->controller.https()) {
            clear();
            Q_EMIT ready("failed",0);
        }
    });
    connect(this,&Preview::ready,this,[this](const QString& kind) {
        if (kind=="failed" || kind=="unsupported") viewConnection.reset();
    });
    nextFrame.setSingleShot(true);
    connect(&nextFrame,&QTimer::timeout,this,[this] {
        if (renderer) QMetaObject::invokeMethod(renderer,&PreviewRenderer::nextFrame,Qt::QueuedConnection);
    });
}

Preview::~Preview()
{
    clear();
    for (auto thread : findChildren<QThread*>()) thread->wait();
}

void Preview::open(const QString& key, const QString& savedPath)
{
    read(key,savedPath,Action::View);
}

void Preview::saveText(const QString& id, const QString& sha, const QString& value,
                       const QUrl& destination, const QString& expected, bool reload, bool tableDraft)
{
    // A cell can gain or lose lines without changing subsequent record endings.
    controller.saveEdit({id,sha,value,{},expected,reload,false,tableDraft ? value : original,editPrefix},destination);
}

void Preview::applyAnnotation(QImage picture)
{
    image = std::move(picture);
    ++frameNumber;
    Q_EMIT frameChanged();
    Q_EMIT imageEdited();
}

void Preview::saveImage(const QString& id, const QString& sha, const QString& expected, bool reload)
{
    FileEdit edit{id,sha,{},{},expected,reload};
    edit.image = image;
    controller.saveEdit(std::move(edit),{});
}

void Preview::copyFile(const QString& key, const QString& savedPath)
{
    read(key,savedPath,Action::Copy);
}

void Preview::read(const QString& key, const QString& savedPath, Action action)
{
    clear();
    const auto source = controller.previewSource(key,savedPath);

    const auto failed = [this,action,picture=source.file.imageNote](const QString& kind) {
        if (action==Action::Copy) Q_EMIT controller.notice(picture ? tr("无法读取或复制图片") : tr("无法读取或复制文本"),true);
        else Q_EMIT ready(kind,0);
    };
    // A blocked filesystem call cannot be forcibly interrupted. Bound the number
    // of abandoned jobs and detach late replies from the current preview.
    if (findChildren<QThread*>().size()>=4) return failed("failed");
    const auto& file = source.file;
    if (file.path.isEmpty() && !source.allowed()) return failed("failed");
    plaintext = source.base.scheme()=="http";
    if (action==Action::View && file.path.isEmpty() && file.versioned) {
        viewConnection = std::make_unique<HttpClient>(source.network);
        auto url = source.readUrl();
        url.setPath(url.path()+"/view");
        keepPreviewOpen(viewConnection.get(),url,source.fingerprint);
    }
    const auto block = file.path.isEmpty() ? networkFirst : sectionSize;
    const bool editing = !file.note.isEmpty() && !file.id.isEmpty() && !file.path.isEmpty();
    if (action==Action::View && file.bytes>block && !file.sha.isEmpty() &&
        (file.textFile || !file.note.isEmpty()) && !editing) {
        stream = std::make_unique<PreviewStream>();
        stream->source = source;
        return loadSection(0);
    }
    auto result = std::make_shared<Result>();
    auto worker = QThread::create([this,source,result,action] {
        try {
            auto report = [this,thread=QThread::currentThread()](int percent,const QImage& picture) {
                QMetaObject::invokeMethod(this,[this,thread,percent,picture] {
                    if (thread!=active) return;
                    if (!picture.isNull()) {
                        image = picture;
                        Q_EMIT ready("image",0);
                    }
                    Q_EMIT readProgress(percent);
                },Qt::QueuedConnection);
            };
            *result = readPreview(source,action!=Action::Copy,action!=Action::Copy ? Progress(report) : Progress{});
        } catch (const std::exception&) {
            result->kind = "failed";
        }
    });
    active = worker;
    worker->setParent(this);
    connect(worker,&QThread::finished,this,[this,worker,result,action,failed,picture=file.imageNote] {
        worker->deleteLater();
        if (active!=worker) return;
        active = nullptr;
        if (action==Action::Copy) {
            if (result->kind=="text") controller.copy(result->text);
            else if (picture && result->kind=="image") copyImage(result->image);
            else failed("failed");
            return;
        }
        if (result->kind=="video" || result->kind=="audio")
            return Q_EMIT mediaReady(result->media,result->kind=="audio");
        const bool refining = !image.isNull();
        image = std::move(result->image);
        if (refining && !image.isNull()) {
            ++frameNumber;
            Q_EMIT frameChanged();
        }
        Q_EMIT readProgress(-1);
        text = std::move(result->text);
        original = text;
        editPrefix = result->prefix;
        boundaries = std::move(result->boundaries);
        if (result->kind=="pdf") {
            if (!startRenderer()) return Q_EMIT ready("failed",0);
            QMetaObject::invokeMethod(renderer,[worker=renderer,input=result->input] {
                worker->openPdf(input);
            },Qt::QueuedConnection);
            return;
        }
        if (result->input && startRenderer()) {
            QMetaObject::invokeMethod(renderer,[worker=renderer,input=result->input,size=image.size()] {
                worker->animate(input,size);
            },Qt::QueuedConnection);
        }
        Q_EMIT ready(result->kind,boundaries.isEmpty() ? 0 : int(boundaries.size()-1));
    });
    worker->start();
}

void Preview::cancelRead()
{
    viewConnection.reset();
    if (copying) {
        copying->requestInterruption();
        copying = nullptr;
    }
    if (!active) return;
    active->requestInterruption();
    active = nullptr;
    if (stream) Q_EMIT readingSectionChanged();
}

QString Preview::markupFor(const QString& name) const
{
    return markupType(name);
}

void Preview::highlight(QQuickTextDocument* document, const QString& type, const QJSValue& lexer, bool dark)
{
    delete highlighter.data();
    if (!document || type.isEmpty() || !lexer.isCallable()) return;
    highlighter = new CodeHighlighter(document->textDocument(),type,lexer,dark);
    highlighter->rehighlight();
}

void Preview::setTable(const QJSValue& grid)
{
    static_cast<CellModel*>(table)->reset(grid);
}

int Preview::setDraft(const QString& value)
{
    text = value;
    edits.clear();
    boundaries = pageBoundaries(text);
    return std::max(1,int(boundaries.size())-1);
}

bool Preview::modified(const QString& value) const
{
    if (value==original) return false;
    auto normalize = [](QString s) { return s.replace("\r\n","\n").replace('\r','\n'); };
    return normalize(value)!=normalize(original);
}

void Preview::showPdfPage(int index)
{
    if (!renderer) return;
    QMetaObject::invokeMethod(renderer,[worker=renderer,index] {
        worker->pdfPage(index);
    },Qt::QueuedConnection);
}

bool Preview::startRenderer()
{
    if (findChildren<QThread*>().size()>=4) return false;
    auto thread = new QThread(this);
    renderer = new PreviewRenderer;
    renderer->moveToThread(thread);
    connect(thread,&QThread::finished,renderer,&QObject::deleteLater);
    connect(thread,&QThread::finished,thread,&QObject::deleteLater);
    connect(renderer,&PreviewRenderer::pdfRendered,this,[this,token=generation](int index,int pages,QImage pixels) {
        if (token!=generation) return;
        if (pixels.isNull()) {
            if (!image.isNull()) return Q_EMIT sectionFailed();
            cancelRender();
            return Q_EMIT ready("unsupported",0);
        }
        image = std::move(pixels);
        ++frameNumber;
        Q_EMIT frameChanged();
        Q_EMIT pdfPageReady(index,pages);
    });
    connect(renderer,&PreviewRenderer::gifFrame,this,[this,token=generation](int index,QImage frame,int delay) {
        if (token!=generation) return;
        frameNumber = index;
        image = std::move(frame);
        Q_EMIT frameChanged();
        nextFrame.start(delay);
    });
    connect(renderer,&PreviewRenderer::painted,this,[this,token=generation](QString status,QImage pixels,QSize size,QRect rect) {
        if (token!=generation) return;
        painting = false;
        Q_EMIT renderingChanged();
        if (pixels.isNull()) cancelRender();
        else {
            image = std::move(pixels);
            extent = size;
            area = rect;
        }
        Q_EMIT renderReady(status,size,rect,++serial);
    });
    thread->start(QThread::LowPriority);
    return true;
}

void Preview::render(const QString& type, const QFont& font, QColor color, QRect view, qreal scale,
                     const QString& draft)
{
    if (painting || view.isEmpty()) return;
    if (renderer && type=="svg") return;
    const auto visible = view.intersected(QRect({},extent));
    if (lastView.size()==view.size() && !visible.isEmpty() && area.contains(visible)) return;
    if (!renderer && !startRenderer()) return Q_EMIT renderReady("limited",{},{},0);
    lastView = view;
    painting = true;
    Q_EMIT renderingChanged();
    // Section boundaries can fall inside a quoted field.
    const bool structured = type!="markdown" && type!="html" && type!="svg";
    const auto whole = stream && extent.isEmpty() && (type=="svg" || structured)
        ? std::make_shared<Remote>(stream->source) : nullptr;
    QMetaObject::invokeMethod(renderer,[worker=renderer,source=stream ? text : draft,type,font,color,view,scale,whole,structured] {
        if (whole) {
            if (structured && whole->file.bytes>2*1024*1024) return Q_EMIT worker->painted("limited");
            const auto result = readPreview(*whole,false);
            if (result.kind!="text") return Q_EMIT worker->painted(structured ? "limited" : "unsupported");
            return worker->paint(result.text,type,font,color,view,scale);
        }
        worker->paint(source,type,font,color,view,scale);
    },Qt::QueuedConnection);
}

void Preview::cancelRender()
{
    if (painting) {
        painting = false;
        Q_EMIT renderingChanged();
    }
    nextFrame.stop();
    ++generation;
    if (renderer) {
        auto thread = renderer->thread();
        thread->requestInterruption();
        thread->quit();
        renderer = nullptr;
    }
    area = lastView = {};
    extent = {};
    image = {};
    frameNumber = 0;
}

QString Preview::page(int index) const
{
    if (index<0 || index>=boundaries.size()-1) return {};
    const auto edited = edits.constFind(index);
    if (edited!=edits.cend()) return edited.value();
    return text.mid(boundaries[index],boundaries[index+1]-boundaries[index]);
}

bool Preview::editPage(int index, const QString& value)
{
    if (index>=0 && index<boundaries.size()-1) {
        auto original = text.mid(boundaries[index],boundaries[index+1]-boundaries[index]);
        if (original==value || original.replace("\r\n","\n").replace('\r','\n')==value) edits.remove(index);
        else edits.insert(index,value);
    }
    return !edits.isEmpty();
}

QString Preview::fullText() const
{
    if (edits.isEmpty()) return text;
    QString result;
    result.reserve(text.size());
    for (int i=0; i<boundaries.size()-1; ++i) result.append(page(i));
    return result;
}

void Preview::copyImage(const QImage& picture)
{
    QGuiApplication::clipboard()->setImage(picture);
    Q_EMIT controller.notice(tr("图片已复制"),false);
}

void Preview::copyAll()
{
    if (!stream) {
        if (!text.isEmpty()) controller.copy(text);
        return;
    }
    if (copying) return;
    auto result = std::make_shared<Result>();
    auto worker = QThread::create([source=stream->source,result] {
        try { *result = readPreview(source,false); }
        catch (const std::exception&) { result->kind = "failed"; }
    });
    copying = worker;
    worker->setParent(this);
    connect(worker,&QThread::finished,this,[this,worker,result] {
        worker->deleteLater();
        if (worker!=copying) return;
        copying = nullptr;
        if (result->kind=="text") controller.copy(result->text);
        else Q_EMIT controller.notice(tr("无法读取或复制文本"),true);
    });
    worker->start(QThread::LowPriority);
}

void Preview::clear()
{
    plaintext = false;
    delete highlighter.data();
    setTable({});
    original.clear();
    cancelRead();
    cancelRender();
    stream.reset();
    text.clear();
    boundaries.clear();
    edits.clear();
}

QImage Preview::requestImage(const QString&, QSize* size, const QSize&)
{
    if (size) *size = image.size();
    return image;
}
} // namespace drop
