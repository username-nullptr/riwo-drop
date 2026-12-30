#include "desktop.h"

namespace window_test {
void videoPreview(const QString& folder, const QString& fixture)
{
    Desktop ui(simulatedLan());
    auto& c = ui.controller;
    const auto path = folder+"/colors.mp4";
    // Six seconds of silent H.264, switching from red to blue halfway.
    // Pad with a valid MP4 free box to exercise large-file streaming.
    check(QFile::copy(fixture,path),"copy video fixture");
    QFile clip(path);
    check(clip.open(QIODevice::Append) && clip.write("\0\0\0\0free",8)==8 &&
          clip.resize(32*1024*1024+1024),"large video fixture");
    clip.close();
    c.addFiles({QUrl::fromLocalFile(path)});
    check(QTest::qWaitFor([&]{return c.shared().size()==1;}),"video prepared");
    const auto row = c.shared().first().toMap();
    check(row["videoType"]=="video/mp4" && !row["textFile"].toBool(),"video classification");
    const auto bytes = clip.size();
    check(c.previewSource(row["id"].toString(),{}).file.path==path,"video uses the original file directly");
    QTest::qWait(animationWait);
    auto player = ui.engine.findChild<drop::VideoPlayback*>();
    check(player,"video controller");
    auto open = [&]() {
        check(QTest::qWaitFor([&]{ return ui.find("videoPreview")!=nullptr; }),"video component loaded");
        const bool started = QTest::qWaitFor([&]{
            return player->failed() ||
                   (player->playing() && player->position()>0 && player->videoSink() &&
                    player->videoSink()->videoFrame().isValid());
        },8000);
        check(started && !player->failed(),"video autoplays and decodes frames");
        const auto textures = qgetenv("RIWODROP_TEST_TEXTURES");
        if (textures=="1")
            check(player->videoSink()->videoFrame().handleType()==QVideoFrame::RhiTextureHandle,
                  "native renderer receives a shared video texture");
        else if (textures=="0")
            check(player->videoSink()->videoFrame().handleType()==QVideoFrame::NoHandle,
                  "fallback playback does not depend on shared textures");
        QTest::qWait(animationWait);
        return ui.item("videoPreview")->property("mediaUrl").toUrl();
    };
    auto close = [&] {
        QSignalSpy stopped(player,&drop::VideoPlayback::released);
        ui.click("closePreview");
        check(!player->videoSink(),"detach the video before the exit transition");
        check(QTest::qWaitFor([&]{return !stopped.isEmpty() && !ui.find("videoPreview");}),
              "closing releases player and unloads the view");
    };
    QTest::mouseDClick(ui.window,Qt::LeftButton,Qt::NoModifier,
                       ui.item("fileRow0_0")->mapToScene({85,30}).toPoint());
    check(open().isLocalFile() && ui.link().isEmpty(),"play original offline");
    auto resume = ui.item("videoResume");
    auto screen = ui.item("videoOutput");
    auto showsBlue = [&] {
        auto sink = player->videoSink();
        if (!sink || !sink->videoFrame().isValid()) return false;
        if (!sink->rhi()) return sink->videoFrame().toImage().pixelColor(0,0).blue()>160;
        // Inspect the rendered picture away from the central play button.
        // Converting a live GPU frame on the GUI thread creates another QRhi
        // that can race the scene graph's texture conversion in Qt 6.5.
        const auto rect = screen->property("contentRect").toRectF();
        const auto point = screen->mapToScene(rect.center()-QPointF(rect.width()*.25,0));
        const auto image = ui.window->grabWindow();
        const auto pixel = (point*image.devicePixelRatio()).toPoint();
        return image.valid(pixel) && image.pixelColor(pixel).blue()>160;
    };
    auto picture = screen->mapToScene({screen->width()*.3,screen->height()/2}).toPoint();
    check(!resume->isVisible(),"no resume overlay during playback");
    QTest::mouseClick(ui.window,Qt::LeftButton,Qt::NoModifier,picture);
    QTest::qWait(QApplication::doubleClickInterval()+50);
    check(player->playing() && !resume->isVisible(),"single picture click keeps playing");
    QTest::mouseDClick(ui.window,Qt::LeftButton,Qt::NoModifier,picture);
    check(QTest::qWaitFor([&]{return player->paused() && resume->isVisible();}),"double click pauses video");
    check(QLineF(resume->mapToScene(resume->boundingRect().center()),
                 screen->mapToScene(screen->boundingRect().center())).length()<1,
          "resume control is centered over the picture");
    ui.settle("qml-video-paused");
    QTest::mouseClick(ui.window,Qt::LeftButton,Qt::NoModifier,picture);
    QTest::qWait(QApplication::doubleClickInterval()+50);
    check(player->paused() && resume->isVisible(),"single click outside the center keeps video paused");
    QTest::mouseDClick(ui.window,Qt::LeftButton,Qt::NoModifier,picture);
    check(QTest::qWaitFor([&]{return player->playing() && !resume->isVisible();}),"double click resumes video");
    ui.click("videoToggle");
    check(QTest::qWaitFor([&]{return player->paused() && resume->isVisible();}),"pause with toolbar");
    auto seek = ui.item("videoSeek");
    check(seek->isEnabled(),"seek available");
    auto at = [&](qreal ratio) {
        return seek->mapToScene({seek->width()*ratio,seek->height()/2}).toPoint();
    };
    auto thumb = [&] { return seek->property("position").toReal(); };
    QTest::mouseClick(ui.window,Qt::LeftButton,Qt::NoModifier,at(.7));
    check(thumb()>.65 && player->position()>3000,"paused seek holds its target immediately");
    check(QTest::qWaitFor([&]{return !player->seeking() && showsBlue();}),
          "paused seek displays the blue frame");
    ui.click("videoResume");
    check(QTest::qWaitFor([&]{return player->playing() && !resume->isVisible();}),"single click on center button resumes video");
    auto drag = [&](qreal from,qreal to) {
        seek = ui.item("videoSeek");
        QTest::mousePress(ui.window,Qt::LeftButton,Qt::NoModifier,at(from));
        for (int i=1; i<=12; ++i) {
            const qreal progress = from+(to-from)*i/12;
            QTest::mouseMove(ui.window,at(progress),2);
            QTest::qWait(14);
            check(std::abs(thumb()-progress)<.035 && !player->seeking(),"drag follows the pointer without decoding intermediate targets");
        }
        const auto held = thumb();
        QTest::mouseRelease(ui.window,Qt::LeftButton,Qt::NoModifier,at(to));
        check(std::abs(thumb()-held)<.005,"release keeps the thumb at the drag target");
        for (int i=0; i<12; ++i) {
            QTest::qWait(12);
            check(std::abs(thumb()-held)<.08,"old clock events cannot undo the seek");
        }
        check(QTest::qWaitFor([&]{ return !player->seeking() && player->playing(); }),"seek resumes playback");
    };
    drag(.7,.18);
    player->seek(4400);
    player->seek(900);
    player->seek(3900);
    check(QTest::qWaitFor([&] { return !player->seeking() && player->position()>=3700 && showsBlue(); }),
        "rapid seeks land on the last requested frame");
    close();

    ui.startLan();
    drop::Item item{row["id"].toString(),"colors.mp4",row["sha"].toString(),bytes};
    item.videoType = row["videoType"].toString();
    drop::Remote remote{item,QUrl(ui.link()),"peer"};
    QNetworkAccessManager reader;
    reader.setProxy(QNetworkProxy::NoProxy);
    QNetworkRequest get(remote.readUrl("play"));
    get.setRawHeader("Range","bytes=0-1023");
    reader.get(get);
    reader.get(get);
    check(QTest::qWaitFor([&] {
        return ui.item("readerCount0")->property("text")=="1" &&
               ui.item("readerCount0")->property("tip")=="1 个节点正在访问";
    }),"two ranges from one client count as one node");
    ui.click("readerCount0");
    QTest::qWait(animationWait);
    check(!ui.item("readerList")->property("interactive").toBool(),"reader details use desktop scrolling");
    check(ui.item("closeReaders")->isVisible() && ui.item("readerTitle")->property("text")=="1 个节点正在访问" &&
          !c.readers().value(item.id).toList().first().toMap()["ip"].toString().isEmpty(),"open reader details");
    ui.settle("qml-readers");
    ui.click("closeReaders");
    QTest::qWait(animationWait);
    QTest::mouseDClick(ui.window,Qt::LeftButton,Qt::NoModifier,
                       ui.item("fileRow0_0")->mapToScene({85,30}).toPoint());
    open();
    reader.get(get);
    check(QTest::qWaitFor([&] {
        return ui.item("previewReaders")->property("text")=="1" &&
               ui.item("previewReaders")->property("glyph")=="Nodes" &&
               ui.item("previewReaders")->property("tip")==ui.item("readerCount0")->property("tip");
    }),"preview displays the same reader count");
    ui.click("previewReaders");
    QTest::qWait(animationWait);
    ui.click("closeReaders");
    check(QTest::qWaitFor([&] { return c.readers().isEmpty(); }),"finished readers time out");
    check(!ui.item("readerCount0")->isVisible() && !ui.item("previewReaders")->isVisible(),
          "expired readers disappear from both views");
    close();
    c.downloads.setAvailable({remote});
    ui.click("tab1");
    QTest::qWait(animationWait);
    ui.click("more1_0");
    QTest::qWait(animationWait);
    ui.click("previewFile");
    check(open().scheme()=="http" && c.downloads.finished().isEmpty() &&
          c.downloads.active().isEmpty(),"stream without saving a download");
    drag(.1,.77);
    player->seek(3500);
    check(QTest::qWaitFor([&] { return !player->seeking() && player->position()>=3400; }),"mark resume position");
    c.downloads.setAvailable({},drop::CatalogChange::Offline);
    check(!player->videoSink() && ui.item("playbackInterruption")->property("text").toString().contains("等待"),
          "offline releases player and waits");
    c.downloads.setAvailable({remote});
    const auto reopened = open();
    check(reopened.query().contains(item.sha) &&
          QTest::qWaitFor([&] { return !player->seeking() && player->position()>=3300; },1800),
          "same version reopens at saved position");
    auto newer = remote;
    newer.file.sha = QString(64,'b');
    c.downloads.setAvailable({newer});
    check(!player->videoSink() && ui.item("openLatest")->isVisible(),"updated media stops and offers explicit reopen");
    ui.checkProtection("openLatest","notice");
    ui.click("closePreview");
    QTest::qWait(animationWait);
    c.setHttps(true);
    check(QTest::qWaitFor([&]{return ui.link().startsWith("https://");}),"encrypted playback link");
    auto encrypted = remote;
    encrypted.base = QUrl(ui.link());
    encrypted.network.encryptedOnly = true;
    encrypted.fingerprint = c.session()["fingerprint"].toByteArray();
    c.downloads.setAvailable({encrypted});
    QTest::qWait(animationWait);
    ui.click("more1_0");
    QTest::qWait(animationWait);
    ui.click("previewFile");
    check(open().scheme()=="https","stream pinned HTTPS media through Riwo");
    close();
    c.setHttps(false);
    check(QTest::qWaitFor([&]{return ui.link().startsWith("http://");}),"restore plain link");
    remote.base = QUrl(ui.link());
    QTcpServer stalled;
    check(stalled.listen(QHostAddress::LocalHost),"listen for a stalled video request");
    auto waiting = remote;
    waiting.base = QUrl("http://127.0.0.1:"+QString::number(stalled.serverPort()));
    c.downloads.setAvailable({waiting});
    QTest::qWait(animationWait);
    ui.click("more1_0");
    QTest::qWait(animationWait);
    ui.click("previewFile");
    check(QTest::qWaitFor([&]{return stalled.hasPendingConnections() && ui.find("videoPreview");}),
          "player starts the network request");
    auto client = stalled.nextPendingConnection();
    QTest::qWait(animationWait);
    // Let the server remain silent throughout the closing animation.
    check(!ui.item("videoResume")->isVisible(),"the loading player is not paused");
    QSignalSpy released(player,&drop::VideoPlayback::released);
    QElapsedTimer closing;
    closing.start();
    ui.click("closePreview");
    check(!player->videoSink() && QTest::qWaitFor([&]{return !ui.find("videoPreview");},1000) &&
          closing.elapsed()<1000,"close while the video probe is stalled");
    client->abort();
    stalled.close();
    check(QTest::qWaitFor([&]{return !released.isEmpty();},6000),"stalled decoder released in background");
    c.downloads.setAvailable({remote});
    const auto received = folder+"/received";
    check(QDir().mkpath(received),"separate video download folder");
    c.downloads.setDefaultFolder(QUrl::fromLocalFile(received));
    c.downloads.start(remote.key());
    check(QTest::qWaitFor([&]{return c.downloads.finished().size()==1;},8000),"download video");
    c.power();
    c.downloads.setAvailable({});
    ui.click("tab3");
    QTest::qWait(animationWait);
    QTest::mouseDClick(ui.window,Qt::LeftButton,Qt::NoModifier,
                       ui.item("fileRow3_0")->mapToScene({85,30}).toPoint());
    check(open().toLocalFile()==received+"/colors.mp4" && ui.link().isEmpty(),"play downloaded video offline");
    close();
    check(!ui.warnings,"video QML warnings");
}
} // namespace window_test
