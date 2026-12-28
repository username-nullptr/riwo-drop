#pragma once
#include <QTimer>
#include <QThread>
#include <QQuickImageProvider>
#include <QUrl>
#include <QHash>
#include <memory>

namespace drop {
class Controller;
class PreviewRenderer;
struct PreviewStream;

// The engine owns this provider. Only the active sheet's image is retained.
class Preview final : public QQuickImageProvider {
    Q_OBJECT
    Q_PROPERTY(int frame READ frame NOTIFY frameChanged)
    Q_PROPERTY(bool readingSection READ readingSection NOTIFY readingSectionChanged)
    Q_PROPERTY(bool rendering READ rendering NOTIFY renderingChanged)
public:
    explicit Preview(Controller& controller);
    ~Preview() override;
    QImage requestImage(const QString&, QSize* size, const QSize&) override;
    Q_INVOKABLE void open(const QString& key, const QString& savedPath);
    Q_INVOKABLE void edit(const QString& id) { read(id,{},Action::Edit); }
    Q_INVOKABLE void saveText(const QString& id, const QString& sha, const QString& value,
                              const QUrl& destination, const QString& expected, bool reload);
    Q_INVOKABLE void copyFile(const QString& key, const QString& savedPath);
    int frame() const { return frameNumber; }
    bool readingSection() const { return active && stream; }
    bool rendering() const { return painting; }
    Q_INVOKABLE QString fullText() const;
    Q_INVOKABLE QString page(int index) const;
    Q_INVOKABLE bool editPage(int index, const QString& value);
    Q_INVOKABLE QString markupFor(const QString& name) const;
    Q_INVOKABLE void render(const QString& type, const QFont& font, QColor color, QRect view, qreal scale);
    Q_INVOKABLE void cancelRender();
    Q_INVOKABLE void cancelRead();
    Q_INVOKABLE void advance(int direction);
    Q_INVOKABLE void showPdfPage(int index);
    Q_INVOKABLE bool singleEditor() const { return text.size()<=128*1024 && boundaries.size()<=6; }
    Q_INVOKABLE void copyAll();
    Q_INVOKABLE void clear();
Q_SIGNALS:
    void ready(QString kind, int pages);
    void readProgress(int percent);
    void readingSectionChanged();
    void renderingChanged();
    void sectionReady(int pages, int offset, int section, bool more, bool backwards);
    void sectionFailed();
    void mediaReady(QUrl source, bool audio);
    void pdfPageReady(int index, int pages);
    void frameChanged();
    void renderReady(QString status, QSize extent, QRect area, int serial);
private:
    enum class Action { View, Edit, Copy };
    void read(const QString& key, const QString& savedPath, Action action);
    Controller& controller;
    QThread* active = nullptr;
    QThread* copying = nullptr;
    std::unique_ptr<PreviewStream> stream;
    void loadSection(int index);
    void displaySection(int index);
    QString text;
    QByteArray editPrefix;
    QImage image;
    QList<int> boundaries;
    QHash<int,QString> edits;
    int frameNumber = 0;
    QTimer nextFrame;
    bool painting = false;
    PreviewRenderer* renderer = nullptr;
    quint64 generation = 0;
    int serial = 0;
    QRect area, lastView;
    QSize extent;
    bool startRenderer();
};
} // namespace drop
