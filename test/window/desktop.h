#pragma once
#include "app/controller.h"
#include "preview/preview.h"
#include "preview/previewrender.h"
#include "capture/screenshot.h"
#include "ui/languages.h"
#include "capture/ocr.h"
#include <QThread>
#include "ui/themes.h"
#include "preview/videoplayback.h"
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

namespace window_test {
inline void check(bool ok,const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

inline const bool shots = qEnvironmentVariableIsSet("RIWODROP_SHOTS");
inline constexpr int animationSample = 110;
inline constexpr int animationWait = 300 + 50; // Allow a few frames for the final update.

inline QQuickItem* findItem(QQuickItem* item,const QString& name)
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

void titleButtons(Desktop& ui);
void about();
void titleMenu();
void listMotion(const QString& folder);
void selection(const QString& folder);
void scrolling();
void mobileThemes();
void languages();
void themes();
void exercise();
drop::nearby::Config offline();
drop::nearby::Config simulatedLan();
void restoration(const QString& folder);
void preferences(const QString& folder);
void progressActions(const QString& folder);
#ifdef Q_OS_WIN
void windowsHotkey();
#endif
void screenshot();
void restoredScreenshotTools();
void previewModes(const QString& folder);
void filePreview(const QString& folder);
void previewFormats(const QString& folder);
void videoPreview(const QString& folder, const QString& fixture);
void nearby(const QString& folder);
} // namespace window_test
