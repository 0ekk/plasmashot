// KScreenLocker receives one normal pointer motion on the private virtual output.
#include "plasma_fixture_mouse.hpp"
#include <core/output.h>
#include <effect/effect.h>
#include <effect/effecthandler.h>
#include <input.h>
#include <wayland_server.h>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QTimer>
#include <chrono>

namespace KWin {
static bool privateOutput() {
    const QString home = qEnvironmentVariable("HOME");
    const auto outputs = effects->screens();
    return QCoreApplication::arguments().contains(QStringLiteral("--virtual")) && outputs.size() == 1 &&
        outputs.front()->name() == QStringLiteral("Virtual-0") && outputs.front()->pixelSize() == QSize(640, 480) &&
        waylandServer()->socketName() == QStringLiteral("hc-installed-lock") && waylandServer()->isScreenLocked() &&
        QFileInfo(home).canonicalFilePath() == home && home.startsWith(QDir::tempPath() + QStringLiteral("/hc-installed-lock-")) &&
        qEnvironmentVariable("XDG_RUNTIME_DIR") == home + QStringLiteral("/runtime") &&
        qEnvironmentVariable("DBUS_SYSTEM_BUS_ADDRESS") == QStringLiteral("unix:path=") + home + QStringLiteral("/no-system-bus") &&
        qEnvironmentVariableIsEmpty("DISPLAY");
}

class GraceActivity final : public Effect {
public:
    GraceActivity() {
        input()->addInputDevice(&mouse);
        QTimer::singleShot(0, this, [this] {
            if (!privateOutput()) return;
            const auto now = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch());
            Q_EMIT mouse.pointerMotionAbsolute(QPointF(40, 32), now, &mouse);
            Q_EMIT mouse.pointerFrame(&mouse);
        });
    }
    ~GraceActivity() override { input()->removeInputDevice(&mouse); }
    bool isActive() const override { return false; }
private:
    FixtureMouse mouse;
};
KWIN_EFFECT_FACTORY_SUPPORTED_ENABLED(GraceActivity, "plasma_grace_activity.json", return privateOutput();, return false;)
} // namespace KWin
#include "plasma_grace_activity.moc"
