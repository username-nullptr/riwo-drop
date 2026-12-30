#include "ocr.h"
#ifdef RIWODROP_OCR_DETECTION
#include "textdetector.h"
#endif
#include "ui/languages.h"
#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QPainter>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <algorithm>
#include <array>
#include <optional>

namespace drop {
#ifdef RIWODROP_OCR_DETECTION
std::optional<QByteArray> cachedOcr(const QImage& page, const QString& models);
#endif
namespace {
// Backgrounds in screenshots are often dark or low-contrast. Ignore isolated
// highlights (e.g. a caret) when finding the range, and keep antialiased edges.
QImage normalize(const QImage& image)
{
    auto gray = image.convertToFormat(QImage::Format_Grayscale8);
    gray.setDevicePixelRatio(1);
    std::array<int,256> histogram{};
    for (int y=0; y<gray.height(); ++y) {
        const auto row = gray.constScanLine(y);
        for (int x=0; x<gray.width(); ++x) ++histogram[row[x]];
    }
    const int count = gray.width()*gray.height();
    const auto quantile = [&](int rank) {
        for (int i=0; i<255; ++i)
            if ((rank-=histogram[i])<0) return i;
        return 255;
    };
    const int lo = quantile(count/1000), hi = quantile(count-1-count/1000);
    if (hi-lo<10) return gray;
    const bool dark = quantile(count/2)<(lo+hi)/2;
    std::array<uchar,256> levels{};
    for (int i=0; i<256; ++i)
        levels[i] = qBound(0,255*(dark ? hi-i : i-lo)/(hi-lo),255);
    for (int y=0; y<gray.height(); ++y) {
        auto row = gray.scanLine(y);
        for (int x=0; x<gray.width(); ++x) row[x] = levels[row[x]];
    }
    return gray;
}

#ifdef RIWODROP_OCR_DETECTION
QImage textOnly(const QImage& image, const QImage& gray, const QList<QRect>& boxes)
{
    QImage masked(gray.size(),QImage::Format_Grayscale8);
    if (masked.isNull()) return gray;
    masked.fill(255);
    for (const auto& box : boxes) {
        // A highlighted button can still have a dark background after
        // page normalization. Avoid copying that block onto white paper.
        const auto top = gray.constScanLine(box.top()), bottom = gray.constScanLine(box.bottom());
        const int background = (top[box.left()]+top[box.right()]+bottom[box.left()]+bottom[box.right()])/4;
        QImage local;
        if (background<180 || (box.width()<=box.height() && background<225))
            local = normalize(image.copy(box));
        for (int y=0; y<box.height(); ++y) {
            const auto row = local.isNull() ? gray.constScanLine(box.top()+y)+box.left() : local.constScanLine(y);
            std::copy_n(row,box.width(),masked.scanLine(box.top()+y)+box.left());
        }
    }
    return masked;
}
#endif

struct Line {
    QString text;
    int top, height;
    double total = 0;
    int characters = 0;
    double weakestHan = 100;
    double confidence() const { return total/qMax(1,characters); }
    bool largeUncertainHan() const { return height>=32 && weakestHan<90; }
};

#ifdef RIWODROP_OCR_DETECTION
// Only narrow the retry language set after reading the actual screenshot.
// Do not infer the script from the language of the UI.
QString retryModels(QStringView contents, const QString& all, const QString& preferred)
{
    int kana = 0, hangul = 0, cyrillic = 0, han = 0;
    for (QChar c : contents) {
        kana += c.script()==QChar::Script_Hiragana || c.script()==QChar::Script_Katakana;
        hangul += c.script()==QChar::Script_Hangul;
        cyrillic += c.script()==QChar::Script_Cyrillic;
        han += c.script()==QChar::Script_Han;
    }
    if (cyrillic>=4 && !kana && !hangul && !han) return "rus+eng";
    if (kana>=3 && !hangul && !cyrillic) return "jpn+eng";
    if (hangul>=3 && !kana && !cyrillic) return "kor+eng";
    return preferred.isEmpty() ? all : preferred;
}
#endif

// The multilingual engine can alternate between simplified and traditional
// Chinese within a single UI. Use common script-specific characters as hints
// for the retry only. Never transliterate the recognized text.
QString chineseScript(QStringView text,int minimum = 2)
{
    constexpr auto simplified = u"这为个们来时说对过还没开关发经应长见问从学现实动进机间无电体书页网连设区选项载传输数识图双击写编辑态测试显换语标记码";
    constexpr auto traditional = u"這為個們來時說對過還沒開關發經應長見問從學現實動進機間無電體書頁網連設區選項載傳輸數識圖雙擊寫編輯態測試顯換語標記碼";
    for (auto ch : text) {
        if (ch.script()==QChar::Script_Hiragana || ch.script()==QChar::Script_Katakana ||
            ch.script()==QChar::Script_Hangul) return {};
    }
    // Repeated labels should not outweigh distinct evidence from other lines.
    int score = 0;
    for (auto ch : QStringView(simplified)) if (text.contains(ch)) ++score;
    for (auto ch : QStringView(traditional)) if (text.contains(ch)) --score;
    if (score>=minimum) return "chi_sim";
    if (score<=-minimum) return "chi_tra";
    return {};
}

bool preferRetry(const Line& first, const Line& retry, const QString& preferred)
{
    if (retry.characters*2<first.characters) return false;
    if (retry.confidence()>first.confidence()) return true;
    if (preferred.isEmpty() || retry.confidence()<75 || chineseScript(retry.text,1)!=preferred) return false;
    const auto script = chineseScript(first.text,1);
    if (script.isEmpty()) return false;
    if (script!=preferred) return true;
    // At very small sizes prefer an equally complete, higher resolution
    // reading when confidence scores are within one percentage point.
    return first.height<16 && retry.characters==first.characters && first.confidence()-retry.confidence()<1;
}

void mergeLines(QList<Line>& lines, const QList<Line>& retry, const QString& preferred)
{
    if (lines.isEmpty()) {
        lines = retry;
        return;
    }
    for (const auto& other : retry) {
        auto match = std::ranges::find_if(lines,[&](const Line& line) {
            return qAbs((line.top*2+line.height)-(other.top*2+other.height)) < qMin(line.height,other.height);
        });
        if (match==lines.end()) {
            if (other.confidence()>=75) lines.append(other);
        } else if (preferRetry(*match,other,preferred)) *match = other;
    }
    std::stable_sort(lines.begin(),lines.end(),[](const Line& a,const Line& b) { return a.top<b.top; });
}

std::optional<QByteArray> runOcr(const QImage& page, const QString& models)
{
#ifdef RIWODROP_OCR_DETECTION
    if (qgetenv("RIWODROP_OCR_DETECTION")!="0")
        if (auto output = cachedOcr(page,models)) return output;
#endif
    QStringList args{"stdin","stdout","-l",models,"--psm","6","-c","tessedit_create_tsv=1",
                     "-c","textord_noise_rejrows=0","-c","textord_noise_rejwords=0"};
    QProcess process;
#ifdef RIWODROP_BUNDLE_OCR
    const QDir dir(QCoreApplication::applicationDirPath()+"/ocr");
#ifdef Q_OS_WIN
    const auto path = dir.filePath("tesseract.exe");
#else
    const auto path = dir.filePath("tesseract");
#endif
    // Relative data paths also work with non-ASCII Windows install directories.
    process.setWorkingDirectory(dir.absolutePath());
    args << "--tessdata-dir" << "tessdata";
#else
    const auto path = QStandardPaths::findExecutable("tesseract");
    if (path.isEmpty()) return std::nullopt;
#endif
    QBuffer pixels;
    if (!pixels.open(QIODevice::WriteOnly) || !page.save(&pixels,"PGM")) return std::nullopt;
    process.start(path,args);
    if (!process.waitForStarted(5000) || process.write(pixels.data())!=pixels.size()) return std::nullopt;
    process.closeWriteChannel();
    if (!process.waitForFinished(30000)) {
        process.kill();
        process.waitForFinished();
        return std::nullopt;
    }
    if (process.exitStatus()!=QProcess::NormalExit || process.exitCode()) return std::nullopt;
    return process.readAllStandardOutput();
}

bool readLines(const QImage& image, const QString& models, qreal scale, QList<Line>& lines)
{
    // Keep the native layout on the first pass. Pad tight crops on retries.
    const int margin = scale==1 ? 0 : 12;
    QImage page = image;
    if (scale!=1) {
        page = QImage(image.size()*scale+QSize(2*margin,2*margin),QImage::Format_Grayscale8);
        if (page.isNull()) return false;
        page.fill(255);
        QPainter painter(&page);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(QRect(QPoint(margin,margin),image.size()*scale),image);
    }
    const auto output = runOcr(page,models);
    if (!output) return false;
    for (const auto& row : output->split('\n')) {
        const auto fields = row.split('\t');
        if (fields.size()!=12) continue;
        if (fields[0]=="4") { // Tesseract TSV line, in original screenshot coordinates.
            lines.append(Line{{},qRound((fields[7].toInt()-margin)/scale),qRound(fields[9].toInt()/scale)});
        } else if (fields[0]=="5" && !lines.isEmpty()) {
            const auto word = QString::fromUtf8(fields[11]).trimmed();
            auto& line = lines.last();
            if (!line.text.isEmpty()) line.text += ' ';
            line.text += word;
            const double confidence = fields[10].toDouble();
            if (std::ranges::any_of(word,[](QChar ch) { return ch.script()==QChar::Script_Han; }))
                line.weakestHan = qMin(line.weakestHan,confidence);
            line.total += confidence*word.size();
            line.characters += word.size();
        }
    }
    lines.removeIf([](const Line& line) { return !line.characters; });
    return true;
}

// High-confidence Latin words can mask ambiguous Chinese glyphs on the same
// line. Re-read large type at a smaller size with both scripts still enabled.
void refineLargeText(const QImage& gray, const QString& models, QList<Line>& lines)
{
    QList<Line> smaller;
    if (!readLines(gray,models,0.8,smaller) || smaller.size()!=lines.size()) return;
    static const QRegularExpression hanOrSpace(QStringLiteral("[\\p{Han}\\s]"));
    QList<Line> confirmation;
    auto compact = [](QString text) { return text.remove(QChar(' ')); };
    for (qsizetype i=0;i<lines.size();++i) {
        auto& first = lines[i];
        const auto& other = smaller.at(i);
        if (!first.largeUncertainHan() || other.weakestHan<90 ||
            other.characters!=first.characters || other.confidence()<=first.confidence() ||
            qAbs(first.top-other.top)>first.height/3) continue;
        if (compact(first.text)==compact(other.text) ||
            QString(first.text).remove(hanOrSpace)!=QString(other.text).remove(hanOrSpace)) continue;
        // A single resample can also introduce the opposite error. Require
        // agreement at a second scale before changing the original script.
        if (confirmation.isEmpty() &&
            (!readLines(gray,models,0.65,confirmation) || confirmation.size()!=lines.size())) return;
        const auto& confirmed = confirmation.at(i);
        if (confirmed.weakestHan>=90 && compact(other.text)==compact(confirmed.text))
            first = other;
    }
}
} // namespace

QString recognizeText(const QImage& image)
{
    if (image.isNull()) return {};
    QStringList models;
#ifdef RIWODROP_BUNDLE_OCR
    models << "LatinLight" << "spa";
#endif
    for (const auto& language : languages)
        if (!models.contains(language.model)) models.append(language.model);
    const auto scripts = models.join('+');
    auto gray = normalize(image);
    bool dense = false;
#ifdef RIWODROP_OCR_DETECTION
    const bool optimized = qgetenv("RIWODROP_OCR_DETECTION")!="0";
    if (optimized) {
        if (const auto boxes = detectText(image)) {
            if (boxes->isEmpty()) return QStringLiteral("");
            gray = textOnly(image,gray,*boxes);
            // For dense small text start at the usual retry scale. Avoid a full
            // pass at native size when at least half the boxes are 24 px or smaller.
            dense = gray.sizeInBytes()<=2*1024*1024 && boxes->size()>=8 &&
                    std::ranges::count_if(*boxes,[](QRect r) { return r.height()<=24; })*2>=boxes->size();
        }
    }
#endif
    QList<Line> lines;
    if (!readLines(gray,scripts,dense ? 1.9 : 1.,lines)) return {};
    if (dense && lines.isEmpty() && !readLines(gray,scripts,1,lines)) return {};
    // Bound the pixel cost of any additional passes.
    if (!dense && gray.sizeInBytes()<=2*1024*1024 && (lines.isEmpty() ||
        std::ranges::any_of(lines,[](const Line& l) { return l.height<22 || l.confidence()<80; }))) {
        QStringList contents;
        for (const auto& line : lines) contents.append(line.text);
        const auto text = contents.join('\n');
        const auto preferred = chineseScript(text);
        QList<Line> enlarged;
        auto retry = preferred.isEmpty() ? scripts : preferred;
#ifdef RIWODROP_OCR_DETECTION
        if (optimized) retry = retryModels(text,scripts,preferred);
#endif
        if (readLines(gray,retry,1.9,enlarged))
            mergeLines(lines,enlarged,preferred);
    } else if (!dense && gray.sizeInBytes()<=2*1024*1024 &&
               std::ranges::any_of(lines,&Line::largeUncertainHan)) {
        refineLargeText(gray,scripts,lines);
    }
    QStringList output;
    for (const auto& line : lines) output.append(line.text);
    if (output.isEmpty()) return QStringLiteral("");
    static const QRegularExpression gap(QStringLiteral(
        "(?<=[\\p{Han}\\p{Hiragana}\\p{Katakana}ー，。！？、：；]) +(?=[\\p{Han}\\p{Hiragana}\\p{Katakana}ー，。！？、：；:;,.!?])"));
    return output.join('\n').replace(gap,QString{}).trimmed();
}
} // namespace drop
