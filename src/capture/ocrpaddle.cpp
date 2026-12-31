#include "ocr.h"
#include "ocrmodel.h"
#include "textdetector.h"
#include <QDebug>
#include <QRegularExpression>
#include <algorithm>
#include <array>
#include <stdexcept>
#include <vector>

namespace drop {
namespace {
struct Reading {
    QString text;
    float confidence = 0;
    float firstConfidence = 0;
    bool partial = false;
    bool has(QChar::Script script) const
    {
        return std::ranges::any_of(text,[script](QChar c) { return c.script()==script; });
    }
};

class Reader {
    OcrModel model;
    const QStringList alphabet;

public:
    explicit Reader(const QString& name)
        : model(name+"_PP-OCRv5_rec_mobile.onnx"), alphabet(model.alphabet()) {}

    Reading read(const QImage& image, int minWidth = 320)
    {
        if (image.isNull()) return {};
        constexpr int height = 48;
        const int content = qBound(1,qRound(double(image.width())*height/image.height()),1536);
        const int width = qMax(minWidth,(content+31)/32*32), area = width*height;
        auto bgr = image.scaled(content,height,Qt::IgnoreAspectRatio,Qt::SmoothTransformation)
                        .convertToFormat(QImage::Format_BGR888);
        if (bgr.isNull()) throw std::runtime_error("Cannot resize OCR crop");
        std::vector<float> input(area*3);
        for (int y=0; y<height; ++y) {
            const auto row = bgr.constScanLine(y);
            for (int x=0;x<content;++x)
                for (int c=0;c<3;++c)
                    input[c*area+y*width+x] = row[3*x+c]/127.5f-1.f;
        }
        const auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator,OrtMemTypeDefault);
        const std::array<int64_t,4> dims{1,3,height,width};
        auto tensor = Ort::Value::CreateTensor<float>(memory,input.data(),input.size(),dims.data(),dims.size());
        const auto result = model.run(tensor);
        const auto info = result.GetTensorTypeAndShapeInfo();
        const auto shape = info.GetShape();
        if (info.GetElementType()!=ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || shape.size()!=3 ||
            shape[0]!=1 || shape[1]<=0 || shape[2]!=alphabet.size())
            throw std::runtime_error("Unexpected PP-OCR output");
        const auto data = result.GetTensorData<float>();
        // Greedy CTC. Count non-space characters only. A confident partial
        // transcript can still omit a whole script at either end of a line.
        Reading line;
        int previous = 0, count = 0;
        int first = -1, last = -1;
        for (int i=0; i<shape[1]; ++i) {
            const auto p = data+i*shape[2];
            const int id = int(std::max_element(p,p+shape[2])-p);
            if (id && id!=previous) {
                line.text += alphabet[id];
                if (alphabet[id]!=" ") {
                    if (first<0) {
                        first = i;
                        line.firstConfidence = p[id];
                    }
                    last = i;
                    line.confidence += p[id];
                    ++count;
                }
            }
            previous = id;
        }
        line.text = line.text.trimmed();
        line.confidence /= qMax(1,count);
        const double span = double(content)*shape[1]/width;
        line.partial = content>=height*2 && (first>span*0.27 || last+1<span*0.73);
        return line;
    }
};

Reader& generalReader()
{
    static Reader general("ch");
    return general;
}

Reader& latinReader()
{
    static Reader latin("latin");
    return latin;
}

Reader& slavicReader()
{
    static Reader slavic("eslav");
    return slavic;
}

Reading readKorean(const QImage& image)
{
    static Reader korean("korean");
    const int margin = qMin(image.width(),image.height())/8;
    return korean.read(image.copy(image.rect().adjusted(margin,margin,-margin,-margin)));
}

Reading recognizeLine(const QImage& image, bool seenCyrillic)
{
    auto best = generalReader().read(image);
    const bool ideographs = best.has(QChar::Script_Han) || best.has(QChar::Script_Katakana) ||
                            best.has(QChar::Script_Hiragana);
    const bool incomplete = best.partial || best.confidence<0.8f;
    if (incomplete) {
        auto ko = readKorean(image);
        if (ko.has(QChar::Script_Hangul) && ko.confidence>=0.8f &&
            (ko.confidence>best.confidence || (best.partial && ko.text.size()>best.text.size())))
            return ko;
    }
    if (ideographs && best.confidence>=0.75f) return best;
    // A small quantization change can turn Cyrillic into high-confidence
    // Latin lookalikes. Use prior evidence only within this screenshot.
    const bool recheck = seenCyrillic && best.has(QChar::Script_Latin) && best.text.size()>=3;
    if (recheck || best.confidence<0.96f || best.partial || best.has(QChar::Script_Cyrillic)) {
        auto ru = slavicReader().read(image);
        if (recheck && ru.confidence>=0.90f && !ru.partial && ru.text.size()*4>=best.text.size()*3 &&
            std::ranges::count_if(ru.text,[](QChar c) { return c.script()==QChar::Script_Cyrillic; })>=3) return ru;
        if (ru.has(QChar::Script_Cyrillic) && ru.text.size()>=2 && ru.confidence>=0.85f &&
            (ru.confidence>best.confidence || (best.partial && ru.text.size()>best.text.size())))
            return ru;
    }
    // Ask the Latin model about accents, uncertain words and ambiguous glyphs.
    // Compare complete readings, never rewrite O or 0 by position in a string.
    if (best.confidence<0.96f || best.partial || best.has(QChar::Script_Latin) || best.text.contains('0')) {
        const int margin = best.text.size()>=2 && best.text.size()<=4 && best.has(QChar::Script_Latin)
            ? qMin(image.width(),image.height())/5 : 0;
        auto alt = latinReader().read(margin ? image.copy(image.rect().adjusted(margin,margin,-margin,-margin)) : image);
        if (!alt.partial && alt.text.size()*4>=best.text.size()*3 &&
            (alt.confidence>best.confidence || (alt.text=="O" && best.text=="0" && alt.confidence>0.75f)))
            return alt;
    }
    return best;
}

// The first pass already identified the script. A confirmation needs
// only one reader, even if the first pass tried several languages.
Reading confirmLabel(const QImage& image, const Reading& word, const QString& tail)
{
    if (word.has(QChar::Script_Hangul)) return readKorean(image);
    QChar::Script script = QChar::Script_Common;
    for (QChar c : tail) {
        if (!c.isLetter()) continue;
        if (script!=QChar::Script_Common && script!=c.script()) return generalReader().read(image);
        script = c.script();
    }
    if (script==QChar::Script_Cyrillic) return slavicReader().read(image);
    // The Latin reader can confirm short labels with less right padding.
    // Keep the usual context for mixed scripts and ambiguous punctuation.
    if (script==QChar::Script_Latin && !word.has(QChar::Script_Cyrillic))
        return latinReader().read(image,160);
    return generalReader().read(image);
}

void recheckPrefix(const QImage& crop, Reading& word)
{
    if (word.text.size()<3 || word.firstConfidence>=0.90f ||
        word.firstConfidence>=word.confidence-0.05f) return;
    const int offset = leadingIconEnd(crop);
    if (!offset) return;
    const auto tail = word.text.mid(1).trimmed();
    if (tail.size()<2 || std::ranges::none_of(tail,[](QChar c) { return c.isLetterOrNumber(); })) return;
    const auto suffix = crop.copy(offset,0,crop.width()-offset,crop.height());
    auto label = confirmLabel(suffix,word,tail);
    if (label.confidence<0.92f || label.confidence<=word.confidence || label.text.size()<2) return;
    // Keep the original if the proposed crop would change the rest of the
    // label. The icon may have been decoded as one or two characters.
    if (label.text.compare(tail,Qt::CaseInsensitive)==0 ||
        (word.firstConfidence<0.5f && !word.text[1].isSpace() &&
         label.text.compare(tail.mid(1).trimmed(),Qt::CaseInsensitive)==0))
        word = std::move(label);
}

// The reader can insert a space after '+' in a small shortcut label.
// Match a whole detection box so formulas and gaps between controls survive.
void compactShortcut(QString& text)
{
    if (!text.contains('+') || !text.contains(' ')) return;
    static const QRegularExpression shortcut(QStringLiteral(
        R"(^(?:(?:Ctrl|Alt|Shift|Meta) *\+ *)+(?:[A-Z0-9]|F(?:[1-9]|1[0-2]))$)"),
        QRegularExpression::CaseInsensitiveOption);
    if (shortcut.match(text).hasMatch()) text.remove(' ');
}

// In a monospaced font a zero can have a slash or dot. Only disambiguate
// when both shapes occur together and the visible glyphs align one-to-one
// with the transcript. Never infer a character from the format of an ID.
void compareZeros(const QImage& image, QString& text)
{
    if (text.count('0')<2 || text.size()>64 || image.height()>120 ||
        !std::ranges::any_of(text,[](QChar c) { return c.isUpper(); })) return;
    const auto gray = image.convertToFormat(QImage::Format_Grayscale8);
    if (gray.isNull()) return;
    const int background = gray.constScanLine(0)[0];
    auto ink = [&](int x,int y) { return qAbs(gray.constScanLine(y)[x]-background)>95; };
    QList<QRect> glyphs;
    for (int x=0; x<gray.width(); ++x) {
        int top = gray.height(), bottom = -1;
        for (int y=0; y<gray.height(); ++y) {
            if (!ink(x,y)) continue;
            top = qMin(top,y);
            bottom = y;
        }
        if (bottom<0) continue;
        const QRect column(x,top,1,bottom-top+1);
        if (glyphs.isEmpty() || glyphs.last().right()+1<x) glyphs.append(column);
        else glyphs.last() |= column;
    }
    if (glyphs.size()!=text.size()-text.count(' ')) return;
    QList<int> open;
    QRect reference;
    for (int i=0,j=0; i<text.size(); ++i) {
        if (text[i]==' ') continue;
        const auto r = glyphs[j++];
        if (text[i]!='0') continue;
        if (r.width()<6 || r.height()<9 || r.width()>r.height() ||
            (!reference.isEmpty() && (qAbs(r.width()-reference.width())>2 ||
             qAbs(r.top()-reference.top())>1 || qAbs(r.bottom()-reference.bottom())>1))) return;
        reference = r;
        int center = 0;
        for (int x=r.left()+r.width()/3; x<=r.right()-r.width()/3; ++x)
            for (int y=r.top()+r.height()/3; y<=r.bottom()-r.height()/3; ++y)
                center += ink(x,y);
        if (!center) open.append(i);
        else if (center<3) return;
    }
    if (open.size()<text.count('0'))
        for (int i : open) text[i] = 'O';
}
} // namespace

