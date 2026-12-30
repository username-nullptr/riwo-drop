#include "controller.h"
#include "preview.h"
#include "previewrender.h"
#include "screenshot.h"
#include "languages.h"
#include "ocr.h"
#include <QThread>
#include "themes.h"
#include "videoplayback.h"
#include <QBuffer>
#include <QCryptographicHash>
#include <QImageWriter>
#include <QPdfWriter>
#include <QPainter>
#include <QApplication>
#include <QClipboard>
#include <QScreen>
#include <QElapsedTimer>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QQuickItem>
#include <QQuickItemGrabResult>
#include <QQuickImageProvider>
#include <QVideoFrame>
#include <QVideoSink>
#include <QTest>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QProcess>
#include <QPointer>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QMimeData>
#include <QDragEnterEvent>
#include <QWheelEvent>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QWebSocket>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include <iostream>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {
void check(bool ok,const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

const bool shots = qEnvironmentVariableIsSet("RIWODROP_SHOTS");
constexpr int animationSample = 110;
constexpr int animationWait = 300 + 50; // Allow a few frames for the final update.

QQuickItem* findItem(QQuickItem* item,const QString& name)
{
    if (item->objectName()==name) return item;
    for (auto child : item->childItems())
        if (auto result = findItem(child,name)) return result;
    return nullptr;
}

struct Desktop {
    // Never touch the user's Windows login items during desktop tests.
    QSettings loginItems{QSettings::IniFormat,QSettings::UserScope,"Riwo","TestLoginItems"};
    drop::Controller controller;
    QQmlApplicationEngine engine;
    QQuickWindow* window{};
    int warnings = 0;
    explicit Desktop(drop::nearby::Config config = {}, bool tray = false) : controller(std::move(config),&loginItems)
    {
        QObject::connect(&engine,&QQmlEngine::warnings,&engine,[this](const QList<QQmlError>& errors) {
            for (const auto& error : errors) std::cerr << error.toString().toStdString() << '\n';
            warnings+=errors.size();
        });
        QVariantMap initial{{"trayAvailable",tray}};
        if (QGuiApplication::platformName()=="windows") {
            initial["x"] = -5000;
            initial["y"] = -4000;
        }
        engine.setInitialProperties(initial);
        controller.load(engine);
        check(!engine.rootObjects().isEmpty(),"QML did not load");
        window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
        check(window,"root is a Quick window");
        auto scene = window->property("contentItem").value<QQuickItem*>();
        check(scene && scene->opacity()==0 && scene->scale()<1,"transparent on initial load");
        checkMotion(QQuickItem::Center,"qml-launch");
        waitWindowState(QWindow::Windowed);
        check(scene->scale()==1 && scene->opacity()==1,"launch settled at full size and opacity");
    }
    QString link() { return controller.session().value("link").toString(); }
    void startLan()
    {
        controller.start("127.0.0.2");
        check(QTest::qWaitFor([&] { return link().startsWith("http://127.0.0.2:"); }),"test LAN started");
    }
    QQuickItem* find(const QString& name) { return findItem(window->contentItem(),name); }
    QQuickItem* item(const QString& name)
    {
        auto it = find(name);
        if (!it) throw std::runtime_error("Missing QML item "+name.toStdString());
        return it;
    }
    void checkProtection(const QString& name,const QString& level)
    {
        auto button = item(name);
        const auto colors = controller.palettes()[controller.theme()].toMap();
        check(button->isVisible() && button->property("kind")==level && button->property("glyph")=="Alert" &&
              button->property("baseFill")==colors[button->isEnabled() ? level+"Fill" : "field"] &&
              button->property("ink")==colors[button->isEnabled() ? level+"Ink" : "muted"] &&
              button->property("hoverFill")==colors[level+"Hover"] &&
              button->property("iconTint")==button->property("ink") && !button->property("text").toString().isEmpty(),
              "protection action has a circled exclamation and level-specific colors");
    }
    void click(const QString& name)
    {
        auto it = item(name);
        if (!it->isEnabled() || !it->isVisible()) throw std::runtime_error("Not active "+name.toStdString());
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,
                          it->mapToScene(QPointF(it->width()/2,it->height()/2)).toPoint());
        QTest::qWait(30);
    }
    void chooseLanguage(const QString& code)
    {
        click("languagePicker");
        QTest::qWait(animationWait);
        auto list = item("languageList");
        const auto options = controller.languageOptions();
        const auto it = std::find_if(options.cbegin(),options.cend(),[&](const auto& entry) {
            return entry.toMap()["code"].toString()==code;
        });
        check(it!=options.cend(),"language option exists");
        constexpr int center = 1; // ListView.Center
        check(QMetaObject::invokeMethod(list,"positionViewAtIndex",Q_ARG(int,int(it-options.cbegin())),
                                        Q_ARG(int,center)),"scroll language into view");
        QTest::qWait(60);
        click("language_"+code);
        QTest::qWait(animationWait);
        check(controller.language()==code && item("languagePicker")->property("currentValue")==code,
              "language list selection");
    }
    void openMenu()
    {
        click("menuButton");
        auto menu = window->findChild<QObject*>("appMenu");
        check(menu && QTest::qWaitFor([&] { return menu->property("opened").toBool(); },1000),
              "open title menu");
    }
    void menuAction(const QString& name)
    {
        openMenu();
        click(name);
        auto menu = window->findChild<QObject*>("appMenu");
        check(!menu->property("opened").toBool(),"menu starts closing after action");
    }
    void wheel(QPoint pos, int angle, Qt::KeyboardModifiers modifiers = Qt::NoModifier,
               QPoint pixels = {}, Qt::ScrollPhase phase = Qt::NoScrollPhase)
    {
        QWheelEvent event(pos,window->mapToGlobal(pos),pixels,QPoint(0,angle),
                          Qt::NoButton,modifiers,phase,false);
        QElapsedTimer clock;
        clock.start();
        event.setTimestamp(clock.msecsSinceReference());
        QGuiApplication::sendEvent(window,&event);
    }
    void checkWheel(QQuickItem* view)
    {
        check(view && view->isVisible() && view->property("contentHeight").toReal()>view->height(),
              "expected an overflowing viewport");
        const auto pos = view->mapToScene(view->boundingRect().center()).toPoint();
        const auto y = [&] { return view->property("contentY").toReal(); };
        const auto top = view->property("originY").toReal();
        view->setProperty("contentY",top);
        wheel(pos,-120);
        const auto moved = y();
        check(moved>top && !view->property("moving").toBool(),"wheel moves immediately without animation");
        QTest::qWait(160);
        check(y()==moved && !view->property("flicking").toBool(),"wheel stops on the last event");
        wheel(pos,120);
        check(y()==top,"one wheel notch reverses one notch");
        wheel(pos,-16,Qt::NoModifier,{0,-11},Qt::ScrollUpdate);
        check(y()==top+11,"precise scrolling uses pixel deltas");
        wheel(pos,-12,Qt::NoModifier,{0,-8},Qt::ScrollMomentum);
        check(y()==top+11,"ignore wheel momentum");
        wheel(pos,16,Qt::NoModifier,{0,11},Qt::ScrollUpdate);
        wheel(pos,0,Qt::NoModifier,{},Qt::ScrollEnd);
        check(y()==top,"pixel scrolling returns to the origin");
    }
    void checkTextWheel(const QString& name)
    {
        auto view = item(name)->property("contentItem").value<QQuickItem*>();
        check(view && !view->property("interactive").toBool(),"text starts in desktop mode");
        checkWheel(view);
    }
    void scrollSettings(bool down)
    {
        auto view = item("settingsScroll");
        const QPoint pos = view->mapToScene({view->width()/2,view->height()/2}).toPoint();
        QTest::mouseMove(window,pos);
        auto atEdge = [&] { return view->property(down ? "atYEnd" : "atYBeginning").toBool(); };
        for (int i=0; i<20 && !atEdge(); ++i) {
            wheel(pos,down ? -120 : 120);
        }
        check(atEdge(),"scroll settings to edge");
    }
    void switchTheme(const QString& name)
    {
        if (!item("styleTab")->property("checked").toBool()) click("styleTab");
        auto colors = [&] {
            QList<QColor> result;
            for (auto button : {"Light","Dark","languagePicker","previewShare","closeQuit"}) {
                auto bg = item(button)->property("background").value<QQuickItem*>();
                check(bg,"theme button background");
                result.append(bg->property("color").value<QColor>());
            }
            return result;
        };
        const auto before = colors();
        click(name);
        QTest::qWait(animationSample);
        const auto during = colors();
        shot("qml-switch-"+name);
        QTest::qWait(animationWait - animationSample);
        const auto after = colors();
        for (int i = 0; i < before.size(); ++i)
            check(before[i]!=during[i] && during[i]!=after[i],"theme transition intermediate frame");
        QTest::qWait(200);
        check(colors()==after,"theme buttons still animating after 300 ms");
    }
    void checkMenu(const QString& popupName,const QString& rowName)
    {
        auto menu = window->findChild<QObject*>(popupName);
        check(menu,"list popup");
        QTest::qWait(animationSample);
        const auto opacity = menu->property("opacity").toReal();
        const auto scale = menu->property("scale").toReal();
        check(opacity>0 && opacity<1 && scale>.89 && scale<1,"popup intermediate frame");
        shot("qml-"+popupName+"-opening");
        QTest::qWait(animationWait - animationSample);
        check(menu->property("opened").toBool() && menu->property("scale").toReal()==1,"popup settled");
        auto panel = menu->property("background").value<QQuickItem*>();
        const bool below = popupName=="durations";
        auto trigger = item(below ? "duration" : "lan");
        check(panel && panel->property("arrowBelow").toBool()==below,"arrow on trigger side");
        const auto arrow = panel->mapToScene({panel->property("arrowX").toReal(),below ? panel->height() : 0});
        const auto center = trigger->mapToScene(trigger->boundingRect().center());
        check(qAbs(arrow.x()-center.x())<=1 && (below ? arrow.y()<center.y() : arrow.y()>center.y()),
              "popup arrow points to trigger");
        shot("qml-"+popupName);
        auto row = item(rowName);
        auto highlight = item(rowName+"Highlight");
        QTest::mouseMove(window,QPoint(14,14));
        QTest::qWait(animationWait);
        check(highlight->opacity()==0,"row idle");
        QTest::mouseMove(window,row->mapToScene(QPointF(row->width()/2,row->height()/2)).toPoint());
        check(highlight->opacity()>=.6 && highlight->opacity()<1,"immediate highlight");
        shot("qml-"+popupName+"-hover");
        QTest::qWait(animationWait);
        check(highlight->opacity()==1,"highlight finished");
        QTest::mouseMove(window,QPoint(14,14));
        QTest::qWait(animationSample);
        check(highlight->opacity()>0 && highlight->opacity()<1,"highlight fade");
    }
    void shot(const QString& name)
    {
        if (shots) check(window->grabWindow().save(name+".png"),"snapshot failed");
    }
    void checkCorners(bool rounded)
    {
        const auto frame = window->grabWindow();
        check(!frame.isNull(),"capture window corners");
        const int right = frame.width()-1, bottom = frame.height()-1;
        // The offscreen software backend flattens transparent pixels onto black.
        auto clear = [&](QColor pixel) { return frame.hasAlphaChannel() ? pixel.alpha()==0 : pixel==Qt::black; };
        for (int x : {0,right}) {
            for (int y : {0,bottom}) {
                const auto corner = frame.pixelColor(x,y);
                check(rounded ? clear(corner) : corner==frame.pixelColor(right/2,y),
                      rounded ? "transparent window corners" : "maximized corners fill the screen");
            }
        }
        for (auto point : {QPoint(0,bottom/2),QPoint(right,bottom/2),QPoint(right/2,0),QPoint(right/2,bottom)})
            check(!clear(frame.pixelColor(point)) && frame.pixelColor(point).alpha()==255,"window edges have no inset");
    }
    void settle(const QString& name)
    {
        QTest::qWait(animationWait);
        shot(name);
    }
    void checkMotion(QQuickItem::TransformOrigin origin, const QString& name)
    {
        auto scene = window->property("contentItem").value<QQuickItem*>();
        check(scene && QTest::qWaitFor([&] {
            return scene->opacity()>.4 && scene->opacity()<.8;
        },1000),"window fade intermediate frame");
        check(window->isVisible() && scene->scale()<1,"window scaled during transition");
        check(scene->transformOrigin()==origin,"window motion origin");
        shot(name);
    }
    void waitWindowState(QWindow::Visibility state)
    {
        check(QTest::qWaitFor([&] {
            return window->visibility()==state && !window->property("transitioning").toBool();
        },1500),"window transition finished");
    }
    void waitHidden()
    {
        check(QTest::qWaitFor([&] { return !window->isVisible(); },1500),"window hidden after animation");
    }
    void restoreFromTray()
    {
        const bool reversing = window->isVisible();
        check(QMetaObject::invokeMethod(window,"restoreFromTray"),"tray activation");
        checkMotion(QQuickItem::BottomRight,reversing ? "qml-tray-reverse" : "qml-tray-restore");
        check(QMetaObject::invokeMethod(window,"restoreFromTray"),"second tray activation");
        auto scene = window->property("contentItem").value<QQuickItem*>();
        check(QTest::qWaitFor([&] { return scene->scale()==1 && scene->opacity()==1; },1500) &&
              window->isVisible(),"restored full window");
    }
};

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

