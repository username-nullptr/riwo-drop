#include "desktop.h"

namespace window_test {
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
    )",QUrl("qrc:/qml/controls/ProtectionSample.qml"));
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
} // namespace window_test
