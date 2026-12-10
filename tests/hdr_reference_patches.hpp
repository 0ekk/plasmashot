#pragma once

#include "hdr_reference_frame.hpp"
#include "ui/hdr_image.hpp"
#include <QColorSpace>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QImageReader>
#include <QTemporaryDir>
#include <QtCore/qfloat16.h>
#include <QtEndian>
#include <ultrahdr_api.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>

namespace hdrtest {

// --inspect-file FILE --reference-patches consumes a cropped, upright fixture
// (at least 96x32): three equal vertical bands, no border. Left to right:
// D65 white at 203 and 1000 cd/m², then linear Display-P3 (1,0,0) with a
// 203 cd/m² reference white. Keep annotations outside the measured rectangles.
// Bounds below are half-open and rounded down in decoded native pixels. Each
// pixel must be within 4% of source Y and within 0.005 on both xy axes. The
// encoder-only control checks these tolerances independently of capture.
struct Patch { const char* name; double nits, x, y; };
constexpr Patch patches[]{
    {"white_203", 203, 0.3127, 0.3290}, {"white_1000", 1000, 0.3127, 0.3290},
    {"display_p3_red", 203 * 0.22897456, 0.6800, 0.3200},
};

// Two mismatch bits per patch: Y and xy respectively. Independent bits make
// sure a negative control fails the intended check, not just any check.
constexpr int patchMismatch = 64;
inline int measurePatches(const uhdr_raw_image_t& image, QJsonArray& results) {
    int failures = 0;
    for (int i = 0; i < 3; ++i) {
        const auto& ref = patches[i];
        const int x0 = qint64(4*i+1) * image.w / 12, x1 = qint64(4*i+3) * image.w / 12;
        const int y0 = image.h / 4, y1 = 3LL * image.h / 4;
        double sumX = 0, sumY = 0, sumZ = 0;
        qint64 badY = 0, badXY = 0;
        for (int y = y0; y < y1; ++y) {
            const auto* pixel = static_cast<const qfloat16*>(image.planes[0]) +
                                4 * (size_t(y) * image.stride[0] + x0);
            for (int x = x0; x < x1; ++x, pixel += 4) {
                // libuhdr linear RGB unity is 203 nits. BT.2020/D65 -> XYZ;
                // independent of the encoder's scRGB -> BT.2020 matrix.
                const double r = float(pixel[0])*203., g = float(pixel[1])*203., b = float(pixel[2])*203.;
                const double X = 0.63695805*r + 0.14461690*g + 0.16888098*b;
                const double Y = 0.26270021*r + 0.67799807*g + 0.05930172*b;
                const double Z = 0.02807269*g + 1.06098506*b;
                const double total = X + Y + Z;
                sumX += X; sumY += Y; sumZ += Z;
                // Test every interior pixel, not a global peak or an average
                // that could hide clipped/different-colored pixels in the ROI.
                badY += !(std::abs(Y - ref.nits) <= 0.04 * ref.nits);
                badXY += !(total > 0 && std::abs(X/total - ref.x) <= 0.005 &&
                                        std::abs(Y/total - ref.y) <= 0.005);
            }
        }
        const double sum = sumX + sumY + sumZ;
        results.append(QJsonObject{{"patch", ref.name}, {"roi_xyxy", QJsonArray{x0,y0,x1,y1}},
            {"mean_Y_nits", sumY / (qint64(x1-x0)*(y1-y0))}, {"x", sumX/sum}, {"y", sumY/sum},
            {"bad_Y_pixels", badY}, {"bad_xy_pixels", badXY}});
        failures |= ((badY ? 1 : 0) | (badXY ? 2 : 0)) << (2*i);
    }
    return failures ? patchMismatch | failures : 0;
}

// A JPEG gain map can also be decoded by libuhdr. For the checked mode
// require an HEVC still-image brand in the initial ISOBMFF FileTypeBox.
inline bool isHeic(QByteArrayView bytes) {
    if (bytes.size() < 16 || bytes.sliced(4, 4) != "ftyp") return false;
    const auto size = qFromBigEndian<quint32>(bytes.data());
    if (size < 16 || size > bytes.size() || size % 4) return false;
    for (qsizetype i = 8; i < size; i += (i == 8 ? 8 : 4)) { // skip minor_version
        const auto brand = bytes.sliced(i, 4);
        if (brand == "heic" || brand == "heix") return true;
    }
    return false;
}

inline int inspectFile(const QString& path, float minimumPeak, bool referencePatches, QPoint sample = {-1, -1}) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) { fprintf(stderr, "%s\n", qPrintable(file.errorString())); return 2; }
    auto bytes = file.readAll();
    if (referencePatches && !isHeic(bytes)) { fputs("HDR inspect: expected a gain-map HEIC\n", stderr); return 4; }
    std::unique_ptr<uhdr_codec_private_t, decltype(&uhdr_release_decoder)> decoder(uhdr_create_decoder(), uhdr_release_decoder);
    if (!decoder) return 2;
    uhdr_compressed_image_t input{bytes.data(), size_t(bytes.size()), size_t(bytes.size()),
                                 UHDR_CG_UNSPECIFIED, UHDR_CT_UNSPECIFIED, UHDR_CR_UNSPECIFIED};
    const auto check = [](uhdr_error_info_t e) {
        if (e.error_code == UHDR_CODEC_OK) return true;
        fprintf(stderr, "HDR inspect: %s\n", e.detail); return false;
    };
    auto* dec = decoder.get();
    if (!check(uhdr_dec_set_image(dec, &input)) ||
        !check(uhdr_dec_set_out_img_format(dec, UHDR_IMG_FMT_64bppRGBAHalfFloat)) ||
        !check(uhdr_dec_set_out_color_transfer(dec, UHDR_CT_LINEAR)) ||
        !check(uhdr_dec_set_out_max_display_boost(dec, 10000.f/203)) ||
        !check(uhdr_dec_probe(dec)) || !check(uhdr_decode(dec))) return 3;
    const auto* image = uhdr_get_decoded_image(dec);
    if (!image || image->fmt != UHDR_IMG_FMT_64bppRGBAHalfFloat || image->ct != UHDR_CT_LINEAR ||
        image->cg != UHDR_CG_BT_2100 || !image->planes[0] || image->stride[0] < image->w ||
        !uhdr_dec_get_gainmap_metadata(dec)) { fputs("HDR inspect: expected linear BT.2020 and a gain map\n", stderr); return 4; }
    float peak = 0;
    for (unsigned y = 0; y < image->h; ++y) {
        const auto* row = static_cast<const qfloat16*>(image->planes[0]) + size_t(y)*image->stride[0]*4;
        for (unsigned x = 0; x < image->w; ++x)
            for (int c = 0; c < 3; ++c) peak = std::max(peak, float(row[4*x+c])*203);
    }
    const int gw = uhdr_dec_get_gainmap_width(dec), gh = uhdr_dec_get_gainmap_height(dec);
    QJsonObject report{{"width", int(image->w)}, {"height", int(image->h)}, {"gain_map_width", gw},
                       {"gain_map_height", gh}, {"peak_channel_nits", std::round(double(peak)*100)/100}};
    int result = (gw == int(image->w) && gh == int(image->h) && peak >= minimumPeak) ? 0 : 5;
    if (referencePatches && result == 0) {
        if (image->w < 96 || image->h < 32) { fputs("HDR inspect: fixture must be at least 96x32\n", stderr); return 4; }
        QJsonArray metrics;
        result = measurePatches(*image, metrics);
        report.insert("reference_patches", metrics);
    }
    if (sample.x() >= 0) {
        if (sample.x() >= int(image->w) || sample.y() < 0 || sample.y() >= int(image->h)) return 2;
        auto base = QImageReader(path).read();
        if (base.size() != QSize(int(image->w), int(image->h))) return 4;
        if (base.colorSpace().isValid()) base = base.convertedToColorSpace(QColorSpace::SRgb);
        const QColor primary = base.pixelColor(sample);
        const auto *linear = static_cast<const qfloat16 *>(image->planes[0]) + 4 * (sample.y() * image->stride[0] + sample.x());
        report.insert("sdr_sample_rgb", QJsonArray{primary.red(), primary.green(), primary.blue()});
        report.insert("hdr_sample_rgb_nits", QJsonArray{203.0 * float(linear[0]), 203.0 * float(linear[1]), 203.0 * float(linear[2])});
    }
    puts(QJsonDocument(report).toJson(QJsonDocument::Compact).constData());
    return result;
}

inline int selfCheckReferencePatches() {
    // These are encoder/decoder controls, not evidence about a compositor.
    QTemporaryDir dir;
    if (!dir.isValid()) return 2;
    struct Control { const char* name; float highlight; bool srgbRed; int expected; };
    bool ok = true;
    for (const Control control : {Control{"source", 1000, false, 0},
                                  {"display-compressed", 600, false, patchMismatch | 4},
                                  {"sdr-clipped", 203, false, patchMismatch | 4},
                                  {"lost-gamut", 1000, true, patchMismatch | 32}}) {
        const QImage frame = referenceFrame(control.highlight, control.srgbRed);
        const auto path = dir.filePath(QString::fromLatin1(control.name) + ".heic");
        QString error;
        if (!hyprcapture::ui::saveHdrHeic(frame, path, &error)) {
            fprintf(stderr, "HEIC control %s: %s\n", control.name, qPrintable(error)); return 1;
        }
        const int result = inspectFile(path, 0, true);
        fprintf(stderr, "HEIC codec control %s: inspector returned %d (expected %d)\n", control.name, result, control.expected);
        ok &= result == control.expected;
    }
    return ok ? 0 : 1;
}
} // namespace hdrtest
