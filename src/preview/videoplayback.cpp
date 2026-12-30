#include "videoplayback.h"
#include "app/controller.h"
#include "downloads/transferengine.h"
#include <QBuffer>
#include <QAudioOutput>
#include <QElapsedTimer>
#include <QMediaPlayer>
#include <QMutex>
#include <QTimer>
#include <QVideoFrame>
#include <algorithm>
#include <memory>
#include <utility>
#ifdef Q_OS_WIN
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <objbase.h>
#endif

namespace drop {
namespace {
// A decoder may seek from a native thread. Keep the HTTP event loop off
// that thread and never give the backend an unverified remote URL to reopen.
class MediaInput final : public QIODevice {
    Remote remote;
    std::shared_ptr<TransferState> transfer;
    QThread thread;
    QObject* loader = new QObject;
    QByteArray cache;
    qint64 first = 0;
public:
    MediaInput(Remote source,std::shared_ptr<TransferState> state)
        : remote(std::move(source)),transfer(std::move(state)) {
        loader->moveToThread(&thread);
        connect(&thread,&QThread::finished,loader,&QObject::deleteLater);
        thread.start();
        open(ReadOnly|Unbuffered);
    }
    ~MediaInput() override {
        transfer->cancelled = true;
        thread.quit();
        thread.wait();
    }
    qint64 size() const override { return remote.file.bytes; }
    qint64 writeData(const char*,qint64) override { return -1; }
    qint64 readData(char* data,qint64 count) override {
        if (transfer->cancelled) return -1;
        const auto at = pos();
        if (at>=size() || !count) return 0;
        if (at<first || at>=first+cache.size()) {
            first = at;
            const auto end = std::min(size(),first+1024*1024);
            bool ok = false;
            QMetaObject::invokeMethod(loader,[&] {
                QBuffer output(&cache);
                ok = output.open(WriteOnly|Truncate) && fetchMedia(remote,output,first,end,*transfer);
            },Qt::BlockingQueuedConnection);
            if (!ok) { cache.clear(); return -1; }
        }
        const auto n = std::min(count,first+cache.size()-at);
        memcpy(data,cache.constData()+(at-first),n);
        return n;
    }
};

// Keep only the latest decoded frame if the scene graph falls behind.
struct FrameSlot {
    QMutex mutex;
    QVideoFrame frame;
    quint64 revision = 0;
};

#ifdef Q_OS_WIN
// Windows Media Foundation selects its adapter when the player is opened.
// Only borrow a live D3D11 device. Never change Qt Quick's choice of renderer.
QRhi* sharedDevice(QQuickWindow* window, QVideoSink* output)
{
    if (!window || !window->isSceneGraphInitialized()) return nullptr;
    auto renderer = window->rendererInterface();
    if (!renderer || renderer->graphicsApi()!=QSGRendererInterface::Direct3D11) return nullptr;
    return output->rhi();
}
#endif

// No shared device means the worker creates a regular Qt sink. The platform's
// media plugin still decides which decoder to use, including hardware decoding.
std::shared_ptr<QVideoSink> sharedTextureSink(QVideoSink* output, QThread* thread)
{
#ifdef Q_OS_WIN
    auto item = qobject_cast<QQuickItem*>(output->parent());
    auto window = item ? item->window() : nullptr;
    if (auto device = sharedDevice(window,output)) {
        auto sink = std::shared_ptr<QVideoSink>(new QVideoSink, [](QVideoSink* s) { s->deleteLater(); });
        sink->setRhi(device);
        // Follow VideoOutput's render-thread notifications. Never retain the
        // old graphics device across scene graph teardown or a delayed open.
        std::weak_ptr<QVideoSink> weak = sink;
        QObject::connect(window,&QQuickWindow::sceneGraphInvalidated,output,[weak] {
            if (auto target = weak.lock()) target->setRhi(nullptr);
        },Qt::DirectConnection);
        QObject::connect(window,&QQuickWindow::sceneGraphInitialized,output,[weak,window,output] {
            if (auto target = weak.lock()) target->setRhi(sharedDevice(window,output));
        },Qt::DirectConnection);
        QObject::connect(output,&QObject::destroyed,[weak] {
            if (auto target = weak.lock()) target->setRhi(nullptr);
        });
        sink->moveToThread(thread);
        return sink;
    }
#else
    Q_UNUSED(output);
    Q_UNUSED(thread);
#endif
    return {};
}
}

struct VideoPlayback::Worker final : QObject {
    explicit Worker(VideoPlayback& owner) : owner(owner) {}
    ~Worker() override {
        stop();
#ifdef Q_OS_WIN
        if (initialized) CoUninitialize();
#endif
    }

