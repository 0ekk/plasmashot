#pragma once

#include "shared/config.hpp"
#include <QImage>
#include <QString>

namespace hyprcapture::plasma {
CaptureDefaults plasmaOutputDefaults();
QString plasmaOutputPath(const CaptureDefaults &defaults, const FilenameMetadata &metadata, bool heic, bool displaySet);
void applyPlasmaWatermark(QImage &sdr, QImage &hdr, float referenceWhiteNits, const CaptureDefaults &defaults);
}
