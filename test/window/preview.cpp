#include "desktop.h"

namespace window_test {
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
} // namespace window_test
