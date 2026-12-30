#include "art.h"
#include "themes.h"
#include <QPainter>
#include <QPainterPath>

namespace drop {
namespace {
// A 500 x 210 postcard. Keep landmarks on the right so they also fit the drop area.
using enum Motif;

void star(QPainter& p, int x, int y, bool sparkle)
{
    p.drawEllipse(QPointF(x,y),1.55,1.55);
    if (sparkle) p.drawPolygon(QPolygon{{x-7,y},{x-1,y-1},{x,y-8},{x+1,y-1},
                                        {x+7,y},{x+1,y+1},{x,y+8},{x-1,y+1}});
}

void sky(QPainter& p, const Theme& t, bool banner)
{
    QLinearGradient backdrop(0,0,0,155);
    backdrop.setColorAt(0,t.sky);
    backdrop.setColorAt(1,t.horizon);
    p.fillRect(0,0,500,210,backdrop);

    if (t.motif==Forest) {
        for (int i=0; i<3; ++i) {
            QPainterPath veil;
            veil.moveTo(-10,52+i*34);
            veil.cubicTo(137,-52+i*68,240,166-i*21,510,-14+i*38);
            veil.lineTo(510,-20);
            veil.lineTo(-10,-20);
            QLinearGradient light(250,-14+i*31,264,70+i*20);
            light.setColorAt(0,QColor(79,239,255,0));
            light.setColorAt(1,i==1 ? QColor(119,255,149,167) : QColor(66,255,213,124));
            p.fillPath(veil,light);
        }
    } else if (t.motif==Observatory && !banner) {
        QLinearGradient tail(230,0,129,74);
        tail.setColorAt(0,QColor(162,209,255,0));
        tail.setColorAt(1,QColor(255,255,255,230));
        p.setBrush(tail);
        p.drawPolygon(QPolygon{{230,0},{129,73},{127,70}});
        p.drawEllipse(123,68,7,7);
    }
    if (t.dark()) {
        for (int i=0; i<80; ++i) {
            const int x=(137*i+47)%500, y=(i*i*13+i*7)%127;
            p.setBrush(QColor(255,253,232,120+(i*23)%135));
            star(p,x,y,i%9==3);
        }
    }

    const bool dusk = t.scene==Scene::Dusk;
    const int x = t.motif==Bridge ? 277 : t.motif==Blossom ? 273 : 257;
    const int y = dusk ? 98 : t.motif==Beacon ? 48 : 57;
    const int radius = dusk ? 50 : t.motif==City ? 26 : 32;
    QRadialGradient glow(x,y,130);
    glow.setColorAt(0,QColor(255,234,155,dusk ? 215 : 116));
    glow.setColorAt(1,QColor(255,215,160,0));
    p.fillRect(0,0,500,210,glow);
    QPainterPath disc;
    disc.addEllipse(QPointF(x,y),radius,radius);
    if (t.dark() && t.motif!=City) {
        QPainterPath shade;
        shade.addEllipse(QPointF(x+13,y-10),29,29);
        disc = disc.subtracted(shade);
    }
    QLinearGradient sun(0,y-radius,0,y+radius);
    sun.setColorAt(0,QColor("#fffef3"));
    sun.setColorAt(1,t.scene==Scene::Day ? QColor("#ffd15b") : QColor("#ffe9a5"));
    if (t.motif==City) sun.setColorAt(1,QColor("#ff8db5"));
    p.fillPath(disc,sun);
    if (t.dark()) return;

    p.setBrush(QColor(255,254,242,dusk ? 126 : 182));
    for (auto point : {QPoint(38,60),QPoint(170,94),QPoint(380,42)}) {
        p.save();
        p.translate(point);
        if (!dusk) {
            p.drawEllipse(9,-14,31,24);
            p.drawEllipse(30,-23,45,34);
        }
        p.drawRoundedRect(-8,0,108,10,5,5);
        p.drawRoundedRect(78,16,46,4,2,2);
        p.restore();
    }
    if (banner) return;
    p.setPen(QPen(t.layers[2],3,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    for (auto a : {QPoint(108,38),QPoint(138,26),QPoint(163,48)}) {
        QPainterPath bird(a);
        bird.quadTo(a+QPoint(6,-1),a+QPoint(11,5));
        bird.quadTo(a+QPoint(14,-2),a+QPoint(22,-3));
        p.drawPath(bird);
    }
    p.setPen(Qt::NoPen);
}

void pine(QPainter& p, int x, int y, int h)
{
    p.save();
    p.translate(x,y);
    p.scale(h/100.,h/100.);
    p.drawPolygon(QPolygon{{0,-100},{16,-58},{9,-61},{21,-34},{13,-36},{27,-8},
                           {4,-10},{4,1},{-4,1},{-4,-10},{-27,-8},{-13,-36},
                           {-21,-34},{-9,-61},{-16,-58}});
    p.restore();
}

void mountains(QPainter& p, const Theme& t)
{
    const auto& c = t.layers;
    p.setBrush(c[0]);
    p.drawPolygon(QPolygon{{0,85},{105,133},{192,80},{271,136},{333,97},{410,123},
                           {500,60},{500,210},{0,210}});
    p.setBrush(c[1]);
    p.drawPolygon(QPolygon{{0,152},{68,118},{193,154},{263,128},{311,89},{329,95},
                           {378,35},{451,124},{500,109},{500,210},{0,210}});
    if (t.motif==Alps) {
        p.setBrush(c[2]);
        p.drawPolygon(QPolygon{{378,35},{451,124},{411,140},{362,98},{385,85}});
        p.setBrush(Qt::white);
        p.drawPolygon(QPolygon{{151,105},{192,80},{224,103},{198,97},{189,109},{175,100}});
        p.drawPolygon(QPolygon{{280,114},{311,89},{329,95},{378,35},{433,102},{390,77},
                               {401,99},{374,82},{338,120},{350,95},{330,109},{314,102}});
    }
    p.setBrush(c[2]);
    p.drawPolygon(QPolygon{{0,134},{90,149},{190,181},{267,143},{333,160},{500,102},
                           {500,210},{0,210}});
    p.setBrush(c[3]);
    p.drawPolygon(QPolygon{{0,144},{105,173},{232,201},{352,158},{426,152},{500,134},
                           {500,210},{0,210}});
    for (int i=0; i<8; ++i) {
        pine(p,8+i*19,154+i*5,26+(i*19)%46);
        pine(p,501-i*16,147+i*5,24+(i*17)%40);
    }
    if (t.motif==Forest || t.motif==Alps) {
        for (int i=0; i<13; ++i)
            pine(p,254+i*23,224-i*4,48+(i*41)%72);
        return;
    }
    if (t.motif==Temple) {
        p.translate(370,158);
        p.drawRect(-3,-128,6,50);
        for (int i=0; i<4; ++i) {
            const int w=35+i*9, y=-85+i*25;
            p.drawRect(-w/2,y,w,27);
            QPainterPath roof;
            roof.moveTo(-w,y);
            roof.quadTo(-w+12,y+6,0,y-22);
            roof.quadTo(w-12,y+6,w,y);
            roof.quadTo(0,y+19,-w,y);
            p.drawPath(roof);
            for (int j : {-1,0,1}) p.fillRect(j*10-2,y+10,4,5,t.horizon);
        }
    } else {
        // Observatory dome, slit and telescope.
        p.translate(363,160);
        p.drawRect(-49,-51,98,58);
        p.drawEllipse(-49,-98,98,95);
        p.fillRect(-56,-53,112,7,c[1]);
        p.save();
        p.rotate(-35);
        p.fillRect(7,-105,11,56,c[1]);
        p.fillRect(16,-130,15,68,c[3]);
        p.fillRect(13,-132,21,10,c[2]);
        p.restore();
        for (int j : {-1,0,1}) p.fillRect(j*20-4,-31,8,16,t.horizon);
    }
}

void hill(QPainter& p, QColor color, int left, int bend1, int bend2, int right)
{
    QPainterPath path;
    path.moveTo(0,left);
    path.cubicTo(185,bend1,335,bend2,500,right);
    path.lineTo(500,210);
    path.lineTo(0,210);
    p.fillPath(path,color);
}

void fields(QPainter& p, const Theme& t)
{
    const auto& c = t.layers;
    hill(p,c[0],144,25,224,95);
    hill(p,c[1],110,229,76,131);
    p.setBrush(c[3]);
    if (t.motif==Windmill) {
        p.save();
        p.translate(370,83);
        p.scale(.92,.92);
        p.drawPolygon(QPolygon{{-11,-2},{11,-2},{22,61},{-22,61}});
        p.fillRect(-5,37,10,24,c[1]);
        p.drawEllipse(-13,-14,26,26);
        p.rotate(30);
        for (int i=0; i<4; ++i) {
            p.drawRect(-2,-63,4,63);
            p.drawRect(-15,-63,14,43);
            p.rotate(90);
        }
        p.setBrush(Qt::white);
        p.drawEllipse(-5,-5,10,10);
        p.restore();
    } else if (t.motif==Desert) {
        p.setBrush(c[2]);
        p.drawPolygon(QPolygon{{283,151},{330,105},{340,52},{384,52},{393,89},{407,94},
                               {414,117},{474,158}});
        p.drawPolygon(QPolygon{{430,128},{440,73},{454,73},{461,131}});
    } else {
        for (int x : {60,81,121,294,310,434,448,461})
            p.drawEllipse(x,83+(x%24),14,61);
        for (int j=0; j<3; ++j) {
            const int x=336+j*30,y=99+(j*17)%32;
            p.fillRect(x,y,34,42,t.horizon);
            p.drawPolygon(QPolygon{{x-5,y},{x+15,y-20},{x+38,y}});
            p.fillRect(x+11,y+7,9,18,c[2]);
        }
    }
    hill(p,c[2],130,83,251,125);
    hill(p,c[3],153,292,96,167);
    if (t.motif==Blossom) {
        for (int x : {20,68,482}) {
            p.fillRect(x-5,70,10,120,c[3]);
            for (int i=0; i<22; ++i) {
                const int dx=(i*37)%104-52, dy=(i*13)%44;
                p.setBrush(dy>27 ? c[1] : i%3 ? t.sky : QColor("#ffe1de"));
                p.drawEllipse(x+dx-30,18+dy+dx*dx/73,60,54);
            }
        }
        p.setBrush(QColor("#fff9ed"));
        for (int i=0; i<15; ++i)
            p.drawEllipse((i*63)%490,125+(i*23)%70,9,5);
    } else if (t.motif==Desert) {
        p.setPen(QPen(c[3],11,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        for (int x : {90,422}) {
            p.drawLine(x,95,x,188);
            p.drawPolyline(QPolygon{{x-18,117},{x-18,137},{x,137},{x+17,126},{x+17,112}});
        }
    } else if (t.motif==Wheat) {
        p.setPen(QPen(c[0],2,Qt::SolidLine,Qt::RoundCap));
        p.setBrush(c[0]);
        for (int i=0; i<21; ++i) {
            p.save();
            p.translate(i*26,222-(i*23)%19);
            p.rotate(-22+i%5*9);
            p.drawLine(0,0,0,-40);
            for (int j=0; j<3; ++j) {
                int y=-18-j*9;
                p.drawPolygon(QPolygon{{0,y},{-6,y-9},{0,y-5},{6,y-9}});
            }
            p.restore();
        }
    } else {
        p.setBrush(QColor("#fff4ad"));
        for (int i=0; i<29; ++i)
            p.drawEllipse((i*57)%495,172+(i*31)%37,5+i%3,4);
    }
}

void water(QPainter& p, const Theme& t)
{
    const auto& c = t.layers;
    p.setBrush(c[0]);
    p.drawPolygon(QPolygon{{0,97},{135,120},{187,144},{266,143},{432,99},{500,92},
                           {500,150},{0,150}});
    p.fillRect(0,142,500,68,c[1]);
    for (int i=0; i<40; ++i) {
        p.setBrush(i%3 ? c[0] : t.horizon);
        p.drawRoundedRect((i*89)%500,147+(i*31)%60,10+i%22,3,1.5,1.5);
        if (i<11) p.drawRoundedRect(225+(i*47)%46,144+i*6,19+i%4*8,3,1.5,1.5);
    }
    p.setBrush(c[3]);
    if (t.motif==Sailboats) {
        for (int x : {162,362}) {
            p.save();
            p.translate(x,x==162 ? 146 : 166);
            if (x==162) p.scale(.58,.58);
            p.drawPolygon(QPolygon{{-59,-13},{55,-13},{39,2},{-42,2}});
            p.drawRect(-2,-119,4,108);
            p.setBrush(Qt::white);
            p.drawPolygon(QPolygon{{-6,-113},{-6,-19},{-59,-19}});
            p.setBrush(QColor("#ff7754"));
            p.drawPolygon(QPolygon{{7,-99},{48,-19},{7,-19}});
            p.restore();
        }
    } else if (t.motif==Beacon) {
        p.drawPolygon(QPolygon{{275,176},{325,142},{389,109},{500,140},{500,185}});
        p.drawPolygon(QPolygon{{355,139},{365,56},{392,56},{402,134}});
        p.fillRect(359,51,39,8,c[3]);
        p.fillRect(365,33,27,19,c[3]);
        p.fillRect(371,37,15,14,QColor("#ffecad"));
        p.drawPolygon(QPolygon{{356,33},{378,18},{400,33}});
        QLinearGradient beam(374,47,139,102);
        beam.setColorAt(0,QColor(255,241,171,215));
        beam.setColorAt(1,QColor(255,241,171,0));
        p.setBrush(beam);
        p.drawPolygon(QPolygon{{377,37},{377,50},{118,149},{118,128}});
    } else if (t.motif==Bridge) {
        p.fillRect(0,124,500,8,c[3]);
        for (int x : {121,379}) {
            p.drawRect(x-7,42,14,120);
            p.drawRect(x-17,152,34,12);
        }
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(c[3],4));
        QPainterPath cable;
        cable.moveTo(-8,108);
        cable.quadTo(57,105,121,48);
        cable.quadTo(250,183,379,48);
        cable.quadTo(434,108,508,108);
        p.drawPath(cable);
        p.setPen(QPen(c[3],2));
        for (int x=13; x<500; x+=18) {
            const int dx=qAbs(x-250);
            const int y=dx<129 ? 115-dx*dx/248 : 108-(250-dx)*(250-dx)/244;
            p.drawLine(x,y,x,125);
        }
        p.setPen(Qt::NoPen);
    } else {
        for (int i=0; i<21; ++i) {
            const int x=i*25, y=75+(i*17)%54;
            p.fillRect(x,y,28,144-y,c[2]);
        }
        for (int i=0; i<14; ++i) {
            const int x=i*38, y=i==10 ? 39 : 78+(i*31)%57;
            p.fillRect(x,y,39,147-y,c[3]);
            p.fillRect(x+5,y-8,18,9,c[3]);
            p.fillRect(x+9,y-25,3,22,c[3]);
            for (int j=0; j<3; ++j) {
                const auto light=(i+j)%3 ? t.horizon : QColor("#ffcb87");
                for (int k=y+6; k<137; k+=11)
                    if ((k+j)%4) p.fillRect(x+6+10*j,k,5,5,light);
                p.fillRect(x+6+10*j,151,5,6+(j+i*19)%28,c[2]);
            }
        }
    }
    hill(p,c[3],167,247,227,176);
}

// Extend the night sky through the gap between the actions and the postcard.
// Only the ribbons and distant ridges stretch. Stars keep their original size.
void extendSky(QPainter& p, const Theme& t, qreal freeWidth)
{
    if (!t.dark() || freeWidth<=500) return;
    p.translate(500-freeWidth,0);
    const qreal span = freeWidth-340;
    const qreal fade = qMin(1.,(freeWidth-500)/200.);
    if (t.motif==Forest) {
        p.save();
        p.scale(span/700.,1);
        auto wash = [](QColor color) {
            QLinearGradient g(0,0,700,0);
            auto clear = color;
            clear.setAlpha(0);
            g.setColorAt(0,clear);
            g.setColorAt(.55,color);
            g.setColorAt(1,clear);
            return g;
        };
        QPainterPath ribbon;
        ribbon.moveTo(0,132);
        ribbon.cubicTo(208,96,294,-48,532,8);
        ribbon.quadTo(619,24,700,-6);
        ribbon.cubicTo(515,106,436,-92,180,86);
        p.setOpacity(.23*fade);
        p.fillPath(ribbon,wash(t.focus));
        p.setOpacity(.12*fade);
        p.fillPath(ribbon.translated(0,32),wash(t.focus));
        p.setOpacity(.31*fade);
        p.setBrush(wash(t.layers[0]));
        p.drawPolygon(QPolygon{{0,210},{110,187},{184,190},{270,161},{321,177},{381,160},
                               {420,167},{500,119},{532,130},{613,82},{700,146},{700,210}});
        p.setBrush(wash(t.layers[3]));
        p.setOpacity(.58*fade);
        p.drawPolygon(QPolygon{{89,210},{338,185},{402,196},{498,151},{535,162},
                               {600,132},{644,147},{700,115},{700,210}});
        p.restore();
    }
    p.setBrush(t.ink);
    for (int i=0; i<span/60; ++i) {
        const int x=45+i*54, y=12+(i*37)%78;
        p.setOpacity(fade*(.36+(i%4)*.12));
        star(p,x,y,i%5==2);
    }
}
} // namespace

void drawLandscape(QPainter& p, const QRectF& bounds, const Theme& t, int bannerSpace)
{
    if (bounds.isEmpty()) return;
    const bool banner = bannerSpace>0;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    QPainterPath area;
    const int radius = banner ? 18 : 9;
    area.addRoundedRect(bounds,radius,radius);
    p.setClipPath(area);
    // Crop around the centre in thumbnails. The banner extends the sky to
    // the left under the controls without stretching the illustration.
    const qreal scale = banner ? bounds.height()/210. :
                               qMax(bounds.width()/500.,bounds.height()/210.);
    const qreal width = bounds.width()/scale;
    p.translate(bounds.center());
    p.scale(scale,scale);
    p.translate(banner ? width/2-500 : -250,-105);
    const qreal freeWidth = bannerSpace/scale;
    const qreal compact = qBound(0.,(400-freeWidth)/100.,1.);
    if (banner) {
        QLinearGradient background(500-width,0,0,0);
        background.setColorAt(0,t.hover);
        background.setColorAt(1,t.tint);
        p.fillRect(QRectF(500-width,0,width,210),background);
        p.translate(44*compact,0);
    }
    p.save();
    if (banner) p.setClipRect(0,0,500,210,Qt::IntersectClip);
    sky(p,t,banner);
    switch (t.motif) {
    case Alps: case Temple: case Observatory: case Forest:
        mountains(p,t); break;
    case Windmill: case Blossom: case Desert: case Wheat:
        fields(p,t); break;
    case Sailboats: case Bridge: case Beacon: case City:
        water(p,t); break;
    }
    p.restore();
    if (banner) {
        QLinearGradient mist(0,0,200+53*compact,0);
        mist.setColorAt(0,t.tint);
        mist.setColorAt(.22,t.tint);
        auto clear = t.tint;
        clear.setAlpha(0);
        mist.setColorAt(1,clear);
        p.fillRect(0,0,500,210,mist);
        extendSky(p,t,freeWidth);
    }
    p.restore();
}
} // namespace drop
