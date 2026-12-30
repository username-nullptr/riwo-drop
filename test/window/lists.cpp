#include "desktop.h"

namespace window_test {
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
} // namespace window_test
