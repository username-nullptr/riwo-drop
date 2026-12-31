#include "window/desktop.h"
#ifdef RIWODROP_OCR_DETECTION
#include "capture/textdetector.h"
#endif

using namespace window_test;

int main(int argc,char** argv)
try {
    QApplication app(argc,argv);
    QQuickStyle::setStyle("Basic");
    QStandardPaths::setTestModeEnabled(true);
    if (app.arguments().contains("--ocr-bundled")) {
        // Fixed Linux samples also cover hosts that substitute a different
        // Chinese font or cannot render Hangul at all.
        const auto path = app.arguments().value(app.arguments().indexOf("--ocr-bundled")+1);
        if (!path.isEmpty()) {
            const QDir fixtures(path);
            const QImage mixed(fixtures.filePath("ocr-mixed.pgm"));
#ifdef RIWODROP_OCR_DETECTION
            // Ensure a missing runtime cannot silently pass through Tesseract fallback.
            const auto regions = drop::detectText(mixed);
            check(regions && !regions->isEmpty(),"PP-OCR finds mixed text");
            QImage blank(mixed.size(),QImage::Format_RGB32);
            blank.fill(Qt::white);
            const auto empty = drop::recognizeText(blank);
            check(!empty.isNull() && empty.isEmpty(),"blank detection is not an OCR failure");
#endif
            check(!mixed.isNull() && drop::recognizeText(mixed)=="截图测试 Hello 12345",
                  "mixed OCR preserves simplified Chinese and Latin text");
            const QImage korean(fixtures.filePath("ocr-ko.pgm"));
            check(!korean.isNull() && drop::recognizeText(korean)=="한국어 12345",
                  "Korean OCR reads Hangul independently of system fonts");
#ifdef RIWODROP_OCR_PADDLE
            // Settings shortcut and its adjacent Reset button, at 100% scaling.
            const QImage shortcut(fixtures.filePath("ocr-shortcut.png"));
            check(!shortcut.isNull() && drop::recognizeText(shortcut)=="Ctrl+Shift+A Reset",
                  "OCR keeps the space before Reset but not inside the shortcut");
            QImage bilingual(qMax(mixed.width(),korean.width()),mixed.height()+korean.height(),QImage::Format_RGB32);
            bilingual.fill(Qt::white);
            QPainter page(&bilingual);
            page.drawImage(0,0,mixed);
            page.drawImage(0,mixed.height(),korean);
            page.end();
            const auto both = drop::recognizeText(bilingual).remove(' ');
            check(both.contains("截图测试Hello12345") && both.contains("한국어12345"),
                  "different lines in one screenshot can use different recognition models");
#endif
        }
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
#ifndef RIWODROP_OCR_PADDLE
            passed &= QFileInfo::exists(QCoreApplication::applicationDirPath()+
                                        "/ocr/tessdata/"+lang.model+".traineddata");
#endif
        }
#ifdef RIWODROP_OCR_PADDLE
        for (const auto& name : QStringList{"ch","latin","korean","eslav"})
            passed &= QFileInfo::exists(QCoreApplication::applicationDirPath()+"/ocr/"+name+"_PP-OCRv5_rec_mobile.onnx");
#endif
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
