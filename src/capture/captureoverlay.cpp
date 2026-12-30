#include "captureoverlay.h"
#include "ocr.h"
#include "screenshot.h"
#include "ui/themes.h"
#include <QGuiApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QQmlEngine>
#include <QQuickTextDocument>
#include <QSaveFile>
#include <QScreen>
#include <QStandardPaths>
#include <QTextBlock>
#include <QTextLayout>
#include <QThread>
#include <QWindow>
#include <functional>
#include <memory>
#include <utility>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <dwmapi.h>
#endif

namespace drop {
namespace {
const QColor colors[]{"#ff4343","#ff942e","#ffe044","#26cc72","#2890ff","#ab66ff","#16191c","#ffffff"};
const QStringList emojis{"😀","😂","😍","😅","😮","😭","😡","👍","👏","❤️"};
// Stable keys for the tools, independent of the interface language.
const QStringList toolNames{"","box","oval","arrow","pen","mosaic","text","emoji"};

QImage pixelated(const QImage& image, int weight)
{
    const int block = (6+weight*5)*image.devicePixelRatio();
    return image.scaled(qMax(1,image.width()/block),qMax(1,image.height()/block),
                        Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
}

QRect recognitionArea(QRect crop, QRect screen)
{
    constexpr int gap = 10;
    screen.adjust(gap,gap,-gap,-gap);
    const auto size = QSize(420,300).boundedTo(screen.size());
    QRect area(crop.topLeft(),size);
    const int right = screen.right()-crop.right()-gap;
    const int left = crop.left()-screen.left()-gap;
    const int below = screen.bottom()-crop.bottom()-gap;
    const int above = crop.top()-screen.top()-gap;
    if (qMax(right,left)>=300) {
        area.setWidth(qMin(size.width(),qMax(right,left)));
        if (right>=left) area.moveLeft(crop.right()+gap);
        else area.moveRight(crop.left()-gap);
    } else if (qMax(below,above)>=150) {
        area.setHeight(qMin(size.height(),qMax(below,above)));
        if (below>=above) area.moveTop(crop.bottom()+gap);
        else area.moveBottom(crop.top()-gap);
    } else {
        // A full-screen selection has no outside space. Keep the result at its edge.
        area.moveBottomRight(crop.bottomRight()-QPoint(gap,gap));
    }
    area.moveLeft(qBound(screen.left(),area.left(),screen.right()-area.width()+1));
    area.moveTop(qBound(screen.top(),area.top(),screen.bottom()-area.height()+1));
    return area;
}

QUrl pictureLocation()
{
    const auto name = Screenshot::tr("截图")+QDateTime::currentDateTime().toString("-yyyyMMdd-hhmmss.png");
    const auto folder = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    return QUrl::fromLocalFile(QDir(folder).filePath(name));
}

bool savePicture(const QUrl& url, const QImage& image)
{
    if (!url.isLocalFile() || image.isNull()) return false;
    QSaveFile file(url.toLocalFile());
    return file.open(QIODevice::WriteOnly) && image.save(&file,"PNG") && file.commit();
}

class PaintLayer final : public QQuickPaintedItem {
public:
    PaintLayer(QQuickItem* parent, std::function<void(QPainter&)> draw)
        : QQuickPaintedItem(parent), draw(std::move(draw)) {}
    void paint(QPainter* painter) override { draw(*painter); }
private:
    std::function<void(QPainter&)> draw;
};

class PinnedPicture final : public QQuickView {
    Q_OBJECT
public:
    PinnedPicture(QQmlEngine* engine, QScreen* screen, QImage image, const QRect& area)
        : QQuickView(engine,nullptr), image(std::move(image))
    {
        setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        setObjectName("pinnedPicture");
        setScreen(screen);
        auto surfaceFormat = format();
        surfaceFormat.setAlphaBufferSize(8);
        setFormat(surfaceFormat);
        setColor(Qt::transparent);
        setGeometry(area);
        setResizeMode(SizeRootObjectToView);
        setInitialProperties({{"picture",QVariant::fromValue(this)},{"original",area.size()},
                              {"workArea",screen->availableGeometry()}});
        setSource(QUrl("qrc:/qml/capture/PinnedPicture.qml"));
        if (!rootObject()) return;
        auto surface = rootObject()->findChild<QQuickItem*>("pinnedImage");
        auto pixels = new PaintLayer(surface,[this,surface](QPainter& p) {
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.drawImage(QRectF(QPointF(),surface->size()),this->image);
        });
        pixels->setSize(surface->size());
        const auto resize = [surface,pixels] { pixels->setSize(surface->size()); };
        connect(surface,&QQuickItem::widthChanged,pixels,resize);
        connect(surface,&QQuickItem::heightChanged,pixels,resize);
        connect(this,&QWindow::visibleChanged,this,[this](bool shown) { if (!shown) deleteLater(); });
        connect(engine,&QObject::destroyed,this,&QObject::deleteLater);
    }
    Q_INVOKABLE void copyImage() { QGuiApplication::clipboard()->setImage(image); }
    Q_INVOKABLE void save() { Q_EMIT saveRequested(pictureLocation()); }
    Q_INVOKABLE bool saveImage(const QUrl& url) { return savePicture(url,image); }
Q_SIGNALS:
    void saveRequested(QUrl suggestedFile);
private:
    QImage image;
};

// Selection-format outlines get clipped to each text run by QTextLayout.
// Use the shaped glyphs (including fallback fonts) to paint underneath the fill.
QPainterPath glyphPath(const QTextLayout& layout, int length)
{
    QPainterPath path;
    // QTextBlock-backed layouts don't store their text in layout.text().
    for (const auto& run : layout.glyphRuns(0,length)) {
        const auto face = run.rawFont();
        const auto glyphs = run.glyphIndexes();
        const auto positions = run.positions();
        for (qsizetype i=0; i<glyphs.size(); ++i)
            path.addPath(face.pathForGlyph(glyphs[i]).translated(positions[i]));
    }
    return path;
}
} // namespace

// QML owns the controls. Only the frozen pixels and vector annotations
// are painted here, so transient UI never becomes part of the exported crop.
class CaptureCanvas final : public QQuickPaintedItem {
public:
    explicit CaptureCanvas(CaptureOverlay& view) : QQuickPaintedItem(view.contentItem()), view(view)
    {
        setSize(view.size());
        setAcceptHoverEvents(true);
        setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
        setCursor(Qt::CrossCursor);
    }
    void paint(QPainter* p) override { view.paint(*p); }
    void mousePressEvent(QMouseEvent* e) override { view.press(e); }
    void mouseMoveEvent(QMouseEvent* e) override { view.dragTo(e->position().toPoint(),e->modifiers()); }
    void mouseReleaseEvent(QMouseEvent* e) override { view.release(e); }
    void mouseDoubleClickEvent(QMouseEvent* e) override { view.doubleClick(e); }
    void hoverMoveEvent(QHoverEvent* e) override { view.dragTo(e->position().toPoint(),e->modifiers()); }
    void keyPressEvent(QKeyEvent* e) override { view.key(e); }
private:
    CaptureOverlay& view;
};

QFont CaptureOverlay::Mark::font() const
{
    QFont f = QGuiApplication::font();
    f.setPixelSize(tool==Emoji ? 28+weight*16 : fontSize);
    f.setWeight(QFont::DemiBold);
    return f;
}

QPen CaptureOverlay::Mark::textStroke() const
{
    if (tool!=Text || !outline) return QPen(Qt::NoPen);
    return QPen(colors[outline-1],qBound(1.,fontSize/8.,8.),Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin);
}

QRectF CaptureOverlay::Mark::measureText(int width, int* editorMargin)
{
    int margin = 4+(outline ? qCeil(textStroke().widthF()/2) : 0);
    // Reserve the editor border and caret, then account for glyphs extending
    // left of the insertion point or above the first line (e.g. j and Á).
    wrapWidth = qMax(1,width-2*margin-4);
    auto bounds = labelBounds();
    const auto overhang = points.first()-bounds.topLeft();
    const int needed = 4+qCeil(qMax(overhang.x(),overhang.y()));
    if (needed>margin) {
        margin = needed;
        wrapWidth = qMax(1,width-2*margin-4);
        if (bounds.width()>wrapWidth) bounds = labelBounds();
    }
    if (editorMargin) *editorMargin = margin;
    return bounds;
}

void CaptureOverlay::Mark::fitText(const QRect& crop)
{
    if (tool!=Text) return;
    const auto box = measureText(crop.width()).toAlignedRect();
    const auto room = crop.adjusted(2,2,-2,-2);
    const int x = qBound(room.left(),box.x(),qMax(room.left(),room.right()+1-box.width()));
    const int y = qBound(room.top(),box.y(),qMax(room.top(),room.bottom()+1-box.height()));
    points[0] += QPoint(x,y)-box.topLeft();
}

QRectF CaptureOverlay::Mark::labelBounds(QPainter* painter) const
{
    // Use the same line breaks for hit testing, the selection frame and export.
    const auto origin = points.first();
    const auto face = font();
    const auto stroke = textStroke();
    QRectF ink;
    qreal w = 0, h = 0;
    for (const auto& paragraph : text.split('\n')) {
        QTextLayout layout(paragraph,face);
        QTextOption option;
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        option.setFlags(QTextOption::IncludeTrailingSpaces);
        layout.setTextOption(option);
        layout.beginLayout();
        while (true) {
            auto line = layout.createLine();
            if (!line.isValid()) break;
            line.setLineWidth(wrapWidth ? wrapWidth : 100000);
            line.setPosition({0,h});
            w = qMax(w,line.naturalTextWidth());
            h += qCeil(line.height());
        }
        layout.endLayout();
        if (stroke.style()!=Qt::NoPen) {
            const auto path = glyphPath(layout,paragraph.size()).translated(origin);
            const auto radius = stroke.widthF()/2+1;
            if (!path.isEmpty()) ink |= path.boundingRect().adjusted(-radius,-radius,radius,radius);
            if (painter) painter->strokePath(path,stroke);
        }
        if (!painter) continue;
        painter->setPen(colors[color]);
        layout.draw(painter,origin);
    }
    return QRectF(origin,QSizeF(w,h)).united(ink);
}

void CaptureOverlay::Mark::paint(QPainter& p, const QRect& crop, const QImage& mosaic) const
{
    const auto a = points.first(), b = points.last();
    const QRectF bounds = QRectF(a,b).normalized();
    const qreal width = 2+weight*2;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const auto ink = colors[color];
    // Paint the outer stroke behind the entire path, including joins and arrowheads.
    auto stroke = [&](const QPainterPath& path, const QPainterPath& fill = {}) {
        if (outline) {
            p.strokePath(path,QPen(colors[outline-1],width+3+weight,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
            p.strokePath(fill,QPen(colors[outline-1],3+weight,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        }
        p.strokePath(path,QPen(ink,width,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        p.fillPath(fill,ink);
    };
    QPainterPath path;
    switch (tool) {
    case Box: path.addRect(bounds); stroke(path); break;
    case Oval: path.addEllipse(bounds); stroke(path); break;
    case Arrow: {
        const QLineF line(a,b);
        if (line.length()<1) break;
        const auto unit = (b-a)/line.length();
        const QPointF normal(-unit.y(),unit.x());
        const auto length = qMin(line.length(),width*3+8);
        const auto base = b-unit*length;
        path.moveTo(a);
        path.lineTo(base+unit*(length*.25));
        QPainterPath head;
        head.addPolygon(QPolygonF{b,base+normal*(length*.45),base+unit*(length*.2),base-normal*(length*.45)});
        head.closeSubpath();
        stroke(path,head);
        break;
    }
    case Pen:
        if (points.size()==1) {
            path.addEllipse(a,width/2,width/2);
            stroke({},path);
        } else {
            path.addPolygon(points);
            stroke(path);
        }
        break;
    case Mosaic: {
        const int diameter = 18+weight*14;
        QPainterPath mask;
        if (points.size()==1) mask.addEllipse(a,diameter/2,diameter/2);
        else {
            QPainterPath line;
            line.addPolygon(points);
            QPainterPathStroker brush(QPen(Qt::black,diameter,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
            mask = brush.createStroke(line);
        }
        p.setClipPath(mask,Qt::IntersectClip);
        p.setRenderHint(QPainter::SmoothPixmapTransform,false);
        p.drawImage(crop,mosaic);
        break;
    }
    case Emoji: case Text:
        labelBounds(&p);
        break;
    case None: break;
    }
    p.restore();
}

CaptureOverlay::CaptureOverlay(Screenshot& owner, QScreen* screen, QImage frame, bool editing)
    : QQuickView(qobject_cast<QQmlEngine*>(owner.parent()),nullptr),
      owner(owner), theme(*owner.theme), editing(editing), frame(std::move(frame))
{
    setObjectName("captureOverlay");
    setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setScreen(screen);
    setGeometry(screen->geometry());
    setResizeMode(SizeRootObjectToView);
    pointer = QCursor::pos()-geometry().topLeft();
    canvas = new CaptureCanvas(*this);
    setInitialProperties({{"capture",QVariant::fromValue(this)}});
    setSource(QUrl("qrc:/qml/capture/Capture.qml"));
    if (!rootObject()) return;
    bar = rootObject()->findChild<QQuickItem*>("tools");
    editor = rootObject()->findChild<QQuickItem*>("annotation");
    auto doc = editor->property("textDocument").value<QQuickTextDocument*>()->textDocument();
    strokeLayer = new PaintLayer(editor,[this,doc](QPainter& p) {
        if (!draft.outline) return;
        const qreal pad = editor->property("padding").toReal();
        p.translate(pad,pad);
        p.setRenderHint(QPainter::Antialiasing);
        for (auto block=doc->begin(); block.isValid(); block=block.next()) {
            const auto pos = block.layout()->position();
            if (pos.y()>editor->height()) break;
            p.strokePath(glyphPath(*block.layout(),block.length()-1).translated(pos),draft.textStroke());
        }
    });
    strokeLayer->setZ(-1);
    canvas->forceActiveFocus();
    if (editing) {
        // Fit the existing image without sampling the desktop or resizing
        // its pixels. The editor and the saved note share a fixed canvas.
        const auto available = (size()-QSize(48,230)).expandedTo({1,1});
        const auto scale = qMax(1.,qMax(double(this->frame.width())/available.width(),
                                       double(this->frame.height())/available.height()));
        this->frame.setDevicePixelRatio(scale);
        selection = QRect(QPoint(),(this->frame.size()/scale).expandedTo({1,1}));
        selection.moveCenter(rect().center()-QPoint(0,32));
        refresh();
        return;
    }
#ifdef Q_OS_WIN
    if (owner.global()) {
        // Enumerate before any overlay is shown. DWM excludes transparent
        // resize margins and returns physical coordinates in desktop Z order.
        EnumWindows([](HWND window, LPARAM data) -> BOOL {
            if (!IsWindowVisible(window) || IsIconic(window)) return TRUE;
            DWORD cloaked = 0;
            DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloaked,sizeof(cloaked));
            if (cloaked || (GetWindowLongPtr(window,GWL_EXSTYLE) & WS_EX_TRANSPARENT)) return TRUE;
            RECT r;
            if (FAILED(DwmGetWindowAttribute(window,DWMWA_EXTENDED_FRAME_BOUNDS,&r,sizeof(r))) &&
                !GetWindowRect(window,&r)) return TRUE;
            auto& view = *reinterpret_cast<CaptureOverlay*>(data);
            const auto scale = view.frame.devicePixelRatio();
            const auto origin = view.geometry().topLeft();
            const auto area = QRectF((r.left-origin.x())/scale,(r.top-origin.y())/scale,
                                     (r.right-r.left)/scale,(r.bottom-r.top)/scale).toRect() & view.rect();
            if (!area.isEmpty()) view.windows.append(area);
            return TRUE;
        },reinterpret_cast<LPARAM>(this));
    }
#endif
}

QStringList CaptureOverlay::swatches() const
{
    QStringList result;
    for (const auto& ink : colors) result.append(ink.name());
    return result;
}

QStringList CaptureOverlay::faces() const { return emojis; }

QVariantMap CaptureOverlay::toolState() const
{
    return {{"mode",toolNames.at(tool)},{"crop",selection},{"visible",drag==Idle && !selection.isEmpty()},
            {"weight",weight},{"color",color},{"outline",outline},{"fontSize",fontSize},{"emoji",emoji},
            {"undo",!changes.isEmpty() || (editor && editor->isVisible())},
            {"redo",!undone.isEmpty() && (!editor || !editor->isVisible())}};
}

void CaptureOverlay::trigger(const QString& action)
{
    const int mode = toolNames.indexOf(action);
    if (mode>0) choose(tool==mode ? None : Tool(mode));
    else if (action=="undo") history(false);
    else if (action=="redo") history(true);
    else if (action=="ocr") extract();
    else if (action=="pin") pin();
    else if (action=="save") save();
    else if (action=="share" && !editing) share();
    else if (action=="cancel") owner.finish();
    else if (action=="done") complete();
}

void CaptureOverlay::setOption(const QString& key, int value)
{
    if (tool==None) return;
    if (key=="fontSize" && tool==Text && value>=8 && value<=128) fontSize = value;
    else if (key=="color" && value>=0 && value<int(std::size(colors))) color = value;
    else if (key=="outline" && value>=0 && value<=int(std::size(colors))) outline = value;
    else if (key=="weight" && value>=0 && value<3) weight = value;
    else if (key=="emoji" && value>=0 && value<emojis.size()) emoji = value;
    else return;
    optionsChanged();
    Q_EMIT toolsChanged();
}

QRect CaptureOverlay::pixels() const
{
    if (editing) return frame.rect();
    const auto scale = frame.devicePixelRatio();
    return QRectF(selection.x()*scale,selection.y()*scale,selection.width()*scale,
                  selection.height()*scale).toRect() & frame.rect();
}

QRect CaptureOverlay::windowAt(QPoint pos) const
{
    for (const auto& area : windows)
        if (area.contains(pos)) return area;
    return {};
}

Qt::Edges CaptureOverlay::edgesAt(QPoint pos) const
{
    if (editing) return {};
    if (selection.isEmpty() || !selection.adjusted(-5,-5,5,5).contains(pos)) return {};
    Qt::Edges hit;
    if (qAbs(selection.left()-pos.x())<=5) hit |= Qt::LeftEdge;
    else if (qAbs(selection.right()-pos.x())<=5) hit |= Qt::RightEdge;
    if (qAbs(selection.top()-pos.y())<=5) hit |= Qt::TopEdge;
    else if (qAbs(selection.bottom()-pos.y())<=5) hit |= Qt::BottomEdge;
    return hit;
}

int CaptureOverlay::labelAt(QPoint pos) const
{
    for (int i=int(marks.size())-1; i>=0; --i) {
        const auto& mark = marks[i];
        if ((mark.tool==Text || (mark.tool==Emoji && (tool==None || tool==Emoji))) &&
            mark.labelBounds().adjusted(-4,-4,4,4).contains(pos)) return i;
    }
    return -1;
}

void CaptureOverlay::paint(QPainter& p)
{
    if (editing) p.fillRect(rect(),theme.base);
    else p.drawImage(rect(),frame);
    const bool aiming = selection.isEmpty() && drag==Idle;
    const auto area = aiming ? windowAt(pointer) : selection;
    p.save();
    p.setClipRegion(QRegion(rect()).subtracted(area));
    p.fillRect(rect(),QColor(0,0,0,112));
    p.restore();

    auto hint = [&](QPoint origin,const QString& text) {
        auto font = p.font();
        font.setPixelSize(13);
        p.setFont(font);
        const QSize size(p.fontMetrics().horizontalAdvance(text)+20,28);
        QRect box(origin,size);
        box.moveLeft(qBound(0,origin.x(),qMax(0,width()-size.width())));
        p.setBrush(theme.panel);
        p.setPen(Qt::NoPen);
        p.drawRoundedRect(box,5,5);
        p.setPen(theme.ink);
        p.drawText(box,Qt::AlignCenter,text);
        p.setBrush(Qt::NoBrush);
    };
    if (!area.isEmpty()) {
        p.save();
        p.setClipRect(area);
        if (!result.isNull()) p.drawImage(drag==Move || drag==Resize ? initial : area,result);
        if (drag==Draw || drag==MoveLabel) draft.paint(p,area,mosaic);
        if (selected>=0 && !editor->isVisible() && marks[selected].tool==Text) {
            const auto& label = drag==MoveLabel ? draft : marks[selected];
            p.setPen(QPen(theme.focus,1,Qt::DashLine));
            p.drawRect(label.labelBounds().adjusted(-4,-4,4,4));
        }
        p.restore();
        p.setPen(QPen(theme.focus,2));
        p.drawRect(area);
        if (drag==Idle && !aiming && !editing) {
            p.setBrush(Qt::white);
            for (int x : {area.left(),area.center().x(),area.right()})
                for (int y : {area.top(),area.center().y(),area.bottom()})
                    if (QPoint(x,y)!=area.center()) p.drawRect(x-3,y-3,6,6);
            p.setBrush(Qt::NoBrush);
        }
        const auto size = aiming ? (area.size()*frame.devicePixelRatio()) : pixels().size();
        const bool covered = bar->isVisible() && QRectF(bar->position(),bar->size()).intersects(QRect(area.left(),area.top()-35,110,28));
        hint({area.left(),area.top()>=35 && !covered ? area.top()-35 : area.top()+7},
             QStringLiteral("%1 × %2").arg(size.width()).arg(size.height()));
    }
    if (aiming && area.isEmpty()) {
        const auto text = Screenshot::tr("拖选区域，按 Esc 或右键取消");
        hint({(width()-p.fontMetrics().horizontalAdvance(text)-20)/2,32},text);
    }
    if ((aiming || drag==Select || drag==Resize) && rect().contains(pointer)) {
        const auto sample = (pointer*frame.devicePixelRatio());
        if (!frame.rect().contains(sample)) return;
        const int x = pointer.x()+152<width() ? pointer.x()+18 : pointer.x()-152;
        const int y = pointer.y()+132<height() ? pointer.y()+20 : pointer.y()-132;
        const QRect lens(x,y,133,77);
        p.fillRect(lens.adjusted(-1,-1,1,29),theme.panel);
        p.drawImage(lens,frame,QRect(sample-QPoint(9,5),QSize(19,11)));
        p.setPen(theme.focus);
        p.drawLine(x,lens.center().y(),lens.right(),lens.center().y());
        p.drawLine(lens.center().x(),y,lens.center().x(),lens.bottom());
        const auto rgb = frame.pixelColor(sample);
        p.setPen(theme.ink);
        p.drawText(x,y+77,133,28,Qt::AlignCenter,
                   QString("RGB %1, %2, %3").arg(rgb.red()).arg(rgb.green()).arg(rgb.blue()));
    }
}

void CaptureOverlay::redraw()
{
    Q_EMIT toolsChanged();
    canvas->update();
}

void CaptureOverlay::choose(Tool next)
{
    commitText();
    selected = -1;
    tool = next;
    canvas->forceActiveFocus();
    if (tool==None) return redraw();
    const auto saved = owner.tools.value(toolNames.at(tool)).toMap();
    const auto index = [&](const QString& name,int count,int fallback = 0) {
        bool ok = false;
        const int n = saved.value(name).toInt(&ok);
        return ok && n>=0 && n<count ? n : fallback;
    };
    color = index("color",std::size(colors));
    outline = index("outline",std::size(colors)+1);
    weight = index("weight",3,1);
    emoji = index("emoji",emojis.size());
    const int px = saved.value("fontSize").toInt();
    fontSize = px>=8 && px<=128 ? px : 24;
    redraw();
}

void CaptureOverlay::optionsChanged()
{
    QVariantMap saved;
    if (tool==Text) saved.insert("fontSize",fontSize);
    else saved.insert("weight",weight);
    if (tool==Emoji) saved.insert("emoji",emoji);
    else if (tool!=Mosaic) {
        saved.insert("color",color);
        saved.insert("outline",outline);
    }
    owner.remember(toolNames.at(tool),saved);
    applyStyle();
}

void CaptureOverlay::reset()
{
    selection = {};
    marks.clear();
    changes.clear();
    undone.clear();
    result = {};
    mosaic = {};
    editor->setVisible(false);
    drag = Idle;
    choose(None);
}

void CaptureOverlay::refresh()
{
    // Rebuild from the frozen crop. Undo stores only vector marks. Every
    // output action uses these same pixels, without handles or toolbars.
    const auto crop = pixels();
    result = crop.isEmpty() ? QImage{} : frame.copy(crop);
    for (int i=0; i<marks.size(); ++i) {
        if (result.isNull() || (i==selected && (drag==MoveLabel || editor->isVisible()))) continue;
        const auto& mark = marks.at(i);
        const auto source = mark.tool==Mosaic ? pixelated(result,mark.weight) : QImage{};
        QPainter p(&result);
        p.translate(-selection.topLeft());
        mark.paint(p,selection,source);
    }
    redraw();
}

void CaptureOverlay::record(int index, const Mark& mark)
{
    if (index<0) index = marks.size();
    const auto before = marks.value(index);
    if (before==mark) return;
    changes.append({index,before,mark});
    undone.clear();
    apply(changes.last(),true);
}

void CaptureOverlay::apply(const Change& change, bool forward)
{
    const auto& from = forward ? change.before : change.after;
    const auto& to = forward ? change.after : change.before;
    if (to.tool==None) marks.removeAt(change.index);
    else if (from.tool==None) marks.insert(change.index,to);
    else marks[change.index] = to;
}

void CaptureOverlay::history(bool redo)
{
    commitText();
    selected = -1;
    auto& from = redo ? undone : changes;
    auto& to = redo ? changes : undone;
    if (from.isEmpty()) return;
    to.append(from.takeLast());
    apply(to.last(),redo);
    refresh();
}

void CaptureOverlay::selectLabel(int index)
{
    const auto& mark = marks.at(index);
    if (mark.tool==Text) {
        if (tool!=Text) choose(Text);
        color = mark.color;
        fontSize = mark.fontSize;
        outline = mark.outline;
        Q_EMIT toolsChanged();
    }
    selected = index;
    draft = mark;
}

void CaptureOverlay::applyStyle()
{
    if (editor->isVisible()) {
        draft.fontSize = fontSize;
        draft.color = color;
        draft.outline = outline;
        editor->setProperty("font",draft.font());
        editor->setProperty("color",colors[color]);
        resizeEditor();
    } else if (selected>=0 && marks[selected].tool==Text) {
        auto mark = marks[selected];
        mark.fontSize = fontSize;
        mark.color = color;
        mark.outline = outline;
        mark.fitText(selection);
        record(selected,mark);
        refresh();
    }
}

void CaptureOverlay::beginText(QPoint pos)
{
    start = draft.points.first().toPoint();
    editor->setProperty("text",draft.text);
    editor->setVisible(true);
    applyStyle();
    editor->forceActiveFocus();
    QMetaObject::invokeMethod(editor,"placeCursor",Q_ARG(QVariant,pos.x()-editor->x()),Q_ARG(QVariant,pos.y()-editor->y()));
    refresh();
}

void CaptureOverlay::resizeEditor()
{
    if (!editor || !editor->isVisible()) return;
    draft.text = editor->property("text").toString();
    int margin;
    const auto size = draft.measureText(selection.width(),&margin).size();
    const int pad = margin+1;
    const int w = qMin(selection.width(),qMax(30,qCeil(size.width())+2*pad+2));
    const int h = qMin(selection.height(),qCeil(size.height())+2*pad+2);
    const int x = qBound(selection.x(),start.x()-pad,selection.right()+1-w);
    const int y = qBound(selection.y(),start.y()-pad,selection.bottom()+1-h);
    draft.points.first() = QPointF(x+pad,y+pad);
    editor->setProperty("padding",pad);
    editor->setPosition({qreal(x),qreal(y)});
    editor->setSize({qreal(w),qreal(h)});
    strokeLayer->setSize(editor->size());
    strokeLayer->update();
}

void CaptureOverlay::commitText(bool cancel)
{
    if (!editor->isVisible()) return;
    editor->setVisible(false);
    canvas->forceActiveFocus();
    if (!cancel) {
        draft.fitText(selection);
        record(selected,draft.text.trimmed().isEmpty() ? Mark{} : draft);
    }
    selected = -1;
    refresh();
}

void CaptureOverlay::press(QMouseEvent* event)
{
    if (editor->isVisible() && (event->button()==Qt::LeftButton || event->button()==Qt::RightButton))
        return commitText();
    if (event->button()==Qt::RightButton) {
        if (editing || selection.isEmpty()) owner.finish();
        else reset();
        return;
    }
    if (event->button()!=Qt::LeftButton || drag!=Idle) return;
    for (auto other : std::as_const(owner.overlays))
        if (other!=this && !other->selection.isEmpty()) other->reset();
    canvas->forceActiveFocus();
    const bool deselect = selected>=0;
    selected = -1;
    canvas->update();
    start = pointer = event->position().toPoint();
    initial = selection;
    edges = edgesAt(start);
    if (edges) drag = Resize;
    else if (!selection.contains(start)) {
        if (editing || !marks.isEmpty()) return;
        reset();
        drag = Select;
    } else if (const int label = labelAt(start); label>=0) {
        selectLabel(label);
        drag = MoveLabel;
        refresh();
    } else if (deselect) {
        return;
    } else if (tool==None) {
        if (editing) return;
        drag = Move;
    } else {
        draft = {tool,color,weight,outline,{QPointF(start)},{}};
        if (tool==Text) return beginText(start);
        if (tool==Mosaic) mosaic = pixelated(result,weight);
        if (tool==Emoji) draft.text = emojis[emoji];
        drag = Draw;
    }
    Q_EMIT toolsChanged();
    dragTo(start,event->modifiers());
}

void CaptureOverlay::dragTo(QPoint pos, Qt::KeyboardModifiers mods)
{
    pointer = pos;
    const auto delta = pos-start;
    switch (drag) {
    case Idle: {
        const auto hit = edgesAt(pos);
        if (hit==(Qt::TopEdge|Qt::LeftEdge) || hit==(Qt::BottomEdge|Qt::RightEdge)) canvas->setCursor(Qt::SizeFDiagCursor);
        else if (hit==(Qt::TopEdge|Qt::RightEdge) || hit==(Qt::BottomEdge|Qt::LeftEdge)) canvas->setCursor(Qt::SizeBDiagCursor);
        else if (hit & (Qt::LeftEdge|Qt::RightEdge)) canvas->setCursor(Qt::SizeHorCursor);
        else if (hit) canvas->setCursor(Qt::SizeVerCursor);
        else if (selection.contains(pos) && ((!editing && tool==None) || labelAt(pos)>=0)) canvas->setCursor(Qt::SizeAllCursor);
        else if (editing && (tool==None || !selection.contains(pos))) canvas->setCursor(Qt::ArrowCursor);
        else canvas->setCursor(tool==Text && selection.contains(pos) ? Qt::IBeamCursor : Qt::CrossCursor);
        if (!selection.isEmpty()) return;
        break;
    }
    case Select:
        selection = QRectF(start,pos).normalized().toRect() & rect();
        break;
    case Move:
        selection.moveTo(qBound(0,initial.x()+delta.x(),width()-initial.width()),
                         qBound(0,initial.y()+delta.y(),height()-initial.height()));
        break;
    case Resize:
        if (edges & Qt::LeftEdge) selection.setLeft(qBound(0,initial.left()+delta.x(),initial.right()));
        if (edges & Qt::RightEdge) selection.setRight(qBound(initial.left(),initial.right()+delta.x(),width()-1));
        if (edges & Qt::TopEdge) selection.setTop(qBound(0,initial.top()+delta.y(),initial.bottom()));
        if (edges & Qt::BottomEdge) selection.setBottom(qBound(initial.top(),initial.bottom()+delta.y(),height()-1));
        break;
    case MoveLabel:
        draft.points[0] = marks[selected].points[0]+delta;
        draft.fitText(selection);
        break;
    case Draw:
        if (tool==Emoji) {
            const int radius = draft.font().pixelSize()/2;
            draft.points[0] = pos-QPoint(radius,radius);
        } else if (tool==Mosaic || (tool==Pen && !(mods & Qt::ShiftModifier))) {
            if (draft.points.last()!=QPointF(pos)) draft.points.append(pos);
        } else {
            if ((mods & Qt::ShiftModifier) && (tool==Box || tool==Oval)) {
                const int side = qMin(qAbs(delta.x()),qAbs(delta.y()));
                pos = start+QPoint(delta.x()<0 ? -side : side,delta.y()<0 ? -side : side);
            }
            draft.points = {QPointF(start),QPointF(pos)};
        }
        break;
    }
    canvas->update();
}

void CaptureOverlay::release(QMouseEvent* event)
{
    if (event->button()!=Qt::LeftButton || drag==Idle) return;
    const auto pos = event->position().toPoint();
    dragTo(pos,event->modifiers());
    if (drag==Select && pos==start) selection = windowAt(pos);
    if (drag==Draw && (pos!=start || tool==Pen || tool==Mosaic || tool==Emoji)) record(-1,draft);
    if (drag==MoveLabel) {
        record(selected,draft);
        if (draft.tool==Emoji) selected = -1;
    }
    mosaic = {};
    drag = Idle;
    refresh();
}

void CaptureOverlay::doubleClick(QMouseEvent* event)
{
    const auto pos = event->position().toPoint();
    if (event->button()!=Qt::LeftButton || !selection.contains(pos)) return;
    if (editor->isVisible()) return commitText();
    const int label = labelAt(pos);
    if (label>=0 && marks[label].tool==Text) {
        drag = Idle;
        selectLabel(label);
        beginText(pos);
    } else complete();
}

void CaptureOverlay::key(QKeyEvent* event)
{
    if (event->key()==Qt::Key_Escape) return owner.finish();
    if (drag!=Idle) return;
    if (!editing && event->matches(QKeySequence::SelectAll)) {
        commitText();
        selection = rect();
        return refresh();
    }
    if (selection.isEmpty()) return;
    if (event->matches(QKeySequence::Undo)) history(false);
    else if (event->matches(QKeySequence::Redo) || event->keyCombination()==(Qt::CTRL | Qt::Key_Y)) history(true);
    else if (event->matches(QKeySequence::Save)) save();
    else if (event->key()==Qt::Key_Return || event->key()==Qt::Key_Enter) complete();
    else if (event->matches(QKeySequence::Copy)) {
        if (editing) QGuiApplication::clipboard()->setImage(result);
        else complete();
    } else if (!editing) {
        QPoint delta;
        switch (event->key()) {
        case Qt::Key_Left: delta = {-1,0}; break;
        case Qt::Key_Right: delta = {1,0}; break;
        case Qt::Key_Up: delta = {0,-1}; break;
        case Qt::Key_Down: delta = {0,1}; break;
        default: return;
        }
        if (rect().contains(selection.translated(delta))) {
            selection.translate(delta);
            refresh();
        }
    }
}

void CaptureOverlay::closeEvent(QCloseEvent* event)
{
    event->ignore();
    owner.finish();
}

void CaptureOverlay::complete()
{
    commitText();
    if (result.isNull()) return;
    if (editing) {
        owner.finish();
        if (!marks.isEmpty()) {
            result.setDevicePixelRatio(1);
            Q_EMIT owner.annotated(result);
        }
        return;
    }
    QGuiApplication::clipboard()->setImage(result);
    owner.finish();
    Q_EMIT owner.copied();
}

void CaptureOverlay::share()
{
    commitText();
    if (result.isNull()) return;
    owner.finish();
    Q_EMIT owner.shareRequested(result);
}

void CaptureOverlay::save()
{
    commitText();
    if (!result.isNull()) Q_EMIT saveRequested(pictureLocation());
}

bool CaptureOverlay::saveImage(const QUrl& url)
{
    if (!savePicture(url,result)) return false;
    owner.finish();
    return true;
}

void CaptureOverlay::pin()
{
    commitText();
    if (result.isNull()) return;
    auto picture = new PinnedPicture(engine(),screen(),result,selection.translated(geometry().topLeft()));
    if (!picture->rootObject()) { delete picture; return Q_EMIT owner.failed(); }
    owner.finish();
    picture->show();
    picture->requestActivate();
}

void CaptureOverlay::extract()
{
    commitText();
    if (result.isNull()) return;
    const auto origin = geometry().topLeft();
    const auto area = recognitionArea(selection.translated(origin),screen()->availableGeometry());
    Q_EMIT recognitionStarted(area.translated(-origin));
    const auto job = ++recognitionJob;
    recognized.clear();
    auto output = std::make_shared<QString>();
    auto thread = QThread::create([image=result,output] { *output = recognizeText(image); });
    connect(thread,&QThread::finished,thread,&QObject::deleteLater);
    connect(thread,&QThread::finished,this,[this,output,job] {
        if (job!=recognitionJob) return;
        recognized = *output;
        Q_EMIT recognitionFinished(recognized,!recognized.isNull());
    });
    thread->start();
}

void CaptureOverlay::copyRecognition()
{
    if (recognized.isEmpty()) return;
    QGuiApplication::clipboard()->setText(recognized);
    owner.finish();
}
} // namespace drop

#include "captureoverlay.moc"
