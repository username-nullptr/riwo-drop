#include "textdetector.h"
#include "ocrmodel.h"
#include <QDebug>
#include <algorithm>
#include <array>
#include <vector>

namespace drop {
namespace {
// Measure visible strokes against a flat button background. Empty columns
// separate an icon from the label when both were put in one detection box.
struct Strokes {
    QImage gray;
    int background;
    explicit Strokes(const QImage& image, QRect box)
        : gray(image.copy(box).convertToFormat(QImage::Format_Grayscale8)),
          background(gray.isNull() ? 0 : gray.constScanLine(0)[0]) {}
    bool ink(int x,int y) const { return qAbs(gray.constScanLine(y)[x]-background)>55; }
    QRect bounds(int start, bool firstOnly=false) const
    {
        QRect result;
        for (int x=start;x<gray.width();++x) {
            bool empty = true;
            for (int y=0;y<gray.height();++y) {
                if (!ink(x,y)) continue;
                empty = false;
                result |= QRect(x,y,1,1);
            }
            if (empty && firstOnly && !result.isEmpty()) break;
        }
        return result;
    }
};

// Only suppress an isolated tool strip when different geometric shapes
// corroborate each other. A column of numbers can have the same spacing.
bool toolStrip(const QImage& image, const QList<QRect>& boxes)
{
    if (boxes.size()<3) return false;
    bool frame = false, cross = false;
    for (auto box : boxes) {
        if (qAbs(box.width()-box.height())>box.height()/3 ||
            qAbs(box.center().x()-boxes.first().center().x())>box.height()/3) return false;
        const Strokes s(image,box);
        const auto r = s.bounds(0);
        if (r.width()<8 || qAbs(r.width()-r.height())>r.height()/4) return false;
        const auto c = r.center();
        int horizontal = 0, vertical = 0, edges = 0;
        for (int x=r.left();x<=r.right();++x) {
            horizontal += s.ink(x,c.y());
            edges += s.ink(x,r.top())+s.ink(x,r.bottom());
        }
        for (int y=r.top();y<=r.bottom();++y) {
            vertical += s.ink(c.x(),y);
            edges += s.ink(r.left(),y)+s.ink(r.right(),y);
        }
        frame |= edges>1.7*(r.width()+r.height()) && !s.ink(c.x(),c.y());
        cross |= horizontal==r.width() && vertical==r.height() && edges<r.width();
    }
    return frame && cross;
}

// An isolated hamburger button on a screen can be read as the Han numeral
// three. Require three solid bars with *identical* endpoints and spacing.
bool menuIcon(const QImage& image, QRect box)
{
    if (box.width()>2*box.height() || box.height()>64) return false;
    const Strokes s(image,box);
    const auto r = s.bounds(0);
    if (r.width()<12 || r.height()<9 || r.width()<r.height()) return false;
    int bars = 0, start[3]{};
    bool solid = false;
    for (int y=r.top();y<=r.bottom();++y) {
        int count = 0;
        for (int x=r.left();x<=r.right();++x) count += s.ink(x,y);
        if (count && count!=r.width()) return false;
        if (count && !solid) {
            if (bars==3) return false;
            start[bars++] = y;
        }
        solid = count!=0;
    }
    return bars==3 && qAbs(start[0]+start[2]-2*start[1])<=1;
}

void trimLeadingIcon(const QImage& image, QRect& box, bool dense)
{
    if (box.width()<3*box.height() || box.height()>80) return;
    const Strokes s(image,box);
    const auto first = s.bounds(0,true);
    if (first.height()<10 || first.width()<0.7*first.height() || first.width()>1.2*first.height()) return;
    const auto rest = s.bounds(first.right()+1);
    const int gap = rest.left()-first.right();
    if (rest.width()<2*first.width() || gap<0.4*first.height()) return;
    if (rest.height()*1.15>first.height() && !(dense && gap>0.6*first.height())) return;
    // Require the bottom rule of a framed pictogram, not just a capital letter.
    int edge = 0;
    for (int x=first.left();x<=first.right();++x) edge += s.ink(x,first.bottom());
    if (edge>=first.width()*0.75) box.setLeft(box.left()+(first.right()+rest.left())/2);
}

// PP-OCR predicts the interior of text lines. Expand connected regions back
// to full glyphs. Desktop screenshots normally have horizontal text.
std::optional<QList<QRect>> regions(float* scores, int width, int height, const QImage& image,
                                   QSet<QRect>* ambiguous)
{
    const QSize original = image.size();
    const double sx = double(original.width())/width, sy = double(original.height())/height;
    QList<QRect> boxes;
    std::vector<int> pixels;
    constexpr float threshold = 0.30f;
    for (int i=0; i<width*height; ++i) {
        if (scores[i]<threshold) continue;
        pixels.clear();
        double sum = 0;
        auto visit = [&](int j) {
            if (scores[j]<threshold) return;
            sum += scores[j];
            scores[j] = 0;
            pixels.push_back(j);
        };
        visit(i);
        int left = width, top = height, right = 0, bottom = 0;
        for (size_t k=0; k<pixels.size(); ++k) {
            const int x = pixels[k]%width, y = pixels[k]/width;
            left = qMin(left,x);
            right = qMax(right,x);
            top = qMin(top,y);
            bottom = qMax(bottom,y);
            for (int row=qMax(0,y-1); row<=qMin(y+1,height-1); ++row)
                for (int col=qMax(0,x-1); col<=qMin(x+1,width-1); ++col)
                    visit(row*width+col);
        }
        if (right-left<2 || bottom-top<2 || sum<0.55*pixels.size()) continue;
        const int pad = qCeil(0.65*qMin(right-left+1,bottom-top+1));
        QRect box(QPoint(qFloor((left-pad)*sx),qFloor((top-pad)*sy)),
                  QPoint(qCeil((right+pad+1)*sx)-1,qCeil((bottom+pad+1)*sy)-1));
        boxes.append(box.intersected(QRect(QPoint(),original)));
        // Bound pairwise comparisons on highly textured images.
        if (boxes.size()>1024) return std::nullopt;
    }
    // PP-OCR can confidently label an isolated toolbar icon as a glyph.
    // Require a separate, wider label on the same row to avoid dropping
    // lone characters and small badges.
    QList<QRect> labels;
    for (const auto& box : boxes) {
        if (std::ranges::any_of(boxes,[&](QRect r) { return r!=box && r.contains(box); })) continue;
        const int h = box.height();
        const bool square = qAbs(box.width()-h)<=h/4;
        if (square && std::ranges::any_of(boxes,[&](const QRect& label) {
            if (label.width()<1.5*label.height() ||
                qAbs(box.center().y()-label.center().y())>h/2) return false;
            const int gap = qMax(label.left()-box.right(),box.left()-label.right());
            return gap>0 && (h>=label.height() || (gap>3*h && h>=label.height()*0.9));
        })) {
            // Detection padding can turn a narrow list number into a square.
            const auto strokes = Strokes(image,box).bounds(0);
            if (strokes.width()>=strokes.height()*0.8) {
                if (!ambiguous || !shortLabel(image,box,boxes)) continue;
                ambiguous->insert(box);
            }
        }
        labels.append(box);
    }
    return labels;
}
} // namespace

static std::optional<QList<QRect>> detectAt(const QImage& image, double scale, QSet<QRect>* ambiguous)
{
    try {
        static OcrModel model("ch_PP-OCRv5_det_mobile.onnx");
        auto align = [scale](int n) { return qMax(1,qRound(n*scale/32))*32; };
        const int width = align(image.width()), height = align(image.height()), area = width*height;
        auto bgr = image.scaled(width,height,Qt::IgnoreAspectRatio,Qt::SmoothTransformation)
                        .convertToFormat(QImage::Format_BGR888);
        if (bgr.isNull()) return std::nullopt;
        constexpr float mean[]{0.485f,0.456f,0.406f}, deviation[]{0.229f,0.224f,0.225f};
        std::vector<float> input(3*area);
        for (int y=0; y<height; ++y) {
            const auto row = bgr.constScanLine(y);
            for (int x=0; x<width; ++x)
                for (int c=0; c<3; ++c)
                    input[c*area+y*width+x] = (row[3*x+c]/255.f-mean[c])/deviation[c];
        }
        const auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator,OrtMemTypeDefault);
        const std::array<int64_t,4> dims{1,3,height,width};
        auto tensor = Ort::Value::CreateTensor<float>(memory,input.data(),input.size(),dims.data(),dims.size());
        auto result = model.run(tensor);
        const auto info = result.GetTensorTypeAndShapeInfo();
        if (info.GetElementType()!=ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT ||
            info.GetShape()!=std::vector<int64_t>{1,1,height,width}) return std::nullopt;
        return regions(result.GetTensorMutableData<float>(),width,height,image,ambiguous);
    } catch (const std::exception& e) {
        qWarning() << "PP-OCR detection failed:" << e.what();
        return std::nullopt;
    }
}

