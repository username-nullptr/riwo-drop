#pragma once
#include <QImage>
#include <QSet>
#include <optional>

namespace drop {
// Pixel coordinates in the original screenshot. nullopt means the detector failed.
// Supply a set to keep ambiguous short labels for confidence checks by
// the line reader. Without it the detector omits these as in the hybrid path.
std::optional<QList<QRect>> detectText(const QImage& image, QSet<QRect>* ambiguous = nullptr);
void filterIcons(const QImage& image, QList<QRect>& boxes, QSet<QRect>* ambiguous = nullptr);
bool shortLabel(const QImage& image, QRect box, const QList<QRect>& boxes);
int leadingIconEnd(const QImage& crop);
void filterToolSymbols(const QImage& crop, QRect box, QSize screen, QString& text, float confidence);
} // namespace drop
