#pragma once
#include <QImage>
#include <optional>

namespace drop {
// Pixel coordinates in the original screenshot. nullopt means the detector failed.
std::optional<QList<QRect>> detectText(const QImage& image);
} // namespace drop
