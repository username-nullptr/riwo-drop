#include "desktop.h"

namespace window_test {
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
} // namespace window_test