drop::nearby::Config simulatedLan();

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
          ui.item("updateStatus")->property("text").toString().contains("自动停止分享"),"explain share shutdown");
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
    check(!restarted.session()["running"].toBool(),"stopped share stays stopped on restart");
    QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    check(!prefs.contains("share/address") && !prefs.contains("share/adapter"),"clear share restore settings");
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
    ui.click("duration");
    QTest::qWait(animationWait);
    auto amount = ui.item("durationAmount");
    check(!ui.item("applyDuration")->isEnabled(),"blank duration is invalid");
    amount->setProperty("text","7");
    ui.click("durationUnit1440");
    ui.settle("qml-custom-duration");
    ui.click("applyDuration");
    check(c.session()["minutes"]==7*1440 && ui.item("duration")->property("text")=="7 天",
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

void listMotion(const QString& folder)
{
    Desktop ui;
    auto& controller = ui.controller;
    auto list = ui.item("fileList0");
    auto count = [&](int n) {
        check(QTest::qWaitFor([&] { return list->property("count").toInt()==n; }),"local list count");
    };
    auto fading = [](QQuickItem* row) { return row && row->opacity()>0 && row->opacity()<1; };
    controller.note("a");
    count(1);
    QTest::qWait(animationSample);
    QPointer<QQuickItem> first = ui.item("fileRow0_0");
    ui.shot("qml-first-add");
    check(fading(first) && first->x()>0,"first item animates in");
    QTest::qWait(animationWait-animationSample);
    check(first->opacity()==1 && first->x()==0,"entry settles");
    const auto top = first->mapToItem(list,{0,0}).y();
    controller.note("b");
    count(2);
    QTest::qWait(animationSample);
    QPointer<QQuickItem> second = ui.item("fileRow0_0");
    ui.shot("qml-list-add");
    check(fading(second) && first && first==ui.item("fileRow0_1"),"prepend preserves existing row");
    auto y = first->mapToItem(list,{0,0}).y();
    check(y>top && y<top+first->height(),"prepend moves existing row down");
    QTest::qWait(animationWait-animationSample);
    ui.click("quickUnshare0");
    count(1);
    QTest::qWait(animationSample);
    ui.shot("qml-list-remove");
    check(fading(second) && !second->isEnabled(),"removed row fades without accepting input");
    check(first && first==ui.item("fileRow0_0") && first->mapToItem(list,{0,0}).y()>top,
          "remaining row moves up");
    QTest::qWait(animationWait-animationSample);
    check(!second && first && first->mapToItem(list,{0,0}).y()==top,"remaining row settles");
    ui.click("quickUnshare0");
    count(0);
    QTest::qWait(animationSample);
    ui.shot("qml-last-remove");
    check(fading(first),"last item animates out");
    QTest::qWait(animationWait-animationSample);
    check(!first && !ui.warnings,"rows released without warnings");
    controller.note("keep");
    count(1);
    QTest::qWait(70);
    QPointer<QQuickItem> kept = ui.item("fileRow0_0");
    controller.note("remove");
    count(2);
    QTest::qWait(70);
    controller.remove(controller.shared().first().toMap()["id"].toString());
    count(1);
    QTest::qWait(animationWait);
    check(kept && kept==ui.item("fileRow0_0") && kept->opacity()==1 && kept->x()==0 &&
          kept->mapToItem(list,{0,0}).y()==top && kept->isEnabled() && !ui.warnings,
          "rapid insert and removal leave the original row ready for input");

    controller.setTheme("Aurora");
    QTest::mouseMove(ui.window,{10,10});
    QFile text(folder+"/settings.json");
    check(text.open(QIODevice::WriteOnly) && text.write("{}")==2,"reader text fixture");
    text.close();
    controller.addFiles({QUrl::fromLocalFile(text.fileName())});
    count(2);
    const auto path = folder+"/"+QString("Project-2026-").repeated(8)+"screen.png";
    QImage image(8,8,QImage::Format_RGB32);
    image.fill(Qt::green);
    check(image.save(path),"reader image fixture");
    controller.addFiles({QUrl::fromLocalFile(path)});
    count(3);
    ui.settle("qml-reader-columns");
    check(!ui.item("noteAction0_0")->isVisible() && ui.item("noteAction0_1")->isVisible(),
          "mixed rows with and without copy");
    auto readers = ui.item("readerCount0");
    check(!readers->isVisible() && !ui.item("readerCount1")->isVisible() &&
          !ui.item("readerCount2")->isVisible(),"zero reader counts are hidden");
    const auto pathWidth = ui.item("fileSource0_0")->width();
    check(pathWidth==ui.item("fileSource0_1")->width() && pathWidth==ui.item("fileTitle0_2")->width(),
          "hidden reader and copy buttons reserve their columns");
    // Exercise multiple counts without requiring additional LAN interfaces.
    readers->setProperty("count",1);
    ui.item("readerCount1")->setProperty("count",2);
    ui.item("readerCount2")->setProperty("count",3);
    QTest::qWait(100);
    check(readers->isVisible() && readers->property("glyph")=="Nodes" && readers->property("text")=="1" &&
          readers->property("tip")=="1 个节点正在访问","node count has an explanatory tooltip");
    check(!readers->property("baseFill").value<QColor>().alpha() &&
          !readers->property("hoverFill").value<QColor>().alpha() &&
          readers->property("ink")==readers->property("iconTint"),"subtle reader count has no fill");
    const auto left = [](QQuickItem* item) { return item->mapToScene({}).x(); };
    auto checkColumns = [&] {
        auto source = ui.item("fileSource0_0");
        check(source->property("truncated").toBool() &&
              source->parentItem()->clip() && left(source)+source->width()+10<=left(readers),
              "long source elides before the separate reader column");
        check(left(readers)==left(ui.item("readerCount1")) && left(readers)==left(ui.item("readerCount2")) &&
              left(ui.item("quickUnshare0"))==left(ui.item("quickUnshare1")) &&
              left(ui.item("more0_0"))==left(ui.item("more0_1")),"reader and action columns stay aligned");
    };
    checkColumns();
    check(pathWidth==ui.item("fileSource0_0")->width(),"reader activity must not reflow paths");
    const auto original = left(readers);
    readers->setProperty("count",12);
    ui.settle("qml-reader-active");
    check(left(readers)==original && readers->property("text")=="12","a second digit does not move the column");
    ui.window->resize(ui.window->minimumSize());
    ui.settle("qml-reader-narrow");
    checkColumns();
    QTest::mouseMove(ui.window,readers->mapToScene(readers->boundingRect().center()).toPoint());
    QTest::qWait(600);
    ui.shot("qml-reader-tip");
    check(readers->property("showHint").toBool() && !ui.warnings,"reader hint works in a narrow layout");
    check(ui.window->cursor().shape()==Qt::PointingHandCursor,"enabled reader button has hand cursor");
    readers->setProperty("count",0);
    QTest::mouseMove(ui.window,{10,10});
    ui.settle("qml-reserved-actions");
    check(!readers->isVisible() && ui.item("fileSource0_0")->width()==ui.item("fileSource0_1")->width() &&
          left(ui.item("fileSource0_0"))+ui.item("fileSource0_0")->width()+14<=left(ui.item("fileActions0_0")),
          "text stays out of the action column even if both buttons are hidden");

    check(QFile::rename(path,folder+"/original.png"),"move shared image aside");
    check(QTest::qWaitFor([&]{return controller.shared().first().toMap()["missing"].toBool();}),
          "source disappearance detected");
    image.fill(Qt::blue);
    check(image.save(path),"replace the shared image");
    check(QTest::qWaitFor([&]{return ui.find("approveShare0") && ui.item("approveShare0")->isVisible();}),
          "replacement requires confirmation");
    ui.settle("qml-protection-row");
    ui.checkProtection("approveShare0","warning");
    auto checkGap = [&] {
        auto source = ui.item("fileSource0_0");
        auto approve = ui.item("approveShare0");
        check(left(source)+source->width()+14<=left(approve) &&
              left(approve)+approve->width()<left(ui.item("quickUnshare0")),"warning clears path and actions");
    };
    checkGap();
    controller.setLanguage("pt_BR");
    controller.setTheme("Light");
    ui.settle("qml-protection-wide-label");
    checkGap();
    controller.setLanguage("zh_CN");
    QTest::qWait(animationWait);
    ui.click("approveShare0");
    ui.settle("qml-protection-confirm");
    ui.checkProtection("confirmShare","warning");
    check(controller.shared().first().toMap()["review"].toBool(),"opening protection dialog keeps file private");
    ui.click("confirmShare");
    check(QTest::qWaitFor([&]{return !controller.shared().first().toMap()["review"].toBool();}) && !ui.warnings,
          "only confirming publishes the replacement");
}

void selection(const QString& folder)
{
    QJsonArray records;
    for (int i=0;i<2;++i) {
        const auto name = QString("copy%1.txt").arg(i);
        QFile file(folder+"/"+name);
        check(file.open(QIODevice::WriteOnly) && file.write("a")==1,"test download");
        file.close();
        // Both copies were modified since download. Confirm must not trash either one.
        records.append(QJsonObject{{"path",file.fileName()},{"name",name},{"key",name},
                                   {"bytes",1},{"size","1 B"},{"source","Workstation"},{"modified",1}});
    }
    QSettings(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop").setValue(
        "download/records",QJsonDocument(records).toJson());
    Desktop ui;
    auto& c = ui.controller;
    auto& downloads = c.downloads;
    auto tab = [&](int index) { ui.click("tab"+QString::number(index)); QTest::qWait(animationWait); };
    auto checkHand = [&](const QString& name) {
        const auto button = ui.item(name);
        QTest::mouseMove(ui.window,button->mapToScene({button->width()/2,button->height()/2}).toPoint());
        if (!QTest::qWaitFor([&]{return ui.window->cursor().shape()==Qt::PointingHandCursor;},300))
            throw std::runtime_error("No hand cursor over "+name.toStdString());
    };
    auto pick = [&](int page,int row,Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        auto item = ui.item(QString("fileRow%1_%2").arg(page).arg(row));
        QTest::mouseClick(ui.window,Qt::LeftButton,modifiers,item->mapToScene({85,25}).toPoint());
        QTest::qWait(50);
    };
    auto count = [&](int page,int expected) {
        const auto actual = ui.item("batchCount"+QString::number(page))->property("text").toString();
        if (actual!=QString("已选 %1").arg(expected))
            throw std::runtime_error(QString("page %1 expected %2, got %3").arg(page).arg(expected).arg(actual).toStdString());
    };
    c.note("one");
    c.note("two");
    c.note("three");
    check(QTest::qWaitFor([&]{return c.shared().size()==3;}),"shared notes");
    tab(0);
    for (const auto name : {"closeWindow","minimizeWindow","maximizeWindow","menuButton",
                            "choose","note","captureScreen","tab0","multiSelect0","quickUnshare0","more0_0"})
        checkHand(name);
    ui.click("multiSelect0");
    c.setTheme("Aurora");
    const QPoint outside(10,120);
    QTest::mouseMove(ui.window,outside);
    QTest::qWait(animationWait);
    auto action = ui.item("unshareSelected");
    const auto center = action->mapToScene(action->boundingRect().center()).toPoint();
    // Sample the composed background inside the padding, away from the label.
    auto fill = [&] {
        const auto image = ui.window->grabWindow();
        const auto point = action->mapToScene({6,action->height()/2});
        // Offscreen grabWindow() can report a DPR of 1 even for a scaled frame.
        return image.pixelColor((point*(qreal(image.width())/ui.window->width())).toPoint());
    };
    const auto disabled = fill();
    QTest::mouseMove(ui.window,center);
    QTest::mousePress(ui.window,Qt::LeftButton,Qt::NoModifier,center);
    QTest::qWait(60);
    check(!action->isEnabled() && !action->property("hovered").toBool() &&
          !action->property("showHint").toBool() && action->scale()==1 && fill()==disabled &&
          ui.window->cursor().shape()!=Qt::PointingHandCursor,"disabled action stays idle");
    QTest::mouseRelease(ui.window,Qt::LeftButton,Qt::NoModifier,center);
    QTest::mouseMove(ui.window,outside);
    pick(0,1);
    count(0,1);
    check(ui.item("selectionBox0_1")->property("marked").toBool() &&
          !ui.item("selectionBox0_0")->property("marked").toBool(),"checkbox follows the selected row");
    check(action->isEnabled() && action->opacity()==1,"enabling does not start a second fade");
    const auto idle = fill();
    const auto hover = c.palettes()[c.theme()].toMap()["hover"].value<QColor>();
    auto checkFade = [&](QPoint dest,QColor target) {
        // In Aurora the red channel used to overshoot both endpoints on entry and exit.
        int distance = qAbs(fill().red()-target.red());
        QTest::mouseMove(ui.window,dest);
        for (int i=0; i<9; ++i) {
            QTest::qWait(20);
            const int next = qAbs(fill().red()-target.red());
            check(next<=distance+1,"batch hover must not flash or reverse");
            distance = next;
        }
        check(distance<=1,"batch hover reaches its destination");
    };
    checkFade(center,hover);
    checkFade(outside,idle);
    pick(0,2,Qt::ControlModifier);
    count(0,2);
    ui.click("unshareSelected");
    check(QTest::qWaitFor([&]{return c.shared().size()==1;}),"only unshare selection");
    QList<drop::Remote> files;
    QTcpServer sender;
    check(sender.listen(QHostAddress::LocalHost),"selection test sender");
    const QUrl address(QString("http://127.0.0.1:%1").arg(sender.serverPort()));
    for (int i=1;i<=55;++i) {
        drop::Item file{QString::number(i),QString("Document %1.pdf").arg(i),QString(64,'a'),1024,{},"Workstation"};
        files.append({file,address,"host"});
    }
    downloads.setAvailable(files);
    tab(1);
    QTest::mouseMove(ui.window,{5,5});
    ui.settle("qml-compact-banner");
    check(ui.item("fileList1")->height()>=4*ui.item("fileRow1_0")->height(),"four full rows with default pagination");
    checkHand("downloadAll");
    checkHand("downloadAllMenu");
    ui.click("downloadAllMenu");
    ui.settle("qml-batch-menu");
    check(ui.item("downloadAllTo")->property("text")=="全部下载至","download destination menu");
    checkHand("downloadAllTo");
    QTest::keyClick(ui.window,Qt::Key_Escape);
    QTest::qWait(animationWait);
    pick(1,1,Qt::ControlModifier);
    count(1,1);
    pick(1,3,Qt::ShiftModifier);
    count(1,3);
    pick(1,0,Qt::ControlModifier);
    count(1,4);
    ui.click("nextPage1");
    QTest::qWait(animationWait);
    pick(1,1,Qt::ShiftModifier);
    count(1,52);
    ui.click("selectAll1");
    count(1,55);
    ui.click("selectAll1");
    count(1,0);
    check(!ui.item("downloadAll")->isEnabled(),"cannot download an empty selection");
    QTest::keyClick(ui.window,Qt::Key_A,Qt::ControlModifier);
    count(1,55);
    tab(0);
    check(!ui.item("listPage1")->property("selecting").toBool(),"leaving a tab exits selection immediately");
    tab(1);
    check(ui.item("multiSelect1")->isVisible() && ui.item("pageNumber1")->property("text")=="2 / 2",
          "switching backs out of selection but preserves pagination");
    ui.click("multiSelect1");
    count(1,0);
    QTest::keyClick(ui.window,Qt::Key_Escape);
    check(ui.item("multiSelect1")->isVisible(),"escape selection");
    pick(1,1,Qt::ControlModifier);
    pick(1,3,Qt::ControlModifier);
    ui.settle("qml-multi");
    downloads.setAvailable(files.first(53));
    count(1,1);
    downloads.setDefaultFolder(QUrl::fromLocalFile(folder));
    ui.click("downloadAll");
    check(downloads.active().size()==1 && downloads.active().first().toMap()["key"]==files[51].key(),
          "selection by identity across refresh");
    tab(2);
    ui.click("multiSelect2");
    ui.click("selectAll2");
    ui.window->resize(916,780);
    for (const auto lang : {"ru","en","ja","ko","de","es","fr","it","pt_BR","tr","zh_TW","zh_CN"}) {
        c.setLanguage(lang);
        QTest::qWait(75);
        const auto last = ui.item("endSelection2");
        auto banner = ui.item("banner");
        auto note = ui.item("note");
        auto capture = ui.item("captureScreen");
        const auto noteBounds = note->mapRectToItem(banner,note->boundingRect());
        const auto captureBounds = capture->mapRectToItem(banner,capture->boundingRect());
        check(capture->isVisible() && captureBounds.left()>noteBounds.right() &&
              captureBounds.center().y()==noteBounds.center().y(),"screenshot follows the note button");
        check(captureBounds.right()<=banner->width()-100,"localized actions leave space for the illustration");
        check(last->x()+last->width()<=last->parentItem()->width()+1 &&
              ui.item("batchCount2")->width()>30,"compact transfer actions fit");
        if (shots && c.language()=="ru") ui.settle("qml-multi-small");
    }
    ui.click("pauseSelected");
    check(QTest::qWaitFor([&]{return ui.item("resumeSelected")->isEnabled();}),"pause selected");
    ui.click("resumeSelected");
    check(ui.item("pauseSelected")->isEnabled(),"resume selected");
    ui.click("cancelSelected");
    check(QTest::qWaitFor([&]{return downloads.active().isEmpty();}),"cancel selection");
    // Keep the entry wider than the row even with narrow fallback glyphs.
    Q_EMIT downloads.saved(QStringLiteral("产品设计评审会议纪要与需求变更清单（含附件和交互说明）-")+
                           QStringLiteral("review-").repeated(12)+"2026-12-25.pdf");
    Q_EMIT downloads.saved("项目进度表.xlsx");
    tab(4);
    auto multi = ui.item("multiSelect4");
    check(multi->property("kind")!="border" && multi->property("glyph")=="SelectArea",
          "multi-select uses the selection tool icon");
    checkHand("copyEvent0");
    const auto before = c.history();
    check(before.size()>=2,"history for copying");
    QTest::mouseMove(ui.window,{5,5});
    ui.shot("qml-history-readonly");
    check(ui.item("fileRow4_1")->property("truncated").toBool(),"long history entry is elided");
    ui.click("copyEvent1");
    check(QGuiApplication::clipboard()->text()==before.at(1) && multi->isVisible() && c.history()==before,
          "copy one event without entering selection or changing history");
    pick(4,0,Qt::ControlModifier);
    check(!ui.find("forgetSelected4") && !ui.item("copyEvent0")->isVisible(),"history offers batch copy only");
    const auto line = before.first();
    Q_EMIT downloads.saved("会议纪要.txt");
    check(QTest::qWaitFor([&]{return c.history().first()!=line;}),"new event");
    ui.click("copyEvents");
    check(QGuiApplication::clipboard()->text()==line,"copy original selected event");
    QTest::qWait(animationWait);
    const auto updated = c.history();
    pick(4,0,Qt::ControlModifier);
    count(4,2);
    ui.shot("qml-history-multi");
    ui.click("copyEvents");
    check(QGuiApplication::clipboard()->text()==updated.first()+"\n"+line && c.history()==updated,
          "multi-copy uses display order and leaves records intact");
    ui.click("endSelection4");
    ui.click("copyEvent0");
    check(QGuiApplication::clipboard()->text()==updated.first() && c.history()==updated,
          "single copy follows the row after insertion");
    tab(3);
    QTest::mouseMove(ui.window,{5,5});
    if (shots) {
        QTest::qWait(2200); // Let clipboard feedback disappear.
        ui.shot("qml-list-actions");
        c.setTheme("Light");
        ui.settle("qml-list-actions-light");
        c.setTheme("Dark");
        QTest::qWait(animationWait);
    }
    checkHand("deleteCopies");
    ui.click("deleteCopies");
    ui.settle("qml-delete-confirm");
    ui.checkProtection("confirm","danger");
    auto prompt = ui.window->findChild<QObject*>("prompt");
    check(prompt && prompt->property("message").toString().contains("2 个") &&
          downloads.finished().size()==2,"confirm count before deleting");
    ui.click("cancelPrompt");
    QTest::qWait(animationWait);
    check(downloads.finished().size()==2,"cancel keeps all records");
    pick(3,0,Qt::ControlModifier);
    count(3,1);
    ui.click("deleteCopies");
    QTest::qWait(animationWait);
    check(prompt->property("message").toString().contains("选中的 1 个"),"confirm selected copies");
    QSignalSpy errors(&downloads,&drop::Downloads::failed);
    ui.click("confirm");
    QTest::qWait(animationWait);
    check(errors.size()==1 && downloads.finished().size()==2,"preserve modified files");
    ui.click("forgetSelected3");
    check(downloads.finished().size()==1 && QFile::exists(folder+"/copy0.txt"),"forget keeps copy");
    check(!ui.warnings,"selection QML warnings");
}

void scrolling()
{
    Desktop ui;
    ui.window->resize(916,654);
    ui.menuAction("preferences");
    QTest::qWait(animationWait);
    // Constrain the style tab to exercise wheel, mouse and touch input.
    ui.item("settingsPage")->setHeight(432);
    ui.click("styleTab");
    QTest::qWait(animationWait);
    auto scroll = ui.item("settingsScroll");
    auto bar = ui.item("settingsScrollBar");
    check(!scroll->property("interactive").toBool(),"desktop starts without swipe gestures");
    check(bar->opacity()==0,"idle settings scrollbar is transparent");
    ui.checkWheel(scroll);
    check(bar->opacity()>0,"immediate wheel movement reveals scrollbar");
    check(QTest::qWaitFor([&]{return bar->opacity()==0;},1600),"idle settings scrollbar fades away");
    auto y = [&] { return scroll->property("contentY").toReal(); };
    auto drag = [&](QPoint from, int dy) {
        QTest::mousePress(ui.window,Qt::LeftButton,Qt::NoModifier,from);
        for (int i=1; i<=8; ++i)
            QTest::mouseMove(ui.window,from+QPoint(0,i*dy/8),15);
        QTest::mouseRelease(ui.window,Qt::LeftButton,Qt::NoModifier,from+QPoint(0,dy));
        QTest::qWait(80);
    };
    const auto start = scroll->mapToScene({12,300}).toPoint();
    drag(start,-140);
    check(y()==0,"mouse drag on the page must not scroll");
    auto card = ui.item("Violet");
    drag(card->mapToScene(card->boundingRect().center()).toPoint(),-185);
    check(y()==0,"mouse drag over a choice must not scroll");
    check(ui.controller.theme()=="Dark","mouse drag off a choice must not select it");
    drag(bar->mapToScene({bar->width()/2,40}).toPoint(),100);
    check(y()>0,"scrollbar still draggable");
    ui.scrollSettings(false);
    const auto overBar = bar->mapToScene(bar->boundingRect().center()).toPoint();
    ui.wheel(overBar,-120);
    check(y()>0 && !scroll->property("moving").toBool(),"immediate wheel motion over the scrollbar");
    ui.scrollSettings(true);
    ui.scrollSettings(false);
    auto pad = QTest::createTouchDevice(QInputDevice::DeviceType::TouchPad);
    QTest::touchEvent(ui.window,pad).press(0,start,ui.window);
    check(!scroll->property("interactive").toBool(),"a touchpad is not a touchscreen");
    QTest::touchEvent(ui.window,pad).release(0,start,ui.window);
    auto screen = QTest::createTouchDevice(QInputDevice::DeviceType::TouchScreen);
    QTest::touchEvent(ui.window,screen).press(0,start,ui.window);
    check(scroll->property("interactive").toBool(),"touchscreen enables native swipes on first press");
    for (int i=1; i<=8; ++i) {
        QTest::qWait(20);
        QTest::touchEvent(ui.window,screen).move(0,start-QPoint(0,i*18),ui.window);
    }
    QTest::touchEvent(ui.window,screen).release(0,start-QPoint(0,144),ui.window);
    check(QTest::qWaitFor([&] { return y()>0; },500),"finger swipes still scroll");
    for (auto type : {QEvent::MouseButtonPress,QEvent::MouseButtonRelease}) {
        QMouseEvent companion(type,start,start,ui.window->mapToGlobal(start),Qt::LeftButton,
                              type==QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
                              Qt::NoModifier,Qt::MouseEventSynthesizedBySystem,screen);
        QGuiApplication::sendEvent(ui.window,&companion);
    }
    check(scroll->property("interactive").toBool(),"a companion mouse event keeps the touchscreen active");
    ui.wheel(start,120);
    check(!scroll->property("interactive").toBool() && !scroll->property("moving").toBool(),
          "wheel cancels finger motion on a hybrid device");
    ui.scrollSettings(false);
    QTest::touchEvent(ui.window,screen).press(0,start,ui.window);
    QTest::touchEvent(ui.window,screen).release(0,start,ui.window);
    drag(start,-140);
    check(y()==0 && !scroll->property("interactive").toBool(),"switching back to a mouse disables page dragging");
    ui.click("generalTab");
    check(y()==0,"switching tabs resets scroll position");
    auto folder = ui.item("defaultFolder");
    folder->forceActiveFocus(Qt::TabFocusReason);
    check(folder->mapToItem(scroll,{0,folder->height()}).y()<=scroll->height(),"reveal focused folder");
    ui.item("languagePicker")->forceActiveFocus(Qt::BacktabFocusReason);
    check(ui.item("languagePicker")->mapToItem(scroll,{0,0}).y()>=0,"reveal focused language");
    ui.click("back");
    QTest::qWait(animationWait);
    for (int i=0; i<8; ++i) ui.controller.note(QString::number(i));
    auto list = ui.item("fileList0");
    check(QTest::qWaitFor([&] { return list->property("contentHeight").toReal()>list->height(); }),"scrollable file list");
    check(!list->property("interactive").toBool() && list->property("keyNavigationEnabled").toBool(),
          "keyboard navigation works without touch gestures");
    QTest::qWait(animationWait);
    auto more = ui.item("more0_0");
    auto fileBar = ui.item("fileList0Bar");
    auto pane = ui.item("filePane");
    auto grip = fileBar->property("contentItem").value<QQuickItem*>();
    const auto buttonRight = [&] { return more->mapToItem(pane,{more->width(),0}).x(); };
    const auto right = buttonRight();
    check(qAbs(pane->width()-right-20)<0.5 && right+6<=fileBar->mapToItem(pane,{0,0}).x(),
          "original button position clears the scrollbar hit area");
    check(grip && qAbs(pane->width()-grip->mapToItem(pane,{grip->width(),0}).x()-4)<0.5,
          "scrollbar thumb sits four pixels inside the file card");
    ui.checkWheel(list);
    check(fileBar->opacity()>0 && buttonRight()==right,"showing the scrollbar keeps actions in place");
    ui.shot("qml-file-scrollbar");
    drag(list->mapToScene({90,list->height()-20}).toPoint(),-105);
    check(list->property("atYBeginning").toBool(),"mouse drag must not pan files");
    QList<drop::Remote> files;
    for (int i=1; i<=101; ++i) {
        drop::Item file{QString::number(i),QString("Document %1.pdf").arg(i),QString(64,'a'),1024,{},"Workstation"};
        files.append({file,QUrl("http://127.0.0.1"),"host"});
    }
    auto& downloads = ui.controller.downloads;
    downloads.setAvailable(files);
    ui.click("tab1");
    ui.settle("qml-pagination");
    auto text = [&](const QString& name) { return ui.item(name)->property("text").toString(); };
    auto count = [&]{ return ui.item("fileList1")->property("count").toInt(); };
    check(ui.item("fileList1")->height()>=3*ui.item("fileRow1_0")->height(),"three full rows with compact pagination");
    check(count()==50 && text("tabCount1")=="99+" && text("totalCount1")=="共 101 项","capped badge and exact total");
    check(!ui.item("prevPage1")->isEnabled() && text("pageNumber1")=="1 / 3","first page");
    ui.item("fileList1")->setProperty("contentY",500);
    ui.click("nextPage1");
    check(count()==50 && text("pageNumber1")=="2 / 3" && ui.item("fileList1")->property("atYBeginning").toBool(),
          "page change resets scroll");
    ui.click("nextPage1");
    check(count()==1 && !ui.item("nextPage1")->isEnabled(),"last page");
    ui.click("tab0");
    QTest::qWait(animationWait);
    check(!ui.item("pager0")->isVisible(),"short list needs no pager");
    ui.click("tab1");
    ui.settle("qml-pagination-last");
    check(text("pageNumber1")=="3 / 3","restore separate page per tab");
    downloads.setAvailable(files.first(100));
    check(QTest::qWaitFor([&]{return count()==50 && text("pageNumber1")=="2 / 2";}),"clamp after removal");
    check(text("tabCount1")=="99+" && text("totalCount1")=="共 100 项","three digit count");
    downloads.setAvailable(files.first(99));
    check(QTest::qWaitFor([&]{return count()==49 && text("tabCount1")=="99";}),"two digit count");
    ui.click("prevPage1");
    downloads.setAvailable(files.first(50));
    check(QTest::qWaitFor([&]{return count()==50 && !ui.item("pager1")->isVisible();}),"exactly one full page");
    downloads.setAvailable({});
    check(QTest::qWaitFor([&]{return count()==0 && !ui.item("tabCount1")->isVisible();}),"empty badge");
    check(!ui.warnings,"input QML warnings");
}

void mobileThemes()
{
    Desktop ui(simulatedLan());
    auto& c = ui.controller;
    ui.startLan();
    const auto link = ui.link();
    QNetworkAccessManager client;
    client.setProxy(QNetworkProxy::NoProxy);
    auto get = [&](const QString& path) {
        auto reply = client.get(QNetworkRequest(QUrl(link+path)));
        check(QTest::qWaitFor([&] { return reply->isFinished(); }) &&
              reply->error()==QNetworkReply::NoError,"read themed page");
        reply->deleteLater();
        return reply->readAll();
    };
    QWebSocket live;
    live.setProxy(QNetworkProxy::NoProxy);
    QSignalSpy messages(&live,&QWebSocket::textMessageReceived);
    QUrl url(link+"/live");
    url.setScheme("ws");
    live.open(url);
    check(QTest::qWaitFor([&] { return live.isValid(); }),"live browser connected");
    ui.menuAction("preferences");
    QTest::qWait(animationWait);
    ui.click("styleTab");
    for (const auto& name : c.palettes().keys()) {
        if (name!=c.theme()) {
            ui.click(name);
            check(QTest::qWaitFor([&] { return !messages.empty(); }) &&
                  messages.takeFirst().first()=="theme","theme change notifies existing browser");
        }
        auto data = QJsonDocument::fromJson(get("/files")).object();
        auto palette = data["theme"].toObject();
        const auto expected = c.palettes()[name].toMap();
        check(palette["name"]==name && palette["dark"].toBool()==expected["dark"].toBool(),"mobile mode");
        check(palette["scene"].toString()==expected["scene"].toString(),"same scene on phone");
        for (auto key : {"base","panel","field","line","border","tint","hover",
                         "ink","text","muted","accent","focus","brand",
                         "noticeFill","noticeInk","noticeHover","noticeBorder",
                         "warningFill","warningInk","warningHover","warningBorder",
                         "dangerFill","dangerInk","dangerHover","dangerBorder"})
            check(palette[key].toString()==expected[key].value<QColor>().name(),"desktop color on phone");
        check(get("").contains("applyTheme("+QJsonDocument(palette).toJson(QJsonDocument::Compact)+");"),
              "initial page has current theme before refresh");
        check(ui.link()==link && data["uploads"].toBool() && live.isValid(),"same session and permissions");
    }
    live.close();
    check(!ui.warnings,"mobile theme QML warnings");
}

void languages()
{
    using drop::Controller;
    check(Controller::matchLanguage({"zh-Hant-HK"})=="zh_TW" &&
          Controller::matchLanguage({"zh-HK"})=="zh_TW" &&
          Controller::matchLanguage({"zh-Hans-SG"})=="zh_CN","Chinese writing systems");
    check(Controller::matchLanguage({"nl-NL","es-MX","en-US"})=="es" &&
          Controller::matchLanguage({"pt-PT"})=="pt_BR" &&
          Controller::matchLanguage({"de-AT"})=="de" &&
          Controller::matchLanguage({"nl-NL"})=="en","system language preferences and fallback");
    {
        Desktop ui;
        auto& c = ui.controller;
        c.setTheme("Aurora");
        ui.menuAction("preferences");
        ui.settle("qml-languages");
        auto picker = ui.item("languagePicker");
        check(picker->property("count").toInt()==13 && picker->property("displayText")=="简体中文",
              "system and twelve language options");
        ui.click("languagePicker");
        ui.settle("qml-language-list");
        auto list = ui.item("languageList");
        check(list->property("contentHeight").toReal()>list->height(),"bounded language list");
        auto systemItem = ui.item("language_system");
        check(systemItem->mapToItem(list,{0,0}).y()>=0,"system option visible on first open");
        ui.click("languagePicker");
        QTest::qWait(animationWait);
        check(!picker->property("down").toBool() && c.language()=="zh_CN" && ui.window->property("settingsOpen").toBool(),
              "clicking the language picker again closes its list without changing the language");
        const auto arrow = picker->mapToScene({picker->width()-22,picker->height()/2}).toPoint();
        QTest::mouseClick(ui.window,Qt::LeftButton,Qt::NoModifier,arrow);
        QTest::qWait(animationSample);
        check(picker->property("down").toBool(),"clicking the arrow opens the language list");
        QTest::mouseClick(ui.window,Qt::LeftButton,Qt::NoModifier,arrow);
        QTest::qWait(animationWait);
        check(!picker->property("down").toBool(),"the arrow also closes the list during its opening animation");
        ui.click("languagePicker");
        QTest::qWait(animationWait);
        check(picker->property("down").toBool(),"language list reopens after toggling");
        ui.wheel(list->mapToScene(list->boundingRect().center()).toPoint(),-120);
        check(list->property("contentY").toReal()>list->property("originY").toReal() && c.language()=="zh_CN","scroll without selecting");
        QTest::keyClick(ui.window,Qt::Key_Escape);
        QTest::qWait(animationWait);
        check(ui.window->property("settingsOpen").toBool() && !picker->property("down").toBool(),
              "Escape closes only the language menu");
        ui.window->resize(916,654);
        ui.chooseLanguage("ko");
        check(ui.item("generalTab")->property("text")!="常规","translated last item");
        ui.click("languagePicker");
        ui.settle("qml-language-end");
        QTest::keyClick(ui.window,Qt::Key_Home);
        check(picker->property("highlightedIndex").toInt()==0,"Home moves to the system option");
        QTest::keyClick(ui.window,Qt::Key_Return);
        QTest::qWait(animationWait);
        check(c.language()=="system" && c.effectiveLanguage()==Controller::matchLanguage(QLocale::system().uiLanguages()),
              "keyboard chooses system language");
        const auto options = c.languageOptions();
        check(picker->property("displayText").toString().contains(options.first().toMap()["name"].toString()),
              "system choice shows the resolved language");
        ui.chooseLanguage("es");
        check(ui.item("choose")->property("text")=="Elegir archivos" &&
              ui.item("captureScreen")->property("text")=="Captura de pantalla","Spanish action labels");
        for (const auto& entry : options.mid(1)) {
            const auto option = entry.toMap();
            const auto code = option["code"].toString();
            c.setLanguage(code);
            QTest::qWait(60);
            check(picker->property("displayText")==option["name"] && c.effectiveLanguage()==code,
                  "language displayed by its native name");
            check((ui.item("generalTab")->property("text")=="常规")==(code=="zh_CN"),
                  "language translated immediately");
            if (shots) ui.shot("qml-language-"+code);
        }
        ui.chooseLanguage("system");
        ui.shot("qml-language-system");
        c.setLanguage("invalid");
        check(c.language()=="system","ignore unknown language");
        check(!ui.warnings,"language menu QML warnings");
    }
    Desktop restored;
    check(restored.controller.language()=="system" &&
          restored.controller.effectiveLanguage()==Controller::matchLanguage(QLocale::system().uiLanguages()),
          "restore system choice instead of freezing the detected language");
}

double contrast(QColor a, QColor b)
{
    auto linear = [](double c) { return c<=.04045 ? c/12.92 : std::pow((c+.055)/1.055,2.4); };
    auto luminance = [&](QColor c) {
        return .2126*linear(c.redF())+.7152*linear(c.greenF())+.0722*linear(c.blueF());
    };
    const auto first = luminance(a), second = luminance(b);
    return (std::max(first,second)+.05)/(std::min(first,second)+.05);
}

void protectionThemes(Desktop& ui)
{
    // Keep the same buttons alive as themes change, just like an open dialog.
    QQmlComponent sample(&ui.engine);
    sample.setData(R"(
        import QtQuick
        Rectangle {
            x: 24; y: 24; z: 1000; width: 536; height: 62
            color: Theme.target.panel
            property string caption
            Row {
                anchors.centerIn: parent; spacing: 12
                Rectangle { width: 10; height: 10; radius: 5; y: 13; color: Theme.brand }
                UiText { text: caption; width: 74; height: 36; font.weight: Font.DemiBold }
                AppButton { objectName: "notice"; kind: "notice"; text: "打开最新版本" }
                AppButton { objectName: "warning"; kind: "warning"; text: "确认分享" }
                AppButton { objectName: "danger"; kind: "danger"; text: "强制保存" }
            }
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.target.line }
        }
    )",QUrl("qrc:/qml/ProtectionSample.qml"));
    QScopedPointer<QObject> object(sample.create());
    auto row = qobject_cast<QQuickItem*>(object.data());
    check(row,"create protection button samples");
    row->setParentItem(ui.window->contentItem());
    QTest::mouseMove(ui.window,{10,10});
    const auto palettes = ui.controller.palettes();
    QImage gallery;
    int y = 0;
    for (const auto& theme : drop::themes) {
        ui.controller.setTheme(theme.name);
        const auto colors = palettes[theme.name].toMap();
        auto color = [&](const QString& key) { return colors[key].value<QColor>(); };
        check(color("noticeFill")==theme.notice.fill && color("warningFill")==theme.warning.fill &&
              color("dangerFill")==theme.danger.fill,"use the selected theme's protection colors");
        check(contrast(theme.muted,theme.field)>=4.5,"legible disabled actions");
        for (const auto surface : {"panel","field","hover","tint"})
            check(contrast(theme.focus,color(surface))>=3,"keyboard focus visible against active surface");
        for (const QString level : {"notice","warning","danger"}) {
            ui.checkProtection(level,level);
            for (const QString state : {"Fill","Hover"})
                check(contrast(color(level+"Ink"),color(level+state))>=4.5,"readable button label and icon");
            for (const auto surface : {"panel","field","hover","tint"})
                check(contrast(color(level+"Border"),color(surface))>=3,"button outlined against active surface");
        }
        ui.item("danger")->setEnabled(false);
        ui.checkProtection("danger","danger");
        ui.item("danger")->setEnabled(true);
        if (shots) {
            row->setProperty("caption",ui.item(theme.name)->property("text"));
            QTest::qWait(50);
            const auto frame = ui.window->grabWindow();
            const auto scale = qreal(frame.width())/ui.window->width();
            const auto strip = frame.copy(QRect((row->position()*scale).toPoint(),(row->size()*scale).toSize()));
            if (gallery.isNull()) gallery = QImage(strip.width(),strip.height()*palettes.size(),QImage::Format_RGB32);
            QPainter(&gallery).drawImage(0,y,strip);
            y += strip.height();
        }
    }
    if (shots) check(gallery.save("qml-protection-themes.png"),"save protection theme samples");
}

