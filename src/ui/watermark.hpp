#pragma once

#include "shared/config.hpp"

#include <QImage>

namespace hyprcapture::ui {

struct Watermark {
    QImage image;
    QPoint position;
};
Watermark prepareWatermark(const QSize& target, const CaptureDefaults& defaults);
void paintWatermark(QImage& image, const Watermark& watermark);
void applyWatermark(QImage& image, const CaptureDefaults& defaults);

} // namespace hyprcapture::ui
