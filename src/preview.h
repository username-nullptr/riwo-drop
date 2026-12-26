#pragma once
#include <QBuffer>
#include <QMovie>
#include <QQuickImageProvider>
#include <QUrl>
#include <memory>

namespace drop {
class Controller;

// The engine owns this provider. Only the active sheet's image is retained.
class Preview final : public QQuickImageProvider {
    Q_OBJECT
    Q_PROPERTY(int frame READ frame NOTIFY frameChanged)
public:
    explicit Preview(Controller& controller);
    ~Preview() override;
    QImage requestImage(const QString&, QSize* size, const QSize&) override;
    Q_INVOKABLE void open(const QString& key, const QString& savedPath);
    Q_INVOKABLE void copyFile(const QString& key, const QString& savedPath);
    int frame() const { return movie ? movie->currentFrameNumber() : 0; }
    Q_INVOKABLE QString fullText() const { return text; }
    Q_INVOKABLE QString page(int index) const;
    Q_INVOKABLE void copyAll();
    Q_INVOKABLE void clear();
Q_SIGNALS:
    void ready(QString kind, int pages);
    void videoReady(QUrl source);
    void frameChanged();
private:
    enum class Action { View, Copy };
    void read(const QString& key, const QString& savedPath, Action action);
    Controller& controller;
    QThread* active = nullptr;
    QString text;
    QImage image;
    QBuffer animation;
    std::unique_ptr<QMovie> movie;
};
} // namespace drop