    VideoPlayback& owner;
    std::shared_ptr<QVideoSink> sink;
    std::unique_ptr<QAudioOutput> audio;
    std::unique_ptr<MediaInput> input;
    std::unique_ptr<QMediaPlayer> player;
    std::shared_ptr<FrameSlot> slot = std::make_shared<FrameSlot>();
    quint64 revision = 0;
    QElapsedTimer seeking;
    qint64 target = 0;
    bool receivedFrame = false;
#ifdef Q_OS_WIN
    bool initialized = false;
#endif

    void stop()
    {
        if (audio) audio->setMuted(true);
        player.reset();
        input.reset();
        sink.reset();
        audio.reset();
        seeking.invalidate();
    }

    void start(const QUrl& source, quint64 id, const std::shared_ptr<QVideoSink>& decoder, bool audioOnly,
               const Remote& remote, const std::shared_ptr<TransferState>& state)
    {
        stop();
        if (id!=owner.revision) return;
#ifdef Q_OS_WIN
        if (!initialized) initialized = SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED));
#endif
        revision = id;
        if (!audioOnly) sink = decoder ? decoder : std::make_shared<QVideoSink>();
        audio = std::make_unique<QAudioOutput>();
        audio->setVolume(.8f);
        player = std::make_unique<QMediaPlayer>();
        auto p = player.get();
        if (sink) p->setVideoSink(sink.get());
        p->setAudioOutput(audio.get());
        auto changed = [this] { publish(); };
        connect(p,&QMediaPlayer::durationChanged,p,changed);
        connect(p,&QMediaPlayer::playbackStateChanged,p,changed);
        connect(p,&QMediaPlayer::mediaStatusChanged,p,changed);
        connect(p,&QMediaPlayer::bufferProgressChanged,p,changed);
        connect(p,&QMediaPlayer::positionChanged,p,changed);
        connect(p,&QMediaPlayer::seekableChanged,p,changed);
        connect(p,&QMediaPlayer::hasAudioChanged,p,changed);
        connect(p,&QMediaPlayer::errorChanged,p,changed);
        if (sink) {
            connect(sink.get(),&QVideoSink::videoFrameChanged,p,[this](const QVideoFrame& frame) {
                present(frame);
            });
        }
        if (source.isLocalFile()) p->setSource(source);
        else {
            input = std::make_unique<MediaInput>(remote,state);
            p->setSourceDevice(input.get());
        }
        if (id==owner.revision) p->play();
        publish();
    }

    void seek(qint64 value, quint64 id)
    {
        if (id!=owner.revision || !player) return;
        revision = id;
        target = value;
        receivedFrame = false;
        seeking.start();
        player->setPosition(value);
        publish();
#ifdef Q_OS_WIN
        // Media Foundation can finish a pending pause without delivering the
        // scrub frame. Request it once more while the same pause is active.
        if (sink && player->playbackState()==QMediaPlayer::PausedState) {
            QTimer::singleShot(600,player.get(),[this,id] {
                if (id==revision && id==owner.revision && seeking.isValid() && !receivedFrame &&
                    player->playbackState()==QMediaPlayer::PausedState)
                    player->setPosition(target);
            });
        }
#endif
        // A paused player may acknowledge the target without decoding a new
        // frame. Recheck its clock, but never release a stalled seek by time alone.
        QTimer::singleShot(1500,player.get(),[this,id] {
            if (id==revision && seeking.isValid()) publish();
        });
    }

    void publish()
    {
        if (revision!=owner.revision) return;
        const auto status = player->mediaStatus();
        const bool failed = player->error()!=QMediaPlayer::NoError || status==QMediaPlayer::InvalidMedia;
        if (failed || status==QMediaPlayer::EndOfMedia) seeking.invalidate();
        const bool buffering = status==QMediaPlayer::LoadingMedia || status==QMediaPlayer::StalledMedia ||
            (status==QMediaPlayer::BufferingMedia && player->bufferProgress()<1);
        const auto position = player->position();
        if (seeking.isValid()) {
            const bool atTarget = std::abs(position-target)<=500+seeking.elapsed();
            const bool paused = !player->isPlaying() && !buffering && seeking.hasExpired(1400);
            // An audio-only session has no sink, so its playback clock is the acknowledgement.
            if (atTarget && (!sink || receivedFrame || paused)) seeking.invalidate();
        }
        const State next{.playing = player->isPlaying(),
                         .paused = player->playbackState()==QMediaPlayer::PausedState,
                         .buffering = buffering, .seeking = seeking.isValid(), .failed = failed,
                         .seekable = player->isSeekable(), .hasAudio = player->hasAudio(),
                         .duration = player->duration()};
        QMetaObject::invokeMethod(&owner,[ui=&owner,id=revision,next,time=next.seeking ? target : position] {
            if (id==ui->revision) ui->update(next,time);
        },Qt::QueuedConnection);
    }

    void present(const QVideoFrame& frame)
    {
        // Preserve the last picture during a flush. Frames still in the old
        // decoder queue must not pull a freshly released thumb backwards.
        if (revision!=owner.revision || !frame.isValid()) return;
        if (seeking.isValid()) {
            const auto pts = frame.startTime()/1000;
            // Some streams have a non-zero timestamp origin. Only filter
            // stale decoded frames during the initial decoder flush.
            if (frame.startTime()>=0 && std::abs(pts-target)>500 && seeking.elapsed()<150) return;
            receivedFrame = true;
            publish();
        }
        QVideoFrame latest = frame;
        {
            QMutexLocker lock(&slot->mutex);
            const bool pending = slot->frame.isValid();
            slot->frame.swap(latest);
            slot->revision = revision;
            if (pending) return;
        }
        QMetaObject::invokeMethod(&owner,[ui=&owner,slot=slot] {
            QMutexLocker lock(&slot->mutex);
            auto frame = std::exchange(slot->frame,QVideoFrame{});
            const auto id = slot->revision;
            lock.unlock();
            if (id==ui->revision && ui->screen) ui->screen->setVideoFrame(frame);
        },Qt::QueuedConnection);
    }
};

