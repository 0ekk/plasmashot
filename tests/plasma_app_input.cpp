// Send input only to the mapped editor in the test's private, virtual KWin.
#include <core/graphicsbufferview.h>
#include <wayland/subcompositor.h>
#include "plasma/hdr_capture.hpp"
#include "plasma_fixture_mouse.hpp"
#include "plasma_fixture_process.hpp"
#include "plasma_window_fixture.hpp"
#include <core/output.h>
#include <effect/effect.h>
#include <effect/effecthandler.h>
#include <input.h>
#include <wayland/surface.h>
#include <wayland_server.h>
#include <window.h>
#include <workspace.h>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QTextStream>
#include <QTimer>
#include <linux/input-event-codes.h>

namespace KWin {
static bool fixture() {
    const QString home = qEnvironmentVariable("HOME");
    const auto screens = effects->screens();
    if (screens.size() != 1) return false;
    const bool virtualSdr = QCoreApplication::arguments().contains("--virtual") && waylandServer()->socketName() == "ps-app-test" &&
        screens.front()->name() == "Virtual-0" && screens.front()->pixelSize() == QSize(1280,720);
    const bool virtualHdr = QCoreApplication::instance()->property("hcIsolatedHdrFixture").toBool() && waylandServer()->socketName() == "ps-test" &&
        screens.front()->name() == "PS-HDR-0" && screens.front()->pixelSize() == QSize(384,128);
    return (virtualSdr || virtualHdr) && home.startsWith(QDir::tempPath() + "/ps-installed-app-") && QFileInfo(home).canonicalFilePath() == home &&
        qEnvironmentVariable("XDG_RUNTIME_DIR") == home+"/runtime" &&
        qEnvironmentVariable("DBUS_SYSTEM_BUS_ADDRESS") == "unix:path="+home+"/no-system-bus" && qEnvironmentVariableIsEmpty("DISPLAY") &&
        (qEnvironmentVariable("WAYLAND_DISPLAY") == waylandServer()->socketName() || (virtualHdr && qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")));
}
// The private editor uses an unscaled wl_shm buffer. On this row the synthetic
// white and red bands are visible above the toolbar and below any HDR controls.
static bool reportPreviewAlpha(SurfaceInterface *surface, int pid, bool hdr) {
    auto *buffer = surface->buffer();
    if (!buffer->shmAttributes() || buffer->size() != surface->size()) return false;
    const GraphicsBufferView view(buffer, GraphicsBuffer::Read);
    if (view.isNull()) return false;
    const QImage &image = *view.image();
    const int y = image.height() * 3 / 8;
    const int center = image.width() / 2;
    const QColor white = image.pixelColor(center, y);
    if (white.green() < 140 || qAbs(white.red() - white.green()) > 10 || qAbs(white.blue() - white.green()) > 10) return false;

    // The red band reaches the right edge of the centered crop. Find the edge
    // by its color so an opaque surrounding panel cannot define its own bounds.
    int right = image.width() - 1;
    for (; right > center; --right) {
        const QColor pixel = image.pixelColor(right, y);
        if (pixel.red() > 140 && pixel.green() < 90 && pixel.blue() < 90) break;
    }
    const int left = image.width() - 1 - right;
    if (left < 3 || right - center < 4 || (!hdr && right - left + 1 != 304)) return false;
    int outside = 0, inside = 255;
    const auto opaque = surface->opaque();
    bool opaqueGutter = false;
    for (int x = 0; x < image.width(); ++x) {
        const int alpha = image.pixelColor(x, y).alpha();
        if (x < left - 1 || x > right + 1) {
            outside = qMax(outside, alpha);
            opaqueGutter |= opaque.contains(QPointF(x + 0.5, y + 0.5));
        } else if (x > left && x < right) {
            inside = qMin(inside, alpha);
        }
    }
    const int outline = qMin(image.pixelColor(left - 1, y).alpha(), image.pixelColor(right + 1, y).alpha());
    int top = y;
    const QColor band = image.pixelColor(right - 2, y);
    while (top > 0 && image.pixelColor(right - 2, top - 1) == band) --top;
    qInfo("PS_APP_ALPHA=%d outside=%d inside=%d opaqueGutter=%d outline=%d cropX=%d..%d cropTop=%d y=%d",
          pid, outside, inside, opaqueGutter, outline, left, right, top, y);
    return true;
}
// Called only after the private fixture, process, output and lock checks in the input probe.
static bool reportNativePreview(Window *window, bool picker) {
    auto *parent = window->surface();
    const auto below = parent->below();
    if (below.size() != 1) return false;
    auto *child = below.front()->surface();
    const QSize expected = picker ? QSize(384, 128) : QSize(383, 127);
    if (!child->isMapped() || !child->buffer() || child->buffer()->size() != expected) return false;
    const QRect rect = QRectF(below.front()->position(), child->size()).toRect();
    const QRect panel(QPoint{}, parent->size().toSize());
    if (!panel.contains(rect) || (picker && panel != rect)) return false;
    const int y = picker ? 80 : panel.height() * 3 / 8;
    if (y <= rect.top() || y >= rect.bottom()) return false;
    const auto scene = plasmashot::plasma::captureHdrOutput(window->output());
    if (scene.image.isNull()) return false;
    const QPoint origin = window->frameGeometry().topLeft().toPoint();
    const auto sample = [&](qreal fraction) {
        const QPoint point = origin + QPoint(rect.left() + int(rect.width() * fraction), y);
        return scene.image.pixelColor(point);
    };
    const QColor white = sample(0.2), highlight = sample(0.52), red = sample(0.8);
    const qreal reference = 80 * white.greenF(), peak = 80 * highlight.greenF();
    if (qAbs(reference - (picker ? 127 : 203)) > 8 || qAbs(peak - (picker ? 627 : 1000)) > 50 ||
        red.redF() * 80 < (picker ? 130 : 200) || red.greenF() >= 0 || red.blueF() >= 0) return false;
    if (!picker) {
        const GraphicsBufferView view(parent->buffer(), GraphicsBuffer::Read);
        if (view.isNull() || rect.left() < 2 || rect.right() + 2 >= panel.width()) return false;
        int leftOutline = 0, rightOutline = 0;
        for (int x = 0; x < panel.width(); ++x) {
            // Qt rasterizes a fractional edge. The native child rounds outwards to integer surface coordinates.
            const int alpha = view.image()->pixelColor(x, y).alpha();
            if (!alpha) {
                if (parent->opaque().contains(QPointF(x + 0.5, y + 0.5))) return false;
            } else if (alpha == 255 && (x == rect.left() - 1 || x == rect.left())) ++leftOutline;
            else if (alpha == 255 && (x == rect.right() || x == rect.right() + 1)) ++rightOutline;
            else return false;
        }
        if (leftOutline != 1 || rightOutline != 1) return false;
    }
    qInfo("PS_APP_NATIVE=%d %s reference=%.2f highlight=%.2f red=(%.2f,%.2f,%.2f) crop=%dx%d",
          window->pid(), picker ? "picker" : "editor", reference, peak, 80.0 * red.redF(), 80.0 * red.greenF(),
          80.0 * red.blueF(), child->buffer()->size().width(), child->buffer()->size().height());
    return true;
}

class InstalledInputProbe final : public Effect {
public:
    InstalledInputProbe() {
        input()->addInputDevice(&mouse);
        connect(&poll, &QTimer::timeout, this, [this] {
            if (!fixture() || waylandServer()->isScreenLocked()) return;
            const QString pattern = qEnvironmentVariable("PS_WINDOW_PATTERN");
            if (!pattern.isEmpty()) placePatternWindows(pattern);
            Window *target = nullptr, *result = nullptr, *pin = nullptr;
            for (auto *w : workspace()->windows()) {
                if (w->isDeleted() || !w->readyForPainting() || QByteArrayView(w->metaObject()->className()) != "KWin::LayerShellV1Window") continue;
                const auto mode = fixtureAppMode(w->pid());
                if (mode == "--editor") target = w;
                if (mode == "--pin") {
                    pin = w;
                    if (!w->property("hcPinSeen").toBool()) {
                        w->setProperty("hcPinSeen", true);
                        qInfo("PS_APP_PIN=%d", w->pid());
                    }
                }
                if (mode == "--result" && qEnvironmentVariableIsSet("PS_RESULT_TEST")) {
                    result = w;
                    if (!w->property("hcResultSeen").toBool()) {
                        w->setProperty("hcResultSeen", true);
                        qInfo("PS_APP_RESULT=%d", w->pid());
                    }
                }
            }
            if (!target) target = result ? result : pin;
            // A result helper or desktop pin receives only explicit commands, never the picker drag or panel checks.
            const bool direct = target && (target == result || target == pin);
            const auto now = [] { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()); };
            if (!target) {
                if (!sentShortcut && QFileInfo::exists(qEnvironmentVariable("XDG_RUNTIME_DIR") + "/ps-test-shortcut")) {
                    sentShortcut = true;
                    for (int key : {KEY_LEFTMETA, KEY_LEFTSHIFT, KEY_F8}) Q_EMIT mouse.keyChanged(key, KeyboardKeyState::Pressed, now(), &mouse);
                    for (int key : {KEY_F8, KEY_LEFTSHIFT, KEY_LEFTMETA}) Q_EMIT mouse.keyChanged(key, KeyboardKeyState::Released, now(), &mouse);
                    qInfo("PS_APP_SHORTCUT=Meta+Shift+F8");
                }
                return;
            }
            const auto *output = effects->screens().front();
            const QRectF bounds = RectF(output->geometry());
            const QRectF frame = target->frameGeometry();
            auto *surface = target->surface();
            if (target->output() != output || !surface || !surface->isMapped() || !surface->buffer() ||
                surface->size() != frame.size()) return;
            const bool hdr = QCoreApplication::instance()->property("hcIsolatedHdrFixture").toBool();
            if (!direct && surface != picker) {
                if (frame != bounds) return;
                if (hdr && qEnvironmentVariableIsSet("PS_NATIVE_PREVIEW_TEST") && !reportNativePreview(target, true)) return;
                picker = surface;
                panelReported = false;
                if (!pattern.isEmpty() || (qEnvironmentVariableIsSet("PS_RESULT_TEST") &&
                    QFileInfo::exists(qEnvironmentVariable("XDG_RUNTIME_DIR") + "/ps-feedback-full"))) return;
                const auto start = bounds.topLeft() + (hdr ? QPoint(0, 0) : QPoint(40, 32));
                const auto end = bounds.topLeft() + (hdr ? QPoint(383, 127) : QPoint(344, 96));
                qInfo("PS_APP_DRAG=%d %dx%d", target->pid(), int(frame.width()), int(frame.height()));
                Q_EMIT mouse.pointerMotionAbsolute(start,now(),&mouse); Q_EMIT mouse.pointerFrame(&mouse);
                Q_EMIT mouse.pointerButtonChanged(BTN_LEFT,PointerButtonState::Pressed,now(),&mouse); Q_EMIT mouse.pointerFrame(&mouse);
                Q_EMIT mouse.pointerMotionAbsolute(end,now(),&mouse); Q_EMIT mouse.pointerFrame(&mouse);
                Q_EMIT mouse.pointerButtonChanged(BTN_LEFT,PointerButtonState::Released,now(),&mouse); Q_EMIT mouse.pointerFrame(&mouse);
                return;
            }
            if (!direct && !panelReported && pattern.isEmpty()) {
                const auto offset = frame.center() - bounds.center();
                const QSize expected = hdr ? QSize(336, 112) : QSize(560, 160);
                if (!bounds.contains(frame) || qAbs(offset.x()) > 1 || qAbs(offset.y()) > 1 || frame.size() != expected) return;
                // HDR export drives the panel while its image is on a separate native HDR surface.
                const bool hdrExport = hdr && qEnvironmentVariableIsSet("PS_RESULT_TEST");
                if (hdr && qEnvironmentVariableIsSet("PS_NATIVE_PREVIEW_TEST")) {
                    if (!reportNativePreview(target, false)) return;
                } else if (!hdrExport && !reportPreviewAlpha(surface, target->pid(), hdr)) return;
                panelReported = true;
                qInfo("PS_APP_PANEL=%d %dx%d at %d,%d", target->pid(), int(frame.width()), int(frame.height()), int(frame.x()), int(frame.y()));
            }
            QFile request(qEnvironmentVariable("XDG_RUNTIME_DIR") + "/ps-test-input");
            if (!request.open(QIODevice::ReadOnly)) return;
            QTextStream commands(&request);
            int id, x, y;
            QString op;
            commands >> id >> op >> x >> y;
            if (commands.status() != QTextStream::Ok || !request.remove()) return;
            QByteArray digest = "-";
            if (op == "sample") {
                // Hash the complete region above the toolbar, including the crop, outline and transparent margins.
                const GraphicsBufferView view(surface->buffer(), GraphicsBuffer::Read);
                if (view.isNull() || y < 0 || y > view.image()->height()) return;
                const QImage &image = *view.image();
                digest = QCryptographicHash::hash(QByteArrayView(image.constBits(), y * image.bytesPerLine()),
                                                  QCryptographicHash::Sha256).toHex();
            } else if (!pattern.isEmpty() && (op == "exclude" || op == "include" || op == "shift")) {
                auto *w = patternWindow(pattern, x);
                if (!w) return;
                if (op == "shift") w->move(w->frameGeometry().topLeft() + QPoint(1, 0));
                else w->setExcludeFromCapture(op == "exclude");
            } else if (!pattern.isEmpty() && (op == "wheel-up" || op == "wheel-down")) {
                const int sign = op == "wheel-down" ? 1 : -1;
                Q_EMIT mouse.pointerAxisChanged(PointerAxis::Vertical, sign * 15, sign * 120, PointerAxisSource::Wheel, false, false, now(), &mouse);
                Q_EMIT mouse.pointerFrame(&mouse);
            } else if (target == result && op == "pixels") {
                const GraphicsBufferView view(surface->buffer(), GraphicsBuffer::Read);
                if (view.isNull() || view.image()->size() != frame.size().toSize()) return;
                const auto &image = *view.image();
                digest.clear();
                for (int y = 1; y < 8; ++y) for (int x = 1; x < 8; ++x)
                    digest += QByteArray::number(image.pixelColor(x * image.width() / 8, y * image.height() / 8).rgba(), 16).rightJustified(8, '0');
            } else if (op == "context" || (target == result && (op == "swipe-right" || op == "swipe-down"))) {
                if (!frame.contains(QPoint(x, y))) return;
                Q_EMIT mouse.pointerMotionAbsolute(QPoint(x, y), now(), &mouse);
                Q_EMIT mouse.pointerFrame(&mouse);
                if (op == "context") {
                    for (auto state : {PointerButtonState::Pressed, PointerButtonState::Released}) {
                        Q_EMIT mouse.pointerButtonChanged(BTN_RIGHT, state, now(), &mouse);
                        Q_EMIT mouse.pointerFrame(&mouse);
                    }
                } else {
                    const auto axis = op == "swipe-right" ? PointerAxis::Horizontal : PointerAxis::Vertical;
                    Q_EMIT mouse.pointerAxisChanged(axis, -150, -1200, PointerAxisSource::Wheel, false, false, now(), &mouse);
                    Q_EMIT mouse.pointerFrame(&mouse);
                }
            } else if (op == "popup") {
                // Report the editor's mapped popup, such as the Live text menu, in global coordinates.
                for (auto *w : workspace()->windows()) {
                    if (w->isDeleted() || w->pid() != target->pid() || !w->isPopupWindow() || !w->readyForPainting()) continue;
                    const auto r = w->frameGeometry().toRect();
                    digest = QStringLiteral("%1,%2,%3,%4").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height()).toLatin1();
                }
            } else if (op == "select-copy") {
                Q_EMIT mouse.keyChanged(KEY_LEFTCTRL, KeyboardKeyState::Pressed, now(), &mouse);
                for (int key : {KEY_A, KEY_C}) {
                    Q_EMIT mouse.keyChanged(key, KeyboardKeyState::Pressed, now(), &mouse);
                    Q_EMIT mouse.keyChanged(key, KeyboardKeyState::Released, now(), &mouse);
                }
                Q_EMIT mouse.keyChanged(KEY_LEFTCTRL, KeyboardKeyState::Released, now(), &mouse);
            } else if (op == "enter" || op == "escape" || op == "ocr" || (!pattern.isEmpty() && op == "next-choice")) {
                const int key = op == "enter" ? KEY_ENTER : op == "escape" ? KEY_ESC : op == "next-choice" ? KEY_DOWN : KEY_O;
                Q_EMIT mouse.keyChanged(key, KeyboardKeyState::Pressed, now(), &mouse);
                Q_EMIT mouse.keyChanged(key, KeyboardKeyState::Released, now(), &mouse);
            } else {
                const QPointF end(x, y);
                const bool burst = op == "burst-release";
                if (!bounds.contains(end) || (!burst && op != "press" && op != "move" && op != "release")) return;
                const QPointF start = effects->cursorPos();
                const int steps = burst ? 4 : 1;
                for (int i = 1; i <= steps; ++i) {
                    Q_EMIT mouse.pointerMotionAbsolute(start + (end - start) * i / steps, now(), &mouse);
                    Q_EMIT mouse.pointerFrame(&mouse);
                }
                if (op != "move") {
                    Q_EMIT mouse.pointerButtonChanged(BTN_LEFT, op == "press" ? PointerButtonState::Pressed : PointerButtonState::Released, now(), &mouse);
                    Q_EMIT mouse.pointerFrame(&mouse);
                }
            }
            qInfo("PS_APP_INPUT=%d %d %d %d %d %d %s", target->pid(), id, int(frame.x()), int(frame.y()),
                  int(frame.width()), int(frame.height()), digest.constData());
        });
        poll.start(80);
    }
    ~InstalledInputProbe() override { input()->removeInputDevice(&mouse); }
    bool isActive() const override { return false; }
private:
    QTimer poll;
    FixtureMouse mouse;
    QPointer<SurfaceInterface> picker;
    bool panelReported = false, sentShortcut = false;
};
KWIN_EFFECT_FACTORY_SUPPORTED_ENABLED(InstalledInputProbe,"plasma_app_input.json",return fixture();,return false;)
} // namespace KWin
#include "plasma_app_input.moc"