std::optional<QList<QRect>> detectText(const QImage& image, QSet<QRect>* ambiguous)
{
    if (ambiguous) ambiguous->clear();
    if (image.isNull()) return std::nullopt;
    const auto limit = 1280./qMax(image.width(),image.height());
    auto boxes = detectAt(image,qMin(2.,limit),ambiguous);
    if (boxes && toolStrip(image,*boxes)) return QList<QRect>{};
    const bool dense = boxes && boxes->size()>=8;
    if (dense) boxes->removeIf([&](QRect r) { return menuIcon(image,r); });
    if (boxes) for (auto& box : *boxes) trimLeadingIcon(image,box,dense);
    if (dense) filterIcons(image,*boxes,ambiguous);
    if (!boxes || boxes->isEmpty() || image.height()>=100 ||
        image.width()<2.5*image.height() || limit<=1.25) return boxes;
    // A badge next to a label can disappear at a larger scale. Use a
    // second view only for ambiguous toolbar layouts, not ordinary lines.
    auto compact = [](QRect r) { return r.width()<=1.25*r.height() && r.height()<=28; };
    if (boxes->size()<3 && !std::ranges::any_of(*boxes,compact)) return boxes;
    const auto other = detectAt(image,1.25,ambiguous);
    if (!other) return boxes;
    auto nearLabel = [&](QRect r) {
        return std::ranges::any_of(*boxes,[&](QRect label) {
            const int gap = r.center().x()-label.right();
            return label.width()>2*label.height() && gap>0 && gap<label.height()+r.width()/2 &&
                   qAbs(label.center().y()-r.center().y())<label.height()/2;
        });
    };
    QList<QRect> combined;
    for (const auto& box : *boxes) {
        if (!compact(box) || nearLabel(box) ||
            std::ranges::any_of(*other,[&](QRect r) { return r.contains(box.center()); }))
            combined.append(box);
    }
    for (auto box : *other) {
        if (!compact(box) || !nearLabel(box)) continue;
        // Padded regions may overlap by a few pixels. Keep the badge
        // without copying the end of the preceding word into it.
        for (auto r : combined)
            if (r.intersects(box) && r.right()<box.center().x()) box.setLeft(r.right()+1);
        if (std::ranges::none_of(combined,[&](QRect r) { return r.intersects(box); })) combined.append(box);
    }
    return combined;
}
} // namespace drop