void themes()
{
    {
        Desktop ui;
        auto& c = ui.controller;
        const auto palettes = c.palettes();
        ui.menuAction("preferences");
        ui.settle("qml-general");
        check(ui.item("generalTab")->property("checked").toBool() && ui.item("languagePicker")->isVisible() &&
              ui.item("closeQuit")->isVisible() && ui.item("defaultFolder")->isVisible() &&
              !ui.item("Light")->isVisible(),"general preferences open first");
        ui.item("generalTab")->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(ui.window,Qt::Key_Right);
        check(ui.item("networkTab")->property("checked").toBool() && ui.item("maxTransfers")->isVisible(),
              "network is the middle tab");
        QTest::keyClick(ui.window,Qt::Key_Right);
        check(ui.item("styleTab")->property("checked").toBool() && ui.item("Dusk")->isVisible(),
              "style is the rightmost tab");
        QTest::keyClick(ui.window,Qt::Key_Left);
        QTest::keyClick(ui.window,Qt::Key_Left);
        check(ui.item("generalTab")->property("checked").toBool(),"left arrow selects general tab");
        ui.click("styleTab");
        ui.settle("qml-themes");
        check(ui.item("Dusk")->isVisible() && !ui.item("languagePicker")->isVisible() && !ui.item("autoStart")->isVisible() &&
              !ui.item("closeQuit")->isVisible() && !ui.item("defaultFolder")->isVisible(),"only themes on style tab");
        check(palettes.size()==12,"twelve style choices");
        protectionThemes(ui);
        for (const QString scene : {"day","dusk","night"}) {
            int count = 0;
            for (const auto& palette : palettes) {
                const auto colors = palette.toMap();
                if (colors["scene"]!=scene) continue;
                check(colors["dark"].toBool()==(scene=="night"),"scene uses matching controls");
                ++count;
            }
            check(count==4,"four themes in each scene");
        }
        for (const QString name : {"Dusk","Violet","Twilight","Harvest"}) {
            const auto dusk = palettes[name].toMap();
            check(dusk["scene"]=="dusk" && !dusk["dark"].toBool(),"sunset uses light controls");
            const auto base = dusk["base"].value<QColor>().lightness();
            check(base>128 && base<palettes["Light"].toMap()["base"].value<QColor>().lightness() &&
                  dusk["panel"].value<QColor>().lightness()>base &&
                  dusk["ink"].value<QColor>().lightness()<base,"dusk has light panels and dark text");
        }
        for (const auto& name : palettes.keys()) {
            ui.click(name);
            ui.settle("qml-settings-"+name);
            check(c.theme()==name && ui.item(name)->property("selected").toBool(),"theme selected");
            check(ui.item("settingsPage")->property("color")==palettes[name].toMap()["base"],"theme applied");
            check(ui.item("shareImage")->property("source").toUrl().path().endsWith("/"+name),"themed device");
            if (shots) {
                ui.click("back");
                ui.settle("qml-home-"+name);
                ui.menuAction("preferences");
                QTest::qWait(animationWait);
            }
        }
        ui.click("Aurora");
        c.setTheme("unknown");
        check(c.theme()=="Aurora","ignore unknown theme");
        ui.window->resize(916,654);
        ui.settle("qml-settings-compact");
        auto last = ui.item("Aurora");
        check(last->mapToItem(ui.item("settingsScroll"),{0,last->height()}).y()<=ui.item("settingsScroll")->height(),
              "all three rows fit in the compact window");
        for (const QString lang : {"ru","ko","ja","zh_TW","de","es","fr","it","pt_BR","tr","en","zh_CN"}) {
            c.setLanguage(lang);
            QTest::qWait(75);
            QSet<QString> names;
            for (const auto& key : palettes.keys()) {
                auto label = findItem(ui.item(key),"themeLabel");
                check(label && !label->property("truncated").toBool(),"translated style name fits");
                names.insert(label->property("text").toString());
            }
            check(names.size()==12 && !names.contains(""),"distinct translated style names");
            ui.shot("qml-styles-"+lang);
        }
        auto header = ui.item("back")->mapToScene({0,0});
        ui.click("generalTab");
        ui.settle("qml-general-compact");
        check(ui.item("settingsScrollBar")->isVisible(),"general settings scroll in a compact window");
        ui.scrollSettings(true);
        check(ui.item("back")->mapToScene({0,0})==header,"settings header stays fixed when scrolling");
        auto folder = ui.item("defaultFolder");
        check(folder->mapToScene({0,folder->height()}).y()<=ui.window->height(),"scroll to the folder action");
        auto renderOption = ui.item("renderByDefault");
        check(renderOption->mapToScene({}).y()>folder->mapToScene({0,folder->height()}).y() &&
              renderOption->mapToScene({0,renderOption->height()}).y()<=ui.window->height(),
              "preview mode is below the download folder and fully reachable");
        ui.shot("qml-general-bottom");
        ui.scrollSettings(false);
        ui.chooseLanguage("en");
        ui.settle("qml-general-english");
        check(ui.item("autoStart")->property("text")=="Start with Windows" &&
              ui.item("generalTab")->property("text")=="General" && ui.item("styleTab")->property("text")=="Style",
              "tabs retranslate in place");
        ui.click("styleTab");
        check(ui.item("Aurora")->property("selected").toBool(),"switching tabs retains selection");
        ui.click("back");
        QTest::qWait(animationWait);
        ui.menuAction("preferences");
        QTest::qWait(animationWait);
        check(ui.item("styleTab")->property("checked").toBool(),"reopening preferences returns to last tab");
        ui.window->resize(1080,738);
        ui.settle("qml-settings-full");
        check(ui.item("settingsScroll")->property("contentY").toReal()==0,"reset offset on resize");
        check(!ui.item("settingsScrollBar")->isVisible(),"hide scrollbar when all sections fit");
        check(!ui.warnings,"theme QML warnings");
    }
    Desktop restored;
    check(restored.controller.theme()=="Aurora" && restored.item("Aurora")->property("selected").toBool(),
          "restored color theme");
    check(!restored.warnings,"restored theme QML warnings");
}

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
    second.address.setIp(QHostAddress("127.0.0.3"));
    mobile.address.setIp(QHostAddress("127.0.0.4"));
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
    ui.window->resize(916,654);
    QTest::qWait(60);

    QTemporaryDir tmp;
    QFile file(tmp.filePath("旅行清单.txt"));
    check(file.open(QIODevice::WriteOnly) && file.write("hello")==5,"file fixture");
    file.close();
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(file.fileName())});
    QDragEnterEvent enter({240,170},Qt::CopyAction,&mime,Qt::LeftButton,Qt::NoModifier);
    QGuiApplication::sendEvent(ui.window,&enter);
    check(enter.isAccepted(),"drag enter");
    QDropEvent drop({240,170},Qt::CopyAction,&mime,Qt::LeftButton,Qt::NoModifier);
    QGuiApplication::sendEvent(ui.window,&drop);
    check(drop.isAccepted(),"drop");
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
    adapters[1].address.setIp(QHostAddress("127.0.0.5"));
    check(QTest::qWaitFor([&]{
        return QUrl(ui.link()).host()=="127.0.0.5" &&
               picture->property("source").toUrl().path(QUrl::FullyDecoded)=="/qr/"+ui.link();
    }) && QUrl(ui.link()).path()==QUrl(beforeUnplug).path(),
          "same adapter with a new DHCP lease updates the QR");
    adapters[1] = first;
    check(QTest::qWaitFor([&]{ return ui.link()==beforeUnplug; }),"DHCP address restored");
    c.setDuration(9999*60);
    ui.settle("qml-long-duration");
    const auto timer = ui.item("durationRemaining");
    check(timer->isVisible() && timer->property("text").toString().contains("416 天") &&
          duration->boundingRect().contains(timer->mapRectToItem(duration,timer->boundingRect())),
          "long countdown fits inside duration picker");
    ui.menuAction("preferences");
    QTest::qWait(animationWait);
    ui.click("Light");
    ui.click("generalTab");
    ui.chooseLanguage("en");
    check(c.theme()=="Light" && c.language()=="en","preferences");
    titleButtons(ui);
    check(ui.warnings==0,"unexpected QML warnings");
}

drop::nearby::Config offline()
{
    return {[] { return QList<drop::nearby::Network>{}; },0};
}

