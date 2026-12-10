#pragma once

#include <QColorSpace>
#include <QImage>
#include <QtCore/qfloat16.h>
#include <array>

namespace hdrtest {
// Shared source for the Wayland test client and the codec-only controls. Color
// expectations in the inspector are independent XYZ values, not these pixels.
inline QImage referenceFrame(float highlightNits = 1000, bool srgbRed = false) {
    QImage frame(384, 128, QImage::Format_RGBA16FPx4);
    frame.setColorSpace(QColorSpace::SRgbLinear);
    const std::array<float, 3> red = srgbRed ? std::array<float, 3>{0.22897456F / 0.21263901F, 0, 0}
        : std::array<float, 3>{1.22494018F, -0.04205695F, -0.01963755F};
    for (int y = 0; y < frame.height(); ++y) {
        auto *row = reinterpret_cast<qfloat16 *>(frame.scanLine(y));
        for (int x = 0; x < frame.width(); ++x, row += 4) {
            for (int c = 0; c < 3; ++c) {
                const float nits = x < 128 ? 203 : x < 256 ? highlightNits : 203 * red[c];
                row[c] = qfloat16(nits / 80);
            }
            row[3] = qfloat16(1.f);
        }
    }
    return frame;
}
} // namespace hdrtest