QString recognizeText(const QImage& image)
{
    QSet<QRect> ambiguous;
    auto boxes = detectText(image,&ambiguous);
    if (!boxes) return {};
    std::ranges::sort(*boxes,{},[](const QRect& r) { return r.center().y(); });
    QStringList lines;
    bool seenCyrillic = false;
    try {
        auto start = boxes->begin();
        while (start!=boxes->end()) {
            const int bottom = start->center().y()+start->height()/2;
            auto end = std::find_if(start,boxes->end(),[&](const QRect& r) { return r.center().y()>bottom; });
            std::sort(start,end,[](QRect a,QRect b) { return a.left()<b.left(); });
            QStringList words;
            for (auto it=start; it!=end; ++it) {
                auto box = *it;
                // Split horizontal padding shared by adjacent words. Otherwise
                // the last letter of one word can appear again in the next.
                // A tentative icon must not shrink a previously valid crop.
                const bool tentative = ambiguous.contains(box);
                if (it!=start && (it-1)->right()>=box.left() && (tentative || !ambiguous.contains(*(it-1))))
                    box.setLeft((box.left()+(it-1)->right())/2+1);
                if (it+1!=end && (it+1)->left()<=box.right() && (tentative || !ambiguous.contains(*(it+1))))
                    box.setRight((box.right()+(it+1)->left())/2);
                if (box.isEmpty()) continue;
                const auto crop = image.copy(box);
                if (crop.isNull()) return {};
                auto word = recognizeLine(crop,seenCyrillic);
                // For ambiguous controls a lone symbol has no supporting
                // context. Keep the lower bar for counters and line numbers.
                if (tentative) {
                    const bool single = word.text.size()==1 && !word.text.front().isDigit();
                    if (word.confidence<(single ? 0.98f : 0.90f)) word = {};
                }
                if (boxes->size()>=8) {
                    filterToolSymbols(crop,box,image.size(),word.text,word.confidence);
                    recheckPrefix(crop,word);
                }
                if (word.confidence>=0.90f && word.has(QChar::Script_Cyrillic)) seenCyrillic = true;
                compareZeros(crop,word.text);
                compactShortcut(word.text);
                if (word.confidence>=0.5f && !word.text.isEmpty()) words.append(word.text);
            }
            if (!words.isEmpty()) lines.append(words.join(' '));
            start = end;
        }
    } catch (const std::exception& e) {
        qWarning() << "PP-OCR recognition failed:" << e.what();
        return {};
    }
    return lines.isEmpty() ? QStringLiteral("") : lines.join('\n');
}
} // namespace drop
