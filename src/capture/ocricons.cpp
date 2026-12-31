#include "textdetector.h"
#include "ui/art.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace drop {
namespace {
// A contrast mask removes the theme color. Project separated runs of ink
// onto the horizontal axis, including punctuation and a button's leading icon.
struct Mask {
    QImage pixels;
    QList<QRect> parts;
    bool ruled = false;
    int threshold = 20;

    explicit Mask(QImage gray, bool ignoreRules = false)
        : pixels(gray.convertToFormat(QImage::Format_Grayscale8))
    {
        if (pixels.isNull()) return;
        pixels.setDevicePixelRatio(1);
        std::array<int,256> counts{};
        for (int y=0; y<pixels.height(); ++y) {
            auto row = pixels.constScanLine(y);
            for (int x=0; x<pixels.width(); ++x) ++counts[row[x]];
        }
        const int bg = int(std::max_element(counts.begin(),counts.end())-counts.begin());
        int peak = 0;
        for (int y=0; y<pixels.height(); ++y) {
            auto row = pixels.scanLine(y);
            for (int x=0; x<pixels.width(); ++x) {
                const int d = qAbs(row[x]-bg);
                row[x] = uchar(d);
                peak = qMax(d,peak);
            }
        }
        threshold = qMax(20,peak/4);
        // Cell borders run through the padding on both sides of the glyph.
        // Don't let them determine the width of a list number or cell address.
        if (ignoreRules) {
            for (int y=0; y<pixels.height(); ++y) {
                if (y>=pixels.height()/4 && y<pixels.height()*3/4) continue;
                auto row = pixels.scanLine(y);
                if (std::count_if(row,row+pixels.width(),[&](uchar v) { return v>=threshold; })
                    <pixels.width()*0.9) continue;
                std::fill_n(row,pixels.width(),0);
                ruled = true;
            }
        }
        for (int x=0; x<pixels.width(); ++x) {
            int top = pixels.height(), bottom = -1;
            for (int y=0; y<pixels.height(); ++y) {
                if (pixels.constScanLine(y)[x]<threshold) continue;
                top = qMin(top,y);
                bottom = y;
            }
            if (bottom<0) continue;
            const QRect col(x,top,1,bottom-top+1);
            if (parts.isEmpty() || x>parts.last().right()+1) parts.append(col);
            else parts.last() |= col;
        }
    }

    QRect bounds() const
    {
        QRect result;
        for (const auto& part : parts) result |= part;
        return result;
    }

