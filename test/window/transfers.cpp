#include "desktop.h"

namespace window_test {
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
} // namespace window_test
