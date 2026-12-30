#include "desktop.h"

namespace window_test {
drop::nearby::Config offline()
{
    return {[] { return QList<drop::nearby::Network>{}; },0};
}

drop::nearby::Config simulatedLan()
{
    drop::nearby::Network net;
    net.ip = asio::ip::make_address_v4("127.0.0.2");
    net.id = "ethernet";
    net.prefix = 8;
    return {[net] { return QList{net}; },0};
}

void restoration(const QString& folder)
{
    QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    prefs.setValue("share/address","127.0.0.1");
    prefs.sync();
    {
        Desktop ui(simulatedLan());
        check(ui.link().isEmpty() && !prefs.contains("share/address"),"discard old local mode");
        ui.controller.start("127.0.0.1");
        QTest::qWait(animationWait);
        check(ui.link().isEmpty() && ui.item("address0")->isVisible(),"invalid address asks for a LAN");
    }
    const auto path = folder+"/restore.txt";
    QFile file(path);
    check(file.open(QIODevice::WriteOnly) && file.write("test")==4,"restore fixture");
    file.close();
    QString id;
    {
        Desktop ui(offline());
        ui.click("power");
        check(ui.link().isEmpty() && !ui.item("shareImage")->property("qr").toBool(),
              "no interface keeps sharing stopped");
        ui.controller.addFiles({QUrl::fromLocalFile(path)});
        check(QTest::qWaitFor([&]{ return ui.controller.shared().size()==1; }),"prepared");
        id = ui.controller.shared().first().toMap()["id"].toString();
    }
    {
        Desktop ui(offline());
        check(ui.controller.shared().size()==1 && ui.controller.shared().first().toMap()["id"]==id &&
              ui.item("more0_0")->isEnabled() && ui.item("noteAction0_0")->isVisible() && !ui.warnings,
              "restored row keeps its identity and enables text actions when ready");
    }
    const QString largeId(24,'L');
    QFile large(folder+"/large.mp4");
    check(large.open(QIODevice::WriteOnly) && large.resize(4*1024*1024),"larger restore fixture");
    large.close();
    const QJsonArray saved{QJsonObject{{"id",id},{"path",path}},
                           QJsonObject{{"id",largeId},{"path",large.fileName()}}};
    prefs.setValue("share/files",QJsonDocument(saved).toJson(QJsonDocument::Compact));
    prefs.sync();
    {
        drop::Controller c(offline());
        // No event loop turn yet. No snapshot has been delivered to the UI.
        const auto initial = c.shared();
        check(initial.size()==2 && initial[0].toMap()["name"]=="restore.txt" &&
              initial[1].toMap()["name"]=="large.mp4" && initial[0].toMap()["restoring"].toBool() &&
              initial[1].toMap()["restoring"].toBool() && c.previewSource(largeId,{}).file.path.isEmpty(),
              "all saved rows appear before disk work completes, without an unpublished preview");
        QList<QVariantList> observed;
        QObject::connect(&c,&drop::Controller::filesChanged,&c,[&] { observed.append(c.shared()); });
        check(QTest::qWaitFor([&] { return !c.session()["preparing"].toInt(); }),"restore completes");
        check(observed.size()==2 && observed[0].size()==2 && observed[1].size()==2 &&
              !observed[0][0].toMap()["restoring"].toBool() && observed[0][1].toMap()["restoring"].toBool() &&
              observed[1][0].toMap()["id"]==id && observed[1][1].toMap()["id"]==largeId &&
              !observed[1][1].toMap()["restoring"].toBool(),"smaller file ready first without reordering");
    }
    {
        drop::Controller c(offline());
        c.remove(largeId);
        check(!prefs.value("share/files").toByteArray().contains(largeId.toLatin1()),
              "cancel a pending restore immediately");
        check(QTest::qWaitFor([&] { return c.shared().size()==1 && !c.session()["preparing"].toInt(); }) &&
              c.shared().first().toMap()["id"]==id &&
              c.previewSource(largeId,{}).file.path.isEmpty(),"old restore events cannot resurrect a cancelled file");
    }
    check(file.remove(),"remove original");
    Desktop ui(offline());
    check(ui.controller.shared().isEmpty() && !prefs.value("share/files").toByteArray().contains(id.toLatin1()),
          "missing original removed");
}

void preferences(const QString& folder)
{
    const auto preferred = QUrl::fromLocalFile(folder+"/default");
    const auto last = QUrl::fromLocalFile(folder+"/last");
    check(QDir().mkdir(preferred.toLocalFile()) && QDir().mkdir(last.toLocalFile()),"test directories");
    QFile file(folder+"/fixture.txt");
    check(file.open(QIODevice::WriteOnly) && file.write("test")==4,"LAN fixture");
    file.close();
    {
        Desktop ui(simulatedLan(),true);
        ui.window->resize(916,654);
        auto& c = ui.controller;
        check(c.closeAction().isEmpty(),"no close action before the first choice");
        Desktop other(offline(),true);
        ui.click("closeWindow");
        ui.settle("qml-first-close");
        check(ui.window->isVisible() && ui.item("chooseQuit")->isVisible(),"close options");
        const auto geometry = ui.window->geometry();
        const auto link = ui.link();
        ui.click("chooseTray");
        ui.checkMotion(QQuickItem::BottomRight,"qml-tray-hide");
        ui.waitHidden();
        check(c.closeAction()=="tray" && ui.link()==link,"hide to tray keeps sharing");
        if (QGuiApplication::platformName()=="offscreen") {
            other.click("maximizeWindow");
            other.waitWindowState(QWindow::Maximized);
        }
        other.click("closeWindow");
        other.waitHidden();
        check(other.controller.closeAction()=="tray","already running window skips first-close prompt");
        ui.restoreFromTray();
        check(ui.window->geometry()==geometry && ui.link()==link,"restore keeps geometry and session");
        ui.click("closeWindow");
        ui.checkMotion(QQuickItem::BottomRight,"qml-tray-repeat");
        ui.restoreFromTray();
        QTest::qWait(animationWait);
        check(ui.window->isVisible(),"restore during hide cancels pending hide");
        ui.menuAction("preferences");
        ui.settle("qml-tray-settings");
        ui.click("networkTab");
        ui.settle("qml-network");
        const auto httpsRow = ui.item("httpsSwitch");
        const auto http2Row = ui.item("http2Switch");
        check(httpsRow->property("text")=="启用加密传输" &&
              httpsRow->property("description").toString().contains("设备发现"),"encryption covers discovery");
        check(http2Row->y()>=httpsRow->y()+httpsRow->height() &&
              http2Row->x()==httpsRow->x() && http2Row->width()==httpsRow->width(),
              "HTTPS and HTTP/2 use two full-width rows");
        check(ui.item("speedLimit")->property("text")=="0" && !c.https() && c.http2() &&
              ui.item("http2Switch")->property("checked").toBool() && ui.item("http2SwitchMark")->isVisible() &&
              c.proxy()["mode"]=="system","network defaults");
        check(c.downloads.maxTransfers()==3,"default download limit");
        ui.click("moreTransfers");
        check(c.downloads.maxTransfers()==4 && ui.item("maxTransfers")->property("text")=="4",
              "increase concurrent file limit");
        auto transfers = ui.item("maxTransfers");
        const auto maximum = c.downloads.transferLimit();
        auto enterCount = [&](QString digits, Qt::Key finish, int expected) {
            transfers->forceActiveFocus();
            QTest::keyClick(ui.window,Qt::Key_A,Qt::ControlModifier);
            QTest::keyClick(ui.window,Qt::Key_Backspace);
            for (auto digit : digits) QTest::keyClick(ui.window,Qt::Key(digit.unicode()));
            QTest::keyClick(ui.window,finish);
            check(c.downloads.maxTransfers()==expected &&
                  transfers->property("text").toString()==QString::number(expected),"commit download count");
        };
        enterCount("0",Qt::Key_Return,1);
        check(!ui.item("fewerTransfers")->isEnabled(),"minimum count disables decrement");
        enterCount("",Qt::Key_Tab,1);
        enterCount("5",Qt::Key_Up,6);
        enterCount("5",Qt::Key_Down,4);
        enterCount("004",Qt::Key_Return,4);
        enterCount("999",Qt::Key_Return,maximum);
        check(!ui.item("moreTransfers")->isEnabled(),"CPU limit disables increment");
        ui.click("fewerTransfers");
        check(c.downloads.maxTransfers()==maximum-1 &&
              transfers->property("text").toString()==QString::number(maximum-1),"step after typed input");
        enterCount(QString::number(maximum),Qt::Key_Tab,maximum);
        check(ui.item("httpsSwitchState")->property("text")=="已关闭" &&
              !ui.item("httpsSwitchMark")->isVisible() &&
              ui.item("httpsSwitchThumb")->x()==3,"HTTPS visibly off");
        if (shots) {
            c.setTheme("Aurora");
            ui.settle("qml-https-off");
        }
        ui.click("http2Switch");
        check(!c.http2() && !c.https() && !ui.item("http2SwitchMark")->isVisible() &&
              ui.item("http2SwitchState")->property("text")=="已关闭","HTTP/2 independently disabled");
        ui.click("httpsSwitch");
        ui.settle("qml-https-on");
        check(c.https() && ui.item("httpsSwitchState")->property("text")=="已开启" &&
              ui.item("httpsSwitchMark")->isVisible() &&
              ui.item("httpsSwitchThumb")->x()==21,"HTTPS visibly on");
        ui.scrollSettings(true);
        ui.click("proxy_direct");
        auto speed = ui.item("speedLimit");
        speed->forceActiveFocus();
        QTest::keyClick(ui.window,Qt::Key_A,Qt::ControlModifier);
        QTest::keyClick(ui.window,Qt::Key_5);
        QTest::keyClick(ui.window,Qt::Key_0);
        QTest::keyClick(ui.window,Qt::Key_0);
        QTest::keyClick(ui.window,Qt::Key_Tab);
        check(c.speedLimit()==500,"save a speed limit on focus loss");
        {
            drop::Controller restored(offline());
            check(restored.downloads.maxTransfers()==maximum && restored.speedLimit()==500 && restored.https() &&
                  !restored.http2() && restored.proxy()["mode"]=="direct",
                  "saved network preferences");
        }
        enterCount("4",Qt::Key_Return,4);
        ui.click("fewerTransfers");
        ui.click("httpsSwitch");
        ui.click("http2Switch");
        check(c.http2() && !c.https(),"HTTP/2 can be re-enabled");
        ui.scrollSettings(true);
        ui.click("proxy_http");
        ui.settle("qml-network-custom");
        check(ui.item("proxyHost")->isVisible() && c.proxy()["mode"]=="direct","incomplete proxy not applied");
        const auto host = ui.item("proxyHost");
        const auto viewport = ui.item("settingsScroll");
        check(host->mapToItem(viewport,{0,host->height()}).y()<=viewport->height(),
              "expanded proxy editor remains fully visible");
        ui.item("proxyHost")->setProperty("text","localhost");
        ui.item("proxyPort")->setProperty("text","3128");
        QMetaObject::invokeMethod(ui.item("proxyPort"),"editingFinished");
        check(c.proxy()["mode"]=="http" && c.proxy()["host"]=="localhost" && c.proxy()["port"]==3128,
              "manual HTTP proxy");
        ui.click("proxy_system");
        c.setSpeedLimit(0);
        ui.click("generalTab");
        ui.settle("qml-general-again");
        auto startup = ui.item("autoStart");
        check(startup->isVisible() && !startup->property("checked").toBool() && !c.autoStart() &&
              ui.item("autoStartState")->property("text")=="已关闭" && !ui.item("autoStartMark")->isVisible() &&
              !ui.loginItems.contains("RiwoDrop"),"first use does not register startup");
        ui.loginItems.setValue("OtherApp","unrelated");
        ui.click("autoStart");
        ui.settle("qml-startup-on");
        check(startup->property("checked").toBool() && ui.item("autoStartThumb")->x()==21 &&
              ui.item("autoStartState")->property("text")=="已开启" && ui.item("autoStartMark")->isVisible() &&
              ui.loginItems.value("RiwoDrop").toString()=='"'+QDir::toNativeSeparators(QCoreApplication::applicationFilePath())+'"',
              "startup launches the quoted executable");
        check(!ui.find("closeAsk") && ui.item("closeTray")->property("selected").toBool(),
              "settings only offer exit and tray");
        ui.scrollSettings(true);
        ui.click("closeQuit");
        check(c.closeAction()=="quit","change close action");
        c.setCloseAction("ask");
        check(c.closeAction()=="quit","cannot reset close choice to ask");
        ui.click("closeTray");
        c.downloads.setDefaultFolder(preferred);
        check(c.downloads.folder()==preferred,"new default applied");
        c.downloads.chooseFolder(last);
        check(c.downloads.folder()==last && c.downloads.defaultFolder()==preferred,"separate last folder");
        c.setDuration(120);
        ui.click("back");
        QTest::qWait(animationWait);
        check(!ui.find("phoneUpload"),"no separate phone upload action");
        ui.click("lan");
        QTest::qWait(animationWait);
        ui.click("address0");
        check(QTest::qWaitFor([&] {
            return ui.link().startsWith("http://127.0.0.2:") && c.session()["uploads"].toBool();
        }) && !ui.find("confirm"),"selecting one interface starts sharing without a prompt");
        ui.settle("qml-phone-ready");
        check(ui.item("lanIcon")->property("name")=="Network","unknown adapter has a neutral icon");
        check(ui.item("shareImage")->property("qr").toBool() &&
              ui.window->property("tab").toInt()==0,"LAN QR without leaving the share list");
        const auto phoneLink = ui.link();
        ui.click("shareImage");
        ui.settle("qml-phone-code");
        check(ui.item("largeQr")->width()>=300 &&
              ui.item("largeQr")->property("source")==ui.item("shareImage")->property("source"),
              "enlarge the active QR code");
        ui.click("closeQr");
        QTest::qWait(animationWait);
        QNetworkAccessManager client;
        client.setProxy(QNetworkProxy::NoProxy);
        auto get = [&](const QString& path) {
            auto reply = client.get(QNetworkRequest(QUrl(phoneLink+path)));
            check(QTest::qWaitFor([&] { return reply->isFinished(); }) &&
                  reply->error()==QNetworkReply::NoError,"phone page request");
            reply->deleteLater();
            return reply->readAll();
        };
        const auto page = get("");
        check(page.contains("本机分享") && QJsonDocument::fromJson(get("/files")).object()["uploads"].toBool(),
              "scanned page allows uploads immediately");
        const QByteArray prefix = "data:image/png;base64,";
        const auto start = page.indexOf(prefix)+prefix.size();
        const auto png = QByteArray::fromBase64(page.mid(start,page.indexOf('"',start)-start));
        auto art = static_cast<QQuickImageProvider*>(ui.engine.imageProvider("art"));
        auto desktopQr = art->requestImage("qr/"+QUrl::toPercentEncoding(phoneLink),nullptr,{});
        desktopQr.setDevicePixelRatio(1);
        check(!desktopQr.isNull() && QImage::fromData(png,"PNG")==desktopQr,
              "browser QR matches the desktop share image pixel for pixel");
        c.addFiles({QUrl::fromLocalFile(file.fileName())});
        check(QTest::qWaitFor([&] { return c.shared().size()==1; }),"share phone download");
        const auto path = "/get/"+c.shared().first().toMap()["id"].toString();
        check(get("/files").contains("fixture.txt") && get(path)=="test","download from same QR");
        QNetworkRequest photo(QUrl(phoneLink+"/upload?name=%E7%85%A7%E7%89%87%20%2B%201.jpg"));
        photo.setRawHeader("X-Riwo-Client",QByteArray(32,'a'));
        photo.setRawHeader("Origin",phoneLink.section('/',0,2).toUtf8());
        photo.setHeader(QNetworkRequest::ContentTypeHeader,"image/jpeg");
        client.post(photo,QByteArray("photo"));
        check(QTest::qWaitFor([&] { return c.downloads.files().size()==1; }) &&
              c.downloads.files().first().toMap()["name"]=="照片 + 1.jpg" && get("/files").contains("照片 + 1.jpg"),
              "browser publishes share");
        c.allowUploads(false);
        check(QTest::qWaitFor([&] { return !c.session()["uploads"].toBool(); }) && get(path)=="test",
              "download remains available after disabling uploads");
        ui.click("renew");
        check(QTest::qWaitFor([&] { return !ui.link().isEmpty() && ui.link()!=phoneLink; }) &&
              !c.session()["uploads"].toBool(),"renew respects download-only choice");
        const auto renewed = ui.link();
        c.allowUploads(true);
        check(QTest::qWaitFor([&] { return c.session()["uploads"].toBool(); }) &&
              ui.link()==renewed,"allow uploads without invalidating the new link");
        check(c.downloads.files().isEmpty(),"link rotation retires browser shares");
        c.setHttp2(false);
        check(QTest::qWaitFor([&]{ return !ui.link().isEmpty() && ui.link()!=renewed; }) &&
              ui.link().startsWith("http://"),"changing HTTP/2 renews the active sharing link");
        const auto http1Link = ui.link();
        c.setDuration(0);
        check(QTest::qWaitFor([&] { return !ui.link().isEmpty() && ui.link()!=http1Link &&
              c.remaining()==QStringLiteral("不会自动到期"); }),"permanent selection replaces finite link");
        if (shots) {
            ui.window->resize(1080,738);
            QTest::mouseMove(ui.window,{14,14});
            QTest::qWait(2100); // Let the link change notice fade.
            ui.settle("qml-permanent");
            const auto count = ui.item("connectionCount");
            QTest::mouseMove(ui.window,count->mapToScene(count->boundingRect().center()).toPoint());
            QTest::qWait(650);
            ui.shot("qml-connection-tip");
        }
        check(QMetaObject::invokeMethod(other.window,"requestExit"),"tray menu exit");
        other.waitHidden();
        check(!other.warnings,"tray exit QML warnings");
        ui.menuAction("exit");
        ui.waitHidden();
        check(ui.window->property("quitting").toBool(),"menu exit bypasses tray");
        check(!ui.warnings,"settings QML warnings");
    }
    {
        Desktop ui(simulatedLan(),true);
        auto& c = ui.controller;
        check(QTest::qWaitFor([&]{return ui.link().startsWith("http://127.0.0.2:");}) &&
              c.session()["minutes"]==0 && c.remaining()==QStringLiteral("不会自动到期"),
              "permanent duration survives restart");
        const auto forever = ui.link();
        c.setDuration(75);
        check(QTest::qWaitFor([&]{return ui.link()!=forever && !ui.link().isEmpty() &&
              c.remaining().contains("1:1");}),"custom duration replaces permanent link with countdown");
        QSettings durationSettings(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
        check(durationSettings.value("share/minutes").toInt()==75,"custom minutes persisted");
        check(c.shared().size()==1 && c.downloads.files().isEmpty(),"local share restored and excluded");
        check(c.downloads.folder()==last && c.downloads.defaultFolder()==preferred,"folders restored");
        check(c.autoStart(),"startup restored from login items");
        ui.menuAction("preferences");
        QTest::qWait(animationWait);
        ui.item("autoStart")->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(ui.window,Qt::Key_Space);
        check(!c.autoStart() && !ui.item("autoStart")->property("checked").toBool() &&
              !ui.loginItems.contains("RiwoDrop") && ui.loginItems.value("OtherApp")=="unrelated",
              "disabling startup removes only our entry");
    }
    check(QDir().rmdir(last.toLocalFile()),"remove last folder");
    {
        // Simulate a fresh install for the other first-close choice.
        QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
        prefs.remove("ui/closeAction");
        prefs.sync();
        Desktop ui(offline(),true);
        check(!ui.controller.autoStart() && !ui.loginItems.contains("RiwoDrop"),"startup stays disabled");
        check(ui.link().isEmpty() && ui.controller.downloads.folder()==preferred &&
              ui.item("power")->property("text")=="停止分享","missing IP waits for saved interface");
        ui.click("power");
        check(QTest::qWaitFor([&]{ return !ui.controller.session()["running"].toBool(); }),
              "cancel pending restore before the adapter returns");
        check(QDir().mkdir(last.toLocalFile()),"recreate last folder");
        ui.controller.downloads.chooseFolder(last);
        check(QDir().rmdir(last.toLocalFile()),"remove directory before reopening list");
        check(ui.controller.downloads.folder()==preferred,"folder checked on every new list");
        ui.click("closeWindow");
        QTest::qWait(animationWait);
        ui.click("chooseQuit");
        ui.checkMotion(QQuickItem::Center,"qml-first-quit");
        ui.window->close();
        check(ui.window->isVisible(),"repeated close does not bypass exit animation");
        ui.waitHidden();
        check(ui.controller.closeAction()=="quit","first close quit");
    }
    check(QDir().rmdir(preferred.toLocalFile()),"remove default folder");
    Desktop ui(simulatedLan(),true);
    check(ui.link().isEmpty() && !ui.controller.session()["running"].toBool(),
          "manual stop while offline prevents restoring after restart");
    check(ui.controller.downloads.folder()==drop::Downloads().folder(),"system folder fallback");
    ui.click("closeWindow");
    ui.checkMotion(QQuickItem::Center,"qml-repeat-quit");
    ui.waitHidden();
}
} // namespace window_test
