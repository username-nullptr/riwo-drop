#include "desktop.h"

namespace window_test {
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
} // namespace window_test
