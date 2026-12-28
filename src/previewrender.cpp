#include "previewrender.h"
#include <QAbstractTextDocumentLayout>
#include <QBuffer>
#include <QImageReader>
#include <QJSEngine>
#include <QPainter>
#include <QRegularExpression>
#include <QTextBlock>
#include <QTextCursor>
#include <QThread>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <algorithm>
#include <cmath>
#include <limits>

namespace drop {
void OfflineDocument::load(const QString& source, const QString& type, const QFont& font,
                           const QColor& linkColor)
{
    setLayoutEnabled(false);
    setUndoRedoEnabled(false);
    if (type=="markdown") {
        setMarkdown(source,{QTextDocument::MarkdownDialectGitHub,QTextDocument::MarkdownNoHTML});
    } else if (type=="html") {
        setDefaultStyleSheet("td, th { padding: 3px 8px; }");
        setHtml(source);
        setMetaInformation(QTextDocument::DocumentTitle,{});
    }
    // Replace from the end so expanding image alt text leaves earlier ranges intact.
    QList<QPair<int,int>> ranges;
    for (auto block = begin(); block.isValid(); block = block.next()) {
        if (QThread::currentThread()->isInterruptionRequested()) return;
        if (type=="markdown" && block.blockFormat().headingLevel()) {
            auto heading = block.blockFormat();
            heading.setTopMargin(block.position() ? 14 : 0);
            heading.setBottomMargin(8);
            QTextCursor(block).setBlockFormat(heading);
        }
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            const auto format = fragment.charFormat();
            if (format.isAnchor() || format.isImageFormat())
                ranges.prepend({fragment.position(),fragment.position()+fragment.length()});
        }
    }
    QTextCursor cursor(this);
    for (const auto& [start,end] : ranges) {
        if (QThread::currentThread()->isInterruptionRequested()) return;
        cursor.setPosition(start);
        cursor.setPosition(end,QTextCursor::KeepAnchor);
        auto format = cursor.charFormat();
        if (format.isImageFormat()) {
            cursor.insertText(format.stringProperty(QTextFormat::ImageAltText),QTextCharFormat{});
            continue;
        }
        const QUrl url(format.anchorHref(),QUrl::StrictMode);
        if (linkColor.isValid() && url.isValid() && !url.host().isEmpty() &&
            (url.scheme()=="https" || url.scheme()=="http")) {
            // Qt's Markdown parser sets an explicit foreground that overrides Text.linkColor.
            format.setForeground(linkColor);
            format.setFontUnderline(true);
        } else {
            format.setAnchor(false);
            format.clearProperty(QTextFormat::AnchorHref);
            format.setFontUnderline(false);
            format.clearForeground();
        }
        cursor.setCharFormat(format);
    }
    setDefaultFont(font);
}

namespace {
bool cancelled() { return QThread::currentThread()->isInterruptionRequested(); }

QImage renderSvg(const QString& text)
{
    // Feed the SVG plugin a standalone drawing, without external images, processing
    // instructions (including stylesheets), scripts or external references.
    QXmlStreamReader xml(text);
    xml.setEntityExpansionLimit(0);
    QByteArray bytes;
    QXmlStreamWriter out(&bytes);
    if (!xml.readNextStartElement() || xml.name()!=u"svg") return {};
    int depth = 0;
    while (!xml.atEnd()) {
        if (cancelled()) return {};
        if (xml.isStartElement()) {
            const auto name = xml.name();
            if (name==u"image" || name==u"script" || name==u"foreignObject") {
                xml.skipCurrentElement();
            } else {
                if (++depth>128) return {};
                out.writeStartElement(name.toString());
                if (depth==1) out.writeNamespace("http://www.w3.org/1999/xlink","xlink");
                for (const auto& attr : xml.attributes()) {
                    if (!attr.prefix().isEmpty() && attr.prefix()!=u"xlink" && attr.prefix()!=u"xml") continue;
                    if (attr.name()==u"href" && !attr.value().startsWith(u'#')) continue;
                    out.writeAttribute(attr.qualifiedName().toString(),attr.value().toString());
                }
            }
        } else if (xml.isEndElement()) {
            out.writeEndElement();
            --depth;
        } else if (xml.isCharacters()) {
            out.writeCharacters(xml.text().toString());
        }
        xml.readNext();
    }
    if (xml.hasError()) return {};
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer,"svg");
    const auto size = reader.size();
    if (size.isEmpty()) return {};
    reader.setScaledSize(size.scaled(2048,2048,Qt::KeepAspectRatio).expandedTo(QSize(1,1)));
    return reader.read();
}

