#include "plasma_hdr_roundtrip.hpp"
#include "hdr_reference_patches.hpp"
#include "ui/annotation_editor.hpp"
#include <QApplication>
#include <QBuffer>
#include <QImageReader>
#include <QMouseEvent>
#include <QSpinBox>
#include <QToolButton>

using namespace hyprcapture;
namespace {
bool fail(const char *stage) { qWarning("HDR round trip: %s", stage); return false; }

// The 32x32 exclusion markers sit wholly inside the first two checked ROIs.
// Compare every pixel in each ROI, not merely the brightest channel or center.
template<class Check> bool checkBands(Check check) {
    for (int i = 0; i < 3; ++i)
        for (int y = 32; y < 96; ++y)
            for (int x = 32 + 128*i; x < 96 + 128*i; ++x)
                if (!check(x, y)) return false;
    return true;
}
bool sdrBands(const QImage &actual, const QImage &expected) {
    if (actual.size() != expected.size()) return false;
    return checkBands([&](int x, int y) {
        const QColor a = actual.pixelColor(x,y), b = expected.pixelColor(x,y);
        return std::abs(a.red()-b.red()) <= 6 && std::abs(a.green()-b.green()) <= 6 &&
               std::abs(a.blue()-b.blue()) <= 6 && a.alpha() == 255;
    });
}
bool darkStroke(const QImage &sdr) {
    // Check the flat opaque interior and nearby untouched white, including both sides.
    for (int y = 108; y < 113; ++y) for (int x = 50; x <= 78; ++x) {
        const QColor c = sdr.pixelColor(x,y);
        if (std::max({c.red(), c.green(), c.blue()}) > 55 || c.alpha() != 255) return false;
    }
    return sdr.pixelColor(26,110).green() > 160 && sdr.pixelColor(102,110).green() > 160;
}
bool inspectDecoded(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    QByteArray bytes = file.readAll();
    if (!hdrtest::isHeic(bytes)) return false;
    uhdr_compressed_image_t data{bytes.data(), size_t(bytes.size()), size_t(bytes.size()),
        UHDR_CG_UNSPECIFIED, UHDR_CT_UNSPECIFIED, UHDR_CR_UNSPECIFIED};
    std::unique_ptr<uhdr_codec_private_t, decltype(&uhdr_release_decoder)> decoder(uhdr_create_decoder(), uhdr_release_decoder);
    auto *d = decoder.get();
    const auto ok = [](uhdr_error_info_t e) {
        if (e.error_code == UHDR_CODEC_OK) return true;
        qWarning("HDR round trip: decoder: %s", e.detail); return false;
    };
    if (!d || !ok(uhdr_dec_set_image(d, &data)) || !ok(uhdr_dec_set_out_img_format(d, UHDR_IMG_FMT_64bppRGBAHalfFloat)) ||
        !ok(uhdr_dec_set_out_color_transfer(d, UHDR_CT_LINEAR)) || !ok(uhdr_dec_set_out_max_display_boost(d, 10000.F/203)) ||
        !ok(uhdr_dec_probe(d)) || !ok(uhdr_decode(d))) return false;
    const auto *im = uhdr_get_decoded_image(d);
    const auto *meta = uhdr_dec_get_gainmap_metadata(d);
    if (!im || im->w != 384 || im->h != 128 || im->cg != UHDR_CG_BT_2100 || im->ct != UHDR_CT_LINEAR ||
        im->fmt != UHDR_IMG_FMT_64bppRGBAHalfFloat || !im->planes[0] || im->stride[0] < im->w || !meta ||
        meta->hdr_capacity_max <= 3 || uhdr_dec_get_gainmap_width(d) != 384 || uhdr_dec_get_gainmap_height(d) != 128) return false;
    QJsonArray patches;
    const int status = hdrtest::measurePatches(*im, patches);
    qInfo().noquote() << "HDR decoded reference patches:" << QJsonDocument(patches).toJson(QJsonDocument::Compact);
    if (status) return false;
    for (int y = 108; y < 113; ++y) for (int x = 50; x <= 78; ++x) {
        const auto *p = static_cast<const qfloat16 *>(im->planes[0]) + (y*im->stride[0] + x)*4;
        for (int c = 0; c < 3; ++c) if (!(float(p[c])*203 >= 0 && float(p[c])*203 < 20)) return false;
    }
    return true;
}
}

