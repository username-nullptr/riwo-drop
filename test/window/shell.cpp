#include "desktop.h"

namespace window_test {
void titleButtons(Desktop& ui)
{
    const bool offscreen = QGuiApplication::platformName()=="offscreen";
    if (offscreen || QCoreApplication::arguments().contains("--native-resize")) {
        ui.window->setPosition(64,52);
        QTest::qWait(50);
        const auto normal = ui.window->geometry();
        auto surface = ui.item("windowSurface");
        ui.checkCorners(true);
        auto checkResize = [&](const QString& name,QWindow::Visibility target) {
            check(QTest::qWaitFor([&] {
                return surface->x()>10 && surface->x()<54 && surface->size()!=normal.size() &&
                       surface->size()!=ui.window->size();
            },1000),"window position and size intermediate frame");
            auto marker = ui.item("tabMarker");
            auto tab = ui.item("tab"+ui.window->property("tab").toString());
            check(qAbs(marker->width()-tab->width())<1 &&
                  qAbs(marker->mapToScene({}).x()-tab->mapToScene({}).x())<1,
                  "tab marker tracks the live width and position during window motion");
            ui.shot(name);
            ui.waitWindowState(target);
            check(surface->position().isNull() && surface->size()==ui.window->size(),"final window layout");
            QTest::qWait(50);
            ui.checkCorners(target==QWindow::Windowed);
            ui.shot(name+"-settled");
        };
        ui.click("maximizeWindow");
        checkResize("qml-maximize",QWindow::Maximized);
        ui.click("maximizeWindow");
        checkResize("qml-unmaximize",QWindow::Windowed);
        check(ui.window->geometry()==normal,"restore normal bounds");
        if (offscreen) {
            QTest::mouseDClick(ui.window,Qt::LeftButton,Qt::NoModifier,QPoint(212,37));
            checkResize("qml-title-maximize",QWindow::Maximized);
        } else ui.window->setPosition(-5000,-4000);
    }
    const auto before = ui.window->visibility();
    ui.click("minimizeWindow");
    ui.checkMotion(QQuickItem::Bottom,"qml-taskbar-minimize");
    ui.waitWindowState(QWindow::Minimized);
    check(ui.window->isVisible(),"taskbar minimize does not hide to tray");
    ui.window->setVisibility(before);
    ui.checkMotion(QQuickItem::Bottom,"qml-taskbar-restore");
    ui.waitWindowState(before);
#ifdef Q_OS_WIN
    if (QGuiApplication::platformName()=="windows") {
        auto hwnd = reinterpret_cast<HWND>(ui.window->winId());
        for (int i=0; i<3; ++i) {
            SendMessageW(hwnd,WM_SYSCOMMAND,SC_MINIMIZE,0);
            check(!IsIconic(hwnd),"system minimize waits for animation");
            ui.checkMotion(QQuickItem::Bottom,"qml-system-minimize");
            ui.waitWindowState(QWindow::Minimized);
            check(IsIconic(hwnd) && ui.window->opacity()==0,"minimized native surface is transparent");
            // grabWindow() only sees Qt's scene. Sample the native surface too,
            // where the legacy caption and icon can bleed through on restore.
            auto dc = GetWindowDC(hwnd);
            check(dc,"read minimized window");
            const auto corner = GetPixel(dc,0,0);
            const bool clear = GetPixel(dc,8,8)==corner && GetPixel(dc,20,10)==corner;
            ReleaseDC(hwnd,dc);
            check(clear,"no native caption in the top left corner");
            SendMessageW(hwnd,WM_SYSCOMMAND,SC_RESTORE,0);
            check(ui.window->opacity()==0,"restore starts with a transparent surface");
            ui.checkMotion(QQuickItem::Bottom,"qml-system-restore");
            if (i==1) {
                // A second click while expanding must reverse the motion in place.
                SendMessageW(hwnd,WM_SYSCOMMAND,SC_MINIMIZE,0);
                check(!IsIconic(hwnd),"rapid taskbar toggle still animates");
                ui.waitWindowState(QWindow::Minimized);
                SendMessageW(hwnd,WM_SYSCOMMAND,SC_RESTORE,0);
                check(ui.window->opacity()==0,"rapid restore starts transparent");
                ui.checkMotion(QQuickItem::Bottom,"qml-system-rapid-restore");
            }
            ui.waitWindowState(before);
            auto scene = ui.window->property("contentItem").value<QQuickItem*>();
            check(ui.window->opacity()==1 && !IsIconic(hwnd) && scene->opacity()==1,"native restore completes");
        }
    }
#endif
    ui.click("closeWindow");
    ui.checkMotion(QQuickItem::Center,"qml-exit");
    ui.waitHidden();
}

void about()
{
    Desktop ui(simulatedLan());
    auto& c = ui.controller;
    auto busy = [&]{ return c.session()["busy"].toBool(); };
    for (int i=0;i<20;++i) c.start("127.0.0.2");
    check(busy() && !ui.item("power")->isEnabled() && !ui.item("lan")->isEnabled(),"guard pending start");
    check(QTest::qWaitFor([&]{ return !busy() && !ui.link().isEmpty(); }) && c.history().size()==1,
          "a burst launches one session");
    c.setSharing(true);
    check(!busy() && !ui.link().isEmpty(),"replaying start after acknowledgement keeps the link");
    const auto versions = c.versions();
    check(!versions["app"].toString().isEmpty() && versions["qt"].toString()==qVersion() &&
          !versions["riwo"].toString().isEmpty(),"component versions");
    const auto link = ui.link();
    ui.menuAction("preferences");
    QTest::qWait(animationWait);
    check(!ui.find("aboutSettings"),"no about action on settings page");
    ui.click("updatesTab");
    ui.settle("qml-update-settings");
    if (!drop::Updates::repositories().isEmpty()) {
        auto automatic = ui.item("automaticUpdates");
        auto preview = ui.item("previewUpdates");
        check(automatic->isVisible() && automatic->property("checked").toBool() &&
              preview->isVisible() && !preview->property("checked").toBool(),"update defaults");
        ui.click("automaticUpdates");
        ui.click("previewUpdates");
        QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
        check(!automatic->property("checked").toBool() && !prefs.value("updates/automatic",true).toBool() &&
              preview->property("checked").toBool() && prefs.value("updates/previews").toBool(),
              "preview channel independent of automatic checking");
    }
    ui.click("generalTab");
    QTest::qWait(animationWait);
    ui.menuAction("about");
    ui.settle("qml-about");
    ui.checkCorners(true);
    check(ui.item("appVersion")->property("text").toString()=="v"+versions["app"].toString(),"about version");
    check(!ui.item("automaticUpdates")->isVisible(),"no automatic setting in about");
    auto has = [&](const QString& text) {
        return ui.item("licenseBody")->property("text").toString().contains(text);
    };
    for (const QString lang : {"zh_TW","ru","ko","ja","de","es","fr","it","pt_BR","tr","en","zh_CN"}) {
        c.setLanguage(lang);
        QTest::qWait(70);
        const auto label = ui.item("noticesTitle")->property("text").toString();
        check(!label.isEmpty() && (lang=="zh_CN")== (label=="开源组件与许可"),"translated license header");
        if (shots) ui.shot("qml-about-"+lang);
    }
    check(c.licenseText("OpenSSL").contains("Apache License") &&
          c.licenseText("nghttp2").contains("Tatsuhiro"),"network library notices");
    const auto sourceUrl = [&] { return ui.item("sourceLink")->property("targetUrl").toUrl().toString(); };
    ui.click("license0");
    ui.settle("qml-qt-license");
    check(has("GNU LESSER GENERAL PUBLIC LICENSE"),"LGPL text");
    ui.checkTextWheel("licenseScroll");
    check(sourceUrl().startsWith("https://download.qt.io/archive/qt/") &&
          sourceUrl().endsWith("/"+versions["qtBuild"].toString()+"/submodules/"),"upstream Qt sources");
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    if (versions["qtBuild"]=="6.5.2") {
        ui.click("Qt");
        ui.settle("qml-qt-notice");
        check(has(sourceUrl()),"Qt notice and source button agree");
#ifdef Q_OS_LINUX
        check(has("FFmpeg/FFmpeg") && has("unicode-org/icu"),"Linux upstream sources");
#else
        check(has("FFmpeg/FFmpeg") && !has("unicode-org/icu"),"Windows upstream sources");
#endif
    }
#endif
    ui.click("GPL-3.0-only");
    check(has("GNU GENERAL PUBLIC LICENSE"),"GPL text");
    ui.click("Qt-ThirdParty");
    check(has("HarfBuzz") && has("zlib"),"Qt third-party notices");
    QTest::keyClick(ui.window,Qt::Key_Escape);
    QTest::qWait(animationWait);
    check(ui.item("license1")->isVisible() && ui.window->property("settingsOpen").toBool(),"back to about");
    ui.click("license1");
    ui.settle("qml-riwo-license");
    check(has("MIT License") && has("Xiaoqiang") && has("THE SOFTWARE IS PROVIDED"),"Riwo notice");
    check(c.licenseText("Asio").contains("Boost Software License") &&
          c.licenseText("Nayuki").contains("Project Nayuki"),"additional notices");
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    if (versions["qtBuild"]=="6.5.2") {
        ui.click("licenseBack");
        QTest::qWait(animationWait);
        auto view = ui.item("componentScroll")->property("contentItem").value<QQuickItem*>();
        check(view && view->property("contentHeight").toReal()>view->height(),"scrollable components");
        view->setProperty("contentY",view->property("contentHeight").toReal()-view->height());
        ui.settle("qml-media-components");
#ifdef Q_OS_LINUX
        ui.click("license7");
#else
        ui.click("license6");
#endif
        ui.settle("qml-ffmpeg");
        check(sourceUrl()=="https://github.com/FFmpeg/FFmpeg/tree/n6.0","FFmpeg source tag");
        check(has("FFmpeg 6.0") && has("LGPL"),"FFmpeg notice");
        ui.click("LGPL-2.1-only");
        check(has("GNU LESSER GENERAL PUBLIC LICENSE") && has("Version 2.1"),"FFmpeg license");
        ui.click("FFmpeg-ThirdParty");
        check(has("Additional third-party notices"),"FFmpeg third-party notices");
#ifdef Q_OS_LINUX
        ui.click("licenseBack");
        QTest::qWait(animationWait);
        ui.click("license8");
        QTest::qWait(animationWait);
        check(sourceUrl()=="https://github.com/unicode-org/icu/releases/tag/release-56-1","ICU release");
        check(has("ICU4C 56.1") && has("Third-Party Software Licenses"),"ICU notices");
        check(c.licenseText("QtWayland").contains("Wayland Protocol"),"Wayland notices");
#endif
        view->setProperty("contentY",0);
    }
#endif
    ui.click("closeAbout");
    QTest::qWait(animationWait);
    ui.window->resize(916,654);
    ui.chooseLanguage("en");
    ui.click("styleTab");
    ui.click("Light");
    QTest::qWait(animationWait);
    ui.menuAction("help");
    QTest::qWait(animationWait);
    ui.click("aboutHelp");
    ui.settle("qml-about-light");
    check(ui.item("noticesTitle")->isVisible() &&
          ui.item("noticesTitle")->property("text").toString()=="Open-source components and licenses","about in English");
    ui.click("closeAbout");
    QTest::qWait(animationWait);
    // Show the real update sheet without contacting a release server.
    auto context = ui.engine.rootContext();
    const auto updater = context->contextProperty("updater");
    const QString notes = "## Riwo Drop v0.2.0\n\nShare files directly from your browser. "
                          "[Release details](https://example.org/release)\n\n"
                          "### New features\n\n- **File sharing** on demand\n- Faster downloads\n"
                          "- Direct transfers between devices\n\n### Fixes\n\n- Resume interrupted downloads";
    QVariantMap update{{"version","v0.2.0"},{"source","Gitee"},{"notes",notes},
                       {"phase","available"},{"configured",true},{"portable",true}};
    const auto render = [&] {
        context->setContextProperty("updater",QVariantMap{{"automatic",false},{"previews",true},{"info",update}});
        QTest::qWait(50);
    };
    const QString longVersion = "v0.2.0-preview."+QString(80,'9');
    update["version"] = longVersion;
    render();
    auto badge = ui.item("updateBadge");
    check(badge->property("text").toString().startsWith("New v0.2.0") && badge->width()<240 &&
          badge->property("tip").toString().contains(longVersion) && !ui.item("networkStatus")->property("truncated").toBool(),
          "long preview tag fits the title bar and keeps the full tooltip");
    update["version"] = "v0.2.0";
    render();
    check(badge->isVisible() && badge->property("text")=="New v0.2.0" &&
          badge->property("glyph")=="Upgrade" && badge->property("tip")=="Version v0.2.0 is available",
          "title bar identifies the new version");
    ui.shot("qml-update-badge");
    ui.menuAction("checkUpdates");
    ui.settle("qml-updates");
    check(ui.item("updateAction")->property("text")=="Download update","translated update sheet");
    auto document = ui.item("updateNotes")->findChild<QTextDocument*>();
    check(document && document->firstBlock().blockFormat().headingLevel()==2 &&
          document->firstBlock().text()=="Riwo Drop v0.2.0","Markdown heading in release notes");
    const auto feature = document->find("File sharing");
    check(feature.currentList() && feature.charFormat().fontWeight()==QFont::Bold &&
          document->find("Release details").charFormat().anchorHref()=="https://example.org/release",
          "Markdown list, emphasis and link in release notes");
    ui.checkTextWheel("updateNotesScroll");
    update["notes"] = "![Screenshot](qrc:/example.png) [Local](file:///example) <img src='qrc:/image'/> `a < b`";
    render();
    check(document->toPlainText().contains("Screenshot Local <img src='qrc:/image'/> a < b") &&
          !document->find("Local").charFormat().isAnchor() && !document->toHtml().contains("<img"),
          "release notes keep image labels and code but disable embedded HTML, images and local links");
    const QString command = "riwodrop --file "+QString(120,'x');
    update["notes"] = "```\n"+command+"\n```";
    render();
    auto notesView = ui.item("updateNotesScroll")->property("contentItem").value<QQuickItem*>();
    check(document->toPlainText()==command && notesView &&
          notesView->property("contentWidth").toReal()>=ui.item("updateNotes")->property("contentWidth").toReal(),
          "wide code blocks remain readable in the release notes viewport");
    update["notes"] = notes;
    update["phase"] = "downloading";
    update["percent"] = 63;
    update["amount"] = "14.9 MiB / 23.6 MiB";
    update["speed"] = "3.2 MiB/s";
    render();
    ui.shot("qml-update-progress");
    check(ui.item("updateStatus")->property("text").toString().endsWith("63%") &&
          !ui.item("restartLater")->isVisible() && !ui.item("updateRestartHint")->isVisible() &&
          ui.item("updateProgress")->isVisible() && qFuzzyCompare(ui.item("updateProgress")->property("value").toDouble(),0.63) &&
          ui.item("updateSpeed")->property("text")=="↓ 3.2 MiB/s" && ui.item("updateAmount")->property("text")==update["amount"],
          "update progress and transfer rate");
    update["percent"] = -1;
    update["amount"] = "14.9 MiB";
    render();
    check(ui.item("updateProgress")->property("indeterminate").toBool() &&
          !ui.item("updateStatus")->property("text").toString().contains('%'),"unknown size");
    update["phase"] = "ready";
    render();
    check(ui.item("updateAction")->property("text")=="Restart automatically" && ui.item("updateAction")->isEnabled() &&
          ui.item("restartLater")->property("text")=="Restart manually later" &&
          ui.item("updateRestartHint")->isVisible() &&
          ui.item("updateRestartHint")->property("text").toString().contains("Restart Riwo Drop") &&
          !ui.item("updateSpeed")->isVisible() && c.session()["running"].toBool(),"install allowed during sharing");
    ui.shot("qml-update-restart");
    for (const auto lang : {"ru","ja","ko","de","es","fr","it","pt_BR","tr","zh_TW","en"}) {
        c.setLanguage(lang);
        QTest::qWait(60);
        const auto later = ui.item("restartLater"), now = ui.item("updateAction");
        check(later->x()>=0 && later->x()+later->width()<=now->x() &&
              now->x()+now->width()<=now->parentItem()->width()+1 &&
              now->mapToScene({0,now->height()}).y()<=ui.window->height(),
              "localized restart options fit the minimum window");
    }
    const auto sheet = ui.window->findChild<QObject*>("updateSheet");
    QSignalSpy actions(sheet,SIGNAL(installRequested(bool)));
    ui.click("restartLater");
    QTest::qWait(animationWait);
    check(actions.size()==1 && !actions.first().first().toBool() && !sheet->property("visible").toBool() &&
          ui.link()==link && ui.item("updateBadge")->isVisible() &&
          ui.item("toastText")->property("text").toString().contains("manually"),
          "deferring the update keeps sharing and the verified offer available");
    ui.click("updateBadge");
    QTest::qWait(animationWait);
    ui.click("updateAction");
    check(actions.size()==2 && actions.last().first().toBool() && ui.link()==link,
          "automatic restart requests installation, failed launch does not stop share");
    ui.click("closeUpdate");
    QTest::qWait(animationWait);
    ui.click("back");
    ui.window->resize(1080,738);
    c.setLanguage("zh_CN");
    c.setTheme("Aurora");
    update["phase"] = "available";
    render();
    QTest::qWait(animationWait);
    auto model = qobject_cast<drop::Updates*>(updater.value<QObject*>());
    check(model,"update model");
    Q_EMIT model->newVersion("v0.2.0");
    ui.openMenu();
    ui.settle("qml-update-notice");
    check(ui.item("checkUpdatesBadge")->isVisible() && ui.item("checkUpdates")->property("badge")=="新版" &&
          badge->property("text")=="新版 v0.2.0" && badge->property("tip")=="发现新版本 v0.2.0" &&
          ui.item("toastText")->property("text")=="发现新版本 v0.2.0","background update in both locations");
    QTest::keyClick(ui.window,Qt::Key_Escape);
    QTest::qWait(animationWait);
    ui.shot("qml-update-badge-zh");
    ui.click("updateBadge");
    QTest::qWait(animationWait);
    check(ui.item("updateAction")->isVisible(),"open update from title badge");
    update["phase"] = "downloading";
    update["preview"] = true;
    update["percent"] = 63;
    update["amount"] = "14.9 MiB / 23.6 MiB";
    update["notes"] = "## Riwo Drop v0.2.0\n\n### 新功能\n\n- **按需分享**，可直接在浏览器中分享文件\n"
                      "- 支持设备间直传\n- 改善大文件下载稳定性\n\n[查看详情](https://example.org/release)";
    render();
    ui.shot("qml-update-progress-zh");
    check(document->find("查看详情").charFormat().foreground().color()==c.palettes()["Aurora"].toMap()["accent"].value<QColor>(),
          "release links follow the dark theme");
    update["phase"] = "ready";
    render();
    ui.shot("qml-update-restart-zh");
    check(ui.item("restartLater")->property("text")=="稍后手动重启" &&
          ui.item("updateAction")->property("text")=="自动重启" &&
          ui.item("updateRestartHint")->property("text")=="更新已下载，需要重启 Riwo Drop 才能生效。" &&
          !ui.item("updateStatus")->property("text").toString().contains("重启"),"separate restart notice");
    update["portable"] = false;
    update["notes"] = "更新测试";
    render();
    ui.shot("qml-update-installer-zh");
#ifdef Q_OS_WIN
    check(ui.item("updateStatus")->property("text").toString().contains("自动覆盖安装") &&
          ui.item("updateStatus")->property("text").toString().contains("权限") &&
#else
    check(ui.item("updateStatus")->property("text").toString().contains("系统提示") &&
#endif
          ui.item("updateRestartHint")->isVisible(),"system installation instructions stay separate");
    update["portable"] = true;
    render();
    check(document->toPlainText()=="更新测试","plain release notes");
    check(ui.item("updateAction")->isEnabled() &&
          ui.item("updateStatus")->property("text").toString().contains("自动恢复。请重新扫码"),
          "explain that sharing resumes with a new QR code");
    update["problems"] = QVariantList{QVariantMap{{"reason","busy"},{"detail","12345"}}};
    render();
    check(ui.item("updateStatus")->property("text").toString().contains("12345") &&
          ui.item("updateRestartHint")->isVisible() &&
          ui.item("updateAction")->isEnabled(),"busy instance can be retried without downloading again");
    ui.shot("qml-install-busy");
    if (shots) QTest::qWait(1100);
    update["phase"] = "checkFailed";
    update["version"] = "";
    update["notes"] = "";
    update["preview"] = false;
    update["problems"] = QVariantList{QVariantMap{{"source","Gitee"},{"reason","preview"},{"detail","v0.1.1"}},
                                     QVariantMap{{"source","GitHub"},{"reason","notFound"}}};
    render();
    const auto previewOnly = ui.item("updateStatus")->property("text").toString();
    check(!ui.item("restartLater")->isVisible() && !ui.item("updateRestartHint")->isVisible() &&
          !ui.item("updateNotesScroll")->isVisible() && previewOnly.contains("Gitee") && previewOnly.contains("预览版 v0.1.1") &&
          previewOnly.contains("GitHub") && previewOnly.contains("404"),"explain both release sources");
    ui.shot("qml-preview-only");
    update["problems"] = QVariantList{QVariantMap{{"source","Gitee"},{"reason","timeout"}},
                                     QVariantMap{{"source","GitHub"},{"reason","network"}}};
    render();
    check(ui.item("updateStatus")->property("text").toString().contains("网络连接失败"),"network failure");
    ui.shot("qml-update-network");
    ui.click("closeUpdate");
    QTest::qWait(animationWait);
    context->setContextProperty("updater",updater);
    Q_EMIT c.installFailed("busy","12345");
    ui.settle("qml-error-dark");
    auto panel = ui.item("noticePanel");
    const auto darkText = ui.item("toastText")->property("color").value<QColor>();
    check(panel->property("error").toBool() && darkText.lightness()>190 &&
          ui.item("toastText")->property("text").toString().contains("安装更新失败"),"dark-theme error");
    c.setTheme("Light");
    Q_EMIT c.notice("保存失败，请检查便签和目标路径",true);
    ui.settle("qml-error-light");
    auto lightText = ui.item("toastText")->property("color").value<QColor>();
    check(lightText.lightness()<110 && lightText.red()>lightText.green(),"light-theme error");
    Q_EMIT c.notice("已复制",false);
    check(!panel->property("error").toBool(),"next normal notification clears error style");
    check(!ui.warnings && ui.link()==link,"about preserves the session");
    const auto events = c.history().size();
    for (int i=0;i<20;++i) c.renew();
    check(busy() && !ui.item("renew")->isEnabled() && !ui.item("copyLink")->isEnabled(),
          "disable stale link actions during rotation");
    check(QTest::qWaitFor([&] { return !busy() && !ui.link().isEmpty() && ui.link()!=link; }) &&
          c.history().size()==events+1 && ui.item("power")->isEnabled(),"rotate the link only once");
    for (int i=0;i<20;++i) c.setSharing(false);
    c.setDuration(15);
    check(QTest::qWaitFor([&] { return !busy() && !c.session()["running"].toBool(); }) &&
          c.history().size()==events+2,"a settings change while stopping must not restart sharing");
    c.setSharing(false);
    check(!busy() && !c.session()["running"].toBool(),"replaying stop after acknowledgement stays stopped");
    drop::Controller restarted(simulatedLan());
    check(!restarted.session()["running"].toBool() && restarted.session()["address"]=="127.0.0.2" &&
          restarted.session()["adapterId"]=="ethernet","restart remembers the selection without sharing");
    QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    check(!prefs.contains("share/address") && !prefs.contains("share/adapter"),"clear share restore settings");
    restarted.setSharing(true);
    check(QTest::qWaitFor([&] { return restarted.session()["link"].toUrl().host()=="127.0.0.2"; }),
          "start sharing again without picking the same adapter");
}

void titleMenu()
{
    Desktop ui(simulatedLan(),true);
    auto& c = ui.controller;
    c.setCloseAction("tray");
    ui.checkCorners(true);
    auto button = ui.item("menuButton");
    auto menu = ui.window->findChild<QObject*>("appMenu");
    check(menu && menu->property("modal").toBool() && menu->property("dim").toBool(),"modal title menu");
    auto center = button->mapToScene(button->boundingRect().center()).toPoint();
    QTest::mouseMove(ui.window,center);
    QTest::mousePress(ui.window,Qt::LeftButton,Qt::NoModifier,center);
    QTest::qWait(160);
    QTest::mouseRelease(ui.window,Qt::LeftButton,Qt::NoModifier,center);
    QRectF firstRow;
    bool opening = false;
    for (int i=0; i<24; ++i) {
        QTest::qWait(16);
        auto row = ui.item("preferences");
        const auto bounds = row->mapRectToScene(row->boundingRect());
        check(button->scale()==1 && qAbs(bounds.center().x()-center.x())<.5 &&
              bounds.width()>=firstRow.width()-.01,"menu grows without drifting or bouncing");
        firstRow = bounds;
        const auto opacity = menu->property("opacity").toReal();
        if (opacity>0 && opacity<1 && menu->property("scale").toReal()<1) opening = true;
    }
    check(opening && menu->property("opened").toBool(),"title menu animated in");
    check(firstRow.center().x()==center.x() && firstRow.top()>button->mapToScene({0,button->height()}).y() &&
          firstRow.right()<ui.window->width(),"menu centered below trigger and inside window");
    ui.shot("qml-menu");
    check(!ui.item("updateBadge")->isVisible() && !ui.item("checkUpdatesBadge")->isVisible(),
          "no version indicators before an update is found");
    QTest::mouseMove(ui.window,firstRow.center().toPoint());
    ui.settle("qml-menu-hover");
    ui.checkCorners(true);
    int y = 0;
    for (const auto& [name,label] : std::array<std::pair<QString,QString>,5>{{
        {"preferences","首选项"},{"help","帮助"},{"checkUpdates","检查更新"},{"about","关于"},{"exit","退出"}
    }}) {
        if (name=="checkUpdates" && drop::Updates::repositories().isEmpty()) continue;
        auto row = ui.item(name);
        const auto top = row->mapToScene({0,0});
        check(row->isVisible() && row->property("text")==label && top.y()>y,"title menu order");
        y = qRound(top.y());
    }
    QTest::keyClick(ui.window,Qt::Key_Escape);
    QTest::qWait(animationSample);
    check(menu->property("visible").toBool() && menu->property("opacity").toReal()>0 &&
          menu->property("opacity").toReal()<1 && menu->property("scale").toReal()<1,"title menu animated out");
    QTest::qWait(animationWait-animationSample);
    check(!ui.item("menuButton")->property("checked").toBool(),"dismiss menu with Escape");
    ui.menuAction("help");
    ui.settle("qml-menu-help");
    auto prompt = ui.window->findChild<QObject*>("prompt");
    check(prompt && prompt->property("opened").toBool(),"help opened");
    prompt->setProperty("message",QString("Help\n").repeated(60));
    QTest::qWait(80);
    ui.checkTextWheel("promptScroll");
    QTest::keyClick(ui.window,Qt::Key_P,Qt::ControlModifier);
    check(!ui.window->property("settingsOpen").toBool(),"preferences stays closed under a dialog");
    ui.click("closeHelp");
    QTest::qWait(animationWait);
    check(!prompt->property("visible").toBool() &&
          !ui.window->property("settingsOpen").toBool(),"close help without navigating");
    auto preferencesKey = [&] {
#ifdef Q_OS_WIN
        if (QGuiApplication::platformName()=="windows") {
            auto hwnd = reinterpret_cast<HWND>(ui.window->winId());
            BYTE old[256], state[256]{};
            check(GetKeyboardState(old),"read thread keyboard state");
            state[VK_CONTROL] = state[VK_LCONTROL] = 0x80;
            SetKeyboardState(state);
            auto key = [&](UINT vk, bool down) {
                auto params = 1 | (MapVirtualKeyW(vk,MAPVK_VK_TO_VSC)<<16);
                SendMessageW(hwnd,down ? WM_KEYDOWN : WM_KEYUP,vk,down ? params : params | 0xc0000000);
            };
            key(VK_CONTROL,true);
            key(VK_OEM_COMMA,true);
            key(VK_OEM_COMMA,false);
            SetKeyboardState(old);
            key(VK_CONTROL,false);
            return;
        }
#endif
        QTest::keyClick(ui.window,Qt::Key_Comma,Qt::ControlModifier);
    };
    preferencesKey();
    QTest::qWait(animationWait);
    check(ui.window->property("settingsOpen").toBool(),"preferences shortcut on home page");
    preferencesKey();
    QTest::qWait(animationWait);
    check(!ui.window->property("settingsOpen").toBool(),"preferences shortcut on settings page");
    ui.openMenu();
    preferencesKey();
    QTest::qWait(animationWait);
    check(ui.window->property("settingsOpen").toBool() && !menu->property("visible").toBool(),
          "Ctrl+comma also works with the menu open");
    ui.click("back");
    QTest::qWait(animationWait);
    ui.openMenu();
    check(ui.item("preferences")->property("shortcutLabel")=="Ctrl+P","preferences shortcut label");
    QTest::keyClick(ui.window,Qt::Key_P,Qt::ControlModifier);
    ui.settle("qml-preferences");
    ui.checkCorners(true);
    check(ui.window->property("settingsOpen").toBool() && !ui.item("menuButton")->property("checked").toBool(),
          "preferences shortcut works with menu open");
    ui.openMenu();
    QTest::keyClick(ui.window,Qt::Key_Escape);
    QTest::qWait(animationWait);
    check(!ui.item("menuButton")->property("checked").toBool() &&
          ui.window->property("settingsOpen").toBool(),"Escape closes only the menu");
    ui.click("back");
    QTest::qWait(animationWait);
    QTest::sendKeyEvent(QTest::Click,ui.window,static_cast<Qt::Key>(u'，'),QStringLiteral("，"),Qt::ControlModifier);
    check(ui.window->property("settingsOpen").toBool(),"fullwidth comma opens preferences");
    QTest::qWait(animationWait);
    QTest::simulateEvent(ui.window,true,Qt::Key_P,Qt::ControlModifier,{},true);
    check(ui.window->property("settingsOpen").toBool(),"holding the shortcut does not toggle repeatedly");
    QTest::keyClick(ui.window,Qt::Key_P,Qt::ControlModifier);
    QTest::qWait(animationWait);
    check(!ui.window->property("settingsOpen").toBool(),"Ctrl+P returns from preferences");
    ui.openMenu();
    const auto link = ui.link();
    ui.click("power");
    QTest::qWait(animationWait);
    check(!ui.item("menuButton")->property("checked").toBool() && ui.link()==link,
          "outside click dismisses menu without activating button underneath");
    ui.click("lan");
    ui.checkMenu("networkMenu","address0");
    QTest::keyClick(ui.window,Qt::Key_Escape);
    QTest::qWait(animationWait);
    const auto durationIcon = ui.item("durationIcon");
    const auto iconBounds = durationIcon->mapRectToScene(durationIcon->boundingRect());
    check(durationIcon->property("name")=="Clock" && ui.item("durationStatus")->property("text")=="链接有效期",
          "idle duration shows a clock and the link lifetime label");
    ui.click("duration");
    ui.checkMenu("durations","minutes15");
    check(ui.item("minutes30Mark")->isVisible() && !ui.item("minutes15Mark")->isVisible(),
          "only the current duration shows a checkmark");
    check(ui.item("minutes180")->property("text")=="3 小时" &&
          ui.item("minutes300")->property("text")=="5 小时" &&
          ui.item("minutes0")->property("text")=="永久","extended link presets");
    ui.click("minutes0");
    check(c.session()["minutes"]==0,"permanent selection");
    QTest::qWait(animationWait);
    check(durationIcon->property("name")=="Infinity" &&
          durationIcon->mapRectToScene(durationIcon->boundingRect())==iconBounds,
          "permanent selection swaps the icon in place");
    ui.click("durationIcon");
    QTest::qWait(animationWait);
    auto amount = ui.item("durationAmount");
    check(!ui.item("applyDuration")->isEnabled(),"blank duration is invalid");
    amount->setProperty("text","7");
    ui.click("durationUnit1440");
    ui.settle("qml-custom-duration");
    ui.click("applyDuration");
    check(c.session()["minutes"]==7*1440 && ui.item("duration")->property("text")=="7 天" &&
          durationIcon->property("name")=="Clock",
          "custom amount times selected unit");
    c.setDuration(75);
    check(ui.item("duration")->property("text")=="75 分钟","custom minutes use exact values");
    c.setDuration(-1);
    check(c.session()["minutes"]==75,"invalid duration ignored");
    QTest::qWait(animationWait);
    ui.window->resize(916,654);
    c.setTheme("Light");
    c.setLanguage("en");
    QTest::qWait(animationWait);
    ui.openMenu();
    ui.shot("qml-menu-compact");
    check(ui.item("preferences")->property("text")=="Preferences" &&
          ui.item("exit")->property("text")=="Quit","translated menu");
    ui.click("exit");
    // A tray minimize would hide the window but leave the event loop running.
    QTimer::singleShot(2500,qApp,[] { QCoreApplication::exit(1); });
    check(QGuiApplication::exec()==0 && ui.window->property("quitting").toBool() &&
          !ui.window->isVisible() && c.closeAction()=="tray","quit bypasses tray and ends event loop");
    check(!ui.warnings,"menu QML warnings");
}
} // namespace window_test
