#include "preview.h"
#include "controller.h"
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QStringConverter>
#include <QThread>
#include <algorithm>

namespace drop {
namespace {
constexpr qsizetype pageSize = 64*1024;

struct Result {
    QString kind;
    QString text;
    QImage image;
    QByteArray gif;
};

Result readPreview(const Remote& source)
{
    const auto& file = source.file;
    if (file.note.isEmpty() && file.bytes>previewLimit) return {"large"};
    if (file.bytes<0 || file.sha.isEmpty()) return {"failed"};
    QByteArray bytes;
    if (!file.path.isEmpty()) {
        QFile input(file.path);
        if (!input.open(QIODevice::ReadOnly) || input.size()!=file.bytes) return {"failed"};
        bytes = input.read(file.bytes);
    } else if (source.base.isEmpty() || !fetchPreview(source,bytes)) {
        return {"failed"};
    }
    if (bytes.size()!=file.bytes || QThread::currentThread()->isInterruptionRequested() ||
        QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()!=file.sha.toLatin1())
        return {"failed"};

    // Detect by content. Never hand markup or documents to a rich renderer.
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    const auto format = reader.format();
    if (format=="png" || format=="jpeg" || format=="bmp" || format=="gif" ||
        format=="webp" || format=="ico" || format=="tiff") {
        const auto size = reader.size();
        if (size.isEmpty()) return {"unsupported"};
        if (qint64(size.width())*size.height()>40000000) return {"large"};
        reader.setAutoTransform(true);
        if (size.width()>4096 || size.height()>4096)
            reader.setScaledSize(size.scaled(4096,4096,Qt::KeepAspectRatio));
        auto image = reader.read();
        if (image.isNull()) return {"unsupported"};
        if (format=="gif" && reader.canRead()) return {"image",{},std::move(image),bytes};
        return {"image",{},std::move(image)};
    }

    const auto encoding = QStringConverter::encodingForData(bytes).value_or(QStringConverter::Utf8);
    QStringDecoder decoder(encoding,QStringConverter::Flag::Stateless);
    QString text = decoder(bytes);
    if (decoder.hasError() || std::ranges::any_of(text,[](QChar c) {
        return c.category()==QChar::Other_Control && !c.isSpace();
    })) return {"unsupported"};
    return {"text",std::move(text)};
}
} // namespace

Preview::Preview(Controller& controller)
    : QQuickImageProvider(QQuickImageProvider::Image), controller(controller) {}

Preview::~Preview()
{
    clear();
    for (auto thread : findChildren<QThread*>()) thread->wait();
}

void Preview::open(const QString& key, const QString& savedPath)
{
    read(key,savedPath,Action::View);
}

void Preview::copyFile(const QString& key, const QString& savedPath)
{
    read(key,savedPath,Action::Copy);
}

void Preview::read(const QString& key, const QString& savedPath, Action action)
{
    clear();
    const auto source = controller.previewSource(key,savedPath);
    if (action==Action::View && !source.file.videoType.isEmpty()) {
        // The player reads the local snapshot or seeks directly over HTTP.
        // Never buffer a whole video or create a download record for playback.
        const auto& file = source.file;
        if (!file.path.isEmpty()) {
            const QFileInfo local(file.path);
            if (local.isFile() && local.size()==file.bytes)
                Q_EMIT videoReady(QUrl::fromLocalFile(file.path));
            else Q_EMIT ready("failed",0);
        } else if ((source.base.scheme()=="http" || source.base.scheme()=="https") && !file.id.isEmpty()) {
            auto url = source.base;
            url.setPath(url.path()+"/get/"+file.id);
            url.setQuery("play=1");
            Q_EMIT videoReady(url);
        } else Q_EMIT ready("failed",0);
        return;
    }
    auto result = std::make_shared<Result>();
    auto worker = QThread::create([source,result] {
        try {
            *result = readPreview(source);
        } catch (const std::exception&) {
            result->kind = "failed";
        }
    });
    active = worker;
    worker->setParent(this);
    connect(worker,&QThread::finished,this,[this,worker,result,action] {
        worker->deleteLater();
        if (active!=worker) return;
        active = nullptr;
        if (action==Action::Copy) {
            if (result->kind=="text") controller.copy(result->text);
            else Q_EMIT controller.notice(result->kind=="large" ? tr("文件过大，无法复制") : tr("无法读取或复制文本"),true);
            return;
        }
        image = std::move(result->image);
        text = std::move(result->text);
        if (!result->gif.isEmpty()) {
            // Play the verified bytes without caching all the decoded frames.
            animation.setData(result->gif);
            animation.open(QIODevice::ReadOnly);
            movie = std::make_unique<QMovie>(&animation,"gif");
            movie->setScaledSize(image.size());
            connect(movie.get(),&QMovie::frameChanged,this,[this] {
                image = movie->currentImage();
                Q_EMIT frameChanged();
            });
            movie->start();
        }
        Q_EMIT ready(result->kind,int((text.size()+pageSize-1)/pageSize));
    });
    worker->start();
}

// Keep layout work bounded without splitting a surrogate pair or CRLF.
QString Preview::page(int index) const
{
    if (index<0 || index>=(text.size()+pageSize-1)/pageSize) return {};
    auto boundary = [this](qsizetype pos) {
        if (pos>=text.size()) return text.size();
        if (pos>0 && (text.at(pos).isLowSurrogate() ||
            (text.at(pos)=='\n' && text.at(pos-1)=='\r'))) --pos;
        return pos;
    };
    const auto start = boundary(pageSize*index);
    return text.mid(start,boundary(pageSize*(index+1))-start);
}

void Preview::copyAll()
{
    if (!text.isEmpty()) controller.copy(text);
}

void Preview::clear()
{
    if (active) active->requestInterruption();
    active = nullptr;
    movie.reset();
    animation.close();
    animation.setData(QByteArray{});
    text.clear();
    image = {};
}

QImage Preview::requestImage(const QString&, QSize* size, const QSize&)
{
    if (size) *size = image.size();
    return image;
}
} // namespace drop