drop::nearby::Config simulatedLan()
{
    drop::nearby::Network net;
    net.address.setIp(QHostAddress("127.0.0.2"));
    net.id = "ethernet";
    net.address.setPrefixLength(8);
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

#ifdef Q_OS_WIN
// Exercise RegisterHotKey and Qt's native dispatcher without capturing the
// physical desktop, changing the clipboard or sending any system keystrokes.
void windowsHotkey()
{
    constexpr UINT flags = MOD_CONTROL | MOD_ALT | MOD_SHIFT;
    constexpr int probe = 100;
    const auto modifiers = Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier;
    check(RegisterHotKey(nullptr,probe,flags,VK_F8),"reserve Windows hotkey");
    {
        drop::Screenshot capture("Ctrl+Alt+Shift+F8");
        check(capture.global() && !capture.available(),"detect Windows startup conflict");
        check(capture.assign(Qt::Key_F9,modifiers.toInt()).isEmpty() && capture.available(),
              "recover from startup conflict");
        check(capture.assign(Qt::Key_F8,modifiers.toInt())=="conflict" &&
              !RegisterHotKey(nullptr,probe+1,flags,VK_F9),"retain registration after failed edit");
        QSignalSpy activated(&capture,&drop::Screenshot::activated);
        check(PostThreadMessageW(GetCurrentThreadId(),WM_HOTKEY,1,MAKELPARAM(flags,VK_F9)) &&
              QTest::qWaitFor([&]{return activated.size()==1;}),"receive Windows hotkey message");
        check(UnregisterHotKey(nullptr,probe) && capture.assign(Qt::Key_F8,modifiers.toInt()).isEmpty() &&
              RegisterHotKey(nullptr,probe,flags,VK_F9),"changing shortcuts releases the previous combination");
        UnregisterHotKey(nullptr,probe);
    }
    check(RegisterHotKey(nullptr,probe,flags,VK_F8),"release global hotkey on shutdown");
    UnregisterHotKey(nullptr,probe);
}
#endif

void screenshot()
{
    check(QGuiApplication::platformName()=="offscreen","use the virtual screen and clipboard only");
    QVariantMap shared;
    {
        Desktop ui(offline());
        auto capture = ui.engine.findChild<drop::Screenshot*>();
        check(capture && capture->available() && capture->shortcut()=="Ctrl+Shift+A","default screenshot shortcut");
        ui.menuAction("preferences");
        ui.settle("qml-capture-settings");
        auto button = ui.item("screenshotShortcut");
        auto record = [&](Qt::Key key,Qt::KeyboardModifiers modifiers) {
            ui.click("screenshotShortcut");
            check(button->property("recording").toBool(),"begin recording");
            QTest::keyClick(ui.window,key,modifiers);
            check(!button->property("recording").toBool() && ui.window->property("settingsOpen").toBool(),
                  "recording takes priority over application shortcuts");
        };
        for (auto key : {Qt::Key_P,Qt::Key_N,Qt::Key_O,Qt::Key_S,Qt::Key_A,Qt::Key_C,Qt::Key_Comma}) {
            record(key,Qt::ControlModifier);
            check(button->property("error")=="conflict" && capture->shortcut()=="Ctrl+Shift+A",
                  "reject a shortcut reserved by the app");
        }
        ui.shot("qml-shortcut-conflict");
        record(Qt::Key_B,Qt::NoModifier);
        check(button->property("error")=="invalid","reject bare keys");
        record(Qt::Key_Escape,Qt::NoModifier);
        check(button->property("error")=="" && capture->shortcut()=="Ctrl+Shift+A","cancel shortcut recording");
        record(Qt::Key_B,Qt::AltModifier | Qt::ShiftModifier);
        check(capture->shortcut()=="Alt+Shift+B" && button->property("text")==capture->shortcut(),
              "shortcut updated in place");
        ui.click("back");
        QTest::qWait(animationWait);
        QGuiApplication::clipboard()->setText("keep");
        auto overlay = [&] {
            QWindow* found = nullptr;
            check(QTest::qWaitFor([&] {
                for (auto window : QGuiApplication::topLevelWindows()) {
                    if (window!=ui.window && window->isVisible() && window->type()==Qt::Tool)
                        found = window;
                }
                return found!=nullptr;
            },1800),"screenshot overlay opened");
            return found;
        };
        QTest::keyClick(ui.window,Qt::Key_B,Qt::AltModifier | Qt::ShiftModifier);
        QPointer<QWindow> screen = overlay();
        QTest::keyClick(screen,Qt::Key_Escape);
        check((!screen || !screen->isVisible()) && QGuiApplication::clipboard()->text()=="keep","cancel preserves clipboard");
        QTest::keyClick(ui.window,Qt::Key_B,Qt::AltModifier | Qt::ShiftModifier);
        screen = overlay();
        QTest::mouseClick(screen,Qt::RightButton,Qt::NoModifier,{80,80});
        check((!screen || !screen->isVisible()) && QGuiApplication::clipboard()->text()=="keep","right click cancels screenshot");
        auto action = ui.item("captureScreen");
        check(ui.item("banner")->isAncestorOf(action) && action->property("text")=="截图" &&
              action->property("tip").toString().contains(capture->shortcut()),"banner shows current screenshot shortcut");
        ui.click("captureScreen");
        screen = overlay();
        QTest::mouseClick(screen,Qt::LeftButton,Qt::NoModifier,{80,80});
        check(screen->isVisible() && QGuiApplication::clipboard()->text()=="keep","no full screen copy on an empty selection");
        QTest::mousePress(screen,Qt::LeftButton,Qt::NoModifier,{240,180});
        QTest::mouseMove(screen,{125,95});
        QTest::mouseRelease(screen,Qt::LeftButton,Qt::NoModifier,{110,90});
        check(screen->isVisible() && QGuiApplication::clipboard()->text()=="keep" &&
              ui.controller.shared().isEmpty(),"dragging only selects an area");
        QTest::keyClick(screen,Qt::Key_Return);
        check((!screen || !screen->isVisible()) && QGuiApplication::clipboard()->pixmap().deviceIndependentSize()==QSizeF(130,90) &&
              ui.controller.shared().isEmpty(),"reverse drag copies just the requested region without sharing it");

        auto drag = [&](QPoint from,QPoint to) {
            QTest::mousePress(screen,Qt::LeftButton,Qt::NoModifier,from);
            QTest::mouseMove(screen,to);
            QTest::mouseRelease(screen,Qt::LeftButton,Qt::NoModifier,to);
        };
        auto view = [&] { return qobject_cast<QQuickWindow*>(screen.data()); };
        auto item = [&](const QString& name) {
            auto it = findItem(view()->contentItem(),name);
            if (!it) throw std::runtime_error("missing screenshot item: "+name.toStdString());
            return it;
        };
        auto area = [](QQuickItem* it) { return it->mapRectToScene(QRectF(QPointF(),it->size())).toAlignedRect(); };
        auto tool = [&](const QString& name) {
            QTest::qWait(35);
            auto button = item(name);
            if (!button->isVisible() || !button->isEnabled())
                throw std::runtime_error("inactive screenshot tool: "+name.toStdString());
            check(QRect(QPoint(),screen->size()).contains(area(button)),"toolbar fits on screen");
            QTest::mouseClick(screen,Qt::LeftButton,Qt::NoModifier,area(button).center());
        };
        auto setSize = [&](int px) {
            check(QMetaObject::invokeMethod(screen,"setOption",Q_ARG(QString,"fontSize"),Q_ARG(int,px)),"set font size");
        };
        ui.controller.setLanguage("pt_BR");
        ui.controller.setTheme("Light");
        QTest::qWait(animationWait);
        capture->capture();
        screen = overlay();
        drag({310,250},{screen->width()-4,screen->height()-4});
        auto toolbar = item("tools");
        check(toolbar->isVisible() && toolbar->opacity()<1,"toolbar fades in");
        tool("emoji");
        tool("emoji7");
        tool("size0");
        QTest::mouseClick(screen,Qt::LeftButton,Qt::NoModifier,{350,300});
        tool("oval");
        tool("size2");
        tool("color3");
        drag({380,350},{450,420});
        auto shareButton = item("share");
        check(shareButton->property("text")!="添加至分享","localized share action");
        QTest::qWait(animationWait);
        check(toolbar->opacity()==1 && toolbar->property("color").value<QColor>()==drop::findTheme("Light")->panel,
              "toolbar finishes the transition with the active light theme");
        if (shots) check(view()->grabWindow().save("capture-pt.png"),"localized screenshot editor");
        QTest::mouseClick(screen,Qt::RightButton,Qt::NoModifier,{350,330});
        check(QTest::qWaitFor([&] { return !shareButton->isVisible(); }) && screen->isVisible(),"right-click reselects");
        QTest::keyClick(screen,Qt::Key_A,Qt::ControlModifier);
        check(!item("options")->property("shown").toBool(),"reselect starts without a tool");
        tool("oval");
        tool("cancel");
        check((!screen || !screen->isVisible()) && ui.controller.shared().isEmpty(),"cancel full screen capture");
#ifdef RIWODROP_BUNDLE_OCR
        QImage sample(640,110,QImage::Format_RGB32);
        sample.fill(Qt::white);
        QPainter painter(&sample);
        painter.setFont(QFont("Microsoft YaHei",32));
        const bool hasChinese = painter.fontMetrics().inFont(QChar(u'截'));
        painter.drawText(sample.rect(),Qt::AlignCenter,"截图测试 Hello 12345");
        painter.end();
        if (shots) sample.save("ocr-mixed.pgm");
        capture->annotate(sample);
        screen = overlay();
        tool("ocr");
        auto panel = view()->findChild<QObject*>("recognition");
        check(panel && panel->property("visible").toBool(),"OCR panel opened");
        QRect crop(QPoint(),sample.size());
        crop.moveCenter(QRect(QPoint(),screen->size()).center()-QPoint(0,32));
        const QRect popup(panel->property("x").toInt(),panel->property("y").toInt(),
                          panel->property("width").toInt(),panel->property("height").toInt());
        check(!popup.intersects(crop) && QRect(QPoint(),screen->size()).contains(popup),
              "OCR stays next to the selected image and within the screen");
        auto copyText = item("copyText");
        check(QTest::qWaitFor([&] { return copyText->isEnabled(); },10000),"automatic OCR completed");
        if (shots) check(view()->grabWindow().copy(popup).save("capture-ocr.png"),"localized OCR panel");
        const auto extracted = item("recognitionText")->property("text").toString();
        std::cout << "pt_BR UI: " << extracted.toStdString() << '\n';
        check(extracted.contains("Hello 12345") &&
              (!hasChinese || extracted.contains("截图测试")) &&
              ui.controller.effectiveLanguage()=="pt_BR","mixed-language OCR in Portuguese UI");
        check(!view()->findChild<QObject*>("recognitionLanguage"),"automatic OCR has no language override");
        tool("copyText");
        check(QGuiApplication::clipboard()->text().contains("12345"),"copy automatic OCR result");
#endif
        ui.controller.setLanguage("zh_CN");
        ui.controller.setTheme("Aurora");
        QTest::qWait(animationWait);
        capture->capture();
        screen = overlay();
        drag({80,70},{380,270});
        check(!item("oval")->property("checked").toBool() && !item("options")->property("shown").toBool(),
              "a new capture starts without the previous tool");
        drag({150,120},{170,150});
        drag({399,299},{459,339});
        tool("box");
        check(item("outline0")->property("checked").toBool(),"outline is off by default");
        drag({130,130},{230,195});
        tool("undo");
        tool("redo");
        tool("arrow");
        tool("outline5");
        drag({310,135},{265,180});
        tool("text");
        QTest::mouseClick(screen,Qt::LeftButton,Qt::NoModifier,{160,230});
        auto editor = item("annotation");
        check(editor && editor->isVisible(),"inline screenshot text editor");
        auto fontSize = item("fontSize");
        check(fontSize && fontSize->isVisible() && fontSize->property("currentValue")==24 &&
              !item("size1")->isVisible(),"explicit font size replaces brush weights");
        const auto empty = editor->size();
        editor->setProperty("text","Riwo");
        const auto shortLabel = editor->size();
        editor->setProperty("text","Riwo Drop 便签");
        const auto single = editor->size();
        check(single.width()>empty.width() && single.width()<280,"text box follows the label width");
        tool("fontSize");
        QTest::qWait(animationWait);
        auto list = item("fontSizeList");
        check(list->isVisible(),"font size menu opens during text entry");
        tool("fontSize");
        QTest::qWait(animationWait);
        check(!fontSize->property("down").toBool() && fontSize->property("currentValue")==24 &&
              editor->hasActiveFocus() && editor->property("text")=="Riwo Drop 便签",
              "clicking the size picker again closes its list and keeps the text editable");
        tool("fontSize");
        QTest::qWait(animationWait);
        check(fontSize->property("down").toBool(),"size list reopens after toggling");
        const auto option = area(item("fontSize_32")).center();
        check(area(list).contains(option),"font size item is visible");
        QTest::mouseMove(screen,option);
        QTest::qWait(animationWait);
        if (shots) check(view()->grabWindow().save("capture-size-menu.png"),"font size menu");
        QTest::mouseClick(screen,Qt::LeftButton,Qt::NoModifier,option);
        QTest::qWait(animationWait);
        check(editor->isVisible(),"choosing a size keeps the annotation open");
        check(fontSize->property("currentValue")==32 && !fontSize->property("down").toBool(),"clicking a size applies the menu selection");
        check(editor->property("font").value<QFont>().pixelSize()==32 && editor->height()>single.height() && editor->width()>single.width(),
              "font size resizes the live text box");
        setSize(24);
        check(editor->size()==single,"setting the font size back restores original bounds");
        editor->setProperty("cursorPosition",editor->property("length"));
        QTest::keyClick(screen,Qt::Key_Return);
        check(editor->height()>single.height(),"a trailing newline expands the editor immediately");
        editor->setProperty("text",editor->property("text").toString()+"Second line");
        check(editor->isVisible() && editor->height()>single.height() &&
              editor->property("text").toString()=="Riwo Drop 便签\nSecond line","Enter grows a multiline annotation");
        editor->setProperty("text","Riwo");
        check(editor->width()<single.width() && editor->size()==shortLabel,"text box shrinks after deletion");
        editor->setProperty("text","Riwo Drop\n便签");
        QTest::qWait(animationWait);
        toolbar = item("tools");
        check(toolbar->property("color").value<QColor>()==drop::findTheme("Aurora")->panel,
              "new captures use the updated dark theme");
        if (shots) check(view()->grabWindow().save("capture-text.png"),"adaptive annotation editor");
        QTest::mouseClick(screen,Qt::LeftButton,Qt::NoModifier,{390,230});
        check(!editor->isVisible(),"outside click commits without opening another text box");
        const auto beforeSelection = view()->grabWindow();
        QTest::mouseClick(screen,Qt::LeftButton,Qt::NoModifier,{170,243});
        check(!editor->isVisible() && view()->grabWindow()!=beforeSelection,"single click selects without editing");
        tool("outline8");
        setSize(32);
        QTest::qWait(animationWait);
        if (shots) check(view()->grabWindow().save("capture-selected.png"),"text selection snapshot");
        QTest::mouseDClick(screen,Qt::LeftButton,Qt::NoModifier,{170,243});
        check(editor->isVisible() && editor->property("text").toString()=="Riwo Drop\n便签","double click edits existing text");
        check(editor->property("font").value<QFont>().pixelSize()==32 && fontSize->property("currentValue")==32,"selected label keeps its new font size");
        editor->setProperty("text","Changed");
        QTest::keyClick(screen,Qt::Key_Escape);
        check(!editor->isVisible() && screen->isVisible(),"Escape cancels just the edit");
        QTest::mouseDClick(screen,Qt::LeftButton,Qt::NoModifier,{170,243});
        check(editor->isVisible() && editor->property("text").toString()=="Riwo Drop\n便签","cancel preserves the old label");
        editor->setProperty("text","Edited");
        QTest::mouseClick(screen,Qt::LeftButton,Qt::NoModifier,{390,230});
        tool("undo");
        QTest::mouseDClick(screen,Qt::LeftButton,Qt::NoModifier,{170,243});
        check(editor->isVisible() && editor->property("text").toString()=="Riwo Drop\n便签","undo restores the text in place");
        QTest::keyClick(screen,Qt::Key_Escape);
        tool("redo");
        QTest::mouseClick(screen,Qt::LeftButton,Qt::NoModifier,{438,315});
        editor->setProperty("text",QString("wrap ").repeated(10));
        check(QRect(100,100,360,240).contains(area(editor)) && editor->height()>single.height(),
              "long text wraps inside the crop near a corner");
        QTest::keyClick(screen,Qt::Key_Escape);
        tool("mosaic");
        tool("size0");
        check(!item("outline0")->isVisible(),"no outline on mosaic");
        drag({355,190},{355,305});
        tool("pen");
        tool("outline5");
        drag({180,310},{275,310});
        if (shots) {
            QTest::qWait(animationWait);
            check(view()->grabWindow().save("capture-editor.png"),"screenshot editor snapshot");
        }
        QGuiApplication::clipboard()->setText("keep");
        QSignalSpy sent(capture,&drop::Screenshot::shareRequested);
        tool("share");
        check(sent.size()==1,"share tool emits one image");
        check(!screen || !screen->isVisible(),"share tool closes overlay");
        check(QGuiApplication::clipboard()->text()=="keep","sharing is separate from copy");
        check(QTest::qWaitFor([&] { return ui.controller.shared().size()==1; }),"share screenshot");
        shared = ui.controller.shared().first().toMap();
        const auto name = shared["name"].toString();
        check(shared["imageFile"].toBool() && shared["imageNote"].toBool() && !shared["textFile"].toBool() &&
              shared["note"].toString().isEmpty() && name.startsWith("截图-") && name.endsWith(".png"),"PNG image note");
        QImage saved(shared["path"].toString());
        check(saved.size()==QSize(360,240) && saved.pixelColor(30,50)==QColor("#ff4343") &&
              saved.pixelColor(120,210)==QColor("#ff4343"),"moved and resized crop includes redone rectangle and pen");
        check(saved.pixelColor(120,207)==QColor("#2890ff"),"exported pen has a blue outline");
        int outlined = 0;
        for (int y=130;y<159;++y)
            for (int x=60;x<132;++x)
                if (saved.pixelColor(x,y)==QColor(Qt::white)) ++outlined;
        check(outlined>20,"edited text retains its white outline on export");
        QTest::qWait(animationWait);
        check(!ui.item("fileSource0_0")->property("text").toString().contains(shared["path"].toString()),
              "image note hides its backing path");
        check(QTest::qWaitFor([&] { return ui.item("imageNoteThumbnail0_0")->isVisible(); }),"image note thumbnail");
        ui.shot("qml-image-note");
        ui.click("noteAction0_0");
        check(QTest::qWaitFor([&] { return QGuiApplication::clipboard()->image()==saved; }),"list copies original image");
        const auto pos = ui.item("fileRow0_0")->mapToScene({85,30}).toPoint();
        QTest::mouseDClick(ui.window,Qt::LeftButton,Qt::NoModifier,pos);
        auto sheet = ui.window->findChild<QObject*>("previewSheet");
        check(QTest::qWaitFor([&] { return sheet->property("opened").toBool() && sheet->property("kind")=="image"; }),
              "image note preview");
        QGuiApplication::clipboard()->setText("keep");
        ui.click("copyPreview");
        check(QGuiApplication::clipboard()->image()==saved,"preview copies image");
        ui.click("annotateImage");
        screen = overlay();
        check(!item("share")->isVisible(),"editing an image note cannot duplicate the share");
        check(!item("options")->property("shown").toBool(),"image annotation starts without a tool");
        tool("pen");
        check(item("pen")->property("checked").toBool() &&
              item("outline5")->property("checked").toBool(),"choosing the pen restores its outline");
        const auto center = screen->size()/2;
        drag({center.width()-50,center.height()},{center.width()+50,center.height()});
        tool("done");
        check(sheet->property("dirty").toBool() && ui.item("saveNote")->isEnabled() &&
              QImage(shared["path"].toString())==saved,"annotations stay private until saved");
        ui.click("saveNote");
        check(QTest::qWaitFor([&] { return !sheet->property("visible").toBool() &&
              ui.controller.shared().first().toMap()["sha"]!=shared["sha"]; }),"save image note edits");
        const auto revised = ui.controller.shared().first().toMap();
        check(revised["id"]==shared["id"] && revised["path"]==shared["path"] && revised["imageNote"].toBool() &&
              !revised["textFile"].toBool() && ui.controller.shared().size()==1,"image note keeps its identity and type");
        shared = revised;
        saved = QImage(shared["path"].toString());
        check(saved.size()==QSize(360,240) && saved.pixelColor(180,152)==QColor("#ff4343"),"re-annotate at original resolution");
        QTest::qWait(animationWait);
        ui.click("more0_0");
        QTest::qWait(animationWait);
        check(ui.item("saveCopy")->isVisible() && !ui.item("revealFile")->isVisible(),"image note menu");
        QTest::keyClick(ui.window,Qt::Key_Escape);
        QTemporaryDir folder;
        QSignalSpy exported(&ui.controller,&drop::Controller::noteSaved);
        const auto path = folder.filePath("saved.png");
        ui.controller.saveNote(shared["id"].toString(),shared["sha"].toString(),{},QUrl::fromLocalFile(path));
        check(exported.wait() && exported.first().at(1).toBool() && QImage(path)==saved,"export image note");
        capture->capture();
        screen = overlay();
        const auto bottom = screen->height()-2;
        drag({130,bottom-100},{280,bottom});
        check(!item("pen")->property("checked").toBool(),"next capture leaves the pen unselected");
        tool("text");
        check(item("fontSize")->property("currentValue")==32 &&
              item("outline8")->property("checked").toBool(),"reselecting text restores its own settings");
        tool("pin");
        QPointer<QWindow> pin = overlay();
        QTest::keyClick(pin,Qt::Key_Escape);
        check(pin && pin->isVisible(),"Escape cannot dismiss a pinned picture");
        screen = pin;
        QTest::qWait(70);
        auto surface = item("pinnedImage");
        auto close = item("closePin");
        const auto pinLayout = [&] {
            return close->isVisible() && area(close).right()==area(surface).right() &&
                   area(close).top()>area(surface).bottom() && QRect(QPoint(),pin->size()).contains(area(close)) &&
                   pin->screen()->availableGeometry().contains(area(close).translated(pin->position()));
        };
        check(area(surface).size()==QSize(150,100) && pinLayout(),"pin keeps its size and the close button fits below it");
        // The offscreen window grab is RGB-only. Grab the scene to retain alpha.
        const auto scene = view()->contentItem()->grabToImage();
        check(scene && QTest::qWaitFor([&] { return !scene->image().isNull(); }),"grab pinned image and footer");
        const auto pinned = scene->image();
        check(pinned.pixelColor(10,area(close).center().y()).alpha()==0,"empty space next to close is transparent");
        if (shots) check(pinned.save("capture-pin.png"),"pin close control");
        const auto pinFile = folder.filePath("pin.png");
        bool written = false;
        check(QMetaObject::invokeMethod(pin,"saveImage",Q_RETURN_ARG(bool,written),Q_ARG(QUrl,QUrl::fromLocalFile(pinFile))) &&
              written && QImage(pinFile).convertToFormat(QImage::Format_RGB32)==pinned.copy(area(surface)).convertToFormat(QImage::Format_RGB32),
              "the full picture is visible without controls or a border covering any image pixels");
        const auto pivot = area(surface).center();
        QWheelEvent zoom(pivot,pin->mapToGlobal(pivot),{},QPoint(0,120),Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
        QCoreApplication::sendEvent(pin,&zoom);
        check(QTest::qWaitFor([&] { return area(surface).size()==QSize(165,110) && pinLayout(); }),
              "pin controls remain below the image after zooming");
        QTest::mouseClick(pin,Qt::LeftButton,Qt::NoModifier,area(close).center());
        check((!pin || !pin->isVisible()) && ui.controller.shared().size()==1,"close pin without sharing");

        // With the same glyphs, dragging to any corner must export the full stroke.
        QImage canvas(620,300,QImage::Format_RGB32);
        canvas.fill(QColor("#283142"));
        QSignalSpy annotations(capture,&drop::Screenshot::annotated);
        QImage reference;
        for (const auto& delta : {QPoint(),QPoint(-400,-200),QPoint(400,-200),QPoint(-400,200),QPoint(400,200)}) {
            capture->annotate(canvas);
            screen = overlay();
            const auto center = QRect(QPoint(),screen->size()).center()-QPoint(0,32);
            const auto pos = center-QPoint(110,64);
            tool("text");
            setSize(96);
            QTest::mouseClick(screen,Qt::LeftButton,Qt::NoModifier,pos);
            auto label = item("annotation");
            label->setProperty("text","jÁg字");
            if (delta.isNull()) {
                QTest::qWait(animationWait);
                const auto preview = view()->grabWindow().copy(area(label));
                if (shots) check(preview.save("capture-stroke-edit.png"),"outlined text during input");
                int white = 0;
                QRect outline;
                for (int y=0; y<preview.height(); ++y)
                    for (int x=0; x<preview.width(); ++x)
                        if (preview.pixelColor(x,y)==QColor(Qt::white)) {
                            ++white;
                            outline |= QRect(x,y,1,1);
                        }
                check(white>100 && preview.rect().adjusted(3,3,-3,-3).contains(outline),
                      "editor displays the full outline behind the glyphs");
            }
            QTest::mouseClick(screen,Qt::LeftButton,Qt::NoModifier,{40,40});
            if (!delta.isNull()) drag(pos+QPoint(20,56),center+delta);
            tool("done");
            check(annotations.size()==1,"export outlined label");
            const auto image = annotations.takeFirst().first().value<QImage>();
            QRect ink;
            for (int y=0; y<image.height(); ++y)
                for (int x=0; x<image.width(); ++x)
                    if (image.pixel(x,y)!=canvas.pixel(0,0)) ink |= QRect(x,y,1,1);
            check(!ink.isEmpty() && image.rect().adjusted(2,2,-2,-2).contains(ink),"outline fits inside the crop");
            if (delta.isNull()) {
                reference = image.copy(ink);
                if (shots) check(image.save("capture-stroke-export.png"),"exported text outline");
            } else {
                check((delta.x()<0 ? ink.left()<60 : ink.right()>image.width()-60) &&
                      (delta.y()<0 ? ink.top()<60 : ink.bottom()>image.height()-60),"text moved to the requested corner");
                check(image.copy(ink)==reference,"corner export preserves every outline pixel");
            }
        }
        capture->annotate(canvas);
        screen = overlay();
        tool("text");
        setSize(32);
        tool("cancel");
        check(!ui.warnings,"screenshot QML warnings");
    }
    Desktop restored(offline());
    check(QTest::qWaitFor([&] { return restored.controller.shared()==QVariantList{shared}; }),
          "image note survives restart with the same name and actions");
    restored.controller.remove(shared["id"].toString());
    check(QTest::qWaitFor([&] { return restored.controller.shared().isEmpty(); }),"unshare image note");
    check(QFile::remove(shared["path"].toString()),"clean up screenshot test fixture");
    auto capture = restored.engine.findChild<drop::Screenshot*>();
    check(capture && capture->shortcut()=="Alt+Shift+B","custom shortcut persists");
    restored.menuAction("preferences");
    QTest::qWait(animationWait);
    restored.click("resetScreenshotShortcut");
    check(capture->shortcut()=="Ctrl+Shift+A","reset screenshot shortcut");
}

void restoredScreenshotTools()
{
    QSettings prefs(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    auto saved = prefs.value("ui/screenshotTools").toMap();
    check(!saved.contains("active"),"tool selection is not persisted");
    saved.insert("active","text"); // Older versions stored the selected tool.
    prefs.setValue("ui/screenshotTools",saved);
    Desktop ui(offline());
    auto capture = ui.engine.findChild<drop::Screenshot*>();
    capture->capture();
    QQuickWindow* window = nullptr;
    for (auto w : QGuiApplication::topLevelWindows())
        if (w->objectName()=="captureOverlay" && w->isVisible()) window = qobject_cast<QQuickWindow*>(w);
    check(window,"new process opened screenshot overlay");
    QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,{80,90});
    QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,{380,230});
    const auto button = [window](const QString& name) {
        auto b = findItem(window->contentItem(),name);
        check(b && b->isVisible(),"restored tool option visible");
        return b;
    };
    const auto click = [&](const QString& name) {
        QTest::qWait(40);
        auto b = button(name);
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,b->mapToScene(b->boundingRect().center()).toPoint());
    };
    check(!button("text")->property("checked").toBool() && window->property("tools").toMap()["mode"].toString().isEmpty(),
          "relaunch ignores a previously saved tool selection");
    click("text");
    auto size = button("fontSize");
    check(button("text")->property("checked").toBool() && size && size->isVisible() && size->property("currentValue")==32 &&
          button("outline8")->property("checked").toBool(),"selecting text restores font size and outline after restart");
    click("oval");
    check(button("size2")->property("checked").toBool() && button("color3")->property("checked").toBool() && button("outline0")->property("checked").toBool(),
          "relaunch restores independent shape options");
    click("pen");
    check(button("size1")->property("checked").toBool() && button("color0")->property("checked").toBool() && button("outline5")->property("checked").toBool(),
          "relaunch restores pen options");
    click("mosaic");
    check(button("size0")->property("checked").toBool(),"relaunch restores mosaic size");
    click("emoji");
    check(button("emoji7")->property("checked").toBool() && button("size0")->property("checked").toBool(),"relaunch restores emoji and size");
    click("cancel");
}

