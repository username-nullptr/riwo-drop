#include "qr.h"
#include "qrcodegen.hpp"
#include <QPainter>

namespace drop {
QImage qrCode(const QString& link)
{
    using qrcodegen::QrCode;
    const auto qr = QrCode::encodeText(link.toUtf8().constData(), QrCode::Ecc::MEDIUM);
    constexpr int side = 328;
    const int n = qr.getSize();
    const int unit = side / (n+8); // Leave at least four white modules on each side.
    const int margin = (side-n*unit)/2;
    QImage result(side,side,QImage::Format_RGB32);
    result.fill(Qt::white);
    QPainter p(&result);
    p.translate(margin,margin);
    const QColor ink("#231e42");
    for (int y=0; y<n; ++y)
        for (int x=0; x<n; ++x)
            if (qr.getModule(x,y)) p.fillRect(x*unit,y*unit,unit,unit,ink);
    return result;
}
} // namespace drop
