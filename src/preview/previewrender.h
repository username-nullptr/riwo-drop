#pragma once
#include <QFile>
#include <QImageReader>
#include <memory>
#include <QTextDocument>

namespace drop {
// Qt can request stylesheets and backgrounds even during HTML import.
class OfflineDocument final : public QTextDocument {
public:
    void load(const QString& source, const QString& type, const QFont& font, const QColor& linkColor = {});
private:
    QVariant loadResource(int, const QUrl&) override { return {}; }
};

// Construct and destroy the text layout on the render thread. Only pixels cross
// back to Qt Quick, so it never parses or lays out a second copy of the document.
class PreviewRenderer final : public QObject {
    Q_OBJECT
public:
    void paint(const QString& source, const QString& type, const QFont& font,
               const QColor& color, QRect view, qreal scale);
    void animate(std::shared_ptr<QFile> input, QSize size);
    void nextFrame();
    void openPdf(std::shared_ptr<QFile> input);
    void pdfPage(int index);
Q_SIGNALS:
    void pdfRendered(int index, int pages, QImage image);
    void gifFrame(int index, QImage image, int delay);
    void painted(QString status, QImage pixels = {}, QSize extent = {}, QRect area = {});
private:
    std::unique_ptr<OfflineDocument> document;
    std::shared_ptr<QFile> inputFile;
    int pageCount = 0;
    QSize gifSize;
    std::unique_ptr<QImageReader> reader;
    int loops = 0;
};
} // namespace drop