void previewModes(const QString& folder)
{
    auto open = [](Desktop& ui,int index,bool rendered,QString status = "document") {
        auto sheet = ui.window->findChild<QObject*>("previewSheet");
        const auto pos = ui.item("fileRow0_"+QString::number(index))->mapToScene({85,30}).toPoint();
        QTest::mouseDClick(ui.window,Qt::LeftButton,Qt::NoModifier,pos);
        check(QTest::qWaitFor([&] {
            return sheet->property("opened").toBool() && sheet->property("kind")=="text" &&
                   sheet->property("rendered")==rendered &&
                   (!rendered || sheet->property("renderStatus")==status);
        }),"expected initial preview mode");
    };
    {
        Desktop ui(offline());
        auto& c = ui.controller;
        check(c.renderByDefault(),"markup rendering is on by default");
        for (auto directory : {"first","second"}) {
            check(QDir(folder).mkdir(directory),"create preview directory");
            QFile file(folder+"/"+directory+"/sample.md");
            check(file.open(QIODevice::WriteOnly) && file.write("# Title")>0,"write same-name preview files");
            file.close();
            c.addFiles({QUrl::fromLocalFile(file.fileName())});
        }
        check(QTest::qWaitFor([&]{return c.shared().size()==2;}),"preview files added");
        QTest::qWait(animationWait);
        auto close = [&] {
            QTest::keyClick(ui.window,Qt::Key_Escape);
            QTest::qWait(animationWait);
        };
        open(ui,0,true);
        ui.click("previewSourceTab");
        close();
        open(ui,1,true);
        close();
        open(ui,0,false);
        ui.click("previewRenderedTab");
        close();
        auto addTable = [&](const QString& name,const QByteArray& contents) {
            QFile file(folder+"/"+name);
            check(file.open(QIODevice::WriteOnly) && file.write(contents)==contents.size(),"write preview table");
            file.close();
            c.addFiles({QUrl::fromLocalFile(file.fileName())});
            check(QTest::qWaitFor([&]{return c.shared().first().toMap()["name"]==name;}),"preview table added");
            QTest::qWait(animationWait);
        };
        addTable("data.csv","item,count\nA,1\n");
        open(ui,0,true,"table");
        ui.click("previewSourceTab");
        close();
        open(ui,0,false);
        close();
        ui.menuAction("preferences");
        QTest::qWait(animationWait);
        ui.scrollSettings(true);
        ui.click("renderByDefault");
        check(!c.renderByDefault() && ui.item("renderByDefault")->property("text")=="文件预览时优先显示渲染结果",
              "disable rendering for all dual-view files");
        ui.click("back");
        QTest::qWait(animationWait);
        open(ui,2,false);
        close();
        open(ui,1,true);
        close();
        addTable("data.tsv","item\tcount\nA\t1\n");
        open(ui,0,false);
        ui.click("previewRenderedTab");
        close();
        open(ui,0,true,"table");
        close();
        check(!ui.warnings,"preview mode QML warnings");
    }
    Desktop restored(offline());
    check(!restored.controller.renderByDefault() &&
          QTest::qWaitFor([&]{return restored.controller.shared().size()==4;}),"restore saved default");
    QTest::qWait(animationWait);
    for (int i=0;i<4;++i) {
        open(restored,i,false);
        restored.click("closePreview");
        QTest::qWait(animationWait);
    }
}