VideoPlayback::VideoPlayback(Controller& controller,QObject* parent) : QObject(parent),controller(controller) {}

VideoPlayback::~VideoPlayback()
{
    if (transfer) transfer->cancelled = true;
    ++revision;
    thread.quit();
    thread.wait();
}

void VideoPlayback::open(const QUrl& source, QVideoSink* output, bool audioOnly, const QString& mediaKey)
{
    if (!output) return;
    if (transfer) transfer->cancelled = true;
    Remote remote;
    if (!source.isLocalFile()) {
        remote = controller.previewSource(mediaKey,{});
        if (!remote.allowed() || remote.readUrl("play")!=source || (controller.https() && source.scheme()!="https"))
            return update({.failed=true},0);
    }
    transfer = std::make_shared<TransferState>();
    if (!worker) {
        worker = new Worker(*this);
        worker->moveToThread(&thread);
        connect(&thread,&QThread::finished,worker,&QObject::deleteLater);
        thread.start();
    }
    screen = output;
    const auto id = ++revision;
    update({.buffering = true},0);
    auto sink = audioOnly ? nullptr : sharedTextureSink(output,&thread);
    QMetaObject::invokeMethod(worker,[w=worker,source,id,sink,audioOnly,remote,state=transfer] {
        w->start(source,id,sink,audioOnly,remote,state);
    },Qt::QueuedConnection);
}

void VideoPlayback::close()
{
    if (!worker || !screen) return;
    if (transfer) transfer->cancelled = true;
    screen.clear();
    const auto id = ++revision;
    QMetaObject::invokeMethod(worker,[this,id] {
        worker->stop();
        QMetaObject::invokeMethod(this,[this,id] {
            if (id==revision) Q_EMIT released();
        },Qt::QueuedConnection);
    },Qt::QueuedConnection);
}

void VideoPlayback::toggle()
{
    if (!screen) return;
    QMetaObject::invokeMethod(worker,[w=worker] {
        if (!w->player) return;
        if (w->player->isPlaying()) w->player->pause();
        else w->player->play();
    },Qt::QueuedConnection);
}

void VideoPlayback::resume()
{
    if (!screen) return;
    QMetaObject::invokeMethod(worker,[w=worker] {
        if (w->player && w->player->playbackState()==QMediaPlayer::PausedState)
            w->player->play();
    },Qt::QueuedConnection);
}

void VideoPlayback::seek(qint64 position)
{
    if (!screen || !state.seekable || state.duration<=0) return;
    const auto id = ++revision;
    position = std::clamp(position,qint64(0),state.duration);
    auto next = state;
    next.seeking = true;
    update(next,position);
    QMetaObject::invokeMethod(worker,[w=worker,id,position] { w->seek(position,id); },Qt::QueuedConnection);
}

void VideoPlayback::setAudio(float volume, bool muted)
{
    if (!screen) return;
    QMetaObject::invokeMethod(worker,[w=worker,volume,muted] {
        if (!w->audio) return;
        w->audio->setVolume(volume);
        w->audio->setMuted(muted);
    },Qt::QueuedConnection);
}

void VideoPlayback::update(State next, qint64 position)
{
    const auto old = current;
    current = position;
    if (state!=next) {
        state = next;
        Q_EMIT stateChanged();
    }
    if (current!=old) Q_EMIT positionChanged();
}
} // namespace drop
