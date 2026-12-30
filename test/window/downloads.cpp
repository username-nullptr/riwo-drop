#include "desktop.h"

namespace window_test {
void progressActions(const QString& folder)
{
    Desktop ui(offline());
    const auto originalTheme = ui.controller.theme();
    if (shots) ui.controller.setTheme("Aurora");
    QTcpServer sender;
    check(sender.listen(QHostAddress::LocalHost),"slow sender");
    int requests = 0;
    QObject::connect(&sender,&QTcpServer::newConnection,&sender,[&] {
        while (auto socket=sender.nextPendingConnection()) {
            QObject::connect(socket,&QTcpSocket::readyRead,socket,[socket,&requests] {
                if (!socket->peek(8192).contains("\r\n\r\n")) return;
                const auto request = socket->readAll().toLower();
                if (request.contains("range: bytes=200-"))
                    socket->write("HTTP/1.1 206 Partial Content\r\nContent-Range: bytes 200-599/600\r\nContent-Length: 400\r\n\r\n");
                else if (request.contains("range: bytes=100-"))
                    socket->write("HTTP/1.1 206 Partial Content\r\nContent-Range: bytes 100-599/600\r\nContent-Length: 500\r\n\r\n");
                else
                    socket->write("HTTP/1.1 200 OK\r\nContent-Length: 600\r\n\r\n");
                socket->write(QByteArray(100,'a'));
                ++requests;
            });
        }
    });
    auto& downloads = ui.controller.downloads;
    downloads.setDefaultFolder(QUrl::fromLocalFile(folder));
    drop::Item item{QString(24,'s'),"slow.txt",QString(64,'a'),600,{},"Workstation"};
    item.textFile = true;
    drop::Remote remote{item,QUrl("http://127.0.0.1:"+QString::number(sender.serverPort())),"host"};
    downloads.setAvailable({remote});
    ui.click("tab1");
    QTest::qWait(animationWait);
    ui.click("quickDownload0");
    check(QTest::qWaitFor([&]{return downloads.progress()["current"].toLongLong()==100;}),"shortcut starts download");
    ui.click("tab2");
    auto speed = [&](const QString& name) { return ui.item(name)->property("text").toString(); };
    auto rate = [&](const QString& name) { return speed(name).section(' ',1,1).toInt(); };
    QTest::qWait(animationWait);
    check(QTest::qWaitFor([&] { return rate("fileSpeed2_0")>0; }) &&
          speed("fileSpeed2_0")==speed("totalDownloadSpeed") && ui.item("totalDownloadSpeed")->isVisible(),
          "download rate below the tab and beside the active file");
    ui.shot("qml-progress");
    check(QTest::qWaitFor([&] { return speed("fileSpeed2_0")=="↓ 0 B/s"; }) &&
          speed("totalDownloadSpeed")=="↓ 0 B/s","a stalled download returns to zero");
    auto state = [&] { return ui.item("fileState2_0")->property("text").toString(); };
    check(state().contains("16.7%"),"one decimal percent");
    auto doubleClick = [&] {
        auto pos = ui.item("fileRow2_0")->mapToScene({85,30}).toPoint();
        QTest::mouseDClick(ui.window,Qt::LeftButton,Qt::NoModifier,pos);
    };
    doubleClick();
    check(QTest::qWaitFor([&]{return downloads.progress()["paused"].toBool();}),"double-click pause");
    ui.settle("qml-paused");
    check(!ui.item("fileSpeed2_0")->isVisible() && !ui.item("totalDownloadSpeed")->isVisible(),
          "paused file leaves the rate total");
    check(state().contains("16.7%") && ui.item("togglePause2_0")->property("glyph")=="Start" &&
          ui.item("togglePause2_0")->property("tip")=="继续下载","paused progress");
    ui.click("togglePause2_0");
    check(QTest::qWaitFor([&]{return requests==2 && state().contains("33.3%");}),"resume at offset");
    check(QTest::qWaitFor([&]{ return rate("fileSpeed2_0")>0; }) && rate("fileSpeed2_0")<=223,
          "resume measures the new 100 bytes only");
    ui.click("togglePause2_0");
    check(QTest::qWaitFor([&]{return downloads.progress()["paused"].toBool();}),"pause button");
    QTest::qWait(animationWait);
    doubleClick();
    check(QTest::qWaitFor([&]{return requests==3 && state().contains("50.0%");}),"double-click resume");
    check(ui.item("togglePause2_0")->property("glyph")=="Pause","pause glyph");
    QSignalSpy failures(&downloads,&drop::Downloads::failed);
    ui.click("more2_0");
    ui.settle("qml-cancel-menu");
    ui.click("cancelDownload");
    check(QTest::qWaitFor([&]{return downloads.active().isEmpty();}) && failures.empty() && !ui.warnings,
          "user cancellation is silent");
    check(!downloads.files().first().toMap()["failed"].toBool(),"cancel returns to not downloaded");

    QList<drop::Remote> batch;
    for (int i=0; i<51; ++i) {
        auto entry = remote;
        entry.file.id = QString::number(i).rightJustified(24,'0');
        entry.file.sha = QString::number(i,16).rightJustified(64,'0');
        entry.file.name = "file-"+QString::number(i)+".txt";
        batch.append(entry);
    }
    downloads.setMaxTransfers(2);
    downloads.setAvailable(batch);
    ui.click("tab1");
    QTest::qWait(animationWait);
    ui.click("downloadAll");
    check(QTest::qWaitFor([&] { return requests==5 && downloads.active().size()==51; }),
          "all pages enqueued, two downloads started");
    check(QTest::qWaitFor([&] { return rate("fileSpeed1_0")>0 && rate("fileSpeed1_1")>0; }) &&
          rate("totalDownloadSpeed")==rate("fileSpeed1_0")+rate("fileSpeed1_1") &&
          !ui.item("fileSpeed1_2")->isVisible() && ui.item("totalDownloadSpeed")->isVisible(),
          "external list shows per-file rates and the tab sums only active transfers");
    ui.shot("qml-queue");
    check(!ui.item("downloadAll")->isEnabled() &&
          ui.item("fileState1_0")->property("text").toString().contains("16.7%") &&
          ui.item("fileState1_1")->property("text").toString().contains("16.7%") &&
          ui.item("fileState1_2")->property("text").toString().contains("排队中 · 1"),
          "independent live progress and queue position");
    downloads.setAvailable({});
    check(QTest::qWaitFor([&] { return downloads.active().isEmpty(); }),"clear revoked batch");
    check(!ui.item("totalDownloadSpeed")->isVisible() && !ui.warnings,"clear revoked download rates");
    if (shots) ui.controller.setTheme(originalTheme);
}
} // namespace window_test
