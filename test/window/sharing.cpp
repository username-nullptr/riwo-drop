#include "desktop.h"

namespace window_test {
void exercise()
{
    auto config = simulatedLan();
    auto first = config.interfaces().first(), second = first, mobile = first;
    first.id = "ethernet";
    second.id = "wifi";
    mobile.id = "cellular";
    first.type = drop::nearby::InterfaceType::Ethernet;
    second.type = drop::nearby::InterfaceType::Wifi;
    mobile.type = drop::nearby::InterfaceType::Cellular;
    second.ip = asio::ip::make_address_v4("127.0.0.3");
    mobile.ip = asio::ip::make_address_v4("127.0.0.4");
    QList adapters{first,second,mobile};
    config.interfaces = [&adapters] { return adapters; };
    config.discoveryIntervalMs = 200;
    Desktop ui(config);
    auto& c = ui.controller;
    check(c.theme()=="Dark" && c.language()=="zh_CN","defaults");
    check(ui.window->flags().testFlag(Qt::FramelessWindowHint),"custom title bar");
    check(ui.link().isEmpty() && !ui.find("local") && !ui.item("previewShare")->isEnabled() &&
          !ui.find("uploads"),"no upload switch before starting LAN sharing");
    check(!c.session().contains("local") && c.session()["address"].toString().isEmpty(),"no local mode");
    const auto lanIcon = [&] { return ui.item("lanIcon")->property("name").toString(); };
    check(lanIcon()=="Network","neutral icon before selection");
    const auto status = [&] { return ui.item("networkStatus")->property("text").toString(); };
    const auto details = [&] { return ui.item("networkDetails")->property("text").toString(); };
    const auto picture = ui.item("shareImage");
    const auto checkShareMotion = [&](bool starting) {
        const auto items = {ui.item("networkStatus"),ui.item("networkDetails"),picture};
        const auto fading = [&](bool qr) {
            return picture->property("qr").toBool()==qr && picture->scale()<1 &&
                   std::ranges::all_of(items,[](auto item) { return item->opacity()>0 && item->opacity()<1; });
        };
        check(QTest::qWaitFor([&] { return fading(!starting); },500),
              "old sharing status and artwork fade out together");
        check(!picture->property("canZoom").toBool(),"outgoing QR cannot be opened");
        check(QTest::qWaitFor([&] { return fading(starting) && picture->opacity()>.5; },500),
              "new sharing status and artwork fade in together");
        ui.shot(starting ? "qml-sharing-start" : "qml-sharing-stop");
        check(QTest::qWaitFor([&] {
            return picture->scale()==1 && picture->property("canZoom").toBool()==starting &&
                   std::ranges::all_of(items,[](auto item) { return item->opacity()==1; });
        },500),"sharing transition settles");
    };
    const auto controls = ui.item("sharingControls");
    check(status()=="分享已停止" && details().contains("3 个可用地址") &&
          ui.item("power")->parentItem()==controls && controls->isAncestorOf(ui.item("duration")),
          "stopped LAN status and power grouped with duration");
    const auto count = ui.item("connectionCount");
    check(count->property("text")=="0" && count->parentItem()->property("summary")=="0 个连接",
          "connection count uses a numeric label and a descriptive hint");
    const auto power = ui.item("power");
    const auto duration = ui.item("duration");
    const auto picker = duration->mapRectToItem(controls,duration->boundingRect());
    check(picker.right()<power->x() && power->width()<controls->width()/2 &&
          qAbs(picker.center().y()-power->y()-power->height()/2)<=1,
          "compact sharing action beside the duration picker");
    ui.settle("qml-home");
    ui.click("power");
    QTest::qWait(animationWait);
    check(ui.item("address0")->property("text")=="127.0.0.2" &&
          ui.item("address1")->property("text")=="127.0.0.3" &&
          ui.item("address2")->property("text")=="127.0.0.4" && !ui.find("address3"),
          "only individual network choices");
    check(ui.link().isEmpty(),"opening the network menu does not start sharing");
    adapters.clear();
    check(QTest::qWaitFor([&]{
        auto row = ui.find("address0");
        return row && !row->isEnabled() && row->property("text")=="暂无可用网络";
    }),"open menu shows a disabled empty state");
    adapters = {first,second,mobile};
    check(QTest::qWaitFor([&]{
        auto row = ui.find("address1");
        return row && row->isEnabled() && row->property("text")=="127.0.0.3";
    }),"open menu updates after hotplug");
    ui.settle("qml-hotplug");
    ui.click("address1");
    check(QTest::qWaitFor([&]{ return lanIcon()=="Wifi" && ui.link().startsWith("http://127.0.0.3:"); }),
          "wireless adapter icon");
    checkShareMotion(true);
    ui.shot("qml-network-wifi");
    check(!ui.find("scanAddress") && status().contains("App 分享中 · 3 个地址") && details().contains("Wi-Fi") && details().contains("127.0.0.3:") &&
          !details().contains("/s/") && ui.item("power")->property("text")=="停止分享",
          "show the bound Wi-Fi endpoint without the sharing token");
    const auto qr = ui.item("shareImage")->property("source").toUrl();
    check(ui.item("url")->property("text")==ui.link() && qr.path(QUrl::FullyDecoded)=="/qr/"+ui.link(),
          "QR and displayed URL use the same direct IP");
    ui.click("copyLink");
    check(QGuiApplication::clipboard()->text()==ui.link(),"copy the scannable URL");
    ui.click("lan");
    QTest::qWait(animationWait);
    check(ui.item("address1")->property("checked").toBool(),"current adapter marked");
    ui.click("address0");
    check(QTest::qWaitFor([&]{ return lanIcon()=="Ethernet" && ui.link().startsWith("http://127.0.0.2:"); }),
          "wired adapter icon");
    QTest::qWait(animationWait);
    ui.click("lan");
    ui.settle("qml-network-ethernet");
    ui.click("address2");
    check(QTest::qWaitFor([&]{ return lanIcon()=="Cellular" && ui.link().startsWith("http://127.0.0.4:"); }),
          "cellular adapter icon");
    ui.settle("qml-network-cellular");
    ui.click("lan");
    QTest::qWait(animationWait);
    ui.click("address0");
    check(QTest::qWaitFor([&]{ return lanIcon()=="Ethernet" && ui.item("lan")->property("text")=="127.0.0.2"
                                     && QUrl(ui.link()).host()=="127.0.0.2"; }),
          "switch back to the selected Ethernet address");
    const auto original = ui.link();
    QTest::qWait(animationWait);
    ui.click("duration");
    ui.checkMenu("durations","minutes15");
    ui.checkCorners(true);
    ui.click("minutes30");
    QTest::qWait(animationSample);
    auto menu = ui.window->findChild<QObject*>("durations");
    check(menu->property("visible").toBool() && menu->property("opacity").toReal()<1,"popup exit");
    QTest::qWait(animationWait - animationSample);
    check(!menu->property("visible").toBool(),"closed duration list");
    ui.window->resize(1596,738);
    ui.settle("qml-wide");
    check(ui.item("banner")->width()>1100 && ui.item("banner")->height()<=90,"wide banner layout");
    ui.window->resize(916,654);
    ui.settle("qml-compact");
    check(ui.item("banner")->width()>=500 && ui.item("banner")->width()<540,"compact layout");
    check(ui.item("banner")->height()<=90 && ui.item("filePane")->height()>=425,"compact drop area leaves room for files");
    ui.window->resize(1080,738);
    QTest::qWait(50);
    ui.menuAction("preferences");
    check(ui.window->property("settingsOpen").toBool(),"settings navigation");
    QTest::qWait(animationSample);
    auto offset = ui.item("settingsPage")->x();
    check(offset>0 && offset<ui.window->width(),"transition intermediate frame");
    ui.shot("qml-transition");
    QTest::qWait(animationWait - animationSample);
    check(ui.item("settingsPage")->x()==0,"transition finished");
    ui.shot("qml-settings");
    ui.switchTheme("Light");
    check(c.theme()=="Light","light");
    ui.shot("qml-light-settings");
    ui.click("generalTab");
    ui.click("back");
    ui.window->resize(1596,738);
    ui.settle("qml-light");

    QTemporaryDir tmp;
    QFile file(tmp.filePath("旅行清单.txt"));
    check(file.open(QIODevice::WriteOnly) && file.write("hello")==5,"file fixture");
    file.close();
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(file.fileName())});
    ui.window->resize(1180,800);
    c.setTheme("Aurora");
    QTest::qWait(animationWait);
    auto plane = ui.item("paperPlane");
    auto hint = ui.item("dropHint");
    auto banner = ui.item("banner");
    auto bannerImage = [&] {
        const auto frame = ui.window->grabWindow();
        const qreal scale = qreal(frame.width())/ui.window->width();
        const auto area = banner->mapRectToScene(banner->boundingRect());
        return frame.copy(QRectF(area.topLeft()*scale,area.size()*scale).toAlignedRect());
    };
    const auto rest = plane->position();
    if (shots) check(bannerImage().save("qml-flight.png"),"idle banner snapshot");
    QDragEnterEvent hover({240,170},Qt::CopyAction,&mime,Qt::LeftButton,Qt::NoModifier);
    QGuiApplication::sendEvent(ui.window,&hover);
    check(QTest::qWaitFor([&] { return hint->opacity()==1 && plane->y()<rest.y(); },600),
          "drag lifts the plane and reveals the drop hint");
    const auto dragging = bannerImage();
    if (shots) check(dragging.save("qml-flight-drag.png"),"drag banner snapshot");
    check(QTest::qWaitFor([&] { return bannerImage()!=dragging; },500),"flight path moves during drag");
    QDragLeaveEvent leave;
    QGuiApplication::sendEvent(ui.window,&leave);
    check(QTest::qWaitFor([&] { return hint->opacity()==0 && plane->position()==rest; },600) &&
          c.shared().isEmpty(),"leaving restores the idle banner without adding a file");

    c.setTheme("Light");
    ui.window->resize(916,654);
    ui.settle("qml-flight-compact");
    const auto compactRest = plane->position();
    QDragEnterEvent enter({240,170},Qt::CopyAction,&mime,Qt::LeftButton,Qt::NoModifier);
    QGuiApplication::sendEvent(ui.window,&enter);
    check(enter.isAccepted() && QTest::qWaitFor([&] { return plane->y()<compactRest.y(); },500) &&
          (!hint->isVisible() || (hint->x()>0 && hint->x()+hint->width()<plane->x())),
          "compact drag keeps the actions clear of the hint");
    QDropEvent drop({240,170},Qt::CopyAction,&mime,Qt::LeftButton,Qt::NoModifier);
    QGuiApplication::sendEvent(ui.window,&drop);
    check(drop.isAccepted(),"drop");
    check(QTest::qWaitFor([&] { return plane->position()==compactRest; },600),"drop restores the plane");
    check(QTest::qWaitFor([&] {return c.shared().size()==1;}),"shared file");
    ui.click("note");
    ui.settle("qml-note");
    ui.item("noteInput")->setProperty("text",QString("note line\n").repeated(60));
    QTest::qWait(80);
    ui.checkTextWheel("noteScroll");
    ui.item("noteInput")->setProperty("text","文字内容");
    ui.click("addNote");
    check(QTest::qWaitFor([&] {return c.shared().size()==2;}),"note");
    ui.settle("qml-files");
    struct Locale { const char *code,*choose,*added; };
    for (auto locale : std::array<Locale,6>{{
        {"zh_TW","選擇檔案","已加入"},{"en","Choose files","Added"},
        {"ru","Выбрать файлы","Добавлено"},{"ko","파일 선택","추가됨"},
        {"ja","ファイル選択","追加しました"},{"zh_CN","选择文件","已添加"}
    }}) {
        ui.menuAction("preferences");
        QTest::qWait(animationWait);
        c.setLanguage(locale.code);
        check(ui.item("languagePicker")->property("currentValue")==locale.code,"language picker reflects change");
        check(c.language()==locale.code,"language");
        check(ui.item("choose")->property("text").toString()==locale.choose,"QML translation");
        check(c.history().first().contains(locale.added),"history translation");
        check(c.history()[1].endsWith("旅行清单.txt"),"untranslated filename");
        if (shots) ui.settle("qml-settings-"+QString(locale.code));
        if (QString(locale.code)=="zh_CN") {
            ui.switchTheme("Dark");
        }
        ui.click("back");
        ui.settle("qml-home-"+QString(locale.code));
        check(ui.link()==original && c.shared().size()==2,"retained session");
        auto menuButton = ui.item("menuButton");
        check(menuButton->mapToScene(QPointF(menuButton->width(),0)).x() <
              ui.item("minimizeWindow")->mapToScene({0,0}).x(),"window controls have reserved space");
    }
    check(ui.item("quickUnshare0")->isVisible(),"unshare shortcut");
    check(!ui.find("receive") && c.downloads.files().isEmpty(),"no receive dialog or own shares");
    ui.click("more0_0");
    ui.settle("qml-file-actions");
    check(ui.item("removeFile")->property("text")=="取消分享","local menu");
    QTest::keyClick(ui.window,Qt::Key_Escape);
    QTest::qWait(animationWait);
    check(c.session()["uploads"].toBool() && !ui.find("uploads") && ui.item("duration")->isVisible(),
          "LAN allows uploads without a switch next to the link duration");
    ui.click("tab0");
    ui.click("tab2");
    ui.settle("qml-logs");
    check(ui.window->property("tab").toInt()==2,"tabs");
    check(qAbs(ui.item("tabMarker")->width()-ui.item("tab2")->width())<1,"animated underline");
    ui.click("power");
    check(QTest::qWaitFor([&] {return ui.link().isEmpty();}),"stopped");
    checkShareMotion(false);
    check(!c.session()["uploads"].toBool(),"reset uploads");
    QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    check(!prefs.contains("share/address"),"manual stop cancels startup sharing");
    ui.click("power");
    check(QTest::qWaitFor([&] {return !ui.link().isEmpty() && original!=ui.link();}),"restart");
    const auto beforeUnplug = ui.link();
    adapters.removeFirst();
    check(QTest::qWaitFor([&]{ return status()=="App 分享中 · 2 个地址" && details()=="网页连接已断开"; }) &&
          ui.link().isEmpty() &&
          !ui.item("shareImage")->property("qr").toBool() && !ui.item("copyLink")->isEnabled() &&
          !ui.item("renew")->isEnabled() && !ui.item("previewShare")->isEnabled() &&
          ui.item("power")->property("text")=="停止分享","lost LAN hides links but still allows stopping");
    ui.settle("qml-sharing-disconnected");
    check(picture->opacity()==1 && !picture->property("qr").toBool() &&
          ui.item("networkDetails")->opacity()==1 && details()=="网页连接已断开",
          "an interrupted start settles on the disconnected state");
    auto replacement = first;
    replacement.id = "different-ethernet";
    adapters.append(replacement);
    check(QTest::qWaitFor([&]{ return c.addresses().size()==3; }) && ui.link().isEmpty(),
          "an unrelated adapter cannot take over a reused IP");
    adapters.clear();
    check(QTest::qWaitFor([&]{ return status()=="分享网络已断开"; }),"all networks down");
    adapters = {second,first,mobile};
    check(QTest::qWaitFor([&]{ return ui.link()==beforeUnplug; }) && ui.item("copyLink")->isEnabled(),
          "same interface restored in a different order");
    adapters[1].ip = asio::ip::make_address_v4("127.0.0.5");
    check(QTest::qWaitFor([&]{
        return QUrl(ui.link()).host()=="127.0.0.5" &&
               picture->property("source").toUrl().path(QUrl::FullyDecoded)=="/qr/"+ui.link();
    }) && QUrl(ui.link()).path()==QUrl(beforeUnplug).path(),
          "same adapter with a new DHCP lease updates the QR");
    adapters[1] = first;
    check(QTest::qWaitFor([&]{ return ui.link()==beforeUnplug; }),"DHCP address restored");
    c.setDuration(9999*60);
    ui.settle("qml-long-duration");
    const auto timer = ui.item("durationStatus");
    check(timer->isVisible() && timer->property("text").toString().contains("416 天") &&
          timer->property("contentWidth").toReal()<=timer->width() && duration->height()==picker.height() &&
          duration->boundingRect().contains(timer->mapRectToItem(duration,timer->boundingRect())),
          "long countdown fits without growing the duration picker");
    ui.menuAction("preferences");
    QTest::qWait(animationWait);
    ui.click("Light");
    ui.click("generalTab");
    ui.chooseLanguage("en");
    check(c.theme()=="Light" && c.language()=="en","preferences");
    titleButtons(ui);
    check(ui.warnings==0,"unexpected QML warnings");
}
} // namespace window_test
