#include "plasma/hdr_capture.hpp"
#include <core/outputconfiguration.h>
#include <cursor.h>
#include <cursorsource.h>
#include <effect/effect.h>
#include <effect/effecthandler.h>
#include <wayland_server.h>
#include <workspace.h>
#include <QDir>
#include <QScopeGuard>

namespace KWin {
namespace {
bool privateCursorFixture() {
    const auto home = qEnvironmentVariable("HOME");
    return QCoreApplication::arguments().contains("--virtual") && home.startsWith("/tmp/hc-cursor-") &&
        qEnvironmentVariable("XDG_RUNTIME_DIR") == home + "/runtime" && qEnvironmentVariable("DBUS_SYSTEM_BUS_ADDRESS") == "unix:path=" + home + "/no-system" &&
        !qEnvironmentVariableIsSet("DISPLAY") && waylandServer()->socketName() == "hc-cursor" && effects->screens().size() == 2;
}
}
class CursorProbe final : public Effect {
public:
    CursorProbe() {
        using namespace hyprcapture::plasma;
        LogicalOutput *wide = nullptr, *portrait = nullptr;
        for (auto *output : effects->screens()) {
            if (output->name() == "Virtual-0") wide = output;
            if (output->name() == "Virtual-1") portrait = output;
        }
        if (!wide || !portrait) return;
        OutputConfiguration layout;
        layout.changeSet(wide->backendOutput())->pos = QPoint(0, 0);
        const auto left = layout.changeSet(portrait->backendOutput());
        left->pos = QPoint(-160, 0);
        left->scaleSetting = 1.5;
        left->transform = OutputTransform::Rotate90;
        if (!workspace()->applyOutputConfiguration(layout) || wide->geometry().topLeft() != QPoint(160, 0) || wide->scale() != 1 ||
            portrait->geometry().topLeft() != QPoint() || portrait->scale() != 1.5 || portrait->pixelSize() != QSize(240, 320)) {
            qWarning() << "Unexpected cursor fixture geometry" << wide->geometry() << portrait->geometry() << portrait->pixelSize() << portrait->scale();
            return;
        }
        ShapeCursorSource shape;
        shape.setTheme(CursorTheme("fixture", 12, 1, {qEnvironmentVariable("HOME")}));
        shape.setShape(QByteArray("left_ptr"));
        auto *cursors = Cursors::self();
        auto *pointer = cursors->currentCursor();
        auto *original = pointer->source();
        const auto originalPos = pointer->pos();
        const bool hidden = cursors->isCursorHidden();
        if (hidden) cursors->showCursor();
        const auto restore = qScopeGuard([&] { pointer->setSource(original); pointer->setPos(originalPos); if (hidden) cursors->hideCursor(); });
        for (QPoint pos : {QPoint(203, 57), QPoint(103, 57), QPoint(157, 57)}) {
            pointer->setPos(pos);
            pointer->setSource(&shape);
            FrozenCursor frozen;
            const QPoint origin = pos - QPoint(3, 7);
            const QString error = freezeCaptureCursor(frozen);
            if (!error.isEmpty() || frozen.hotspot != QPoint(3, 7) || frozen.geometry != QRectF(origin, QSize(12, 10))) {
                qWarning() << "Unexpected cursor snapshot" << error << pos << frozen.hotspot << frozen.geometry;
                return;
            }
            pointer->setPos({250, 140});
            cursors->hideCursor();
            const auto unhide = qScopeGuard([&] { cursors->showCursor(); });
            FrozenCursor invisible;
            if (!freezeCaptureCursor(invisible).isEmpty() || !invisible.image.isNull()) return;
            for (auto *out : {wide, portrait}) {
                const auto before = captureSdrOutput(out, invisible);
                const auto after = captureSdrOutput(out, frozen);
                if (before.image.isNull() || after.image.size() != before.image.size()) {
                    qWarning() << "Cursor output capture failed" << out->name() << before.error << after.error;
                    return;
                }
                const QPointF local = origin - out->geometry().topLeft();
                const QRectF target(local * out->scale(), QSizeF(12, 10) * out->scale());
                for (int y = 0; y < after.image.height(); ++y) {
                    for (int x = 0; x < after.image.width(); ++x) {
                        const QPointF center(x + .5, y + .5);
                        const auto sprite = (center - target.topLeft()) / out->scale();
                        QColor expected(Qt::black);
                        if (target.contains(center)) {
                            // Ignore interpolated edges but require both color cores and transparent space.
                            if (QRectF(1, 1, 3, 3).contains(sprite)) expected = Qt::red;
                            else if (QRectF(8, 6, 3, 3).contains(sprite)) expected = Qt::green;
                            else if (!QRectF(1, 6, 4, 3).contains(sprite)) continue;
                        }
                        if (before.image.pixelColor(x, y) != Qt::black || after.image.pixelColor(x, y) != expected) {
                            qWarning() << "Cursor pixel mismatch" << out->name() << pos << QPoint(x, y) << after.image.pixelColor(x, y) << expected;
                            return;
                        }
                    }
                }
            }
        }
        qInfo("HC_CURSOR_GRID_OK: hidden and visible, captured hotspot, moved pointer, native 1x and rotated 1.5x, clipped seam");
    }
    bool isActive() const override { return false; }
};
KWIN_EFFECT_FACTORY_SUPPORTED_ENABLED(CursorProbe, "plasma_cursor_probe.json", return privateCursorFixture();, return false;)
}
#include "plasma_cursor_probe.moc"
