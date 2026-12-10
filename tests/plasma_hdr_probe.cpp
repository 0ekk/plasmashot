// Test only, never installed: no IPC API, frame serialization, clipboard or file
// destination. The host property is set only by our isolated HDR test compositor.
#include "plasma/hdr_capture.hpp"
#include "plasma/editor.hpp"
#include "plasma/capture_authority.hpp"
#include <QCryptographicHash>
#include <QColorSpace>
#include <QProcess>
#include <core/backendoutput.h>
#include <core/output.h>
#include <effect/effect.h>
#include <effect/effecthandler.h>
#include <window.h>
#include <workspace.h>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>
#include <QtCore/qfloat16.h>

namespace KWin {
static bool fixtureHost() {
    const auto screens = effects->screens();
    if (!QCoreApplication::instance()->property("hcIsolatedHdrFixture").toBool() || screens.size() != 1) return false;
    auto *out = screens.front();
    if (!out || out->name() != "HC-HDR-0" || out->pixelSize() != QSize(384,128) || out->scale() != 1) return false;
    auto *backend = out->backendOutput();
    if (!backend || !backend->highDynamicRange()) return false;
    const auto &description = backend->colorDescription();
    return description && std::abs(description->referenceLuminance()-203) < .1 &&
        std::abs(description->maxHdrLuminance().value_or(0)-600) < .1;
}
class HdrProbe final : public Effect {
    QElapsedTimer elapsed;
    QTimer poll;
    enum Phase { LocateMarkers, MeasureMarkers, VerifyExclusion } phase = LocateMarkers;
    QPointer<Window> parentMarker, childMarker;
    hyprcapture::plasma::CaptureAuthority authority;
    hyprcapture::plasma::CaptureLease lease;
    QString diagnostic;
    const QRect scrollRegion{45, 47, 269, 37}; // Includes both markers and three distinct reference bands.
    QImage scrollWithoutEditor;
    static bool visiblePattern(const QImage &im, const QPoint &origin = {}) {
        if (im.format() != QImage::Format_RGBA16FPx4 || !QRect(origin, im.size()).contains(QRect(56, 64, 145, 1))) return false;
        const auto *row = reinterpret_cast<const qfloat16 *>(im.constScanLine(64 - origin.y()));
        // Check both halves of both real xdg_toplevels before enabling policy.
        const auto matches = [&](int x, bool r, bool g, bool b) {
            const bool expected[]{r,g,b};
            for (int c=0;c<3;++c) {
                float v = float(row[4*(x-origin.x())+c]);
                if (expected[c] ? !(v > 1.0F) : !(v < .5F)) return false;
            }
            return true;
        };
        return matches(56,false,true,false) && matches(72,false,true,true) &&
               matches(184,false,false,true) && matches(200,true,false,true);
    }
    bool checkCursor(LogicalOutput *output, Window *window, const hyprcapture::plasma::HdrCaptureResult &plain) {
        using namespace hyprcapture::plasma;
        const QPoint origin = window->frameGeometry().topLeft().toPoint() + QPoint(4, 5);
        // Sample the fixed reference image outside the two animated marker windows.
        const QPoint desktopOrigin(12, 10);
        FrozenCursor cursor{QImage(12, 10, QImage::Format_RGBA8888), {3, 7}, QRectF(desktopOrigin, QSize(12, 10))};
        cursor.image.fill(Qt::transparent);
        cursor.image.setColorSpace(QColorSpace::SRgb);
        cursor.image.setPixelColor(2, 2, Qt::white);
        cursor.image.setPixelColor(9, 7, QColor(255, 0, 0, 128));
        const auto withCursor = captureHdrOutput(output, cursor);
        cursor.geometry.moveTopLeft(origin);
        EditorFrame baseline, selected;
        QString error;
        if (withCursor.image.isNull() || !captureWindowFrame(window, "transparent", false, false, baseline, error) ||
            !captureWindowFrame(window, "transparent", false, false, selected, error, cursor)) {
            qWarning() << "Cursor render failed" << withCursor.error << error;
            return false;
        }
        const auto matches = [&](const QImage &before, const QImage &after, QPoint at) {
            if (before.format() != QImage::Format_RGBA16FPx4 || after.format() != before.format()) return false;
            for (QPoint offset : {QPoint(2, 2), QPoint(9, 7), QPoint(6, 4)}) {
                const QPoint p = at + offset;
                if (!after.rect().contains(p) || before.size() != after.size()) return false;
                const auto *src = reinterpret_cast<const qfloat16 *>(before.constScanLine(p.y())) + 4 * p.x();
                const auto *dst = reinterpret_cast<const qfloat16 *>(after.constScanLine(p.y())) + 4 * p.x();
                const bool white = offset.x() == 2;
                const float alpha = white ? 1.f : offset.x() == 9 ? 128.f / 255 : 0.f;
                const float outAlpha = alpha + float(src[3]) * (1 - alpha);
                if (std::abs(float(dst[3]) - outAlpha) > .001f) {
                    qWarning() << "Incorrect cursor alpha" << p << float(dst[3]) << "expected" << outAlpha;
                    return false;
                }
                for (int c = 0; c < 3; ++c) {
                    const float ink = (white || c == 0) ? 203.f / 80 : 0.f;
                    const float expected = outAlpha ? (ink * alpha + float(src[c]) * float(src[3]) * (1 - alpha)) / outAlpha : 0.f;
                    if (std::abs(float(dst[c]) - expected) > .005f) {
                        qWarning() << "Incorrect scRGB cursor sample" << p << c << float(dst[c]) << "expected" << expected << "over" << float(src[c]);
                        return false;
                    }
                }
            }
            return true;
        };
        return matches(plain.image, withCursor.image, desktopOrigin) && matches(baseline.hdr, selected.hdr, origin - selected.logicalGeometry.topLeft());
    }
    bool checkScroll(LogicalOutput *output) {
        using namespace hyprcapture::plasma;
        const qint64 fixturePid = QCoreApplication::applicationPid();
        const auto withMarkers = captureScrollRegion(output, scrollRegion, true, fixturePid);
        const auto withoutMarkers = captureScrollRegion(output, scrollRegion, true, parentMarker->pid());
        // Stock translucency animates the two markers between renders. Recognize both patterns
        // here and compare every background pixel once the controls have been excluded.
        if (withMarkers.image.size() != scrollRegion.size() || !visiblePattern(withMarkers.image, scrollRegion.topLeft()) ||
            withoutMarkers.image == withMarkers.image || withoutMarkers.image.format() != QImage::Format_RGBA16FPx4 ||
            std::abs(withoutMarkers.referenceWhiteNits - 203) >= .1) {
            qWarning() << "Scroll marker control" << withMarkers.image.size() << withMarkers.error << withoutMarkers.error;
            return false;
        }
        scrollWithoutEditor = withoutMarkers.image;

        const QRect local(3, 5, 23, 15); // Cross the selected window's blue/magenta boundary.
        EditorFrame frame;
        QString error;
        if (!captureWindowFrame(childMarker, "transparent", false, false, frame, error)) return false;
        const auto selected = captureScrollWindow(childMarker, local, "transparent", false, false, true, fixturePid);
        return selected.image == frame.hdr.copy(local) && selected.referenceWhiteNits == frame.referenceWhiteNits &&
            captureScrollWindow(childMarker, local, "transparent", false, false, true, parentMarker->pid()).image.isNull() &&
            captureScrollWindow(nullptr, local, "real", false, false, true, fixturePid).image.isNull() &&
            captureScrollRegion(output, scrollRegion, true, 0).image.isNull() &&
            captureScrollRegion(output, scrollRegion.translated(-46, 0), true, fixturePid).image.isNull();
    }
    bool checkExport(const hyprcapture::plasma::HdrCaptureResult &result) {
        // Keep the editor/codec out of KWin. Only this verified synthetic host
        // can send a fixed-size frame to the fixed, build-local test executable.
        // The invoking session receives verdicts and numbers, never pixel data.
        const QImage &im = result.image;
        if (im.size() != QSize(384,128) || im.format() != QImage::Format_RGBA16FPx4 || im.bytesPerLine() != 384*8 ||
            im.colorSpace() != QColorSpace(QColorSpace::SRgbLinear) || !(std::abs(result.referenceWhiteNits-203) < .1)) return false;
        QProcess child;
        child.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        child.start(QString::fromLocal8Bit(HC_TEST_VERIFIER), {QStringLiteral("--verify-private-frame")});
        if (!child.waitForStarted(1500) || child.write(reinterpret_cast<const char *>(im.constBits()), im.sizeInBytes()) != im.sizeInBytes()) return false;
        child.closeWriteChannel();
        if (!child.waitForFinished(8000) || child.exitStatus() != QProcess::NormalExit || child.exitCode() != 0) return false;
        // The verifier is gone. Require the actual compositor seat to accept its
        // verified PNG; a separate Wayland client checks the offered payload.
        const QByteArray png = child.readAllStandardOutput();
        const QString error = authority.publishImage(lease.generation, png);
        if (!error.isEmpty()) { qWarning().noquote() << "Clipboard commit:" << error; return false; }
        qInfo().noquote() << "HC_HDR_PNG_SHA256=" + QCryptographicHash::hash(png, QCryptographicHash::Sha256).toHex();
        return true;
    }
    void finish(bool ok, const QString &message) {
        poll.stop();
        if (ok) qInfo("HC_HDR_ROUNDTRIP_OK");
        else qWarning().noquote() << "HC_HDR_ROUNDTRIP_FAIL:" << message;
    }
    void step() {
        if (!fixtureHost()) { finish(false,"lost isolated HDR output"); return; }
        if (elapsed.elapsed() >= 15000) { finish(false,"timeout: " + diagnostic); return; }
        if (phase == LocateMarkers) {
            for (auto *window : workspace()->windows()) {
                if (window->isDeleted()) continue;
                if (window->captionNormal() == "HC exclusion parent") parentMarker = window;
                if (window->captionNormal() == "HC exclusion transient") childMarker = window;
            }
            diagnostic = "waiting for both mapped xdg markers";
            if (!parentMarker || !childMarker) return;
            if (childMarker->transientFor() != parentMarker || parentMarker->excludeFromCapture() || childMarker->excludeFromCapture()) {
                finish(false,"invalid transient or unexpected initial exclusion"); return;
            }
            if (workspace()->activeWindow() != childMarker) {
                workspace()->activateWindow(childMarker, true);
                return;
            }
            if (!effects->loadEffect(QStringLiteral("translucency"))) { finish(false,"could not load stock translucency"); return; }
            workspace()->activateWindow(nullptr);
            lease = authority.begin();
            if (!lease.peer) { finish(false,"session guard unavailable"); return; }
            parentMarker->move({48,48}); childMarker->move({176,48});
            phase = MeasureMarkers;
            return;
        }
        if (!parentMarker || !childMarker || childMarker->transientFor() != parentMarker) {
            finish(false,"marker windows disappeared or lost their transient relation"); return;
        }
        if (!effects->isEffectActive(QStringLiteral("translucency"))) {
            diagnostic = QStringLiteral("stock translucency not active during HDR capture");
            return;
        }
        const auto result = hyprcapture::plasma::captureHdrOutput(effects->screens().front());
        if (phase == MeasureMarkers) {
            diagnostic = result.error.isEmpty() ? QStringLiteral("unexcluded controls missing from reference ROIs") : result.error;
            if (!visiblePattern(result.image)) return;
            if (!checkCursor(effects->screens().front(), childMarker, result)) { finish(false, "cursor white or source-over in native scRGB"); return; }
            qInfo("HC_HDR_CURSOR_OK frozen output and selected window, 203-nit white and half-alpha red");
            qInfo("HC_HDR_BOTH_MARKERS_VISIBLE");
            if (!checkScroll(effects->screens().front())) { finish(false, "native scroll region, selected window or editor exclusion"); return; }
            parentMarker->setExcludeFromCapture(true);
            // Explicitly exercise ancestor exclusion as well as KWin's normal
            // propagation: this child is not independently marked for exclusion.
            childMarker->setExcludeFromCapture(false);
            phase = VerifyExclusion;
            return;
        }
        if (!parentMarker->excludeFromCapture() || childMarker->excludeFromCapture() || !result.error.isEmpty()) {
            finish(false,"filtered capture: " + result.error); return;
        }
        const auto fresh = hyprcapture::plasma::captureScrollRegion(effects->screens().front(), scrollRegion, true, QCoreApplication::applicationPid());
        if (fresh.image != scrollWithoutEditor || fresh.image != result.image.copy(scrollRegion)) {
            finish(false, "successive scroll frame includes the protected parent or transient"); return;
        }
        qInfo("HC_HDR_SCROLL_OK source-local window, 203-nit scRGB, editor and transient excluded, fresh protected frame");
        finish(checkExport(result), "annotated filtered frame did not round trip");
    }
public:
    HdrProbe() {
        elapsed.start();
        connect(&poll, &QTimer::timeout, this, &HdrProbe::step);
        poll.start(100);
    }
    bool isActive() const override { return false; }
};
KWIN_EFFECT_FACTORY_SUPPORTED_ENABLED(HdrProbe, "plasma_hdr_probe.json", return fixtureHost();, return false;)
} // namespace KWin
#include "plasma_hdr_probe.moc"
