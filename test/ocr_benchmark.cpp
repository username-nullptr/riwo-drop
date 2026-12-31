#include "capture/ocr.h"
#include "capture/textdetector.h"
#include "ui/art.h"
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <future>
#include <cstdio>


namespace {
struct Sample {
    QString name;
    QImage image;
    QString expected;
};

void checkIconFilter()
{
    // Exercise the filter directly so real C/O/0/X cannot be lost silently
    // due to a change in template thresholds or the definition of a dot.
    QImage panel(352,80,QImage::Format_RGB32);
    for (bool dark : {false,true}) {
        panel.fill(dark ? Qt::black : Qt::white);
        const QColor ink = dark ? Qt::white : Qt::black;
        QPainter p(&panel);
        p.setPen(ink);
        QFont font("Arial");
        font.setPixelSize(19);
        p.setFont(font);
        QList<QRect> text;
        for (const auto& word : QStringList{"C","O","0","X","1","123","ABC","日","口","II"}) {
            text.append(QRect(int(text.size())*35,0,35,32));
            p.drawText(text.last(),Qt::AlignCenter,word);
        }
        auto all = text;
        int x = 0;
        for (auto type : {drop::Glyph::Clock,drop::Glyph::Rotate,drop::Glyph::People,drop::Glyph::Copy}) {
            all.append(QRect(x,40,32,32));
            p.drawImage(all.last().adjusted(4,4,-4,-4),drop::glyphImage(type,ink));
            x += 40;
        }
        p.end();
        drop::filterIcons(panel,all);
        if (all!=text) qFatal("Icon filtering lost a real label or kept a toolbar symbol");
    }
}

void checkToolSymbols()
{
    for (bool dark : {false,true}) {
        const QColor background = dark ? Qt::black : Qt::white;
        const QColor ink = dark ? Qt::white : Qt::black;
        QImage panel(240,128,QImage::Format_RGB32);
        panel.fill(background);
        const QRect close(216,0,24,24), menu(0,32,84,24), next(96,32,24,24);
        const QRect fold(128,32,24,24), picture(160,32,24,24);
        QPainter p(&panel);
        p.setPen(ink);
        p.drawLine(222,6,233,17);
        p.drawLine(222,17,233,6);
        QFont font("Arial");
        font.setPixelSize(16);
        p.setFont(font);
        p.drawText(5,50,"Edit");
        for (int i=0; i<5; ++i) p.drawLine(63+i,42+i,71-i,42+i);
        p.drawLine(103,37,110,44);
        p.drawLine(110,44,103,51);
        p.drawLine(134,36,140,42);
        p.drawLine(140,42,146,36);
        p.drawLine(134,51,140,45);
        p.drawLine(140,45,146,51);
        p.fillRect(164,36,16,16,QColor("#db7615"));
        p.fillRect(167,39,10,10,QColor("#ffcc36"));
        const QStringList labels{"X","V",">","<","0","O","C","+"};
        for (int i=0; i<labels.size(); ++i) {
            const QRect box(i*30,72,25,24);
            p.fillRect(box,QColor("#2383cd"));
            p.drawText(box,Qt::AlignCenter,labels[i]);
        }
        p.end();
        auto check = [&](QRect rect, QString text, const QString& expected, float confidence) {
            drop::filterToolSymbols(panel.copy(rect),rect,panel.size(),text,confidence);
            if (text!=expected)
                qFatal("Toolbar filter expected '%s', got '%s'",qPrintable(expected),qPrintable(text));
        };
        check(close,"×","",0.99f);
        check(close,"X","X",0.98f);
        check(next,">","",0.95f);
        check(fold,"×","",0.95f);
        check(picture,"L","",0.65f);
        check(picture,"L","L",0.99f);
        check(picture,"0","0",0.65f);
        check(picture,"道","道",0.65f);
        check(picture,"OK","OK",0.65f);
        check(menu,"Edit ▼","Edit",0.98f);
        check(menu,"Edit V","Edit V",0.98f);
        for (int i=0; i<labels.size(); ++i)
            check(QRect(i*30,72,25,24),labels[i],labels[i],0.65f);
        auto result = QStringLiteral("×");
        drop::filterToolSymbols(panel.copy(close),QRect(72,72,24,24),panel.size(),result,0.8f);
        if (result!="×") qFatal("Toolbar filter lost a multiplication sign");
    }
}

void checkCompactLabels()
{
    // Mimic a ruled cell, a keypad and a toolbar with counters on both
    // sides of a copy button. Geometry alone must not discard the counters.
    for (bool dark : {false,true}) {
        QImage panel(240,120,QImage::Format_RGB32);
        const QColor background = dark ? Qt::black : Qt::white;
        const QColor ink = dark ? Qt::white : Qt::black;
        panel.fill(background);
        const QRect cell(0,0,32,32), key(54,0,32,32);
        const QRect left(10,80,28,28), copy(50,80,28,28), right(90,80,28,28);
        QPainter p(&panel);
        p.setPen(ink);
        QFont font("Arial");
        font.setPixelSize(14);
        p.setFont(font);
        p.drawText(cell,Qt::AlignCenter,"C9");
        p.drawLine(0,2,31,2);
        p.drawLine(0,29,31,29);
        p.drawText(key,Qt::AlignCenter,"%");
        p.drawText(left,Qt::AlignCenter,"0");
        p.drawText(right,Qt::AlignCenter,"17");
        p.fillRect(55,85,13,14,ink);
        p.fillRect(57,87,11,12,background);
        p.fillRect(59,89,13,14,ink);
        p.fillRect(61,91,9,10,background);
        p.fillRect(13,49,16,16,ink);
        p.drawText(40,62,"Settings");
        p.end();
        if (!drop::shortLabel(panel,cell,{cell}) ||
            !drop::shortLabel(panel,key,{key,key.translated(48,0),key.translated(0,48)}))
            qFatal("Lost a table address or calculator key");
        QList<QRect> boxes{left,copy,right};
        QSet<QRect> ambiguous;
        drop::filterIcons(panel,boxes,&ambiguous);
        if (boxes!=QList<QRect>{left,right} || ambiguous!=QSet<QRect>{left,right})
            qFatal("Copy toolbar lost a counter or failed to identify the copy button");
        const int cut = drop::leadingIconEnd(panel.copy(4,41,120,32));
        if (cut<=24 || cut>=36 || drop::leadingIconEnd(panel.copy(cell))!=0)
            qFatal("Icon prefix cut did not respect the label boundary");
    }
}

QImage menu(bool labels, bool dark)
{
    QImage image(340,190,QImage::Format_RGB32);
    image.fill(dark ? QColor("#16242d") : Qt::white);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor ink = dark ? QColor("#dceaf3") : Qt::black;
    p.setPen(QPen(ink,2));
    p.drawEllipse(13,15,13,13);
    p.drawLine(24,26,31,33);
    p.drawRect(13,52,16,16);
    p.drawLine(14,89,28,103);
    p.drawLine(14,103,28,89);
    p.drawEllipse(13,123,16,16);
    p.drawLine(13,168,29,168);
    p.drawLine(21,160,21,176);
    if (labels) {
        QFont font(dark ? "Microsoft YaHei" : "Segoe UI");
        font.setPixelSize(18);
        p.setFont(font);
        const QStringList names = dark ? QStringList{"搜索文件","全选","关闭窗口","状态","添加文件夹"}
            : QStringList{"Search files","Select all","Close window","Status","Add folder"};
        for (int i=0; i<names.size(); ++i) p.drawText(54,30+i*36,names[i]);
    }
    return image;
}

QImage label(const QString& text)
{
    QImage image(text.size()*24+36,52,QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter p(&image);
    QFont font("Microsoft YaHei");
    font.setPixelSize(24);
    p.setFont(font);
    p.drawText(image.rect(),Qt::AlignCenter,text);
    return image;
}

QImage column(const QStringList& values, bool numbered)
{
    QImage image(260,36*values.size()+12,QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter p(&image);
    QFont font("Microsoft YaHei");
    font.setPixelSize(18);
    p.setFont(font);
    for (int i=0;i<values.size();++i) {
        if (numbered) p.drawText(12,30+36*i,QString::number(i+1));
        p.drawText(numbered ? 60 : 12,30+36*i,values[i]);
    }
    return image;
}

QList<Sample> languageSamples(const QDir& test, const QDir& screens)
{
    QList<Sample> list;
    auto check = [&](const QString& group, const QString& expected, const QImage& image) {
        list.append({group+"-"+QString::number(list.size()),image,expected});
    };
    for (auto family : QStringList{"Microsoft YaHei","Segoe UI","Consolas"}) {
        for (int size:{16,24}) {
            QFont font(family);
            font.setPixelSize(size);
            for (const auto& s : QStringList{"X + O = 10","X + 0 = 10","O","0","ORDER 100","A0B-O01","NO. 100","00100"}) {
                QImage image(QFontMetrics(font).horizontalAdvance(s)+36,size*2+12,QImage::Format_RGB32);
                image.fill(Qt::white);
                QPainter p(&image);
                p.setFont(font);
                p.drawText(image.rect(),Qt::AlignCenter,s);
                p.end();
                check(family+"-"+QString::number(size),s,image);
            }
        }
    }
    {
        const QImage s(screens.filePath("qml-home-ko.png"));
        check("ko","한국어 12345",QImage(test.filePath("ocr-ko.pgm")));
        check("ko","파일 선택 텍스트 메모 스크린샷",s.copy(28,100,516,88));
        check("ko","내 공유 2 외부 공유 다운로드 중 다운로드 완료",s.copy(32,205,501,59));
        check("ko","웹 링크",s.copy(577,110,294,40));
        check("ko","웹 버전 열기",s.copy(578,475,298,54));
    }
    {
        const QImage s(screens.filePath("qml-home-ru.png"));
        check("ru","Выбрать файлы Заметка Снимок экрана",s.copy(28,100,516,88));
        check("ru","Мои файлы 2 В сети Загрузка Скачано",s.copy(32,205,501,59));
        check("ru","Веб-ссылка",s.copy(577,110,294,40));
        check("ru","Открыть веб-клиент",s.copy(578,475,298,54));
        check("ru","Сканируйте код в той же сети для обмена файлами",s.copy(578,362,298,48));
    }
    return list;
}

QList<Sample> additionalSamples(const QDir& screens)
{
    const QImage ja(screens.filePath("qml-home-ja.png")), tw(screens.filePath("qml-home-zh_TW.png"));
    QList<Sample> list{
        {"ja-banner",ja.copy(28,100,516,88),"ファイル選択 メモ スクリーンショット"},
        {"ja-tabs",ja.copy(32,205,501,59),"この端末 2 他の端末 ダウンロード中 ダウンロード済み"},
        {"ja-heading",ja.copy(577,110,294,40),"ウェブリンク"},
        {"ja-button",ja.copy(578,475,298,54),"ウェブ版を開く"},
        {"tw-banner",tw.copy(28,100,516,88),"選擇檔案 文字便箋 螢幕截圖"},
        {"tw-tabs",tw.copy(32,205,501,59),"本機分享 2 外部分享 正在下載 已下載"},
        {"tw-heading",tw.copy(577,110,294,40),"網頁連結"},
        {"tw-button",tw.copy(578,475,298,54),"開啟網頁版"}
    };
    for (const auto& family : QStringList{"Courier New","Arial"}) {
        QFont font(family);
        font.setPixelSize(20);
        for (const auto& value : QStringList{"FOO-000","B00K-10","O0O0","100.00","10.0.0.1","DOC_001.pdf",
                                             "C:/Logs/O0.txt","https://demo.test/O0a"}) {
            QImage image(QFontMetrics(font).horizontalAdvance(value)+40,52,QImage::Format_RGB32);
            image.fill(Qt::white);
            QPainter p(&image);
            p.setFont(font);
            p.drawText(image.rect(),Qt::AlignCenter,value);
            p.end();
            list.append({family+"-"+QString::number(list.size()),image,value});
        }
    }
    return list;
}

// Reuse the very same rendered pixels when comparing hosts with different fonts.
QList<Sample> replay(const QDir& dir)
{
    QFile file(dir.filePath("results.json"));
    if (!file.open(QIODevice::ReadOnly)) qFatal("Cannot open replay manifest");
    QList<Sample> list;
    for (const auto& entry : QJsonDocument::fromJson(file.readAll()).object().value("cases").toArray()) {
        const auto row = entry.toObject();
        const auto name = row.value("name").toString();
        if (name.isEmpty() || name.contains('/') || name.contains('\\') || name.contains(':')) qFatal("Invalid sample name");
        list.append({name,QImage(dir.filePath(name+".png")),row.value("expected").toString()});
    }
    if (list.isEmpty()) qFatal("Empty replay manifest");
    return list;
}

QList<Sample> samples(const QDir& test, const QDir& screens)
{
    if (qEnvironmentVariableIsSet("RIWODROP_BENCH_UI")) {
        QList<Sample> ui;
        for (const auto& name : QStringList{"home-zh_CN","home-en","home-ru","home-ko","home-ja","home-zh_TW",
                                            "home-Light","home-Dusk","general","general-english","capture-settings","batch-menu"})
            ui.append({"qml-"+name,QImage(screens.filePath("qml-"+name+".png")),{}});
        return ui;
    }
    if (qEnvironmentVariableIsSet("RIWODROP_BENCH_EXTRA")) return additionalSamples(screens);
    if (qEnvironmentVariableIsSet("RIWODROP_BENCH_LANGUAGES")) return languageSamples(test,screens);
    if (qEnvironmentVariableIsSet("RIWODROP_BENCH_GUARDS")) {
        QList<Sample> checks{
            {"numbers",column({"1","2","3","4","5"},false),"1 2 3 4 5"},
            {"han-column",column({"中","文","日","月"},false),"中 文 日 月"},
            {"numbered",column({"New file","Save as","Print"},true),"1 New file 2 Save as 3 Print"}
        };
        for (auto text : QStringList{"2","0","A","口","X","Alt+F4","A + B = C","1.25 MB",
                                      "Files 2","下载 3 项","v2.0.1","ABC-123","123.45%"})
            checks.append({"guard-"+QString::number(checks.size()),label(text),text});
        return checks;
    }
    QList<Sample> list{
        {"menu-en",menu(true,false),"Search files Select all Close window Status Add folder"},
        {"menu-zh",menu(true,true),"搜索文件 全选 关闭窗口 状态 添加文件夹"},
        {"icons",menu(false,false),""},
        {"mixed",QImage(test.filePath("ocr-mixed.pgm")),"截图测试 Hello 12345"},
        {"ko",QImage(test.filePath("ocr-ko.pgm")),"한국어 12345"}
    };
    list.append({
        {"digit",label("7"),"7"},
        {"han",label("中"),"中"},
        {"formula",label("X + O = 10"),"X + O = 10"},
        {"shortcut",label("Ctrl+Shift+A"),"Ctrl+Shift+A"}
    });

    // Existing Riwo Drop UI test screenshots, captured at 100% scaling.
    if (!screens.path().isEmpty() && screens.path()!=".") {
        const QImage zh(screens.filePath("qml-home-zh_CN.png")), en(screens.filePath("qml-home-en.png"));
        const QImage settings(screens.filePath("qml-general.png"));
        const QImage green(screens.filePath("qml-general-english.png")), ru(screens.filePath("qml-home-ru.png"));
        if (zh.size()!=QSize(916,654) || en.size()!=zh.size() || settings.size()!=QSize(1180,800) ||
            green.size()!=zh.size() || ru.size()!=zh.size())
            qFatal("Expected 916x654 home and 1180x800 settings screenshots");
        list.append({
            {"ui-qr",zh.copy(645,210,164,164),""},
            {"ui-art",en.copy(318,100,226,88),""},
            {"ui-controls",zh.copy(782,14,120,44),""},
            {"ui-logo",en.copy(12,9,202,57),"Riwo Drop"},
            {"ui-banner-zh",zh.copy(28,100,516,88),"选择文件 文字便签 截图"},
            {"ui-banner-en",en.copy(28,100,516,88),"Choose files Text note Screenshot"},
            {"ui-heading",zh.copy(577,110,294,40),"网页链接"},
            {"ui-tabs",zh.copy(32,205,501,59),"本机分享 2 外部分享 正在下载 已下载"},
            {"ui-button",en.copy(578,475,298,54),"Open web client"},
            {"ui-switch",settings.copy(879,261,129,54),"已关闭"},
            {"ui-language",settings.copy(683,162,319,60),"简体中文"},
            {"ui-settings",settings.copy(158,82,707,60),"设置 常规 网络 风格 更新"},
            {"ui-choices",settings.copy(178,487,826,68),"直接退出 最小化到托盘"},
            {"extra-settings",green.copy(30,84,675,57),"Settings General Network Style Updates"},
            {"extra-language",green.copy(540,157,329,72),"English"},
            {"extra-switch",green.copy(764,260,106,56),"Off"},
            {"extra-choices",green.copy(48,504,821,66),"Quit Minimize to tray"},
            {"extra-shortcut",green.copy(584,358,283,59),"Ctrl+Shift+A Reset"},
            {"extra-banner",ru.copy(28,100,516,88),"Выбрать файлы Заметка Снимок экрана"},
            {"extra-tabs",ru.copy(32,205,501,59),"Мои файлы 2 В сети Загрузка Скачано"},
            {"extra-heading",ru.copy(577,110,294,40),"Веб-ссылка"},
            {"extra-ip",ru.copy(577,145,298,51),"127.0.0.2"},
            {"extra-button",ru.copy(578,475,298,54),"Открыть веб-клиент"},
            {"ui-home",zh,{}}
        });
    }
    return list;
}
} // namespace

int main(int argc,char** argv)
{
    QGuiApplication app(argc,argv);
    auto args = app.arguments();
    if (args.value(1)=="--check") {
        const auto strip = drop::detectText(menu(false,false));
        if (!strip || !strip->isEmpty()) qFatal("Expected icon strip to have no labels");
        if (!QFontMetrics(QFont("Microsoft YaHei")).inFont(QChar(u'中'))) return 77;
        checkIconFilter();
        checkToolSymbols();
        checkCompactLabels();
        auto read = [](QImage image) {
            return std::async(std::launch::async,[image] { return drop::recognizeText(image).simplified(); });
        };
        auto first = read(column({"New file","Save as","Print"},true));
        auto second = read(label("Alt+F4"));
        auto numbered = first.get();
        if (!numbered.contains("1 New file") || !numbered.contains("2 Save as") || !numbered.contains("3 Print") ||
            second.get().remove(' ')!="Alt+F4") qFatal("Concurrent OCR lost numbering or shortcut");
#ifdef RIWODROP_OCR_PADDLE
        if (drop::recognizeText(label("A + B = C"))!="A + B = C")
            qFatal("Shortcut cleanup changed spacing in a formula");
        if (drop::recognizeText(label("00100")).remove(' ')!="00100")
            qFatal("Disambiguation changed an all-numeric identifier");
#endif
        return 0;
    }
    if (args.size()<4 || args[3].toInt()<1)
        qFatal("Usage: ocr_benchmark <test dir> <output dir> <rounds> [UI screenshot dir]");
    const QDir dest(args[2]);
    if (!dest.mkpath(".")) return 1;
    const auto source = qEnvironmentVariable("RIWODROP_BENCH_REPLAY");
    if (source.isEmpty() && (!QFontMetrics(QFont("Microsoft YaHei")).inFont(QChar(u'中')) ||
        !QFontMetrics(QFont("Segoe UI")).inFont(QChar(u'A'))))
        qFatal("Missing fonts (offscreen builds need QT_QPA_FONTDIR)");
    const auto cases = source.isEmpty() ? samples(args[1],args.value(4)) : replay(source);
#ifdef RIWODROP_OCR_PADDLE
    const bool candidateOnly = true;
    const QString reader = "PP-OCRv5 multilingual";
#else
    const bool candidateOnly = qEnvironmentVariableIsSet("RIWODROP_BENCH_ONLY");
    const QString reader = "Tesseract";
#endif
    QElapsedTimer load;
    load.start();
    if (!drop::detectText(cases.first().image)) qFatal("Detection unavailable");
    const double firstMs = load.nsecsElapsed()/1e6;
    fprintf(stderr,"First detection including session initialization: %.2f ms\n",firstMs);
    load.restart();
    qputenv("RIWODROP_OCR_DETECTION","1");
    const auto warm = drop::recognizeText(cases.first().image);
    if (warm.isNull()) return 2;
    const double firstReadMs = load.nsecsElapsed()/1e6;
    QJsonArray results;
    for (const auto& item : cases) {
        if (item.image.isNull() || !item.image.save(dest.filePath(item.name+".png"))) return 1;
        QJsonObject entry{{"name",item.name}};
        if (!item.expected.isNull()) entry["expected"] = item.expected;
        for (int round=0; round<args[3].toInt(); ++round) {
            // Alternate order and include the entire production OCR path and retries.
            for (int pass=0; pass<(candidateOnly ? 1 : 2); ++pass) {
                const bool enabled = candidateOnly || (round+pass)%2;
                qputenv("RIWODROP_OCR_DETECTION",enabled ? "1" : "0");
                QElapsedTimer t;
                t.start();
                const auto text = drop::recognizeText(item.image);
                const double ms = t.nsecsElapsed()/1e6;
                if (text.isNull()) return 2;
                const QString mode = enabled ? "detected" : "baseline";
                auto times = entry[mode+"Ms"].toArray();
                times.append(ms);
                entry[mode+"Ms"] = times;
                if (round && entry[mode].toString()!=text) qFatal("Non-repeatable OCR output");
                entry[mode] = text;
            }
        }
#ifdef RIWODROP_OCR_PADDLE
        QSet<QRect> ambiguous;
        auto boxes = drop::detectText(item.image,&ambiguous);
#else
        auto boxes = drop::detectText(item.image);
#endif
        if (!boxes) qFatal("Detection unavailable");
        QJsonArray coords;
        for (auto r : *boxes) coords.append(QJsonArray{r.x(),r.y(),r.width(),r.height()});
        entry["boxes"] = coords;
        results.append(entry);
        fprintf(stderr,"%s OK\n",qPrintable(item.name));
    }
    QFile file(dest.filePath("results.json"));
    const auto json = QJsonDocument(QJsonObject{{"firstDetectionMs",firstMs},{"firstReadAfterDetectionMs",firstReadMs},
        {"reader",reader},{"cases",results}}).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(json)!=json.size()) return 3;
}
