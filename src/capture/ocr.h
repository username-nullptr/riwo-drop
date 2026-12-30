#pragma once
#include <QImage>

namespace drop {
// Run on a worker thread. Null means no working local engine, empty means
// recognition succeeded but did not find text.
QString recognizeText(const QImage& image);
} // namespace drop
