#include "art.h"
#include "themes.h"
#include "network/qr.h"
#include <QPainter>
#include <QMetaEnum>
#include <QUrl>
#include <QPainterPath>
#include <cmath>

namespace drop {
namespace {
QColor mix(QColor a, QColor b, double weight)
{
    return QColor::fromRgbF(std::lerp(a.redF(),b.redF(),weight),
                            std::lerp(a.greenF(),b.greenF(),weight),
                            std::lerp(a.blueF(),b.blueF(),weight));
}

QLinearGradient gradient(QPointF a, QPointF b, QColor start, QColor end)
{
    QLinearGradient g(a, b);
    g.setColorAt(0, start);
    g.setColorAt(1, end);
    return g;
}

QPixmap surface(int width, int height)
{
    QPixmap pix(width * 2, height * 2);
    pix.setDevicePixelRatio(2);
    pix.fill(Qt::transparent);
    return pix;
}

void star(QPainter& p, int x, int y, int size, QColor color)
{
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawPolygon(QPolygon{{x-size,y},{x-2,y-2},{x,y-size},{x+2,y-2},
                           {x+size,y},{x+2,y+2},{x,y+size},{x-2,y+2}});
}
} // namespace

QIcon icon(Glyph glyph, QColor color)
{
    return QIcon(QPixmap::fromImage(glyphImage(glyph,color)));
}

// A QImage can also be rendered in an OCR worker without using the GUI pixmap cache.
QImage glyphImage(Glyph glyph, QColor color)
{
    QImage pix(48,48,QImage::Format_ARGB32_Premultiplied);
    pix.setDevicePixelRatio(2);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(color, 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    auto line = [&](QPolygon points) { p.drawPolyline(points); };
    using enum Glyph;
    switch (glyph) {
    case Rectangle: p.drawRoundedRect(3,5,18,14,1.5,1.5); break;
    case Ellipse: p.drawEllipse(3,4,18,16); break;
    case Arrow:
        p.drawLine(4,20,20,4); line({{10,5},{20,4},{19,14}}); break;
    case Pencil:
        line({{4,15},{16,3},{21,8},{9,20},{3,21},{4,15}});
        p.drawLine(13,6,18,11); break;
    case Mosaic:
        for (int i=0; i<9; ++i)
            p.fillRect(3+i%3*6,3+i/3*6,5,5,i%2 ? mix(color,Qt::black,.48) : color);
        break;
    case Text:
        line({{4,8},{4,4},{20,4},{20,8}});
        p.drawLine(12,4,12,20); p.drawLine(9,20,15,20); break;
    case Emoji:
        p.drawEllipse(2,2,20,20); p.drawPoint(9,9); p.drawPoint(15,9);
        p.drawArc(7,8,10,9,205*16,130*16); break;
    case Undo: case Redo: {
        if (glyph==Redo) { p.translate(24,0); p.scale(-1,1); }
        line({{9,4},{3,10},{9,16}});
        QPainterPath path;
        path.moveTo(4,10); path.cubicTo(14,10,20,9,21,20); p.drawPath(path);
        break;
    }
    case Pin:
        line({{12,3},{21,12},{17,12},{13,16},{12,20},{4,12},{8,11},{12,7},{12,3}});
        p.drawLine(8,16,3,21); break;
    case Ocr:
        line({{3,8},{3,4},{8,4}}); line({{16,4},{21,4},{21,8}});
        line({{3,16},{3,20},{8,20}}); line({{16,20},{21,20},{21,16}});
        p.drawLine(7,9,17,9); p.drawLine(7,12,17,12); p.drawLine(7,15,13,15); break;
    case Plus: p.drawLine(5,12,19,12); p.drawLine(12,5,12,19); break;
    case Note:
        p.drawRoundedRect(4,3,16,18,3,3);
        p.drawLine(8,9,16,9); p.drawLine(8,14,13,14); break;
    case Copy:
        p.drawRoundedRect(8,8,13,13,3,3);
        line({{15,5},{15,3},{4,3},{3,4},{3,15},{5,15}}); break;
    case Open:
        line({{13,4},{20,4},{20,11}}); p.drawLine(20,4,10,14);
        line({{9,5},{5,5},{4,6},{4,19},{5,20},{18,20},{19,19},{19,15}}); break;
    case Rotate: {
        QPainterPath arc;
        arc.arcMoveTo(QRectF(3,3,18,18), -16);
        arc.arcTo(QRectF(3,3,18,18), -16, -299);
        arc.lineTo(21,9);
        p.drawPath(arc);
        line({{15,9},{21,9},{21,3}}); break;
    }
    case Start:
        p.drawPolygon(QPolygon{{6,4},{20,12},{6,20}}); break;
    case PlayFilled:
        p.setBrush(color);
        p.drawPolygon(QPolygon{{7,5},{19,12},{7,19}}); break;
    case Pause:
        p.drawLine(8,5,8,19); p.drawLine(16,5,16,19); break;
    case Stop:
        p.drawRoundedRect(5,5,14,14,3,3); break;
    case Info:
        p.drawEllipse(3,3,18,18);
        p.drawPoint(12,8); p.drawLine(12,11,12,16); break;
    case Alert:
        p.drawEllipse(2,2,20,20);
        p.setPen(QPen(color,2.5,Qt::SolidLine,Qt::RoundCap));
        p.drawLine(12,7,12,13); p.drawPoint(12,17); break;
    case Help:
        p.drawEllipse(3,3,18,18);
        p.drawArc(QRectF(9,7,6,6), 165*16, -255*16);
        p.drawLine(12,13,12,14); p.drawPoint(12,17); break;
    case Close:
        p.drawLine(6,6,18,18); p.drawLine(18,6,6,18); break;
    case Menu:
        for (int y : {5,12,19}) p.drawLine(3,y,21,y);
        break;
    case Quit:
        p.drawArc(QRectF(3,3,18,18),125*16,290*16);
        p.drawLine(12,2,12,11);
        break;
    case Clock:
        p.drawEllipse(3,3,18,18); line({{12,7},{12,12},{15,14}}); break;
    case Infinity: {
        QPainterPath loop;
        loop.moveTo(6,17);
        loop.cubicTo(10,17,14,7,18,7);
        loop.cubicTo(24,7,24,17,18,17);
        loop.cubicTo(14,17,10,7,6,7);
        loop.cubicTo(0,7,0,17,6,17);
        p.drawPath(loop);
        break;
    }
    case Network:
        p.drawRoundedRect(9,2,6,6,1.5,1.5);
        p.drawRoundedRect(2,15,6,6,1.5,1.5);
        p.drawRoundedRect(16,15,6,6,1.5,1.5);
        p.drawLine(12,8,12,11);
        line({{5,15},{5,11},{19,11},{19,15}}); break;
    case Ethernet:
        p.drawRoundedRect(2,3,20,18,3,3);
        p.drawPolygon(QPolygon{{6,7},{18,7},{18,14},{15,14},{15,17},{9,17},{9,14},{6,14}});
        for (int x : {9,12,15}) p.drawLine(x,7,x,10);
        break;
    case Wifi:
        for (int r : {5,9,13}) p.drawArc(QRectF(12-r,19-r,2*r,2*r), 45*16, 90*16);
        p.drawPoint(12,18); break;
    case Cellular:
        p.setPen(QPen(color,3,Qt::SolidLine,Qt::RoundCap));
        for (int i=0; i<4; ++i)
            p.drawLine(QPointF(4.5+i*5,19),QPointF(4.5+i*5,16-4*i));
        break;
    case Laptop:
        p.drawRoundedRect(4,4,16,13,2,2); p.drawLine(2,20,22,20); break;
    case Upload: case Download:
        if (glyph == Upload) { p.translate(0,21); p.scale(1,-1); }
        p.drawLine(12,3,12,16); line({{7,11},{12,16},{17,11}});
        p.resetTransform(); line({{4,16},{4,20},{20,20},{20,16}}); break;
    case Upgrade:
        p.drawEllipse(2,2,20,20);
        p.drawLine(12,8,12,17); line({{8,12},{12,8},{16,12}}); break;
    case SelectArea:
        line({{3,7},{3,4},{4,3},{7,3}});
        line({{17,3},{20,3},{21,4},{21,7}});
        line({{3,17},{3,20},{4,21},{7,21}});
        p.drawLine(11,3,13,3); p.drawLine(3,11,3,13);
        p.drawLine(21,10,21,11); p.drawLine(10,21,11,21);
        line({{12,12},{21,15},{17,17},{15,21},{12,12}});
        p.drawLine(17,17,21,21);
        break;
    case Trash:
        p.drawLine(3,6,21,6);
        line({{9,6},{9,3},{15,3},{15,6}});
        line({{5,6},{6,20},{7,21},{17,21},{18,20},{19,6}});
        p.drawLine(10,10,10,17); p.drawLine(14,10,14,17);
        break;
    case Check: line({{4,12},{10,18},{20,6}}); break;
    case Activity: line({{2,12},{7,12},{10,4},{14,20},{17,12},{22,12}}); break;
    case Nodes:
        p.drawLine(QPointF(10.5,7.6),QPointF(6.5,15.4));
        p.drawLine(QPointF(13.5,7.6),QPointF(17.5,15.4));
        p.drawLine(8,18,16,18);
        p.drawEllipse(QPointF(12,5),3,3);
        p.drawEllipse(QPointF(5,18),3,3);
        p.drawEllipse(QPointF(19,18),3,3);
        break;
    case People:
        p.drawEllipse(QRectF(4,4,7,7)); p.drawArc(QRectF(1,14,13,12),0,180*16);
        p.drawArc(QRectF(12,4,7,7),90*16,-180*16);
        p.drawArc(QRectF(10,14,12,12),0,90*16); break;
    case Globe:
        p.drawEllipse(QRectF(2.5,2.5,19,19));
        p.drawEllipse(QRectF(8,2.5,8,19));
        p.drawLine(3,12,21,12);
        break;
    case Chevron: line({{7,10},{12,15},{17,10}}); break;
    case File:
        p.drawPolygon(QPolygon{{5,3},{14,3},{20,9},{20,21},{5,21}});
        line({{14,3},{14,9},{20,9}}); p.drawLine(9,14,16,14); break;
    case Back:
        p.drawLine(3,12,21,12); line({{11,4},{3,12},{11,20}}); break;
    case Gear: {
        QPolygonF points;
        for (int i = 0; i < 8; ++i) {
            for (auto offset : {-0.5, -0.30, -0.16, 0.16, 0.30}) {
                double angle = (i + offset) * std::acos(-1.) / 4;
                double radius = std::abs(offset) < .2 ? 10.4 : 8.1;
                points << QPointF(12 + radius*std::cos(angle), 12 + radius*std::sin(angle));
            }
        }
        p.drawPolygon(points);
        p.drawEllipse(QPointF(12,12),3.3,3.3);
        break;
    }
    case Sun:
        p.translate(12,12);
        p.drawEllipse(-5,-5,10,10);
        for (int i=0;i<8;++i) { p.drawLine(8,0,10,0); p.rotate(45); }
        break;
    case Sunset:
        p.drawArc(QRectF(6,9,12,12),0,180*16);
        p.drawLine(2,15,22,15); p.drawLine(6,19,18,19);
        p.drawLine(12,3,12,6); p.drawLine(4,7,6,9); p.drawLine(20,7,18,9);
        break;
    case Moon: {
        QPainterPath moon;
        moon.moveTo(10,2);
        moon.cubicTo(-2,5,1,23,14,21);
        moon.cubicTo(18,20,21,17,22,13);
        moon.cubicTo(14,17,7,10,10,2);
        p.drawPath(moon);
        break;
    }
    case Link:
        p.translate(12,12); p.rotate(-45);
        p.drawLine(-4,0,4,0);
        for (int i = 0; i < 2; ++i) {
            p.drawArc(QRectF(2,-4,9,8),90*16,-180*16);
            p.drawLine(6,-4,1,-4); p.drawLine(6,4,1,4);
            p.rotate(180);
        }
        break;
    }
    p.end();
    return pix;
}

QPixmap logo(int size, const Theme* theme)
{
    auto pix = surface(size, size);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(size/40., size/40.);
    p.setPen(Qt::NoPen);
    const auto start = theme ? mix(theme->focus,Qt::white,.18) : QColor("#9377ff");
    const auto end = theme ? theme->brand.darker(110) : QColor("#5032db");
    p.setBrush(gradient({0,0},{35,40},start,end));
    p.drawRoundedRect(0,0,40,40,12,12);
    p.setBrush(Qt::white);
    p.drawPolygon(QPolygon{{6,18},{33,7},{24,33},{17,23}});
    p.setBrush(theme ? mix(start,Qt::white,.50) : QColor("#c5bbff"));
    p.drawPolygon(QPolygon{{17,23},{33,7},{20,26},{16,31}});
    return pix;
}

// Separate from the landscape so a drag can lift the plane without repainting the sky.
static QPixmap paperPlane(const Theme& t)
{
    auto result = surface(64,40);
    QPainter p(&result);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(t.brand.darker(158));
    p.drawPolygon(QPolygon{{22,23},{64,1},{27,39}});
    p.setBrush(t.focus.lighter(125));
    p.drawPolygon(QPolygon{{27,39},{32,23},{64,1}});
    p.setBrush(Qt::white);
    p.drawPolygon(QPolygon{{0,14},{64,1},{22,23}});
    p.setBrush(gradient({34,37},{57,5},t.brand,t.focus.lighter(150)));
    p.drawPolygon(QPolygon{{29,25},{64,1},{49,39}});
    return result;
}

static QPixmap emptyBox(bool inbox, const Theme& t)
{
    auto result = surface(144,96);
    QPainter p(&result);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(t.tint);
    p.drawEllipse(18,75,110,12);
    p.setBrush(mix(t.brand,t.tint,t.dark() ? .25 : .60));
    p.drawRoundedRect(34,30,76,49,7,7);
    p.drawRoundedRect(34,24,35,26,6,6);
    p.save();
    p.translate(47,20);
    p.rotate(-9);
    p.setBrush(QColor("#fffefd"));
    p.setPen(QPen(mix(t.brand,Qt::white,.80),1.6));
    p.drawRoundedRect(0,0,49,53,5,5);
    p.setPen(QPen(mix(t.brand,Qt::white,.65),2.6,Qt::SolidLine,Qt::RoundCap));
    p.drawLine(10,11,31,11); p.drawLine(10,19,37,19);
    p.restore();
    p.setPen(Qt::NoPen);
    p.setBrush(gradient({64,41},{64,82},mix(t.focus,Qt::white,.14),t.brand));
    p.drawRoundedRect(30,41,84,39,7,7);
    p.setPen(QPen(Qt::white,3,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    if (inbox) {
        p.drawLine(72,51,72,69);
        p.drawPolyline(QPolygon{{65,62},{72,69},{79,62}});
    } else p.drawLine(63,51,81,51);
    if (t.scene==Scene::Night) {
        star(p,117,23,8,"#ffbc76");
        star(p,23,36,6,t.accent);
    }
    p.setBrush(QColor("#ffdbb6")); p.drawEllipse(14,59,5,5);
    return result;
}

static QPixmap idleDevice(const Theme& t)
{
    auto pix = surface(230,154);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    const auto trim = mix(t.brand,Qt::white,.42);
    p.setBrush(t.tint); p.drawEllipse(45,8,140,140);
    p.setBrush(mix(t.tint,t.brand,.10)); p.drawEllipse(23,122,184,15);
    p.setBrush(gradient({85,22},{85,130},trim,t.brand));
    p.drawRoundedRect(48,28,134,96,9,9);
    p.setBrush(t.field); p.drawRoundedRect(54,34,122,83,5,5);
    p.setBrush(t.tint); p.drawRoundedRect(54,34,122,14,4,4);
    for (int x : {62,69,76}) {
        p.setBrush(trim); p.drawEllipse(x,40,4,4);
    }
    p.setBrush(trim); p.drawRoundedRect(32,119,166,10,5,5);
    p.setBrush(t.brand); p.drawRoundedRect(98,119,34,4,2,2);
    drawLandscape(p,QRectF(57,50,116,64),t);
    p.setBrush(t.muted);
    p.setPen(QPen(t.field,3)); p.drawEllipse(152,88,38,38);
    icon(Glyph::Stop, t.panel).paint(&p,QRect(161,97,20,20));
    if (t.scene==Scene::Night) {
        star(p,32,67,7,t.focus);
        star(p,190,25,9,"#ffb673");
    }
    p.setBrush(mix(trim,Qt::white,.35)); p.drawEllipse(198,67,7,7);
    return pix;
}

void drawMenuPanel(QPainter& p, const QRectF& bounds, const Theme& t, qreal arrowX, bool arrowBelow)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF body = bounds.adjusted(12.5,12.5,-12.5,-12.5);
    constexpr qreal radius = 13;
    p.setPen(Qt::NoPen);
    // Soft shadow also works with Qt Quick's software renderer and translucent widgets.
    for (int i=10; i>0; --i) {
        const qreal spread = i * .85;
        p.setBrush(QColor(8,8,24,qRound((t.dark() ? 2.2 : .7) * (11-i))));
        p.drawRoundedRect(body.translated(0,3).adjusted(-spread,-spread,spread,spread),
                          radius+spread,radius+spread);
    }
    QPainterPath panel;
    panel.addRoundedRect(body,radius,radius);
    if (arrowX>=0) {
        const auto tip = QPointF(arrowX,arrowBelow ? body.bottom() : body.top());
        QPainterPath caret;
        caret.moveTo(-10,0);
        caret.cubicTo(-6,0,-3,-7,0,-7);
        caret.cubicTo(3,-7,6,0,10,0);
        caret.lineTo(10,2);
        caret.lineTo(-10,2);
        caret.closeSubpath();
        if (arrowBelow) caret = QTransform::fromScale(1,-1).map(caret);
        panel = panel.united(caret.translated(tip));
    }
    p.setBrush(t.dark() ? mix(t.panel,t.ink,.045) : t.panel);
    p.setPen(QPen(mix(t.line,t.border,.6),1));
    p.drawPath(panel);
    p.restore();
}

// One small nine-slice texture covers even a full-screen pin on the software renderer.
static QImage pinShadow(int inset, bool dark)
{
    QImage image(2*inset+1,2*inset+1,QImage::Format_ARGB32_Premultiplied);
    for (int y=0; y<image.height(); ++y) {
        // A shorter falloff above the image gives the shadow a downward bias.
        const double dy = (y-inset)/(inset*(y<inset ? .6 : 1.));
        for (int x=0; x<image.width(); ++x) {
            const double dx = (x-inset)/(inset*.82);
            const double intensity = std::exp(-5*(dx*dx+dy*dy));
            image.setPixel(x,y,qRgba(0,0,0,qRound((dark ? 195 : 105)*intensity)));
        }
    }
    image.setPixel(inset,inset,0);
    return image;
}

QImage Artwork::requestImage(const QString& id,QSize* size,const QSize& requestedSize)
{
    const auto type = id.section('/',0,0);
    const auto arg = id.section('/',1,1);
    QPixmap result;
    if (const auto t = findTheme(arg)) {
        if (type=="logo") result = logo(64,t);
        else if (type=="plane") result = paperPlane(*t);
        else if (type=="pin-shadow") {
            const int inset = id.section('/',2,2).toInt();
            if (inset<1 || inset>128) return {};
            auto image = pinShadow(inset,t->dark());
            if (size) *size = image.size();
            return image;
        }
        else if (type=="menu") {
            const int width = id.section('/',2,2).toInt();
            const int height = id.section('/',3,3).toInt();
            if (width<25 || height<25 || width>1024 || height>1024) return {};
            result = surface(width,height);
            QPainter painter(&result);
            drawMenuPanel(painter,QRectF(0,0,width,height),*t,
                          id.section('/',4,4).toDouble(),id.endsWith("/bottom"));
        }
        else if (type=="box") result = emptyBox(id.endsWith("/inbox"),*t);
        else if (type=="device") result = idleDevice(*t);
        else if (type=="banner" || type=="preview") {
            const QSize bounds = requestedSize.isEmpty() ? QSize(200,88) : requestedSize;
            result = surface(bounds.width(),bounds.height());
            QPainter painter(&result);
            const int space = type=="banner" ? qMax(1,id.section('/',2,2).toInt()) : 0;
            drawLandscape(painter,QRectF(QPointF(),bounds),*t,space);
        }
    } else if (type=="logo") result = logo(64);
    else if (type=="qr") {
        auto image = qrCode(QUrl::fromPercentEncoding(id.mid(3).toUtf8()));
        image.setDevicePixelRatio(2);
        if (size) *size = image.deviceIndependentSize().toSize();
        return image;
    }
    else if (type=="icon") {
        bool ok = false;
        const int glyph = QMetaEnum::fromType<Glyph>().keyToValue(arg.toLatin1().constData(),&ok);
        if (ok) result = icon(static_cast<Glyph>(glyph),QColor("#"+id.section('/',2))).pixmap(48);
    }
    if (size) *size = result.deviceIndependentSize().toSize();
    return result.toImage();
}
} // namespace drop