// Guard recursive frames and multiplicative table spans even on a short page.
bool unsafeLayout(const QString& source, const QString& type)
{
    if (type!="html") return false;
    static const QRegularExpression spans(R"re(\b(?:rowspan|colspan)\s*=\s*["']?\s*\d{3,})re",
                                          QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression tags(R"re(<\s*(/?)\s*([\w:-]+)[^>]*>)re");
    if (source.contains(spans)) return true;
    int depth = 0;
    auto matches = tags.globalMatch(source);
    while (matches.hasNext()) {
        const auto match = matches.next();
        const auto name = match.captured(2).toLower();
        if (!match.capturedView(1).isEmpty()) depth = std::max(0,depth-1);
        else if (name!="br" && name!="img" && name!="hr" && name!="meta" && name!="input" &&
                 name!="link" && !match.capturedView().endsWith(u"/>")) {
            if (++depth>128) return true;
        }
    }
    return false;
}
} // namespace

void PreviewRenderer::paint(const QString& source, const QString& type, const QFont& font,
                            const QColor& color, QRect view, qreal scale)
try {
    if (cancelled()) return;
    if (!document) {
        if (unsafeLayout(source,type)) return Q_EMIT painted("limited");
        if (type=="svg") {
            const auto image = renderSvg(source);
            return Q_EMIT painted(image.isNull() ? "unsupported" : "svg",image);
        }
        document = std::make_unique<OfflineDocument>();
        if (type=="markdown" || type=="html") {
            document->load(source,type,font);
        } else {
            QFile script(":/structured-preview.js");
            if (!script.open(QIODevice::ReadOnly)) return Q_EMIT painted("limited");
            QJSEngine engine;
            const auto formatter = engine.evaluate(QString::fromUtf8(script.readAll())+"\nstructuredPreview");
            const auto html = formatter.call({source,type,color.lightness()>128});
            if (!html.isString() || cancelled()) return Q_EMIT painted("limited");
            document->load(html.toString(),"html",font);
        }
        if (cancelled()) return;
        document->setDocumentMargin(0);
        document->setTextWidth(view.width());
        document->setLayoutEnabled(true);
    }
    if (document->textWidth()!=view.width()) document->setTextWidth(view.width());
    const auto size = document->size();
    if (cancelled()) return;
    if (!(size.width()>=0 && size.width()<std::numeric_limits<int>::max()/2 && size.height()>=0 && size.height()<std::numeric_limits<int>::max()/2))
        return Q_EMIT painted("limited");

    const auto extent = size.toSize().expandedTo(view.size());
    view.moveLeft(std::clamp(view.x(),0,extent.width()-view.width()));
    view.moveTop(std::clamp(view.y(),0,extent.height()-view.height()));
    // Include a scroll margin on both axes. Never allocate a document-sized bitmap.
    const auto area = view.adjusted(-160,-384,160,384).intersected(QRect({},extent));
    const auto maxScale = std::sqrt(8.*1024*1024/area.width()/area.height());
    const auto pixels = (area.size()*std::min(maxScale,std::clamp(scale,1.,2.))).expandedTo(QSize(1,1));
    QImage image(pixels,QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) return Q_EMIT painted("limited");
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.scale(qreal(pixels.width())/area.width(),qreal(pixels.height())/area.height());
    painter.translate(-area.topLeft());
    QAbstractTextDocumentLayout::PaintContext context;
    context.clip = area;
    context.palette.setColor(QPalette::Text,color);
    document->documentLayout()->draw(&painter,context);
    painter.end();
    if (!cancelled()) Q_EMIT painted("document",image,extent,area);
} catch (const std::exception&) {
    Q_EMIT painted("limited");
}

void PreviewRenderer::openPdf(std::shared_ptr<QFile> input)
{
    inputFile = std::move(input);
    inputFile->moveToThread(QThread::currentThread());
    reader = std::make_unique<QImageReader>(inputFile.get(),"pdf");
    pageCount = reader->imageCount();
    pdfPage(0);
}

void PreviewRenderer::pdfPage(int index)
{
    if (cancelled()) return;
    QImage image;
    if (index>=0 && index<pageCount && reader->jumpToImage(index)) {
        const auto size = reader->size();
        if (!size.isEmpty()) {
            reader->setBackgroundColor(Qt::white);
            reader->setScaledSize(size.scaled(2560,2560,Qt::KeepAspectRatio).expandedTo({1,1}));
            image = reader->read();
        }
    }
    if (!cancelled()) Q_EMIT pdfRendered(index,pageCount,image);
}

void PreviewRenderer::animate(std::shared_ptr<QFile> input, QSize size)
{
    inputFile = std::move(input);
    inputFile->moveToThread(QThread::currentThread());
    gifSize = size;
    nextFrame();
}

// The GUI requests the next frame only after accepting the previous one.
void PreviewRenderer::nextFrame()
{
    if (cancelled()) return;
    if (!reader || !reader->canRead()) {
        if (reader && reader->loopCount()>=0 && loops++>=reader->loopCount()) return;
        reader.reset();
        if (!inputFile->seek(0)) return;
        reader = std::make_unique<QImageReader>(inputFile.get(),"gif");
        reader->setScaledSize(gifSize);
    }
    auto frame = reader->read();
    if (!frame.isNull()) Q_EMIT gifFrame(reader->currentImageNumber(),frame,std::max(33,reader->nextImageDelay()));
}
} // namespace drop
