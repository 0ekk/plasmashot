#include "plasma/hdr_capture.hpp"
#include "plasma/editor.hpp"
#include <core/backendoutput.h>
#include <core/output.h>
#include <core/outputconfiguration.h>
#include <effect/effect.h>
#include <effect/effecthandler.h>
#include <scene/backgroundeffectitem.h>
#include <scene/windowitem.h>
#include <wayland/surface.h>
#include <window.h>
#include <workspace.h>
#include <QCoreApplication>
#include <QPointer>
#include <QTimer>

namespace KWin {
class BlurProbe final : public Effect {
public:
    BlurProbe() {
        connect(&timer, &QTimer::timeout, this, [this] { measure(); });
        timer.start(100);
    }
    bool isActive() const override { return false; }
private:
    void measureWindowCrop(LogicalOutput *output, Window *blur, Window *selected) {
        if (!blur || !selected) return;
        if (output->transform() == OutputTransform::Rotate90) {
            // KWin can reposition windows when the output shrinks. Fix the source placement before sampling it.
            const QPoint position = previousScroll.isNull() ? QPoint(140, 130) : QPoint(180, 170);
            if (selected->frameGeometry().topLeft() != position) {
                selected->move(position);
                return;
            }
            // The 480×640 upright grid occupies 320×427 logical pixels. Outward half-open
            // rounding maps [97,262) × [97,230) to [145,393) × [145,345).
            const QRect logical(97, 97, 165, 133), native(145, 145, 248, 200);
            const auto display = hyprcapture::plasma::captureSdrOutput(output);
            if (display.image.size() != QSize(480, 640)) return;
            const auto expected = display.image.copy(native);
            if (expected.pixelColor(0, 0) == expected.pixelColor(160, 120)) return;
            const auto scroll = hyprcapture::plasma::captureScrollRegion(output, logical, false, QCoreApplication::applicationPid());
            if (scroll.image != expected) {
                timer.stop();
                qWarning() << "HC_BLUR_WINDOW_CROP_FAIL rotated scroll" << output->geometry() << scroll.image.size() << scroll.error;
            } else if (previousScroll.isNull()) {
                previousScroll = scroll.image;
            } else if (scroll.image != previousScroll) {
                timer.stop();
                qInfo("HC_BLUR_ROTATED_SCROLL_OK two distinct 248x200 native frames matched the fractional crop after the window moved");
            }
            return;
        }
        if (!placed) {
            workspace()->activateWindow(blur, true);
            workspace()->activateWindow(selected, true);
            blur->move({100, 100});
            selected->move({140, 130});
            placed = true;
            return;
        }
        const QRect bounds(140, 130, 100, 80);
        const auto display = hyprcapture::plasma::captureSdrOutput(output);
        if (display.image.isNull()) return;
        const auto expected = display.image.copy(bounds);
        const QColor sample = expected.pixelColor(10, 10);
        // All three surfaces must contribute: red backing, green blurred underlay, blue selected window.
        if (sample.red() < 150 || sample.green() < 15 || sample.blue() < 15) return;
        hyprcapture::plasma::EditorFrame frame;
        QString captureError;
        timer.stop();
        const QRect local(3, 9, 89, 61);
        const auto scroll = hyprcapture::plasma::captureScrollWindow(selected, local, QStringLiteral("real"), false, false, false,
                                                                    QCoreApplication::applicationPid());
        if (scroll.image != expected.copy(local)) {
            qWarning() << "HC_BLUR_WINDOW_CROP_FAIL scroll subregion" << scroll.image.size() << scroll.error;
        } else if (!hyprcapture::plasma::captureWindowFrame(selected, QStringLiteral("real"), false, false, frame, captureError) ||
            frame.logicalGeometry != bounds || frame.sdr.size() != bounds.size()) {
            qWarning() << "HC_BLUR_WINDOW_CROP_FAIL" << frame.logicalGeometry << frame.sdr.size() << captureError;
        } else if (frame.sdr != expected) {
            qWarning() << "HC_BLUR_WINDOW_CROP_FAIL display corner" << expected.pixelColor(1, 1)
                       << "window corner" << frame.sdr.pixelColor(1, 1);
        } else {
            qInfo("HC_BLUR_WINDOW_CROP_OK all 8000 pixels matched the display with stock blur across all four edges");
            OutputConfiguration layout;
            const auto change = layout.changeSet(output->backendOutput());
            change->transform = OutputTransform::Rotate90;
            change->scaleSetting = 1.5;
            if (workspace()->applyOutputConfiguration(layout)) timer.start();
        }
    }
    void measure() {
        const auto outputs = effects->screens();
        if (outputs.size() != 1 || outputs.front()->name() != QStringLiteral("Virtual-0") ||
            outputs.front()->modeSize() != QSize(640, 480) || !outputs.front()->backendOutput() || outputs.front()->backendOutput()->highDynamicRange()) return;
        Window *blurPanel = nullptr;
        Window *selected = nullptr;
        for (auto *w : workspace()->windows()) {
            if (w->isDeleted()) continue;
            if (w->captionNormal() == QStringLiteral("HC private blur marker")) marker = w;
            if (w->captionNormal() == QStringLiteral("HC selected window")) selected = w;
            if (w->surface() && !w->surface()->blurRegion().isEmpty() && w->windowItem() &&
                std::ranges::any_of(w->windowItem()->childItems(), [](Item *i) { return qobject_cast<BackgroundEffectItem *>(i); })) {
                blurPanel = w;
            }
        }
        if (!blurPanel || !marker) {
            const QString reason = QStringLiteral("Waiting for mapped clients: blur=%1 marker=%2").arg(blurPanel != nullptr).arg(!marker.isNull());
            if (reason != error) { error = reason; qInfo().noquote() << "HC_BLUR_CAPTURE:" << error; }
            return;
        }
        if (!effects->isEffectActive(QStringLiteral("blur"))) return;
        if (testCase == "window") {
            measureWindowCrop(outputs.front(), blurPanel, selected);
            return;
        }
        if (testCase != "blur") {
            if (!defocused && workspace()->activeWindow() != marker) {
                workspace()->activateWindow(marker, true);
                return;
            }
            if (defocused && (!effects->isEffectActive(QStringLiteral("translucency")) || workspace()->activeWindow() == marker)) return;
        }
        const auto result = hyprcapture::plasma::captureSdrOutput(outputs.front());
        if (result.image.isNull()) {
            if (testCase == "brightness" && defocused && result.error.contains(QStringLiteral("translucency"), Qt::CaseInsensitive)) {
                qInfo().noquote() << "HC_BLUR_BRIGHTNESS_REJECTED" << result.error;
                timer.stop();
            }
            if (error != result.error) { error = result.error; qInfo().noquote() << "HC_BLUR_CAPTURE:" << error; }
            return;
        }
        const QColor panel = result.image.pixelColor(320, 440);
        const QColor backdrop = result.image.pixelColor(320, 150);
        const QString samples = QStringLiteral("%1 %2").arg(panel.name(), backdrop.name());
        if (samples != error) { error = samples; qInfo().noquote() << "HC_BLUR_CAPTURE:" << samples; }
        if (panel.green() <= 60 || backdrop.green() >= 10) return;
        if (!excluded) {
            if (marker->excludeFromCapture() || panel.red() <= 50) return;
            if (testCase != "blur" && !defocused) {
                if (backdrop.red() < 250 || effects->isEffectActive(QStringLiteral("translucency"))) return;
                qInfo("HC_BLUR_FOCUSED panel=%d,%d,%d background=%d,%d,%d", panel.red(), panel.green(), panel.blue(), backdrop.red(), backdrop.green(), backdrop.blue());
                // Load after both clients are mapped so startup focus changes cannot dim the panel.
                if (!effects->loadEffect(QStringLiteral("translucency"))) {
                    qWarning("Could not load the private translucency fixture");
                    timer.stop();
                    return;
                }
                defocused = true;
                workspace()->activateWindow(nullptr);
                return;
            }
            if (testCase == "brightness") return;
            if (testCase == "opacity" ? std::abs(backdrop.red() - 128) > 2 : backdrop.red() <= 200) return;
            qInfo("HC_BLUR_VISIBLE panel=%d,%d,%d background=%d,%d,%d", panel.red(), panel.green(), panel.blue(), backdrop.red(), backdrop.green(), backdrop.blue());
            marker->setExcludeFromCapture(true);
            excluded = true;
        } else if (marker->excludeFromCapture() && panel.red() < 8 && backdrop.red() < 8) {
            qInfo("HC_BLUR_EXCLUDED panel=%d,%d,%d background=%d,%d,%d", panel.red(), panel.green(), panel.blue(), backdrop.red(), backdrop.green(), backdrop.blue());
            timer.stop();
        }
    }
    QTimer timer;
    QPointer<Window> marker;
    QImage previousScroll;
    QString error;
    const QByteArray testCase = qgetenv("HC_BLUR_CASE");
    bool placed = false;
    bool defocused = false;
    bool excluded = false;
};
KWIN_EFFECT_FACTORY_SUPPORTED_ENABLED(BlurProbe, "plasma_blur_probe.json", return QCoreApplication::arguments().contains(QStringLiteral("--virtual")) && qgetenv("HC_BLUR_TEST") == "1";, return false;)
} // namespace KWin
#include "plasma_blur_probe.moc"