bool checkAnnotatedHdrFrame(const QImage &frame, double white, QByteArray *verifiedPng) {
    const QImage expected = hdrtest::referenceFrame();
    if (frame.format() != QImage::Format_RGBA16FPx4 || frame.size() != expected.size() ||
        frame.colorSpace() != QColorSpace(QColorSpace::SRgbLinear) || !(std::abs(white - 203) < 0.1)) return fail("unexpected frame metadata");
    if (!checkBands([&](int x, int y) {
        const auto *p = reinterpret_cast<const qfloat16 *>(frame.constScanLine(y)) + 4*x;
        const auto *q = reinterpret_cast<const qfloat16 *>(expected.constScanLine(y)) + 4*x;
        for (int c = 0; c < 3; ++c) if (!(std::abs(float(p[c])-float(q[c])) <= std::max(.025F, .04F*std::abs(float(q[c]))))) return false;
        return float(p[3]) == 1;
    })) return fail("filtered linear pixels differ from known patch underlay");
    const auto sdr = ui::hdrToSdr(frame, white), expectedSdr = ui::hdrToSdr(expected, 203);
    if (!sdrBands(sdr, expectedSdr)) return fail("SDR preview differs from known underlay");
    for (int x : {64,192,320}) {
        const auto *p = reinterpret_cast<const qfloat16 *>(frame.constScanLine(64)) + 4*x;
        qInfo("HDR capture sample x=%d scRGB=(%.4f %.4f %.4f) SDR=(%d %d %d)", x, float(p[0]),float(p[1]),float(p[2]),
              sdr.pixelColor(x,64).red(), sdr.pixelColor(x,64).green(), sdr.pixelColor(x,64).blue());
    }

    // An unmapped widget and direct local events avoid creating a visible KWin
    // window or processing unrelated compositor events inside the acquisition probe.
    AnnotationEditor editor;
    editor.setHdrEnabled(true);
    editor.setImage(sdr);
    editor.setImageDisplayRect(frame.rect());
    auto *pen = editor.findChild<QToolButton *>("annotationTool5");
    auto *ink = editor.findChild<QToolButton *>("annotationColor202020");
    auto *width = editor.findChild<QSpinBox *>("annotationWidth");
    auto *canvas = editor.findChild<QWidget *>("annotationCanvas");
    if (!pen || !ink || !width || !canvas) return fail("missing editor controls");
    pen->click(); ink->click(); width->setValue(12);
    const auto mouse = [canvas](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons held) {
        QMouseEvent event(type, at, at, at, button, held, Qt::NoModifier);
        QApplication::sendEvent(canvas, &event);
    };
    mouse(QEvent::MouseButtonPress, {40,110}, Qt::LeftButton, Qt::LeftButton);
    mouse(QEvent::MouseMove, {88,110}, Qt::NoButton, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, {88,110}, Qt::LeftButton, Qt::NoButton);
    const QImage edited = editor.resultImage(), hdr = editor.resultImageOn(frame);
    if (!darkStroke(edited) || !sdrBands(edited, expectedSdr)) return fail("SDR edit misplaced or contaminated");
    QBuffer png;
    if (!png.open(QIODevice::WriteOnly) || !edited.save(&png, "PNG")) return fail("PNG encode");
    const QImage pngPixels = QImage::fromData(png.data(), "PNG");
    if (!darkStroke(pngPixels) || !sdrBands(pngPixels, expectedSdr)) return fail("SDR PNG payload mismatch");
    QTemporaryDir privateDir;
    QString error;
    const auto file = privateDir.filePath("annotated.heic");
    if (!privateDir.isValid() || !ui::saveHdrHeic(hdr, file, &error, edited)) {
        qWarning().noquote() << "HDR round trip: HEIC encode:" << error; return false;
    }
    auto base = QImageReader(file).read();
    if (base.colorSpace().isValid()) base = base.convertedToColorSpace(QColorSpace::SRgb);
    if (!sdrBands(base, expectedSdr) || !darkStroke(base)) return fail("decoded HEIC SDR base mismatch");
    if (!inspectDecoded(file)) return fail("decoded HEIC HDR reconstruction mismatch");
    if (verifiedPng) *verifiedPng = png.data();
    return true;
}