    bool ink(int x, int y) const { return pixels.constScanLine(y)[x]>=threshold; }
};

// Compare normalized stroke intensity rather than recognized characters.
// Never use QPixmap or load files from the UI thread.
constexpr int side = 16;
using Pattern = std::array<float,side*side>;

Pattern pattern(const Mask& mask, QRect bounds)
{
    Pattern result{};
    auto patch = mask.pixels.copy(bounds).scaled(side,side,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
    if (patch.isNull()) return result;
    float norm = 0;
    for (int y=0;y<side;++y)
        for (int x=0;x<side;++x) {
            const float v = patch.constScanLine(y)[x];
            result[y*side+x] = v;
            norm += v*v;
        }
    if (norm>0) {
        const float length = std::sqrt(norm);
        for (auto& value : result) value /= length;
    }
    return result;
}

bool matches(const Mask& mask, QRect r, bool leading)
{
    using enum Glyph;
    if (r.height()<5 || r.width()<0.65*r.height() || r.width()>1.9*r.height()) return false;
    static const auto icons = [] {
        QList<std::pair<Glyph,Pattern>> list;
        for (Glyph glyph : {Clock,Rotate,Network,Ethernet,People,Note,File,Copy,SelectArea,Menu,Plus,Stop,Chevron}) {
            auto alpha = glyphImage(glyph,Qt::white).convertToFormat(QImage::Format_Alpha8);
            alpha.reinterpretAsFormat(QImage::Format_Grayscale8);
            const Mask sample(alpha);
            list.append({glyph,pattern(sample,sample.bounds())});
        }
        return list;
    }();
    const auto sample = pattern(mask,r);
    float high = 0;
    Glyph which = Clock;
    for (const auto& [glyph,ref] : icons) {
        if (!leading && (glyph==Plus || glyph==Stop)) continue;
        float similarity = 0;
        for (size_t i=0;i<ref.size();++i) similarity += sample[i]*ref[i];
        if (similarity>high) {
            high = similarity;
            which = glyph;
        }
    }
    if (which==Stop) return high>0.94f && qAbs(r.width()-r.height())<=1;
    if (which==Chevron) return !leading && r.width()>1.3*r.height() && high>0.86f;
    if (which==Copy || which==SelectArea) return high>0.85f;
    if (which==Clock && qAbs(r.width()-r.height())<=1 && high>0.78f) {
        const auto center = r.center();
        return mask.pixels.constScanLine(center.y())[center.x()]>50;
    }
    return high>0.9f;
}

bool moreButton(const QList<QRect>& parts)
{
    if (parts.size()!=3) return false;
    const auto& first = parts.first();
    if (first.height()<2 || first.height()>5 || first.width()>first.height()*2) return false;
    for (const auto& p : parts)
        if (qAbs(p.width()-first.width())>1 || qAbs(p.height()-first.height())>1 ||
            qAbs(p.top()-first.top())>1) return false;
    const int pitch = parts[1].x()-first.x();
    return pitch>first.width() && pitch<=3*first.width() &&
           qAbs(parts[2].x()-parts[1].x()-pitch)<=1;
}

// A second common copy symbol has two nearly square sheets with much
// tighter corners than our own rounded glyph. Verify the offset edges.
bool stackedSheets(const Mask& mask, QRect r)
{
    if (r.height()<12 || qAbs(r.width()-r.height())>r.height()/5) return false;
    const auto sample = pattern(mask,r);
    auto edge = [&](int x,int y,int dx,int dy) {
        int hits = 0;
        for (int i=0;i<9;++i)
            hits += sample[(y+i*dy)*side+x+i*dx]>0.045f;
        return hits>=8;
    };
    return edge(2,1,1,0) && edge(1,2,0,1) &&
           edge(5,14,1,0) && edge(14,5,0,1) &&
           (edge(5,3,1,0) || edge(5,4,1,0)) &&
           (edge(3,5,0,1) || edge(4,5,0,1)) &&
           sample[9*side+9]<0.02f && sample[14*side+1]<0.02f && sample[side+14]<0.02f;
}

// Follow the outside edge from each tip to the middle. The same test
// handles outlined chevrons and solid triangles, in either orientation.
bool arrow(const Mask& mask, QRect r)
{
    const bool vertical = r.height()>r.width();
    const int span = qMax(r.width(),r.height()), depth = qMin(r.width(),r.height());
    if (depth<3 || span<1.25*depth || span>2.1*depth) return false;
    auto ink = [&](int i, int j) {
        return vertical ? mask.ink(r.left()+j,r.top()+i) : mask.ink(r.left()+i,r.top()+j);
    };
    for (int tip : {0,depth-1}) {
        bool follows = true;
        for (int i=0; i<span; ++i) {
            int j = 0;
            while (j<depth && !ink(i,tip==0 ? j : depth-1-j)) ++j;
            const int shift = qRound(double(qMin(i,span-1-i))*(depth-1)/((span-1)/2));
            if (j==depth || qAbs(depth-1-j-shift)>qMax(1,depth/3)) {
                follows = false;
                break;
            }
        }
        if (follows && (ink(span/2,tip) || ink((span-1)/2,tip)) &&
            !ink(0,tip) && !ink(span-1,tip)) return true;
    }
    return false;
}

// A collapse control has two chevrons with a gap between their tips.
// A multiplication sign has ink through the centre.
bool stackedArrows(const Mask& mask, QRect r)
{
    if (r.width()<6 || r.height()<=r.width() || r.height()>2*r.width()) return false;
    auto empty = [&](int y) {
        for (int x=r.left();x<=r.right();++x)
            if (mask.ink(x,y)) return false;
        return true;
    };
    int upper = r.center().y(), lower = upper;
    if (!empty(upper)) return false;
    while (upper>r.top() && empty(upper)) --upper;
    while (lower<r.bottom() && empty(lower)) ++lower;
    return arrow(mask,QRect(r.topLeft(),QPoint(r.right(),upper))) &&
           arrow(mask,QRect(QPoint(r.left(),lower),r.bottomRight()));
}

bool diagonalCross(const Mask& mask, QRect r)
{
    const int n = r.width();
    if (n<6 || n!=r.height()) return false;
    int paired = 0;
    for (int i=0;i<n;++i) {
        bool left = false, right = false;
        for (int j=0;j<n;++j) {
            if (!mask.ink(r.left()+j,r.top()+i)) continue;
            const int a = qAbs(i-j), b = qAbs(n-1-i-j);
            if (qMin(a,b)>qMax(1,n/6)) return false;
            left |= a<=1;
            right |= b<=1;
        }
        paired += left && right;
    }
    return paired>=n-2;
}

// A strip of adjacent controls can be detected as one word. Require an
// actual sequence of arrows or a title-bar group ending in a close button.
bool controlGroup(const Mask& mask, bool title)
{
    const auto& runs = mask.parts;
    if (runs.size()<2 || runs.size()>5) return false;
    const bool close = title && diagonalCross(mask,runs.last());
    if (!close && runs.size()<3) return false;
    bool horizontal = false, vertical = false;
    for (int i=0; i<runs.size()-int(close); ++i) {
        const auto r = runs[i];
        if (i==0 && r.left()==0 && r.width()<=2) continue;
        if (!arrow(mask,r) || (i>0 && r.left()-runs[i-1].right()<r.height()/2)) return false;
        if (r.height()>r.width()) vertical = true;
        else horizontal = true;
    }
    return horizontal && (close || vertical);
}

// Window controls can produce one long region or three intersecting ones.
// Verify the entire group before excluding any individual square or cross.
bool windowButtons(const QImage& image, QRect box)
{
    if (box.top()>image.height()/8 || box.left()<image.width()*0.8 || box.height()>64) return false;
    const QRect area(image.width()*4/5,qMax(0,box.top()-3),image.width()/5-3,box.height()+6);
    const Mask band(image.copy(area));
    const auto& runs = band.parts;
    if (runs.size()<3) return false;
    const auto close = runs.last(), frame = runs[runs.size()-2], dash = runs[runs.size()-3];
    const int step = close.center().x()-frame.center().x();
    const int size = frame.width();
    if (size<8 || step<2*size || step>6*size || qAbs(step-frame.center().x()+dash.center().x())>size/3 ||
        qAbs(frame.height()-size)>2 || qAbs(close.height()-size)>2 || qAbs(close.width()-size)>2 ||
        qAbs(dash.width()-size)>2 || dash.height()>size/4 || qAbs(dash.center().y()-frame.center().y())>2 ||
        qAbs(frame.center().y()-close.center().y())>2) return false;
    return box.left()>=area.left()+dash.left()-step && box.right()>=area.left()+dash.left();
}

bool filter(const QImage& image, QRect& box, QList<QRect>& copies)
{
    if (windowButtons(image,box)) return true;
    if (box.height()>80 || box.width()>box.height()*8) return false;
    const Mask mask(image.copy(box));
    if (mask.parts.isEmpty()) return false;
    const auto bounds = mask.bounds();
    const bool title = box.top()<image.height()/8 && box.right()>image.width()*0.8;
    if (controlGroup(mask,title)) return true;
    if (box.width()<=1.7*box.height() && stackedSheets(mask,bounds)) {
        copies.append(box);
        return true;
    }
    if (bounds.height()>=9 && bounds.width()>=9 && box.width()<=1.4*box.height() &&
        (bounds.top()==0 || bounds.bottom()==box.height()-1)) {
        const int margin = box.height()/3;
        const Mask expanded(image.copy(box.adjusted(-margin,-margin,margin,margin).intersected(image.rect())));
        if (matches(expanded,expanded.bounds(),false)) return true;
    }
    if (moreButton(mask.parts)) return true;
    if (matches(mask,bounds,false)) return true;
    if (mask.parts.size()<2) return false;
    auto left = mask.parts.first();
    const auto right = mask.parts.last();
    int next = 1;
    while (next+1<mask.parts.size() && mask.parts[next].left()-left.right()<=3 &&
           mask.parts[next].right()-left.left()<bounds.height()*1.4)
        left |= mask.parts[next++];
    const int gap = mask.parts[next].left()-left.right()-1;
    const int tail = right.left()-mask.parts[mask.parts.size()-2].right()-1;
    const bool trimLeft = gap>=left.height()*0.30 && matches(mask,left,true);
    const bool trimRight = tail>=right.height()*0.30 && matches(mask,right,false);
    if ((trimLeft || trimRight) && (trimLeft ? next : 0)+int(trimRight)+1==mask.parts.size()) {
        // A counter between two controls needs tighter margins than the
        // original detection region. Leave the whole digit visible.
        const auto digit = mask.parts[trimLeft ? next : 0];
        if (digit.height()>=7 && digit.width()<digit.height()) {
            const int pad = digit.height()/3;
            box = digit.translated(box.topLeft()).adjusted(-pad,-pad,pad,pad).intersected(box);
            return false;
        }
    }
    if (trimLeft) box.setLeft(box.left()+left.right()+(gap+1)/2);
    if (trimRight) box.setRight(box.right()-(mask.pixels.width()-right.left())-tail/2);
    return box.isEmpty();
}
// Text antialiasing often leaves coloured edges. Count only solid 3x3
// patches. A flat highlight behind a label is not a coloured drawing.
bool colouredDrawing(const QImage& crop)
{
    const auto rgb = crop.convertToFormat(QImage::Format_RGB32);
    if (rgb.isNull() || rgb.width()<3 || rgb.height()<3) return false;
    int patches = 0;
    int light = 0, dark = 255;
    for (int y=1;y<rgb.height()-1;++y) {
        int run = 0;
        for (int x=0;x<rgb.width();++x) {
            bool saturated = true;
            for (int row=y-1;row<=y+1;++row) {
                const auto c = reinterpret_cast<const QRgb*>(rgb.constScanLine(row))[x];
                if (std::max({qRed(c),qGreen(c),qBlue(c)})-
                    std::min({qRed(c),qGreen(c),qBlue(c)})<=65) {
                    saturated = false;
                    break;
                }
            }
            run = saturated ? run+1 : 0;
            if (run<3) continue;
            ++patches;
            const auto v = qGray(rgb.pixel(x-1,y));
            light = qMax(light,v);
            dark = qMin(dark,v);
        }
    }
    return light-dark>=20 && 100*patches>=3*(rgb.width()-2)*(rgb.height()-2);
}
} // namespace

void filterToolSymbols(const QImage& crop, QRect box, QSize screen, QString& text, float confidence)
{
    if (text.isEmpty() || crop.height()>64 || crop.height()<5) return;
    // A menu triangle can share a detection with its label. Only remove
    // an explicit trailing marker, leaving the original spelling intact.
    if (text.size()>=3 && text.endsWith(QChar(0x25bc))) {
        const Mask mask(crop,true);
        if (mask.parts.size()<2) return;
        const auto r = mask.parts.last();
        if (r.width()>r.height() && r.height()*3<=crop.height() &&
            r.left()-mask.parts[mask.parts.size()-2].right()>r.height() && arrow(mask,r)) {
            text.chop(1);
            text = text.trimmed();
        }
        return;
    }
    if (crop.width()>1.7*crop.height() || text.front().isDigit() ||
        (text.size()!=1 && !(text.size()==2 && text.front().isHighSurrogate()))) return;
    const Mask mask(crop,true);
    QRect r;
    for (const auto& part : mask.parts) {
        if (part.width()<=2 && (part.left()<=1 || part.right()>=crop.width()-2)) continue;
        r |= part;
    }
    if (r.isEmpty()) return;
    const bool corner = box.top()<screen.height()/8 && box.right()>screen.width()*0.85;
    const bool edge = box.top()<screen.height()/4 && box.right()+box.width()/2>=screen.width();
    if (text==QChar(0xd7) && (((corner || edge) && diagonalCross(mask,r)) || stackedArrows(mask,r))) {
        text.clear();
        return;
    }
    if (QStringLiteral("<>^V√–▼").contains(text) && arrow(mask,r) &&
        (r.height()<r.width() || r.height()>=1.5*r.width())) {
        text.clear();
        return;
    }
    if (text.front().isLetter() && (confidence>=0.95f || text.front().script()!=QChar::Script_Latin)) return;
    if (r.height()<crop.height()*0.6 || r.width()<crop.width()*0.6) return;
    if (confidence>=0.7f && r.height()<=crop.height()*0.8 && r.width()<crop.width()) return;
    if (colouredDrawing(crop)) text.clear();
}

bool shortLabel(const QImage& image, QRect box, const QList<QRect>& boxes)
{
    const Mask mask(image.copy(box),true);
    auto ink = mask.bounds();
    const int h = box.height();
    if (ink.isEmpty()) return false;
    if (mask.ruled && ink.height()<=h*0.65 && ink.width()<=h*0.8 &&
        ink.left()>0 && ink.right()<box.width()-1) return true;
    // Two distinct, upright characters (e.g. a line number). A pair of
    // horizontal arrows otherwise reads as a very confident "11".
    if (mask.parts.size()==2) {
        const auto a = mask.parts.first(), b = mask.parts.last();
        if (a.height()>=0.8*ink.height() && b.height()>=0.8*ink.height() &&
            a.width()<a.height() && b.width()<b.height()) return true;
        if (a.left()==0 && a.width()<=2) ink = b;
        if (b.right()==box.width()-1 && b.width()<=2) ink = a;
    }
    // A narrow glyph can pick up neighbouring ink at either edge.
    if (ink.width()<ink.height() && ink.width()<0.6*box.width() &&
        ink.height()<=0.75*h && ink.top()>0 && ink.bottom()<h-1) return true;
    if (ink.width()>0.65*h || ink.height()>0.5*h) return false;
    // Padded calculator keys form a grid. A row of toolbar icons alone
    // is not enough evidence to exempt an ambiguous square.
    bool row = false, column = false;
    for (const auto& r : boxes) {
        if (r==box || r.width()>2*r.height() || r.height()<h/2 || r.height()>h*2) continue;
        const auto delta = r.center()-box.center();
        const int dx = qAbs(delta.x()), dy = qAbs(delta.y());
        if (qMax(dx,dy)<=h/2 || qMax(dx,dy)>3*h) continue;
        row |= dy<=h/4;
        column |= dx<=h/4;
        if (row && column) return true;
    }
    return false;
}

// Find the gap after a pictogram. The reader verifies the proposed cut
// against both the confidence of the original prefix and a fresh reading.
int leadingIconEnd(const QImage& crop)
{
    if (crop.height()<12 || crop.height()>80 || crop.width()<1.7*crop.height() ||
        crop.width()>10*crop.height()) return 0;
    const Mask mask(crop,true);
    QRect left;
    for (const auto& part : mask.parts) {
        if (left.isEmpty() && part.width()<=2 && part.left()<=2) continue;
        const int gap = part.left()-left.right()-1;
        if (!left.isEmpty() && gap>=qMax(3,qRound(left.height()*0.3))) {
            if (left.height()<8 || left.width()<0.7*left.height() || left.width()>1.35*left.height() ||
                left.left()>crop.height()/2 || mask.parts.last().right()-part.left()+1<left.width()) return 0;
            return part.left()-gap/2;
        }
        left |= part;
    }
    return 0;
}

void filterIcons(const QImage& image, QList<QRect>& boxes, QSet<QRect>* ambiguous)
{
    QList<QRect> labels, removed, copies;
    for (const auto& original : std::as_const(boxes)) {
        auto box = original;
        const bool icon = filter(image,box,copies);
        if (box!=original && std::ranges::any_of(boxes,[&](QRect r) {
            return r!=original && r.contains(box.center());
        })) continue;
        if (icon) removed.append(original);
        else labels.append(box);
    }
    // Keep the same crop boundary the reader would have used for adjacent
    // words. Dropping a clock must not add its right edge to the next label.
    for (auto& label : labels) {
        for (auto icon : std::as_const(removed)) {
            if (icon.right()>=label.left() && icon.right()<label.left()+label.height()/2 && icon.right()<label.center().x() &&
                icon.left()<label.left() && qAbs(icon.center().y()-label.center().y())<label.height()/2)
                label.setLeft((label.left()+icon.right())/2+1);
        }
        // An adjacent compact control may be a speaker or a keyboard.
        // Leave counters and shortcuts available for the reader to verify.
        if (ambiguous && label.width()<=1.7*label.height() &&
            std::ranges::any_of(copies,[&](QRect copy) {
                const auto delta = label.center()-copy.center();
                const int h = copy.height();
                return qAbs(delta.y())<=h/4 && qAbs(delta.x())<=2*h &&
                       label.height()>=h/2 && label.height()<=1.4*h;
            })) ambiguous->insert(label);
    }
    boxes = std::move(labels);
}
} // namespace drop
