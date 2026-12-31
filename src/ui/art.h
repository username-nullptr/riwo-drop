#pragma once
#include <QIcon>
#include <QQuickImageProvider>

namespace drop {
Q_NAMESPACE
struct Theme;
enum class Glyph {
    Plus, Note, Copy, Open, Rotate, Stop, Start, Pause, Help, Close, Clock, Infinity, Network, Ethernet, Wifi, Cellular,
    Laptop, Download, Upload, Upgrade, Check, Activity, People, Chevron, File, Link,
    Gear, Back, Sun, Sunset, Moon, Info, Menu, Quit, SelectArea, Trash, Globe, PlayFilled, Nodes, Alert,
    Rectangle, Ellipse, Arrow, Pencil, Mosaic, Text, Emoji, Undo, Redo, Pin, Ocr
};
Q_ENUM_NS(Glyph)
QIcon icon(Glyph glyph, QColor color = QColor("#615b76"));
QImage glyphImage(Glyph glyph, QColor color);
QPixmap logo(int size, const Theme* theme = nullptr);
// A positive bannerSpace reserves the right end of the drop area for the artwork.
void drawLandscape(QPainter& painter, const QRectF& bounds, const Theme& theme, int bannerSpace = 0);
void drawMenuPanel(QPainter& painter, const QRectF& bounds, const Theme& theme,
                   qreal arrowX = -1, bool arrowBelow = false);

class Artwork final : public QQuickImageProvider {
public:
    Artwork() : QQuickImageProvider(QQuickImageProvider::Image) {}
    QImage requestImage(const QString& id,QSize* size,const QSize& requestedSize) override;
};
} // namespace drop
