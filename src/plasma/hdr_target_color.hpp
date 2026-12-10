#pragma once

#include "shared/hdr_color.hpp"
#include <core/colorspace.h>
#include <memory>

namespace hyprcapture::plasma {
inline std::shared_ptr<KWin::ColorDescription> captureTargetColor(double referenceWhiteNits) {
    using namespace KWin;
    // A per-display peak here would cause KWin's perceptual shader to compress
    // highlights. BT.2020 avoids clipping P3 primaries before conversion to scRGB.
    constexpr double headroom = 65504.0 * color::scRgbNits;
    return std::make_shared<ColorDescription>(Colorimetry::BT2020,
        TransferFunction(TransferFunction::linear, 0, color::scRgbNits), referenceWhiteNits, 0, headroom, headroom);
}
} // namespace hyprcapture::plasma