void filePreview(const QString& folder)
{
    Desktop ui(simulatedLan());
    auto& c = ui.controller;
    c.setRenderByDefault(false);
    auto sheet = ui.window->findChild<QObject*>("previewSheet");
    check(sheet,"preview sheet registered");
    auto opened = [&](const QString& kind) {
        check(QTest::qWaitFor([&] {
            return sheet->property("opened").toBool() && sheet->property("kind")==kind;
        },2500),"preview loaded");
    };
    auto close = [&] {
        ui.click("closePreview");
        check(QTest::qWaitFor([&]{return !sheet->property("visible").toBool();}),"preview closed");
    };
    auto doubleClick = [&](const QString& row) {
        const auto pos = ui.item(row)->mapToScene({85,30}).toPoint();
        QTest::mouseDClick(ui.window,Qt::LeftButton,Qt::NoModifier,pos);
    };
    auto share = [&](const QString& path) {
        auto before = c.shared().size();
        c.addFiles({QUrl::fromLocalFile(path)});
        check(QTest::qWaitFor([&]{return c.shared().size()==before+1;}),"preview fixture");
        QTest::qWait(animationWait);
        return c.shared().first().toMap();
    };

    const auto text = QStringLiteral("# Riwo Drop 文件预览\n\n在 **纯文本** 和 **渲染预览** 之间切换。\n\n"
                                     "## 使用说明\n\n- 本机和其他设备分享的文件均可预览\n"
                                     "- 点击 `复制全文` 获取原始文本\n\n> 切换标签不会修改文件。\n\n"
                                     "示例代码：`<b>plain text</b>`");
    QFile file(folder+"/sample.md");
    check(file.open(QIODevice::WriteOnly) && file.write(text.toUtf8())>0,"write preview text");
    file.close();
    share(file.fileName());
    ui.click("more0_0");
    ui.settle("qml-preview-menu");
    ui.click("previewFile");
    opened("text");
    auto body = ui.item("previewText");
    auto modes = ui.item("previewModes");
    auto indicator = ui.item("previewTabIndicator");
    const auto sourceX = indicator->x(), renderedX = sourceX+indicator->width();
    auto sourceView = ui.item("previewScroll");
    auto renderedView = ui.item("renderedScroll");
    auto switching = [&](QQuickItem* view) {
        return indicator->x()>sourceX && indicator->x()<renderedX &&
               view->opacity()>0 && view->opacity()<1;
    };
    auto formatted = ui.item("renderedText");
    check(body->isVisible() && !body->property("readOnly").toBool() && body->property("text")==text,
          "own Markdown opens in the editor");
    check(modes->isVisible() && modes->property("currentIndex")==0 && !formatted->isVisible(),
          "Markdown opens in source mode");
    ui.shot("qml-preview-text");
    ui.click("previewRenderedTab");
    check(QTest::qWaitFor([&] { return switching(renderedView); },500),"tab indicator slides while the rendered page fades in");
    ui.shot("qml-preview-switch");
    check(QTest::qWaitFor([&] { return indicator->x()==renderedX && renderedView->opacity()==1; }),
          "rendered tab transition settles");
    auto rendered = [&] {
        return QTest::qWaitFor([&] { return sheet->property("renderStatus")=="document" &&
            formatted->isVisible() && formatted->property("sourceSize").toSize().width()>0; });
    };
    drop::OfflineDocument markdown;
    markdown.load(text,"markdown",QFont());
    auto document = &markdown;
    check(rendered() && !body->isVisible() &&
          document->firstBlock().blockFormat().headingLevel()==1 &&
          document->find("纯文本").charFormat().fontWeight()==QFont::Bold &&
          document->toPlainText().contains("<b>plain text</b>"),"render Markdown from the original file");
    ui.shot("qml-preview-markdown");
    if (QGuiApplication::platformName()=="offscreen") {
        ui.click("copyPreview");
        check(QGuiApplication::clipboard()->text()==text,"copy source while viewing formatted text");
    }
    ui.click("previewSourceTab");
    check(body->isVisible() && body->property("text")==text,"switch back without changing the source");
    check(QTest::qWaitFor([&] { return switching(sourceView); },500),"source tab transition");
    ui.click("previewRenderedTab");
    check(QTest::qWaitFor([&] { return indicator->x()==renderedX && renderedView->opacity()==1; }),
          "reversing a transition settles on the last selected tab");
    QTest::keyClick(ui.window,Qt::Key_Escape);
    check(QTest::qWaitFor([&]{return !sheet->property("visible").toBool();}),"escape closes preview");

    auto openMarkup = [&](const QString& name, const QByteArray& data) {
        file.setFileName(folder+"/"+name);
        check(file.open(QIODevice::WriteOnly) && file.write(data)==data.size(),"write markup");
        file.close();
        share(file.fileName());
        doubleClick("fileRow0_0");
        opened("text");
        check(modes->isVisible() && modes->property("currentIndex")==0 && body->isVisible() &&
              indicator->x()==sourceX && sourceView->opacity()==1,
              "new document resets the selected tab");
    };
    openMarkup("page.HTML","<html><head><title>Test</title><script>doNotRun()</script></head>"
               "<body background='qrc:/missing'><h2>应用说明</h2><p>文件可在<b>局域网</b>内分享。</p>"
               "<img src='qrc:/missing' alt='示意图'><a href='file:///example'>本地文件</a></body></html>");
    ui.click("previewRenderedTab");
    drop::OfflineDocument html;
    html.load(body->property("text").toString(),"html",QFont());
    document = &html;
    const auto renderedHtml = c.renderMarkup(body->property("text").toString(),"html",QFont());
    check(rendered() && document->find("局域网").charFormat().fontWeight()==QFont::Bold &&
          !document->find("本地文件").charFormat().isAnchor() && !renderedHtml.contains("qrc:/missing") &&
          !renderedHtml.contains("doNotRun"),"offline HTML rendering excludes scripts and resource loads");
    ui.settle("qml-preview-html");
    close();
    openMarkup("drawing.svg","<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 200 100'>"
               "<rect width='200' height='100' rx='15' fill='#3476bc'/>"
               "<circle cx='100' cy='50' r='30' fill='white'/><image href='file:///missing'/></svg>");
    const auto tabsOrigin = modes->mapToScene({});
    ui.click("previewRenderedTab");
    check(QTest::qWaitFor([&] { return ui.item("previewImage")->isVisible() &&
          ui.item("previewImage")->property("sourceSize").toSize().width()>0; }),"render isolated SVG");
    ui.settle("qml-preview-svg");
    check(modes->mapToScene({})==tabsOrigin,"SVG zoom tools do not move the tab bar");
    close();
    openMarkup("pages.markdown",QByteArray(65530,' ')+"\n\n## Final heading\n");
    ui.click("previewNext");
    const auto lastPage = body->property("text");
    ui.click("previewRenderedTab");
    check(!ui.item("previewNext")->isVisible() && rendered(),"render across source page boundaries");
    ui.click("previewSourceTab");
    check(body->property("text")==lastPage && sheet->property("pageIndex")==1,"restore the page in source mode");
    close();
    openMarkup("broken.svg","<svg><rect>");
    ui.click("previewRenderedTab");
    check(QTest::qWaitFor([&] {return sheet->property("renderStatus")=="unsupported";}) &&
          !ui.item("previewImage")->isVisible() && !ui.item("previewMessage")->property("text").toString().isEmpty(),
          "invalid SVG does not reuse a previous drawing");
    ui.click("previewSourceTab");
    check(body->isVisible() && body->property("text")=="<svg><rect>","invalid SVG source remains available");
    close();

    const QByteArray table = "<table>"+QByteArray("<tr><td>Project</td><td>Release version</td><td>Changes</td><td>Result</td></tr>").repeated(800)+"</table>";
    openMarkup("rows.html",table);
    auto sourceDoc = body->findChild<QTextDocument*>();
    check(sourceDoc && !sourceDoc->firstBlock().layout()->formats().isEmpty() &&
          sourceDoc->firstBlock().layout()->formats().size()<=256,
          "dense HTML limits source decorations per line");
    check(sheet->property("pageCount").toInt()>1 &&
          body->property("text").toString().toUtf8()==table.left(16384),
          "dense HTML retains the complete source page");
    QElapsedTimer switchTime;
    switchTime.start();
    ui.click("previewRenderedTab");
    const auto switchMs = switchTime.elapsed();
    if (switchMs>=500) std::cerr << "Large HTML table tab switch took " << switchMs << " ms\n";
    check(switchMs<500,"large table yields to the UI within 500 ms");
    check(rendered(),"large table renders after switching tabs");
    auto view = renderedView->property("contentItem").value<QQuickItem*>();
    const auto height = view->property("contentHeight").toReal();
    check(height>view->height()*4 && formatted->height()<height/2,"only a band of the table is painted");
    auto firstBand = formatted->property("source");
    view->setProperty("contentY",height-view->height());
    check(QTest::qWaitFor([&] {return formatted->y()>0 && formatted->property("source")!=firstBand;}),
          "scrolling requests another band");
    ui.settle("qml-preview-table");
    close();
    openMarkup("complex.md",QByteArray("x\n").repeated(33000));
    ui.click("previewRenderedTab");
    check(rendered(),"dense documents render without a line-count cutoff");
    close();
    const QByteArray split(128*1024-1,'a');
    const auto tail = QStringLiteral("🌿\r\n## End").toUtf8();
    openMarkup("ranges.md",split+tail);
    check(sheet->property("pageCount").toInt()>1 && !body->property("readOnly").toBool(),
          "large local documents open as editable pages");
    while (ui.item("previewNext")->isEnabled()) ui.click("previewNext");
    const auto last = body->property("text").toString();
    check(last.endsWith("\n## End") && !last.contains(QChar::ReplacementCharacter),"Unicode tail survives paging");
    body->setProperty("text",last+"!");
    ui.click("previewRenderedTab");
    check(rendered() && !ui.item("previewNext")->isVisible(),"render the combined draft");
    ui.click("previewSourceTab");
    check(body->property("text")==last+"!","source returns to edited page");
    body->setProperty("text",last);
    check(!sheet->property("dirty").toBool(),"restoring the last page clears the draft");
    close();
    openMarkup("cancel.md",QByteArray("- **Delivery**: review `build` status and release notes.\n").repeated(5000));
    ui.click("previewRenderedTab");
    ui.click("previewSourceTab");
    close();

    const auto path = folder+"/image.png";
    QImage png(480,320,QImage::Format_RGB32);
    png.fill(QColor("#3c83c8"));
    check(png.save(path),"write preview image");
    const auto row = share(path);
    doubleClick("fileRow0_0");
    opened("image");
    auto picture = ui.item("previewImage");
    check(!modes->isVisible(),"no text modes for raster images");
    check(picture->isVisible() && picture->property("sourceSize").toSize()==png.size(),"decoded PNG");
    ui.shot("qml-preview-image");
    auto canvas = ui.item("imageCanvas");
    auto hBar = ui.item("imageHBar");
    auto vBar = ui.item("imageVBar");
    auto offset = [&] { return QPointF(canvas->property("contentX").toReal(),canvas->property("contentY").toReal()); };
    const auto point = canvas->mapToScene({canvas->width()*.4,canvas->height()*.4}).toPoint();
    const auto underPointer = [&] {
        const auto p = picture->mapFromScene(point);
        return QPointF(p.x()/picture->width(),p.y()/picture->height());
    };
    auto wheel = [&](int angle, Qt::KeyboardModifiers modifiers) {
        ui.wheel(point,angle,modifiers);
        QTest::qWait(60);
    };
    const auto fit = picture->size();
    check(!hBar->isVisible() && !vBar->isVisible(),"fit has no scrollbars");
    wheel(120,Qt::NoModifier);
    check(picture->size()==fit,"ordinary wheel does not zoom");
    const auto anchor = underPointer();
    wheel(480,Qt::ControlModifier);
    check(picture->width()>fit.width() && picture->height()>fit.height(),"Ctrl+wheel enlarges image");
    check(QLineF(anchor,underPointer()).length()<.004,"zoom preserves point under cursor");
    check(hBar->isVisible() && vBar->isVisible(),"overflow shows both scrollbars");
    const auto enlarged = picture->width();
    wheel(-120,Qt::ControlModifier);
    check(picture->width()<enlarged && QLineF(anchor,underPointer()).length()<.004,
          "Ctrl+wheel zooms out without drifting");
    ui.shot("qml-zoomed-image");
    check(!canvas->property("interactive").toBool(),"mouse panning uses no kinetic gestures");
    ui.checkWheel(canvas);
    const auto unshifted = offset();
    ui.wheel(point,-120,Qt::ShiftModifier);
    check(offset().x()>unshifted.x() && offset().y()==unshifted.y(),"Shift+wheel pans horizontally");
    ui.wheel(point,120,Qt::AltModifier);
    check(offset()==unshifted,"Alt+wheel reverses horizontal image movement");
    const auto before = offset();
    QTest::mousePress(ui.window,Qt::LeftButton,Qt::NoModifier,point);
    for (int i=1;i<=6;++i) QTest::mouseMove(ui.window,point-QPoint(i*14,i*12),18);
    QTest::mouseRelease(ui.window,Qt::LeftButton,Qt::NoModifier,point-QPoint(84,72));
    check(offset().x()>before.x() && offset().y()>before.y(),"mouse pans the image on both axes");
    const auto afterMouse = offset();
    QTest::qWait(180);
    check(offset()==afterMouse && !canvas->property("moving").toBool(),"releasing the mouse stops panning");
    auto screen = QTest::createTouchDevice(QInputDevice::DeviceType::TouchScreen);
    QTest::touchEvent(ui.window,screen).press(0,point,ui.window);
    for (int i=1;i<=7;++i) {
        QTest::qWait(20);
        QTest::touchEvent(ui.window,screen).move(0,point+QPoint(i*16,i*12),ui.window);
    }
    QTest::touchEvent(ui.window,screen).release(0,point+QPoint(112,84),ui.window);
    check(offset().x()<afterMouse.x() && offset().y()<afterMouse.y(),"touch pans the image on both axes");
    ui.click("previewZoom");
    check(picture->size()==fit && offset().isNull() && !hBar->isVisible() && !vBar->isVisible(),"fit resets pan");
    ui.click("previewZoom");
    check(picture->width()==png.width() && picture->height()==png.height(),"view at 1:1 scale");
    ui.click("zoomIn");
    check(picture->width()>png.width(),"zoom in without keyboard");
    ui.click("zoomOut");
    check(picture->width()==png.width(),"zoom out without keyboard");
    close();

    check(ui.link().isEmpty(),"local preview needs no server");
    ui.startLan();
    auto& downloads = c.downloads;
    drop::Item item{row["id"].toString(),"picture.bin",row["sha"].toString(),QFileInfo(path).size()};
    item.imageFile = row["imageFile"].toBool();
    drop::Remote remote{item,QUrl(ui.link()),"peer"};
    downloads.setAvailable({remote});
    ui.click("tab1");
    QTest::qWait(animationWait);
    doubleClick("fileRow1_0");
    opened("image");
    check(picture->size()==fit && offset().isNull(),"new image starts fitted");
    check(downloads.finished().isEmpty() && downloads.active().isEmpty() &&
          ui.item("quickDownload0")->isVisible(),"remote image preview without saving");
    close();
    remote.file.sha = QString(64,'0');
    downloads.setAvailable({remote});
    QTest::qWait(animationWait);
    doubleClick("fileRow1_0");
    opened("failed");
    check(!ui.item("previewImage")->isVisible(),"bad digest does not show previous image");
    close();
    remote.file.bytes = 33*1024*1024;
    downloads.setAvailable({remote});
    QTest::qWait(animationWait);
    doubleClick("fileRow1_0");
    opened("failed");
    close();

    QTcpServer slow;
    check(slow.listen(QHostAddress::LocalHost),"slow preview sender");
    remote.file = item;
    remote.base = QUrl("http://127.0.0.1:"+QString::number(slow.serverPort()));
    downloads.setAvailable({remote});
    QTest::qWait(animationWait);
    doubleClick("fileRow1_0");
    opened("loading");
    check(ui.item("previewSpinner")->property("running").toBool(),"initial read shows activity");
    ui.settle("qml-preview-loading");
    check(QTest::qWaitFor([&]{return slow.hasPendingConnections();}),"preview starts GET");
    auto socket = slow.nextPendingConnection();
    auto preview = static_cast<drop::Preview*>(ui.engine.imageProvider("preview"));
    QSignalSpy received(preview,&drop::Preview::ready);
    close();
    check(QTest::qWaitFor([&]{return socket->state()==QAbstractSocket::UnconnectedState;},2000),
          "closing preview aborts a stalled GET");
    check(received.isEmpty(),"cancelled read cannot publish a stale preview");

    // A progressive JPEG should paint the first scan while the peer is idle.
    QImage progressive(1200,800,QImage::Format_RGB32);
    for (int y=0; y<progressive.height(); ++y)
        for (int x=0; x<progressive.width(); ++x)
            progressive.setPixel(x,y,qRgb((x*y)%256,(13*x+37*y)%256,(7*x+5*y)%256));
    QByteArray jpeg;
    QBuffer encoded(&jpeg);
    encoded.open(QIODevice::WriteOnly);
    QImageWriter encoder(&encoded,"jpeg");
    encoder.setProgressiveScanWrite(true);
    check(encoder.write(progressive) && jpeg.size()>128*1024 && jpeg.size()<2*1024*1024,"progressive JPEG fixture");
    encoded.close();
    remote.file.bytes = jpeg.size();
    remote.file.sha = QString::fromLatin1(QCryptographicHash::hash(jpeg,QCryptographicHash::Sha256).toHex());
    downloads.setAvailable({remote});
    QTest::qWait(animationWait);
    doubleClick("fileRow1_0");
    check(QTest::qWaitFor([&]{return slow.hasPendingConnections();}),"remote image requested");
    socket = slow.nextPendingConnection();
    check(QTest::qWaitFor([&]{return socket->bytesAvailable()>0;}),"remote JPEG request");
    socket->readAll();
    socket->write("HTTP/1.1 200 OK\r\nContent-Length: "+QByteArray::number(jpeg.size())+
                  "\r\nConnection: close\r\n\r\n"+jpeg.left(128*1024));
    opened("image");
    check(picture->property("sourceSize").toSize().width()==1024 && sheet->property("progress").toInt()>=0,
          "first progressive scan is displayed before the remaining bytes");
    check(ui.item("previewDetailStatus")->isVisible() &&
          QTest::qWaitFor([&]{return sheet->property("progress").toInt()==100*128*1024/jpeg.size();}),
          "incomplete JPEG shows the actual received percentage even if the sender stalls");
    ui.settle("qml-preview-refining");
    socket->write(jpeg.mid(128*1024));
    socket->disconnectFromHost();
    check(QTest::qWaitFor([&] {return picture->property("sourceSize").toSize()==progressive.size() &&
                                     sheet->property("progress").toInt()==-1;}),
          "complete image replaces the low-detail scan after verification");
    check(!ui.item("previewDetailStatus")->isVisible(),"completed image clears the progress hint");
    close();

    // Advertise a file larger than the former cap. Only deliver the first
    // range, then keep the connection for the second range stalled.
    remote.file.name = "stream.md";
    remote.file.bytes = 64*1024*1024;
    remote.file.imageFile = false;
    remote.file.textFile = true;
    downloads.setAvailable({remote});
    QTest::qWait(animationWait);
    doubleClick("fileRow1_0");
    check(QTest::qWaitFor([&]{return slow.hasPendingConnections();}),"first preview range requested");
    socket = slow.nextPendingConnection();
    check(QTest::qWaitFor([&] {return socket->bytesAvailable()>0;}) &&
          socket->readAll().toLower().contains("range: bytes=0-16383"),"small first range");
    socket->write("HTTP/1.1 206 Partial Content\r\nContent-Length: 16384\r\n"
                  "Content-Range: bytes 0-16383/67108864\r\nConnection: close\r\n\r\n"+QByteArray(16384,'x'));
    socket->disconnectFromHost();
    opened("text");
    check(body->property("text").toString()==QString(16384,'x') &&
          QTest::qWaitFor([&]{return slow.hasPendingConnections();}),"first page usable during prefetch");
    auto hint = ui.item("previewPageHint");
    auto busy = ui.item("previewPageSpinner");
    check(busy->isVisible() && busy->property("running").toBool() &&
          hint->property("text")=="正在预读后续内容…","show ongoing prefetch beside the page controls");
    ui.settle("qml-preview-prefetch");
    socket = slow.nextPendingConnection();
    ui.click("previewNext");
    check(sheet->property("turning").toBool() && body->property("text").toString()==QString(16384,'x'),
          "retain the visible page during network stalls");
    check(busy->isVisible() && hint->property("text")=="正在加载…" &&
          !ui.item("previewNext")->isEnabled(),"avoid duplicate page requests while stalled");
    ui.click("previewRenderedTab");
    check(rendered(),"tabs remain responsive while waiting for the network");
    close();
    check(!busy->property("running").toBool() && !preview->readingSection(),"close stops activity");
    check(QTest::qWaitFor([&]{return socket->state()==QAbstractSocket::UnconnectedState;},2000),
          "closing preview cancels the next range");

    file.setFileName(folder+"/binary.txt");
    check(file.open(QIODevice::WriteOnly) && file.write("a\0b",3)==3,"binary fixture");
    file.close();
    share(file.fileName());
    doubleClick("fileRow0_0");
    QTest::qWait(animationWait);
    check(!sheet->property("visible").toBool(),"binary row ignores double-click even with a text extension");
    ui.click("more0_0");
    QTest::qWait(animationWait);
    check(!ui.item("previewFile")->isVisible() && ui.item("removeFile")->isVisible(),"no binary preview action");
    QTest::keyClick(ui.window,Qt::Key_Escape);
    QTest::qWait(animationWait);

    // Two looping 1x1 frames, red and green, with a 100 ms delay.
    const auto gif = QByteArray::fromHex("47494638396101000100800000ff000000ff00"
        "21ff0b4e45545343415045322e300301000000"
        "21f904000a0000002c0000000001000100000202440100"
        "21f904000a0000002c00000000010001000002024c01003b");
    file.setFileName(folder+"/animation.bin");
    check(file.open(QIODevice::WriteOnly) && file.write(gif)==gif.size(),"animated GIF fixture");
    file.close();
    check(share(file.fileName())["imageFile"].toBool(),"image identified by content");
    doubleClick("fileRow0_0");
    opened("image");
    auto provider = static_cast<QQuickImageProvider*>(ui.engine.imageProvider("preview"));
    auto frame = [&](int index, QColor color) {
        return QTest::qWaitFor([&] {
            return picture->property("source").toUrl().path()=="/"+QString::number(index) &&
                   provider->requestImage({},nullptr,{}).pixelColor(0,0)==color;
        },1500);
    };
    check(frame(0,Qt::red) && frame(1,Qt::green) && frame(0,Qt::red),"GIF plays and loops in preview");
    close();
    QTest::qWait(200);
    check(provider->requestImage({},nullptr,{}).isNull(),"GIF stops when closed");

    file.setFileName(folder+"/empty.txt");
    check(file.open(QIODevice::WriteOnly),"empty fixture");
    file.close();
    share(file.fileName());
    doubleClick("fileRow0_0");
    opened("text");
    check(body->isVisible() && !body->property("readOnly").toBool() &&
          body->property("placeholderText")=="空文件","empty file is ready for input");
    close();

    file.setFileName(folder+"/paged.txt");
    const auto prefix = QString(359,'W')+"\n"+QString("line\n").repeated(2047);
    const auto suffix = QStringLiteral("🌿尾页");
    const auto all = (prefix+suffix).toUtf8();
    check(file.open(QIODevice::WriteOnly) && file.write(all)==all.size(),"paged text fixture");
    file.close();
    share(file.fileName());
    doubleClick("fileRow0_0");
    opened("text");
    check(!modes->isVisible() && body->property("text")==prefix,"ordinary text has no render tab and keeps surrogate pairs");
    auto textView = ui.item("previewScroll")->property("contentItem").value<QQuickItem*>();
    auto horizontal = ui.item("previewScrollHBar");
    auto x = [&]{return textView->property("contentX").toReal();};
    auto y = [&]{return textView->property("contentY").toReal();};
    check(body->property("lineCount").toInt()==2049 && textView->property("contentWidth").toReal()>textView->width()
          && horizontal->isVisible() && horizontal->opacity()==0,"long lines overflow without wrapping or a permanent bar");
    const auto middle = textView->mapToScene(textView->boundingRect().center()).toPoint();
    ui.wheel(middle,-120,Qt::AltModifier);
    check(x()>0 && y()==0,"Alt+wheel moves only the horizontal text offset");
    check(QTest::qWaitFor([&]{return horizontal->opacity()>0 && horizontal->opacity()<1;},350),
          "horizontal scrollbar fades in");
    QTest::qWait(300);
    check(horizontal->opacity()==1,"scrollbar remains visible after a wheel event");
    check(QTest::qWaitFor([&]{return horizontal->opacity()<1 && horizontal->opacity()>0;},1200),
          "horizontal scrollbar fades out");
    check(QTest::qWaitFor([&]{return horizontal->opacity()==0;},500),"idle text scrollbar hidden");
    auto handle = horizontal->property("contentItem").value<QQuickItem*>();
    const auto start = handle->mapToScene(handle->boundingRect().center()).toPoint();
    QTest::mouseMove(ui.window,start);
    check(QTest::qWaitFor([&]{return horizontal->opacity()==1;},500),"hover reveals invisible scrollbar");
    const auto left = x();
    QTest::mousePress(ui.window,Qt::LeftButton,Qt::NoModifier,start);
    QTest::mouseMove(ui.window,start+QPoint(80,-12),30);
    QTest::qWait(1050);
    check(x()>left && y()==0 && horizontal->opacity()==1,"horizontal thumb remains visible during drag");
    QTest::mouseRelease(ui.window,Qt::LeftButton,Qt::NoModifier,start+QPoint(80,-12));
    QTest::mouseMove(ui.window,middle);
    textView->setProperty("contentX",0);
    ui.checkTextWheel("previewScroll");
    const auto firstLine = body->mapToScene({6,12}).toPoint();
    QTest::mousePress(ui.window,Qt::LeftButton,Qt::NoModifier,firstLine);
    QTest::mouseMove(ui.window,firstLine+QPoint(60,0),30);
    QTest::mouseRelease(ui.window,Qt::LeftButton,Qt::NoModifier,firstLine+QPoint(60,0));
    check(!body->property("selectedText").toString().isEmpty(),"mouse drag selects preview text");
    ui.shot("qml-preview-selection");
    auto textBar = ui.item("previewScrollBar");
    auto thumb = textBar->property("contentItem").value<QQuickItem*>();
    check(thumb && thumb->height()>=23,"long documents retain a draggable thumb");
    const auto grip = thumb->mapToScene(thumb->boundingRect().center()).toPoint();
    const auto thumbPosition = [&] { return textBar->property("position").toReal(); };
    QTest::mousePress(ui.window,Qt::LeftButton,Qt::NoModifier,grip);
    QTest::mouseMove(ui.window,grip+QPoint(0,120),30);
    QTest::mouseRelease(ui.window,Qt::LeftButton,Qt::NoModifier,grip+QPoint(0,120));
    const auto stopped = thumbPosition();
    QTest::qWait(150);
    check(stopped>0 && thumbPosition()==stopped,"dragging a long text scrollbar stops at release");
    ui.click("previewNext");
    check(body->property("text")==suffix,"final page keeps complete Unicode characters");
    check(x()==0 && y()==0 && !horizontal->isVisible(),"a short page resets scrolling and hides the track");
    ui.click("previewPrevious");
    check(body->property("text")==prefix,"read previous page");
    close();
    check(ui.item("fileTitle0_0")->property("text")=="paged.txt" &&
          ui.item("noteAction0_0")->isVisible(),"ordinary text files keep their filename and support copy");
    const bool isolated = QGuiApplication::platformName()=="offscreen";
    if (isolated) {
        ui.click("noteAction0_0");
        check(QTest::qWaitFor([&]{return QGuiApplication::clipboard()->text()==prefix+suffix;}) &&
              !sheet->property("visible").toBool(),"one-click copy for ordinary text without preview");
    }
    auto addNote = [&](const QString& value) {
        const auto count = c.shared().size();
        c.note(value);
        check(QTest::qWaitFor([&]{ return c.shared().size()==count+1; }),"note prepared");
        QTest::qWait(animationWait);
    };
    const QString shortText = "复制  这段\n文字";
    addNote(shortText);
    check(ui.item("fileTitle0_0")->property("text")=="复制 这段 文字","note content in list");
    if (isolated) {
        ui.click("noteAction0_0");
        check(QGuiApplication::clipboard()->text()==shortText,"list copies original whitespace");
    }
    addNote(prefix+suffix);
    check(ui.item("fileTitle0_0")->property("text").toString().endsWith("…") &&
          !c.shared().first().toMap()["completeNote"].toBool(),"long note has an ellipsis");
    ui.shot("qml-notes");
    if (isolated) {
        ui.click("noteAction0_0");
        check(QTest::qWaitFor([&]{return QGuiApplication::clipboard()->text()==prefix+suffix;}) &&
              !sheet->property("visible").toBool(),"one-click copy of complete long note");
    }
    doubleClick("fileRow0_0");
    opened("text");
    check(!body->property("readOnly").toBool() && body->property("text")==prefix+suffix &&
          ui.item("saveNote")->isVisible(),"edit full note without page boundaries");
    const auto previous = c.shared().first().toMap();
    const QString edited = "修改后的便签\n保留空格  🌿";
    body->setProperty("text",edited);
    ui.settle("qml-edit-note");
    if (isolated) {
        ui.click("copyPreview");
        check(QGuiApplication::clipboard()->text()==edited,"copy edited note");
    }
    ui.click("closePreview");
    QTest::qWait(animationWait);
    ui.click("keepEditing");
    QTest::qWait(animationWait);
    check(body->property("text")==edited,"cancelling a close retains edits");
    ui.click("saveNote");
    check(QTest::qWaitFor([&]{return !sheet->property("visible").toBool() &&
          c.shared().first().toMap()["note"]==edited;}),"save note updates excerpt");
    const auto revised = c.shared().first().toMap();
    check(previous["id"]==revised["id"] && previous["sha"]!=revised["sha"],"revision preserves identity");
    QFile backing(revised["path"].toString());
    check(backing.open(QIODevice::ReadOnly) && backing.readAll()==edited.toUtf8(),"persist note changes");
    backing.close();
    ui.click("more0_0");
    ui.settle("qml-note-menu");
    check(ui.item("saveCopy")->isVisible() && !ui.item("revealFile")->isVisible(),
          "unsaved note offers Save As without exposing the internal notes directory");
    QTest::keyClick(ui.window,Qt::Key_Escape);
    QTest::qWait(animationWait);
    auto saveAs = [&](const QString& path,bool success) {
        QSignalSpy saved(&c,&drop::Controller::noteSaved);
        for (int i=0;i<10;++i)
            c.saveNote(revised["id"].toString(),revised["sha"].toString(),{},QUrl::fromLocalFile(path));
        check(saved.wait() && saved.size()==1 && saved.first().at(1).toBool()==success,"one save as completion");
    };
    saveAs(folder+"/missing/note.txt",false);
    check(c.shared().first().toMap()==revised,"failed Save As keeps original note");
    QFile exported(folder+"/export.txt");
    saveAs(exported.fileName(),true);
    check(exported.open(QIODevice::ReadOnly) && exported.readAll()==edited.toUtf8(),"export full note as UTF-8");
    check(c.shared().first().toMap()==revised,"Save As preserves the original note and backing path");
    ui.click("more0_0");
    ui.settle("qml-exported-menu");
    check(!ui.item("revealFile")->isVisible() && ui.item("saveCopy")->isVisible(),
          "exported note keeps its actions");
    QTest::keyClick(ui.window,Qt::Key_Escape);
    QTest::qWait(animationWait);
    doubleClick("fileRow0_0");
    opened("text");
    check(!body->property("readOnly").toBool() && body->property("text")==edited,"original note stays editable");
    close();
    const QString longNote = QString(16383,'x')+QStringLiteral("🌿")+QString(140000,'n');
    addNote(longNote);
    doubleClick("fileRow0_0");
    opened("text");
    check(body->property("text")==longNote.left(16385) && !body->property("readOnly").toBool(),
          "long lines are split without splitting a surrogate pair");
    body->setProperty("text","first");
    ui.click("previewNext");
    check(body->property("text")==QString(16384,'n'),"paged editor loads the next section");
    body->setProperty("text","second");
    ui.click("previewPrevious");
    check(body->property("text")=="first","paged editor keeps edits across navigation");
    ui.click("saveNote");
    check(QTest::qWaitFor([&]{return !sheet->property("visible").toBool();}),"paged note saved");
    QFile savedPages(c.shared().first().toMap()["path"].toString());
    check(savedPages.open(QIODevice::ReadOnly) && savedPages.readAll()=="firstsecond"+QByteArray(140000-16384,'n'),
          "paged note preserves unedited sections");
    savedPages.close();

    if (isolated) {
        const QString huge(32*1024*1024+1,'n');
        addNote(huge);
        ui.click("noteAction0_0");
        check(QTest::qWaitFor([&]{return QGuiApplication::clipboard()->text()==huge;},8000) &&
              !sheet->property("visible").toBool(),"large note copy reads the complete file");
        QGuiApplication::clipboard()->clear();
        const auto fixture = c.shared().first().toMap();
        c.remove(fixture["id"].toString());
        check(QFile::remove(fixture["path"].toString()),"remove large note fixture");
    }
    check(!ui.warnings,"file preview QML warnings");
}

