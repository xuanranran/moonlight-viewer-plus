#pragma once

#include <QImage>
#include <QVector>
#include <qfloat16.h>
#include <array>
#include <cmath>

namespace StatsColor {
constexpr int MinNits = 100;
constexpr int MaxNits = 4500;
constexpr int DefaultNits = 480;

inline int effectiveNits(int requested, float panelPeak)
{
    const int target = qBound(MinNits, requested, MaxNits);
    if (!std::isfinite(panelPeak) || panelPeak < 1.f)
        return qMin(target, DefaultNits);
    return int(qMin(float(target), panelPeak));
}

inline const std::array<float, 256>& linearValues()
{
    static const auto table = [] {
        std::array<float, 256> values{};
        for (int i = 0; i < 256; ++i) {
            const float s = i / 255.f;
            values[i] = s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
        }
        return values;
    }();
    return table;
}

// Composite two premultiplied sRGB layers in linear scRGB. A white channel
// at 1.0 represents 80 nits. Only the foreground uses the requested white.
inline void composite(const QImage& panel, const QImage& foreground, int targetNits,
                      float whiteNits, QVector<qfloat16>& out)
{
    const auto& lut = linearValues();
    const float fgGain = targetNits / 80.f;
    const float bgGain = (std::isfinite(whiteNits) && whiteNits >= 50.f ? whiteNits : 200.f) / 80.f;
    out.resize(panel.width() * panel.height() * 4);
    auto* dest = out.data();
    for (int y = 0; y < panel.height(); ++y) {
        const auto* back = reinterpret_cast<const QRgb*>(panel.constScanLine(y));
        const auto* front = reinterpret_cast<const QRgb*>(foreground.constScanLine(y));
        for (int x = 0; x < panel.width(); ++x) {
            const QRgb fg = qUnpremultiply(front[x]), bg = qUnpremultiply(back[x]);
            const float a = qAlpha(fg) / 255.f;
            const float b = (1.f - a) * qAlpha(bg) / 255.f;
            const float f = a * fgGain, g = b * bgGain;
            *dest++ = qfloat16(lut[qRed(fg)] * f + lut[qRed(bg)] * g);
            *dest++ = qfloat16(lut[qGreen(fg)] * f + lut[qGreen(bg)] * g);
            *dest++ = qfloat16(lut[qBlue(fg)] * f + lut[qBlue(bg)] * g);
            *dest++ = qfloat16(a + b);
        }
    }
}
} // namespace StatsColor
