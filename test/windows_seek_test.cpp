#include <QElapsedTimer>
#include <QGuiApplication>
#include <QMediaPlayer>
#include <QTest>
#include <QThread>
#include <QUrl>
#include <QVideoFrame>
#include <QVideoSink>
#include <iostream>

int main(int argc, char** argv)
{
    QGuiApplication app(argc,argv);
    QVideoSink sink;
    QMediaPlayer player;
    player.setVideoSink(&sink);
    player.setSource(QUrl::fromLocalFile(app.arguments().last()));
    player.play();
    if (!QTest::qWaitFor([&] {
        return player.isSeekable() && player.position()>200 && sink.videoFrame().isValid();
    })) {
        std::cerr << "No initial video frame\n";
        return 1;
    }

    // colors.mp4 is 10 fps. EVR schedules a frame 75 ms before its PTS.
    // Pause just before that boundary, where the remaining wait rounds to 0 ms.
    // Poll the actual clock: a timer or positionChanged can miss the 1 ms window.
    QElapsedTimer timer;
    timer.start();
    while (player.position()%100!=24 && timer.elapsed()<300)
        QThread::yieldCurrentThread();
    player.pause();
    QTest::qWait(30);
    std::cerr << "Paused at " << player.position() << " ms\n";
    timer.restart();
    player.setPosition(4200);
    const bool arrived = QTest::qWaitFor([&] {
        const auto frame = sink.videoFrame();
        if (!frame.isValid() || frame.startTime()<4000000) return false;
        const auto image = frame.toImage();
        return !image.isNull() && image.pixelColor(0,0).blue()>160;
    },1500);
    const auto elapsed = timer.elapsed();
    std::cerr << "Frame at " << sink.videoFrame().startTime()/1000
              << " ms after " << elapsed << " ms\n";
    return arrived && elapsed<1500 && player.playbackState()==QMediaPlayer::PausedState ? 0 : 1;
}