void previewFormats(const QString& folder)
{
    Desktop ui(simulatedLan());
    auto& c = ui.controller;
    auto sheet = ui.window->findChild<QObject*>("previewSheet");
    auto open = [&](QString path, QString kind) {
        const auto count = c.shared().size();
        c.addFiles({QUrl::fromLocalFile(path)});
        check(QTest::qWaitFor([&]{return c.shared().size()==count+1;}),"format share");
        QTest::qWait(animationWait);
        QTest::mouseDClick(ui.window,Qt::LeftButton,Qt::NoModifier,
                           ui.item("fileRow0_0")->mapToScene({85,30}).toPoint());
        if (!QTest::qWaitFor([&]{return sheet->property("opened").toBool() && sheet->property("kind")==kind;})) {
            qWarning() << path << sheet->property("kind") << c.shared().first();
            check(false,"preview kind");
        }
    };
    auto close = [&] {
        ui.click("closePreview");
        check(QTest::qWaitFor([&]{return !sheet->property("visible").toBool();}),"format preview closed");
    };
    auto write = [&](QString name, const QByteArray& data) {
        QFile file(folder+"/"+name);
        check(file.open(QIODevice::WriteOnly) && file.write(data)==data.size(),"format fixture");
        return file.fileName();
    };
    auto provider = static_cast<QQuickImageProvider*>(ui.engine.imageProvider("preview"));
    auto pixels = [&] { return provider->requestImage({},nullptr,{}); };
    for (const auto format : {"webp","tiff"}) {
        const auto path = folder+"/image."+format;
        QImage sample(80,60,QImage::Format_RGB32);
        sample.fill(Qt::blue);
        check(sample.save(path,format),"write image through plugin");
        open(path,"image");
        check(pixels().size()==sample.size() && pixels().pixelColor(20,20).blue()>230,"decoded image");
        close();
    }
    const auto path = folder+"/pages.bin";
    {
        QPdfWriter doc(path);
        QPainter painter(&doc);
        painter.fillRect(painter.viewport(),Qt::red);
        check(doc.newPage(),"new PDF page");
        painter.fillRect(painter.viewport(),Qt::blue);
    }
    open(path,"pdf");
    auto center = [&] { auto image=pixels(); return image.pixelColor(image.rect().center()); };
    check(sheet->property("pageCount")==2 && center().red()>240,"first PDF page");
    ui.click("previewNext");
    check(QTest::qWaitFor([&]{return sheet->property("pageIndex")==1;}) && center().blue()>240,"next PDF page");
    ui.click("zoomIn");
    const auto zoom = ui.item("imageCanvas")->property("zoom").toReal();
    check(zoom>0,"page zoom");
    ui.click("pdfPageNumber");
    QTest::keyClick(ui.window,Qt::Key_A,Qt::ControlModifier);
    QTest::keyClick(ui.window,Qt::Key_1);
    QTest::keyClick(ui.window,Qt::Key_Return);
    check(QTest::qWaitFor([&]{return sheet->property("pageIndex")==0;}) && center().red()>240,"jump to PDF page");
    close();
    open(write("bad.pdf","%PDF-1.5\ninvalid"),"unsupported");
    close();
    auto beginCell = [&](const QString& name) {
        auto cell = ui.item(name);
        QTest::mouseDClick(ui.window,Qt::LeftButton,Qt::NoModifier,
                           cell->mapToScene(cell->boundingRect().center()).toPoint());
        check(QTest::qWaitFor([&]{return !cell->property("readOnly").toBool() && cell->hasActiveFocus();},500),
              "double-click starts cell editing");
        return cell;
    };
    auto structured = [&](QString name,QByteArray data,bool valid) {
        open(write(name,data),"text");
        const bool table = name.endsWith(".csv") || name.endsWith(".tsv");
        auto body = ui.item("previewText");
        const auto raw = body->property("text");
        check(ui.item("previewModes")->isVisible()==table && !body->property("readOnly").toBool() &&
              !ui.find("editText"),"local source is immediately editable, only tables have tabs");
        if (table && valid) {
            check(ui.item("previewTable")->isVisible() && !ui.item("previewNext")->isVisible(),
                  "editable table opens by default");
            ui.settle("qml-formats-"+name);
            auto cell = ui.item("previewCell1_1");
            const auto before = cell->property("text");
            ui.click("previewCell1_1");
            QTest::keyClick(ui.window,Qt::Key_7);
            check(cell->property("selected").toBool() && cell->property("readOnly").toBool() &&
                  cell->property("text")==before && !sheet->property("dirty").toBool(),
                  "single click only selects a cell");
            beginCell("previewCell1_1");
            QTest::keyClick(ui.window,Qt::Key_A,Qt::ControlModifier);
            QTest::keyClick(ui.window,Qt::Key_7);
            check(cell->property("text")=="7" && sheet->property("dirty").toBool(),"type in editing cell");
            QTest::keyClick(ui.window,Qt::Key_Return,Qt::AltModifier);
            QTest::keyClick(ui.window,Qt::Key_8);
            check(cell->property("text")=="7\n8" && !cell->property("readOnly").toBool(),"Alt+Enter inserts a newline");
            QTest::keyClick(ui.window,Qt::Key_Return);
            QTest::keyClick(ui.window,Qt::Key_9);
            check(cell->property("readOnly").toBool() && cell->property("selected").toBool() &&
                  cell->property("text")=="7\n8" && sheet->property("visible").toBool(),
                  "Enter finishes the cell without inserting or saving");
            beginCell("previewCell1_1");
            cell->setProperty("text",QStringLiteral("a,b\t\"c\"\nrow"));
            check(sheet->property("dirty").toBool() && ui.item("saveNote")->isEnabled(),"cell edit marks draft");
            cell->setProperty("text",before);
            check(!sheet->property("dirty").toBool(),"undo cell edits");
            ui.click("previewSourceTab");
        } else if (table) check(sheet->property("renderStatus")=="limited","invalid table falls back to editor");
        else if (valid && data.size()<1024) {
            auto doc = body->findChild<QTextDocument*>();
            check(doc && !doc->firstBlock().layout()->formats().isEmpty(),"inline syntax highlighting");
            ui.settle("qml-formats-"+name);
        }
        check(body->isVisible() && body->property("text")==raw,"original source retained");
        if (valid && data.size()<1024) {
            const auto old = c.shared().first().toMap();
            const auto title = ui.item("previewTitle");
            check(title->property("text")==name && ui.item("previewOrigin")->property("text")=="本机分享",
                  "clean file title and local publisher source");
            body->setProperty("text",raw.toString()+" ");
            check(title->property("text")==name+" *","dirty marker follows file name");
            body->setProperty("text",raw);
            check(title->property("text")==name,"undo clears marker");
            body->setProperty("text",raw.toString()+" ");
            if (name=="sample.json") {
                write(name,"external change");
                check(QTest::qWaitFor([&] { return ui.find("overwriteText") && ui.item("overwriteText")->isVisible(); }) &&
                      ui.item("reloadText")->isVisible() && ui.item("overwriteText")->property("text")=="强制保存",
                      "external edit prompts before saving");
                ui.settle("qml-protection-conflict");
                ui.checkProtection("reloadText","warning");
                ui.checkProtection("overwriteText","danger");
                ui.click("overwriteText");
            } else QTest::keyClick(ui.window,Qt::Key_S,Qt::ControlModifier);
            check(QTest::qWaitFor([&] { return !sheet->property("visible").toBool(); }),"save structured file");
            QFile updated(folder+"/"+name);
            const auto now = c.shared().first().toMap();
            check(now["id"]==old["id"] && now["sha"]!=old["sha"] && updated.open(QIODevice::ReadOnly) &&
                  updated.readAll()==data+" ","edited file preserves source bytes and updates the share");
        } else close();
    };
    structured("sample.csv","name,value\r\n\"a,b\",\"one\n\"\"two\"\"\"\r\n<test>,3",true);
    structured("sample.tsv","name\tvalue\nA\t42",true);
    open(write("cells.csv","\xef\xbb\xbf\"header\",amount\r\n\"a,b\",0012\r\n"),"text");
    auto cell = beginCell("previewCell1_0");
    cell->setProperty("text","one,\"two\"");
    ui.item("previewRenderedTab")->forceActiveFocus(Qt::TabFocusReason);
    QTest::keyClick(ui.window,Qt::Key_Left);
    auto source = ui.item("previewText");
    check(QTest::qWaitFor([&] { return source->isVisible() &&
              ui.item("previewModes")->property("tabPosition").toReal()==0; }),
          "left arrow switches the table to the source tab");
    check(source->property("text")=="\"header\",amount\n\"one,\"\"two\"\"\",0012\n",
          "keyboard navigation keeps the quoted draft");
    source->setProperty("text",source->property("text").toString().replace("0012","0042"));
    ui.click("previewRenderedTab");
    check(ui.item("previewTable")->isVisible(),"switch from source back to table by mouse");
    check(QTest::qWaitFor([&] { return ui.find("previewCell1_1") &&
        ui.item("previewCell1_1")->property("text")=="0042"; }),"source draft reaches table");
    QTest::qWait(animationWait);
    cell = beginCell("previewCell0_1");
    cell->setProperty("text","total");
    ui.click("saveNote");
    check(QTest::qWaitFor([&]{return !sheet->property("visible").toBool();}),"save from grid");
    QFile csv(folder+"/cells.csv");
    check(csv.open(QIODevice::ReadOnly) && csv.readAll()=="\xef\xbb\xbf\"header\",total\r\n\"one,\"\"two\"\"\",0042\r\n",
          "cell edit preserves BOM, quoting, leading zeros and CRLF");
    const auto rows = QByteArray("a\tb\r\n1\t\"first\nlast\"\r\n")+QByteArray("x\t02\r\n").repeated(2049);
    open(write("pages.tsv",rows),"text");
    auto tableView = ui.item("previewTable");
    check(!tableView->property("interactive").toBool(),"table defaults to non-touch input");
    ui.checkWheel(tableView);
    const auto centerPoint = tableView->mapToScene(tableView->boundingRect().center()).toPoint();
    auto screen = QTest::createTouchDevice(QInputDevice::DeviceType::TouchScreen);
    QTest::touchEvent(ui.window,screen).press(0,centerPoint,ui.window);
    check(tableView->property("interactive").toBool(),"finger contact enables table swipes");
    for (int i=1; i<=6; ++i) {
        QTest::qWait(18);
        QTest::touchEvent(ui.window,screen).move(0,centerPoint-QPoint(0,20*i),ui.window);
    }
    QTest::touchEvent(ui.window,screen).release(0,centerPoint-QPoint(0,120),ui.window);
    check(tableView->property("contentY").toReal()>0,"finger scrolls the table");
    auto tableBar = ui.item("tableVBar");
    const auto overBar = tableBar->mapToScene(tableBar->boundingRect().center()).toPoint();
    ui.wheel(overBar,-120);
    const auto stoppedY = tableView->property("contentY");
    QTest::qWait(150);
    check(!tableView->property("interactive").toBool() && !tableView->property("flicking").toBool() &&
          stoppedY==tableView->property("contentY"),"wheel over the thumb stops finger inertia");
    tableView->setProperty("contentY",tableView->property("originY"));
    QTest::qWait(80);
    QTest::mousePress(ui.window,Qt::LeftButton,Qt::NoModifier,centerPoint);
    QTest::mouseMove(ui.window,centerPoint-QPoint(0,140),30);
    QTest::mouseRelease(ui.window,Qt::LeftButton,Qt::NoModifier,centerPoint-QPoint(0,140));
    check(!tableView->property("flicking").toBool() &&
          tableView->property("contentY")==tableView->property("originY"),"mouse pan cannot fling the table");
    beginCell("previewCell1_1");
    QTest::keyClick(ui.window,Qt::Key_A,Qt::ControlModifier);
    QTest::keyClick(ui.window,Qt::Key_5);
    QTest::keyClick(ui.window,Qt::Key_Enter);
    check(ui.item("previewCell1_1")->property("readOnly").toBool(),"keypad Enter finishes the cell");
    QTest::keyClick(ui.window,Qt::Key_F2);
    check(!ui.item("previewCell1_1")->property("readOnly").toBool(),"F2 edits a selected cell from the keyboard");
    ui.click("previewCell1_0");
    check(ui.item("previewCell1_1")->property("readOnly").toBool() &&
          ui.item("previewCell1_0")->property("selected").toBool(),"switching cells finishes the previous edit");
    ui.click("previewSourceTab");
    ui.click("previewNext");
    check(source->property("text").toString().endsWith("x\t02\n"),"edited grid retained the final source page");
    QTest::keyClick(ui.window,Qt::Key_S,Qt::ControlModifier);
    check(QTest::qWaitFor([&]{return !sheet->property("visible").toBool();}),"save multi-page table");
    QFile tsv(folder+"/pages.tsv");
    check(tsv.open(QIODevice::ReadOnly) && tsv.readAll()==QByteArray(rows).replace("first\nlast","5"),
          "removing a cell newline preserves untouched CRLF records");
    structured("sample.js","const ok = true; // draft",true);
    structured("sample.json","{\"id\":9007199254740993,\"data\":[false,true,null]}",true);
    structured("records.jsonl","{\"first\":1}\n{\"last\":2}\n",true);
    structured("sample.ndjson","{\"line\":1}\n",true);
    const auto changed = write("reload.txt","first");
    open(changed,"text");
    check(!ui.item("previewText")->property("readOnly").toBool(),"immediate text editor");
    ui.item("previewText")->setProperty("text","draft");
    write("reload.txt","other");
    check(QTest::qWaitFor([&] {return ui.find("reloadText") && ui.item("reloadText")->isVisible();}),"same-size conflict");
    QTest::qWait(animationWait);
    ui.click("reloadText");
    check(QTest::qWaitFor([&] {return ui.item("previewText")->property("text")=="other";}) &&
          ui.item("previewTitle")->property("text")=="reload.txt","reload discards draft and marker");
    QTest::qWait(animationWait);
    ui.startLan();
    const auto row = c.shared().first().toMap();
    QNetworkAccessManager viewer;
    viewer.setProxy(QNetworkProxy::NoProxy);
    auto connection = viewer.get(QNetworkRequest(QUrl(ui.link()+"/get/"+row["id"].toString()+"/view?v="+row["sha"].toString())));
    check(QTest::qWaitFor([&]{return sheet->property("activeReads").toInt()==1;}),"live viewer in the editor");
    ui.item("previewText")->setProperty("text","new draft");
    ui.click("saveNote");
    ui.settle("qml-protection-active");
    ui.checkProtection("continueSave","warning");
    QTest::keyClick(ui.window,Qt::Key_Escape);
    QTest::qWait(animationWait);
    check(sheet->property("dirty").toBool() && (!ui.find("continueSave") || !ui.item("continueSave")->isVisible()) &&
          (!ui.find("discardChanges") || !ui.item("discardChanges")->isVisible()),"escape cancels only the warning");
    ui.click("closePreview");
    ui.settle("qml-protection-discard");
    ui.checkProtection("discardChanges","danger");
    ui.click("discardChanges");
    check(QTest::qWaitFor([&]{return !sheet->property("visible").toBool();}),"discard closes the draft");
    connection->abort();
    structured("split.json",QByteArray(135000,' ')+"[1,2,3]",true);
    structured("broken.json","{",false);
    structured("broken.csv","a,b\n1,\"unterminated",false);
    // Eight seconds of silence. Seeking must finish without any video frames.
    auto wav = QByteArray::fromHex("5249464624f4010057415645666d74201000000001000100401f0000803e0000020010006461746100f40100");
    wav += QByteArray(128000,'\0');
    open(write("sound.wav",wav),"audio");
    auto player = ui.engine.findChild<drop::VideoPlayback*>();
    check(QTest::qWaitFor([&]{return player->hasAudio() && player->seekable() && player->playing();}),
          "audio starts");
    ui.settle("qml-formats-audio");
    player->seek(4000);
    check(QTest::qWaitFor([&]{return !player->seeking() && player->position()>=3900;},2500),"audio-only seek");
    ui.click("videoToggle");
    check(QTest::qWaitFor([&]{return player->paused();}),"pause audio");
    close();
    check(!player->videoSink() && !ui.warnings,"audio closes cleanly");
}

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

