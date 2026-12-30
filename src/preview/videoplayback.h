#pragma once

#include <QObject>
#include <QPointer>
#include <QThread>
#include <QUrl>
#include <QVideoSink>
#include <atomic>
#include <memory>

namespace drop {
class Controller;
struct TransferState;

// The engine owns the player controller. Closing a sheet never waits for the
// media backend to stop reading a URL or release the decoder.
class VideoPlayback final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool playing READ playing NOTIFY stateChanged)
    Q_PROPERTY(bool paused READ paused NOTIFY stateChanged)
    Q_PROPERTY(bool buffering READ buffering NOTIFY stateChanged)
    Q_PROPERTY(bool seeking READ seeking NOTIFY stateChanged)
    Q_PROPERTY(bool failed READ failed NOTIFY stateChanged)
    Q_PROPERTY(bool seekable READ seekable NOTIFY stateChanged)
    Q_PROPERTY(bool hasAudio READ hasAudio NOTIFY stateChanged)
    Q_PROPERTY(qint64 duration READ duration NOTIFY stateChanged)
    Q_PROPERTY(qint64 position READ position NOTIFY positionChanged)
public:
    VideoPlayback(Controller& controller, QObject* parent);
    ~VideoPlayback() override;
    Q_INVOKABLE void open(const QUrl& source, QVideoSink* output, bool audioOnly, const QString& mediaKey);
    Q_INVOKABLE void close();
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void resume();
    Q_INVOKABLE void seek(qint64 position);
    Q_INVOKABLE void setAudio(float volume, bool muted);

    bool playing() const { return state.playing; }
    bool paused() const { return state.paused; }
    bool buffering() const { return state.buffering; }
    bool seeking() const { return state.seeking; }
    bool failed() const { return state.failed; }
    bool seekable() const { return state.seekable; }
    bool hasAudio() const { return state.hasAudio; }
    qint64 duration() const { return state.duration; }
    qint64 position() const { return current; }
    QVideoSink* videoSink() const { return screen; }
Q_SIGNALS:
    void stateChanged();
    void positionChanged();
    void released();
private:
    struct State {
        bool playing = false, paused = false, buffering = false, seeking = false;
        bool failed = false, seekable = false, hasAudio = false;
        qint64 duration = 0;
        bool operator==(const State&) const = default;
    };
    Controller& controller;
    std::shared_ptr<TransferState> transfer;
    struct Worker;
    QThread thread;
    Worker* worker = nullptr;
    QPointer<QVideoSink> screen;
    std::atomic<quint64> revision{0};
    State state;
    qint64 current = 0;
    void update(State next, qint64 position);
};
} // namespace drop
