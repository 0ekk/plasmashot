// Configure two private virtual monitors and drag across their shared corners.
#include "plasma_pin_fixture.hpp"
#include "plasma_scroll_input.hpp"
#include "plasma_geometry_pattern.hpp"
#include <core/graphicsbufferview.h>
#include <core/outputbackend.h>
#include <core/outputconfiguration.h>
#include <main.h>
#include <effect/effect.h>
#include <effect/effecthandler.h>
#include <input.h>
#include <wayland/surface.h>
#include <wayland_server.h>
#include <window.h>
#include <workspace.h>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QTimer>
#include <linux/input-event-codes.h>

namespace KWin {
namespace {
LogicalOutput *screen(const QString &name) {
    for (auto *output : effects->screens()) if (output->name() == name) return output;
    return nullptr;
}

bool geometryFixture() {
    const QString home = qEnvironmentVariable("HOME");
    const auto *wide = screen(QStringLiteral("Virtual-0"));
    const auto *portrait = screen(QStringLiteral("Virtual-1"));
    return QCoreApplication::arguments().contains("--virtual") && effects->screens().size() == 2 &&
        wide && portrait && wide->modeSize() == QSize(960, 720) && portrait->modeSize() == wide->modeSize() &&
        waylandServer()->socketName() == "ps-geometry-test" && qEnvironmentVariable("WAYLAND_DISPLAY") == "ps-geometry-test" &&
        home.startsWith(QDir::tempPath() + "/ps-installed-app-") && QFileInfo(home).canonicalFilePath() == home &&
        qEnvironmentVariable("XDG_RUNTIME_DIR") == home + "/runtime" && qEnvironmentVariableIsEmpty("DISPLAY") &&
        qEnvironmentVariable("DBUS_SYSTEM_BUS_ADDRESS") == "unix:path=" + home + "/no-system-bus";
}

bool pickerMatches(SurfaceInterface *surface, QPoint origin, bool portrait, const QRect &selection, bool diagnose) {
    auto *buffer = surface->buffer();
    if (!buffer->shmAttributes() || surface->bufferTransform() != OutputTransform::Normal) return false;
    const GraphicsBufferView view(buffer, GraphicsBuffer::Read);
    if (view.isNull()) return false;
    const QImage &image = *view.image();
    const QRectF box = surface->bufferSourceBox();
    const auto size = surface->size();
    // Straddle every tile on both axes, including tiles directly on either side
    // of the selection. Avoid the one-pixel border and the unselected picker's label.
    const QRect interior = selection.adjusted(2, 2, -2, -2);
    const QRect nearSelection = selection.adjusted(-1, -1, 1, 1);
    // The picker labels the pointer with its coordinates, below-right of it or above-left near an edge.
    const QPoint pointer = (effects->cursorPos() - QPointF(origin)).toPoint();
    for (int y = 2; y < size.height(); y += 4) {
        for (int x = 2; x < size.width(); x += 4) {
            const QPoint point(x, y);
            if (selection.isEmpty() && y < 40 && qAbs(x - size.width() / 2) < 128) continue;
            if (!selection.isEmpty() && nearSelection.contains(point) && !interior.contains(point)) continue;
            if (qAbs(x - pointer.x()) < 200 && qAbs(y - pointer.y()) < 48) continue;
            const int level = selection.contains(point) ? 255 : 160;
            const QColor tile = geometryTile(x / 16, y / 12, portrait);
            const QColor expected(tile.red() ? level : 0, tile.green() ? level : 0, tile.blue() ? level : 0);
            const QColor actual = image.pixelColor(int(box.x() + (x + 0.5) * box.width() / size.width()),
                                                  int(box.y() + (y + 0.5) * box.height() / size.height()));
            if (actual.alpha() != 255 || qAbs(actual.red() - expected.red()) > 2 || qAbs(actual.green() - expected.green()) > 2 ||
                qAbs(actual.blue() - expected.blue()) > 2) {
                if (diagnose) qWarning() << "Incorrect picker pixel" << (portrait ? "portrait" : "wide") << point
                                        << "selection" << selection << "expected" << expected << "got" << actual;
                return false;
            }
        }
    }
    return true;
}

bool layoutMatches(LogicalOutput *wide, LogicalOutput *portrait) {
    return wide->backendOutput()->position() == QPoint(0, 0) && portrait->backendOutput()->position() == QPoint(-480, -96) &&
        wide->scale() == 1 && wide->transform() == OutputTransform::Normal && wide->pixelSize() == QSize(960, 720) &&
        portrait->scale() == 1.5 && portrait->transform() == OutputTransform::Rotate90 && portrait->pixelSize() == QSize(720, 960) &&
        RectF(wide->geometry()) == QRectF(480, 96, 960, 720) && RectF(portrait->geometry()) == QRectF(0, 0, 480, 640);
}
}

class GeometryInput final : public Effect {
public:
    GeometryInput() {
        OutputConfiguration layout;
        auto *wide = screen(QStringLiteral("Virtual-0"));
        auto *portrait = screen(QStringLiteral("Virtual-1"));
        layout.changeSet(wide->backendOutput())->pos = QPoint(0, 0);
        const auto left = layout.changeSet(portrait->backendOutput());
        left->pos = QPoint(-480, -96);
        left->transform = OutputTransform::Rotate90;
        left->scaleSetting = 1.5;
        if (!workspace()->applyOutputConfiguration(layout) || !layoutMatches(wide, portrait)) {
            for (const auto *output : effects->screens())
                qWarning() << "Unexpected geometry" << output->name() << output->backendOutput()->position() << output->geometry()
                           << output->pixelSize() << output->scale() << output->transform().kind();
            return;
        }
        qInfo("PS_GEOMETRY_LAYOUT=Virtual-1 backend -480,-96 normalized 0,0 480x640 at 1.5 rotated 90 native 720x960; Virtual-0 backend 0,0 normalized 480,96 960x720 at 1 native 960x720");
        input()->addInputDevice(&mouse);
        connect(&poll, &QTimer::timeout, this, &GeometryInput::tick);
        poll.start(60);
    }
    ~GeometryInput() override { if (poll.isActive()) input()->removeInputDevice(&mouse); }
    bool isActive() const override { return false; }
private:
    void tick() {
        if (!geometryFixture() || waylandServer()->isScreenLocked()) return;
        auto *wide = screen(QStringLiteral("Virtual-0"));
        auto *portrait = screen(QStringLiteral("Virtual-1"));
        if (!layoutMatches(wide, portrait)) return;
        if (qEnvironmentVariableIsSet("PS_FIFO_TEST")) {
            // Only the mapped installed surface in this exact unlocked virtual fixture can receive input.
            QFile command(qEnvironmentVariable("XDG_RUNTIME_DIR") + "/ps-fifo-input");
            if (command.open(QIODevice::ReadOnly)) {
                int seq, pid, x, y;
                QString op;
                QTextStream in(&command);
                in >> seq >> pid >> op >> x >> y;
                if (in.status() != QTextStream::Ok || !command.remove()) return;
                for (auto *w : workspace()->windows()) {
                    if (w->pid() != pid || w->isDeleted() || !w->readyForPainting() || !w->surface() || !w->surface()->isMapped() ||
                        QFileInfo(QStringLiteral("/proc/%1/exe").arg(pid)).canonicalFilePath() != qEnvironmentVariable("PS_INSTALLED_APP")) continue;
                    const auto r = w->frameGeometry().toRect();
                    const auto pos = r.topLeft() + QPoint(x, y);
                    if (!r.contains(pos) || (op != "press" && op != "release")) continue;
                    const auto now = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch());
                    Q_EMIT mouse.pointerMotionAbsolute(pos, now, &mouse);
                    Q_EMIT mouse.pointerFrame(&mouse);
                    Q_EMIT mouse.pointerButtonChanged(BTN_LEFT, op == "press" ? PointerButtonState::Pressed : PointerButtonState::Released, now, &mouse);
                    Q_EMIT mouse.pointerFrame(&mouse);
                    qInfo("PS_FIFO_INPUT=%d", seq);
                    break;
                }
            }
        }
        if (qEnvironmentVariableIsSet("PS_PIN_TEST")) pinCommands(mouse);
        if (QFileInfo::exists(qEnvironmentVariable("XDG_RUNTIME_DIR") + QStringLiteral("/unplug-portrait"))) {
            kwinApp()->outputBackend()->removeVirtualOutput(portrait->backendOutput());
            if (effects->screens().size() == 1) qInfo("PS_GEOMETRY_PORTRAIT_REMOVED");
            return;
        }
        if (ready && qEnvironmentVariableIsSet("PS_FIFO_TEST")) return;
        if (qEnvironmentVariableIsSet("PS_SCROLL_TEST")) {
            scrollCommands(mouse);
            return;
        }
        if (ready) reportResults();
        const QString binary = qEnvironmentVariable(ready ? "PS_INSTALLED_APP" : "PS_GEOMETRY_PATTERN");
        QHash<LogicalOutput *, Window *> windows;
        for (auto *w : workspace()->windows()) {
            if (w->isDeleted() || (ready && fixtureAppMode(w->pid()) != "--editor") || !w->readyForPainting() || !w->surface() || !w->surface()->isMapped() || !w->surface()->buffer() ||
                QByteArrayView(w->metaObject()->className()) != "KWin::LayerShellV1Window" || binary.isEmpty() ||
                QFileInfo(QStringLiteral("/proc/%1/exe").arg(w->pid())).canonicalFilePath() != binary) continue;
            windows.insert(w->output(), w);
        }
        if (!windows.contains(wide) || !windows.contains(portrait)) return;
        if (windows[wide]->pid() != windows[portrait]->pid()) return;
        for (auto it = windows.cbegin(); it != windows.cend(); ++it)
            if (it.value()->frameGeometry() != RectF(it.key()->geometry()) ||
                it.value()->surface()->size() != it.value()->frameGeometry().size()) return;
        if (!ready) {
            ready = true;
            qInfo("PS_GEOMETRY_PATTERN_READY");
            return;
        }
        const auto pid = windows[wide]->pid();
        if (pid == lastPid || drags >= 2) return;
        const QPoint start = drags == 0 ? QPoint(385, 553) : QPoint(611, 237);
        const QPoint end = drags == 0 ? QPoint(536, 688) : QPoint(442, 56);
        const auto now = [] { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()); };
        const bool diagnose = ++polls == 15;
        auto *portraitSurface = windows[portrait]->surface();
        auto *wideSurface = windows[wide]->surface();
        const QPoint portraitOrigin = windows[portrait]->frameGeometry().toRect().topLeft();
        const QPoint wideOrigin = windows[wide]->frameGeometry().toRect().topLeft();
        const bool fromPortrait = drags == 0;
        if (!heldPid) {
            if (!pickerMatches(portraitSurface, portraitOrigin, true, {}, diagnose) || !pickerMatches(wideSurface, wideOrigin, false, {}, diagnose)) return;
            heldPid = pid;
            repainted = false;
            polls = 0;
            connect(fromPortrait ? portraitSurface : wideSurface, &SurfaceInterface::damaged, this,
                    [this] { repainted = true; }, Qt::SingleShotConnection);
            Q_EMIT mouse.pointerMotionAbsolute(start, now(), &mouse);
            Q_EMIT mouse.pointerFrame(&mouse);
            Q_EMIT mouse.pointerButtonChanged(BTN_LEFT, PointerButtonState::Pressed, now(), &mouse);
            Q_EMIT mouse.pointerFrame(&mouse);
            Q_EMIT mouse.pointerMotionAbsolute(end, now(), &mouse);
            Q_EMIT mouse.pointerFrame(&mouse);
            return;
        }
        const QRect selected = fromPortrait ? QRect(385, 553, 95, 87) : QRect(0, 0, 131, 141);
        if (pid != heldPid || !repainted || !pickerMatches(portraitSurface, portraitOrigin, true, fromPortrait ? selected : QRect{}, diagnose) ||
            !pickerMatches(wideSurface, wideOrigin, false, fromPortrait ? QRect{} : selected, diagnose)) return;
        qInfo() << "PS_GEOMETRY_HELD" << (fromPortrait ? "portrait" : "wide") << selected << "peer dimmed";
        Q_EMIT mouse.pointerButtonChanged(BTN_LEFT, PointerButtonState::Released, now(), &mouse);
        Q_EMIT mouse.pointerFrame(&mouse);
        lastPid = pid;
        heldPid = 0;
        polls = 0;
        ++drags;
        qInfo("PS_GEOMETRY_DRAG=%d %d,%d to %d,%d", pid, start.x(), start.y(), end.x(), end.y());
    }
    // Save each new buffer of a mapped result thumbnail so the gate can measure its output, geometry and pixels.
    void reportResults() {
        for (auto *w : workspace()->windows()) {
            if (w->isDeleted() || !w->readyForPainting() || !w->output() || !w->surface() || !w->surface()->isMapped() ||
                !w->surface()->buffer() || fixtureAppMode(w->pid()) != "--result") continue;
            auto *buffer = w->surface()->buffer();
            if (results.value(w) == buffer) continue;
            const GraphicsBufferView view(buffer, GraphicsBuffer::Read);
            const QString path = QStringLiteral("%1/ps-result-%2-%3.png").arg(qEnvironmentVariable("XDG_RUNTIME_DIR")).arg(w->pid()).arg(w->output()->name());
            if (view.isNull() || !view.image()->save(path)) continue;
            results.insert(w, buffer);
            const auto r = w->frameGeometry().toRect();
            qInfo("PS_GEOMETRY_RESULT=%d %s %d,%d %dx%d", w->pid(), qPrintable(w->output()->name()), r.x(), r.y(), r.width(), r.height());
        }
    }
    QHash<Window *, GraphicsBuffer *> results;
    QTimer poll;
    FixtureMouse mouse;
    bool ready = false, repainted = false;
    int lastPid = 0, heldPid = 0, drags = 0, polls = 0;
};
KWIN_EFFECT_FACTORY_SUPPORTED_ENABLED(GeometryInput, "plasma_geometry_input.json", return geometryFixture();, return false;)
}
#include "plasma_geometry_input.moc"