void nearby(const QString& folder)
{
    Desktop ui(simulatedLan());
    ui.startLan();
    auto& c = ui.controller;
    c.downloads.setDefaultFolder(QUrl::fromLocalFile(folder));
    check(c.session()["uploads"].toBool(),"allow browser");
    QNetworkAccessManager client;
    client.setProxy(QNetworkProxy::NoProxy);
    auto connectTab = [&](QWebSocket& tab,char owner) {
        QUrl url(ui.link()+"/live");
        url.setScheme("ws");
        tab.setProxy(QNetworkProxy::NoProxy);
        tab.open(url);
        check(QTest::qWaitFor([&] { return tab.isValid(); }),"open browser tab");
        tab.sendTextMessage(QString(32,owner));
    };
    QWebSocket first, second, other;
    connectTab(first,'b');
    connectTab(second,'b');
    connectTab(other,'a');
    auto publish = [&](char owner) {
        QNetworkRequest request(QUrl(ui.link()+"/upload?name=report.txt"));
        request.setRawHeader("X-Riwo-Client",QByteArray(32,owner));
        if (owner=='b') request.setRawHeader("X-Riwo-Note","1");
        request.setHeader(QNetworkRequest::ContentTypeHeader,"text/plain");
        auto reply = client.post(request,"same machine");
        check(QTest::qWaitFor([&] { return reply->isFinished(); }),"browser upload");
        return QString::fromLatin1(reply->readAll());
    };
    publish('a');
    const auto id = publish('b');
    check(QTest::qWaitFor([&] { return c.downloads.files().size()==2; }),"browser shares listed");
    first.close();
    const auto files = c.downloads.files();
    check(files.first().toMap()["source"]!=files.last().toMap()["source"],"distinct sources");
    ui.click("tab1");
    ui.settle("qml-external");
    check(ui.item("fileTitle1_0")->property("text")=="same machine" &&
          ui.item("fileTitle1_1")->property("text")=="report.txt","only marked browser notes show contents");
    auto rightClick = [&](const QString& item) {
        const auto point = ui.item(item)->mapToScene({90,25}).toPoint();
        QTest::mouseClick(ui.window,Qt::RightButton,Qt::NoModifier,point);
        ui.settle("qml-context");
    };
    check(!ui.item("fileState1_0")->isVisible() && ui.item("quickDownload0")->isVisible() &&
          ui.item("fileState1_1")->isVisible() && ui.item("fileState1_1")->property("text")=="未下载",
          "only ordinary files show the not-downloaded label");
    rightClick("fileRow1_0");
    check(ui.item("previewFile")->isVisible() && ui.item("downloadTo")->isVisible() &&
          !ui.item("saveCopy")->isVisible() && !ui.item("removeFile")->isVisible() &&
          !ui.item("revealFile")->isVisible(),"preview and download actions");
    const auto compact = ui.item("downloadTo")->width();
    check(compact>=ui.item("downloadTo")->implicitWidth() && compact<120,"compact download menu");
    ui.shot("qml-download-options");
    ui.click("previewFile");
    ui.settle("qml-web-preview");
    check(QTest::qWaitFor([&]{return ui.item("previewText")->property("text")=="same machine";}) &&
          c.downloads.finished().isEmpty() && ui.item("previewText")->property("readOnly").toBool() &&
          !ui.item("saveNote")->isVisible() && ui.item("copyPreview")->isVisible(),
          "external notes are read-only and copyable");
    check(ui.item("previewOrigin")->isVisible() && ui.item("previewOrigin")->property("text")=="远程文件 · 网络访问",
          "preview identifies network access");
    // The tiny note has finished transferring and the range grace period has elapsed.
    QTest::qWait(1800);
    const auto viewers = c.readers().value(id).toList();
    check(viewers.size()==1 && viewers.first().toMap()["mode"]=="preview" &&
          viewers.first().toMap()["connections"]==1,"open preview keeps the reader active after the GET");
    QTest::keyClick(ui.window,Qt::Key_Escape);
    QTest::qWait(animationWait);
    check(QTest::qWaitFor([&] { return !c.readers().contains(id); }),"closing the sheet releases the reader");
    c.setLanguage("en");
    ui.click("more1_0");
    ui.settle("qml-download-english");
    check(ui.item("downloadTo")->width()>compact &&
          ui.item("downloadTo")->width()>=ui.item("downloadTo")->implicitWidth(),"translated download actions fit");
    QTest::keyClick(ui.window,Qt::Key_Escape);
    QTest::qWait(animationWait);
    c.setLanguage("zh_CN");
    ui.click("more1_0");
    ui.settle("qml-download-compact");
    check(ui.item("downloadTo")->width()==compact,"menu shrinks after translation");
    ui.click("download");
    check(QTest::qWaitFor([&] { return c.downloads.finished().size()==1; }),"download from menu");
    QFile copy(folder+"/report.txt");
    check(copy.open(QIODevice::ReadOnly) && copy.readAll()=="same machine","content");
    copy.close();
    check(ui.item("tab3")->property("total").toInt()==1 && ui.item("quickDownload0")->isVisible() &&
          !ui.item("fileState1_0")->isVisible(),"saved notes keep the download shortcut without a status label");
    const auto savedPath = QDir::toNativeSeparators(copy.fileName());
    check(ui.item("savedPath1_0")->isVisible() && ui.item("savedPath1_0")->property("text")==savedPath,
          "external share shows downloaded path");
    ui.click("more1_0");
    QTest::qWait(animationWait);
    ui.click("previewFile");
    check(QTest::qWaitFor([&] { return ui.item("previewText")->property("text")=="same machine"; }) &&
          ui.item("previewText")->property("readOnly").toBool() && !ui.find("editText"),
          "downloaded external text remains read-only");
    check(ui.item("previewOrigin")->isVisible() && ui.item("previewOrigin")->property("text")=="已下载 · 本地文件",
          "external preview identifies a matching downloaded copy");
    QTest::qWait(1800);
    check(!c.readers().contains(id),"previewing the downloaded copy does not extend network access");
    ui.shot("qml-cached-preview");
    ui.click("closePreview");
    QTest::qWait(animationWait);
    auto decide = [&](const char* action,bool batch = false,bool apply = false) {
        auto dialog = ui.window->findChild<QObject*>("downloadConflict");
        check(dialog && QTest::qWaitFor([&]{ return dialog->property("opened").toBool(); }),
              "open conflict dialog");
        check(ui.item("conflictPath")->property("text")==savedPath &&
              ui.item("overwriteConflict")->property("text")=="覆盖" &&
              ui.item("applyToBatch")->isVisible()==batch && !ui.item("applyToBatch")->property("checked").toBool(),
              "destination and unchecked batch choice");
        ui.checkProtection("overwriteConflict","danger");
        check(ui.item("numberConflict")->property("kind")=="primary","safe alternatives keep normal styling");
        if (apply) ui.click("applyToBatch");
        ui.shot(batch ? "qml-batch-conflict" : "qml-download-conflict");
        ui.click(action);
        check(QTest::qWaitFor([&] { return !dialog->property("visible").toBool(); }),"close conflict dialog");
    };
    ui.click("quickDownload0");
    decide("cancelConflict");
    check(c.downloads.active().isEmpty() && c.downloads.finished().size()==1 && copy.exists(),
          "cancel leaves existing copy alone");
    const auto previousId = c.downloads.finished().first().toMap()["recordId"];
    check(previousId==c.downloads.files().first().toMap()["recordId"],"external row carries the saved record ID");
    ui.click("quickDownload0");
    decide("overwriteConflict");
    check(QTest::qWaitFor([&]{ return c.downloads.active().isEmpty(); }) && c.downloads.finished().size()==1 &&
          c.downloads.finished().first().toMap()["recordId"]!=previousId && copy.exists(),
          "overwrite replaces the record at the same path");
    c.downloads.removeMany({previousId.toString()});
    check(copy.exists() && c.downloads.finished().size()==1,"stale delete cannot remove a replacement");
    ui.click("quickDownload0");
    decide("numberConflict");
    QFile duplicate(folder+"/report (1).txt");
    check(QTest::qWaitFor([&] { return c.downloads.finished().size()==2; }) && copy.exists() &&
          duplicate.open(QIODevice::ReadOnly) && duplicate.readAll()=="same machine",
          "repeat download saves a numbered copy and keeps the original");
    duplicate.close();
    QTest::mouseClick(ui.window,Qt::LeftButton,Qt::ControlModifier,
                      ui.item("fileRow1_0")->mapToScene({90,25}).toPoint());
    ui.click("downloadAll");
    decide("numberConflict");
    check(QTest::qWaitFor([&] { return c.downloads.finished().size()==3; }) &&
          QFile::exists(folder+"/report (2).txt"),"explicit selection can download a saved note again");
    ui.click("downloadAll");
    decide("numberConflict");
    check(QTest::qWaitFor([&] { return c.downloads.active().isEmpty(); }) && c.downloads.finished().size()==4 &&
          !ui.item("downloadAll")->isEnabled() && !ui.item("quickDownload1")->isVisible() &&
          ui.item("fileState1_1")->property("text")=="已下载","download all skips saved notes and saves the ordinary file");
    check(duplicate.remove(),"remove first numbered copy from disk");
    check(QFile::remove(folder+"/report (2).txt"),"remove second numbered copy from disk");
    check(QFile::remove(folder+"/report (3).txt"),"remove third numbered copy from disk");
    // The directory watcher and the QML delegate can refresh on separate event-loop turns.
    const auto restored = QTest::qWaitFor([&] {
        if (c.downloads.finished().size()!=1) return false;
        const auto label = ui.find("savedPath1_0");
        return label && label->isVisible() && label->property("text")==savedPath;
    },1200);
    check(c.downloads.finished().size()==1,"deleting numbered copies removes their history entries");
    check(restored,"removing newer copies restores the original path");
    ui.click("multiSelect1");
    ui.click("selectAll1");
    ui.click("downloadAll");
    decide("cancelConflict",true,true);
    check(QTest::qWaitFor([&]{ return c.downloads.active().isEmpty(); }) && c.downloads.finished().size()==1 &&
          copy.exists(),"apply cancel to both name conflicts in this batch");
    ui.click("more1_0");
    ui.settle("qml-before-external-delete");
    check(ui.item("download")->isVisible() && ui.item("downloadTo")->isVisible() &&
          !ui.item("saveCopy")->isVisible() && ui.item("revealFile")->isVisible(),
          "saved external notes offer both download actions and access to the saved copy");
    check(copy.remove(),"delete download outside the app");
    check(QTest::qWaitFor([&] {
        const auto button = ui.find("quickDownload0");
        const auto reveal = ui.find("revealFile");
        return ui.item("tab3")->property("total").toInt()==0 && button && button->isVisible() &&
               (!reveal || !reveal->isVisible()) && !ui.item("fileState1_0")->isVisible() &&
               !ui.item("savedPath1_0")->isVisible();
    },1200),"external deletion clears note history and leaves the download action available");
    ui.click("quickDownload0");
    check(QTest::qWaitFor([&] { return c.downloads.finished().size()==1; }) && copy.exists(),
          "download again after external deletion");
    check(c.downloads.files().size()==2,"another tab keeps the same browser's shares live");
    second.close();
    check(QTest::qWaitFor([&]{ return c.downloads.files().size()==1; },4500),"last tab retires only its shares");
    auto gone = client.get(QNetworkRequest(QUrl(ui.link()+"/get/"+id)));
    check(QTest::qWaitFor([&]{ return gone->isFinished(); }) &&
          gone->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()==404,"expired browser file no longer served");
    check(c.downloads.finished().size()==1 && c.downloads.files().first().toMap()["path"].toString().isEmpty(),
          "same content from other source is not marked downloaded");
    ui.click("tab3");
    ui.settle("qml-downloaded");
    check(ui.find("more3_0") && !ui.item("fileState3_0")->isVisible(),"history omits redundant state");
    check(ui.item("savedPath3_0")->isVisible() && ui.item("savedPath3_0")->property("text")==savedPath,
          "history shows downloaded path after browser exit");
    QTest::mouseDClick(ui.window,Qt::LeftButton,Qt::NoModifier,
                       ui.item("fileRow3_0")->mapToScene({85,30}).toPoint());
    ui.settle("qml-offline-preview");
    check(QTest::qWaitFor([&]{return ui.item("previewText")->property("text")=="same machine";}),
          "read saved copy after browser exit");
    check(ui.item("previewOrigin")->property("text")=="已下载 · 本地文件","offline preview identifies local copy");
    ui.click("closePreview");
    QTest::qWait(animationWait);
    ui.click("more3_0");
    ui.settle("qml-downloaded-menu");
    check(!ui.item("saveCopy")->isVisible() && ui.item("forgetFile")->isVisible() &&
          !ui.item("download")->isVisible(),"local copy actions");
    check(ui.item("revealFile")->width()>compact &&
          ui.item("revealFile")->width()>=ui.item("revealFile")->implicitWidth(),"menu grows for longer actions");
    ui.click("forgetFile");
    check(c.downloads.finished().isEmpty() && QFile::exists(copy.fileName()),"forget history only");
    ui.settle("qml-history-empty");
    check(!ui.warnings,"download history");
    c.note("local");
    check(QTest::qWaitFor([&]{return c.shared().size()==1;}),"local shortcut fixture");
    QTest::qWait(animationWait);
    ui.click("quickUnshare0");
    check(QTest::qWaitFor([&]{return c.shared().isEmpty();}),"unshare via close shortcut");
    c.power();
    check(QTest::qWaitFor([&]{return ui.link().isEmpty();}),"stop browser session");
}

} // namespace

int main(int argc,char** argv)
try {
    QApplication app(argc,argv);
    QQuickStyle::setStyle("Basic");
    QStandardPaths::setTestModeEnabled(true);
    if (app.arguments().contains("--ocr-bundled")) {
        const QMap<QString,QString> samples{
            {"zh_CN","截图测试"}, {"zh_TW","圖片測試"}, {"en","Hello World"}, {"de","Guten Morgen"},
            {"es","Buenos días"}, {"fr","Café français"}, {"it","Buongiorno"}, {"pt_BR","Olá Brasil"},
            {"tr","Türkçe"}, {"ru","Привет мир"}, {"ja","こんにちは"}, {"ko","한국어"}
        };
        const QMap<QString,QString> fonts{
            {"zh_CN","Microsoft YaHei"}, {"zh_TW","Microsoft JhengHei"},
            {"ja","Yu Gothic"}, {"ko","Malgun Gothic"}
        };
        bool passed = true;
        for (const auto& lang : drop::languages) {
            check(samples.contains(lang.code),"OCR sample for each supported language");
            QImage sample(680,110,QImage::Format_RGB32);
            sample.fill(Qt::white);
            QPainter painter(&sample);
            QFont font(fonts.value(lang.code,"Arial"));
            font.setPixelSize(45);
            painter.setFont(font);
            painter.drawText(sample.rect(),Qt::AlignCenter,samples.value(lang.code)+" 12345");
            painter.end();
            if (shots) sample.save("ocr-"+lang.code+".pgm");
            auto text = drop::recognizeText(sample);
            std::cout << lang.code.toStdString() << " " << text.toStdString() << '\n';
            // Minimal Linux test hosts may lack fonts for some scripts.
            const auto phrase = samples.value(lang.code);
            const QFontMetrics metrics(font);
            const bool hasGlyphs = std::all_of(phrase.cbegin(),phrase.cend(),
                [&](QChar ch) { return metrics.inFont(ch); });
            passed &= text.contains("12345") && (!hasGlyphs || text.contains(phrase));
            passed &= QFileInfo::exists(QCoreApplication::applicationDirPath()+
                                        "/ocr/tessdata/"+lang.model+".traineddata");
        }
        check(passed,"all bundled OCR models read a local image");
        QImage line(320,40,QImage::Format_RGB32);
        line.fill(Qt::white);
        QPainter painter(&line);
        QFont font("Microsoft YaHei");
        font.setPixelSize(16);
        painter.setFont(font);
        painter.drawText(line.rect(),Qt::AlignCenter,"文件分享 Hello 12345");
        painter.end();
        if (shots) line.save("ocr-ui.pgm");
        const auto text = drop::recognizeText(line);
        std::cout << "UI: " << text.toStdString() << '\n';
        check(text.contains("Hello 12345") &&
              (!QFontMetrics(font).inFont(QChar(u'文')) || text.contains("文件分享")),
              "OCR reads typical UI text");
        line.invertPixels();
        const auto inverted = drop::recognizeText(line);
        std::cout << "Dark UI: " << inverted.toStdString() << '\n';
        check(inverted.contains("Hello 12345"),"OCR reads light text on a dark background");
        QImage smallText(320,68,QImage::Format_RGB32);
        smallText.fill(QColor("#16242d"));
        QPainter ui(&smallText);
        QFont uiFont("Microsoft YaHei UI");
        uiFont.setPixelSize(13);
        ui.setFont(uiFont);
        ui.setPen(QColor("#94a5b8"));
        ui.drawText(5,16,"文件分享 Hello 12345");
        ui.drawText(5,37,"截图测试：快速识别图片中的文字。");
        ui.drawText(5,58,"双击文字重新进入编辑状态");
        ui.end();
        if (shots) smallText.save("ocr-small-ui.pgm");
        const auto recognized = drop::recognizeText(smallText);
        std::cout << "Small mixed UI: " << recognized.toStdString() << '\n';
        check(recognized.contains("12345") && (!QFontMetrics(uiFont).inFont(QChar(u'识')) ||
              (recognized.contains("截图测试") && recognized.contains("快速识别") && recognized.contains("双击文字"))),
              "small low-contrast multiline OCR preserves Chinese labels");
        return 0;
    }
    if (app.arguments().contains("--ocr")) {
        QImage sample(520,100,QImage::Format_RGB32);
        sample.fill(Qt::white);
        QPainter painter(&sample);
        painter.setFont(QFont("Microsoft YaHei",32));
        painter.drawText(sample.rect(),Qt::AlignCenter,"截图测试 12345");
        painter.end();
        if (shots) sample.save("ocr-small.pgm");
        QString text;
        auto worker = QThread::create([&] { text = drop::recognizeText(sample); });
        worker->start();
        worker->wait();
        delete worker;
        if (text.isNull()) return 77;
        std::cout << text.toStdString() << '\n';
        check(text.remove(' ').contains("12345"),"OCR reads a local image");
        return 0;
    }
#ifdef Q_OS_WIN
    if (app.arguments().contains("--hotkey")) {
        windowsHotkey();
        return 0;
    }
#endif
    if (app.arguments().contains("--about")) app.setApplicationName("window_test-about");
    else if (app.arguments().contains("--mobile-themes")) app.setApplicationName("window_test-mobile");
    else if (app.arguments().contains("--preferences") || app.arguments().contains("--lan-sender"))
        app.setApplicationName("window_test-preferences");
    else if (shots) app.setApplicationName("window_test-shots");
    if (app.arguments().contains("--restore")) {
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,app.arguments().last());
        Desktop restored(simulatedLan());
        check(restored.controller.theme()=="Light" && restored.controller.language()=="en","stored preferences");
        check(restored.window->title().contains("File sharing"),"restored QML translation");
        check(restored.controller.shared().size()==1 &&
              restored.controller.shared().first().toMap()["note"]=="文字内容","note excerpt restored");
        check(QTest::qWaitFor([&]{return restored.link().startsWith("http://127.0.0.2:");}) &&
              restored.controller.session()["uploads"].toBool(),"LAN policy restored");
        return 0;
    }
    if (app.arguments().contains("--restore-screenshot")) {
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,app.arguments().last());
        restoredScreenshotTools();
        return 0;
    }
    QTemporaryDir config;
    check(config.isValid(),"temporary settings");
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,config.path());
    if (app.arguments().contains("--screenshot")) {
        screenshot();
        check(QProcess::execute(app.applicationFilePath(),{"-platform","offscreen","--restore-screenshot",config.path()})==0,
              "screenshot tool preferences survive process restart");
        return 0;
    }
    if (app.arguments().contains("--preview-modes")) {
        previewModes(config.path());
        return 0;
    }
    if (app.arguments().contains("--languages")) {
        languages();
        return 0;
    }
    if (app.arguments().contains("--preview")) {
        filePreview(config.path());
        return 0;
    }
    if (app.arguments().contains("--formats")) {
        previewFormats(config.path());
        return 0;
    }
    if (app.arguments().contains("--video")) {
        videoPreview(config.path(),app.arguments().last());
        return 0;
    }
    if (app.arguments().contains("--menu")) {
        titleMenu();
        return 0;
    }
    if (app.arguments().contains("--mobile-themes")) {
        mobileThemes();
        return 0;
    }
    if (app.arguments().contains("--themes")) {
        themes();
        return 0;
    }
    if (app.arguments().contains("--downloads")) {
        nearby(config.path());
        return 0;
    }
    if (app.arguments().contains("--progress")) {
        progressActions(config.path());
        return 0;
    }
    if (app.arguments().contains("--sharing")) {
        exercise();
        return 0;
    }
    if (app.arguments().contains("--selection")) {
        selection(config.path());
        return 0;
    }
    if (app.arguments().contains("--scrolling")) {
        scrolling();
        return 0;
    }
    if (app.arguments().contains("--rows")) {
        listMotion(config.path());
        return 0;
    }
    if (app.arguments().contains("--motion")) {
        Desktop ui(offline());
        ui.window->resize(916,654);
        ui.click("tab2");
        QTest::qWait(animationWait);
        titleButtons(ui);
        check(!ui.warnings,"window animation QML warnings");
        return 0;
    }
    if (app.arguments().contains("--about")) {
        about();
        return 0;
    }
    if (app.arguments().contains("--preferences")) {
        preferences(config.path());
        return 0;
    }
    restoration(config.path());
    progressActions(config.path());
    exercise();
    check(QProcess::execute(app.applicationFilePath(),{"-platform",app.platformName(),"--restore",config.path()})==0,"relaunch");
    QSettings invalid(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    check(!invalid.value("share/files").toByteArray().contains("/s/"),"no sharing key persisted");
    invalid.setValue("ui/theme","unknown");
    invalid.setValue("ui/language","xx");
    invalid.setValue("ui/closeAction","unknown");
    invalid.setValue("share/minutes",-1);
    invalid.setValue("network/maxTransfers",drop::maxTransferLimit()+1);
    invalid.sync();
    drop::Controller defaults;
    check(defaults.downloads.maxTransfers()==drop::maxTransferLimit(),"limit saved on a larger machine is capped");
    check(defaults.theme()=="Dark" && defaults.language()=="zh_CN" && defaults.closeAction().isEmpty() &&
          defaults.session()["minutes"]==30,"invalid settings fallback");
    return 0;
} catch(const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
