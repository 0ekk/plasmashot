#include "effect_text.hpp"
#include "capture_authority.hpp"
#include "editor.hpp"
#include "hdr_capture.hpp"
#include "export_pipe.hpp"
#include <thread>
#include "ipc.hpp"
#include "save_stage.hpp"
#include "result_receipt.hpp"
#include "plugin/recording_state.hpp"
#include "shared/audio_timeline.hpp"
#include "shared/process_environment.hpp"
#include "shared/ocr_result.hpp"
#include "shared/trusted_path.hpp"

#include <config-kwin.h>
#include <core/backendoutput.h>
#include <core/output.h>
#include <effect/effect.h>
#include <effect/effecthandler.h>
#include <main.h>
#include <scene/windowitem.h>
#include <scene/workspacescene.h>
#include <wayland/clientconnection.h>
#include <wayland/surface.h>
#include <wayland_server.h>
#include <workspace.h>
#include <window.h>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>
#include <QProcess>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QSocketNotifier>
#include <QTimer>
#include <cerrno>
#include <fcntl.h>
#include <linux/close_range.h>
#include <map>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace plasmashot::plasma {
namespace {
constexpr auto objectPath = "/org/plasmashot/Plasma";

bool idlePeer(int fd) {
    char byte;
    ssize_t count;
    do { count = recv(fd, &byte, 1, MSG_DONTWAIT | MSG_PEEK); } while (count < 0 && errno == EINTR);
    return count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
}

bool callerSocket(int fd, const QString &sender) {
    const int flags = fcntl(fd, F_GETFL);
    if (flags < 0 || !(flags & O_NONBLOCK) || !ipc::isPrivateSocket(fd) || !idlePeer(fd)) return false;
    // Also require an unnamed local endpoint and a peer created by this bus caller.
    sockaddr_un local{};
    socklen_t size = sizeof(local);
    if (getsockname(fd, reinterpret_cast<sockaddr *>(&local), &size) || local.sun_family != AF_UNIX ||
        size != offsetof(sockaddr_un, sun_path)) return false;
    ucred cred{};
    size = sizeof(cred);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &size) || size != sizeof(cred) || cred.pid <= 0) return false;
    const auto *bus = QDBusConnection::sessionBus().interface();
    if (!bus || !sender.startsWith(':')) return false;
    const auto pid = bus->servicePid(sender);
    return pid.isValid() && pid.value() == uint(cred.pid);
}

QProcessEnvironment editorEnvironment() {
    const auto startup = KWin::kwinApp()->processStartupEnvironment();
    QProcessEnvironment env;
    for (const auto &name : startup.keys()) {
        if (name == QStringLiteral("PLASMASHOT_LANGUAGE") || desktopEnvironmentNameAllowed(name.toStdString()))
            env.insert(name, startup.value(name));
    }
    env.insert(QStringLiteral("WAYLAND_DISPLAY"), KWin::waylandServer()->socketName());
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("wayland"));
    env.insert(QStringLiteral("PATH"), QStringLiteral("/usr/bin:/bin"));
    return env;
}

void startHelper(QProcess *child, const std::string &program, const QStringList &arguments, int payload, int guard, int control = -1) {
    child->setProgram(QString::fromStdString(program));
    child->setArguments(arguments);
    child->setProcessEnvironment(editorEnvironment());
    child->setWorkingDirectory(QStringLiteral("/"));
    child->setStandardInputFile(QProcess::nullDevice());
    child->setStandardOutputFile(QProcess::nullDevice());
    child->setProcessChannelMode(QProcess::ForwardedErrorChannel);
    // Prepare the diagnostic before fork; the child only manipulates descriptors.
    child->setChildProcessModifier([child, payload, guard, control, descriptorError = effectText("private capture descriptors").toLocal8Bit()] {
        // Keep Qt's internal exec-error channel functional until exec.
        if (close_range(3, ~0u, CLOSE_RANGE_CLOEXEC) == -1 || (payload >= 0 && fcntl(payload, F_SETFD, 0) == -1) || fcntl(guard, F_SETFD, 0) == -1 ||
            (control >= 0 && fcntl(control, F_SETFD, 0) == -1))
            child->failChildProcessModifier(descriptorError.constData(), errno);
    });
    child->start();
    child->setChildProcessModifier({});
}

void releaseHelper(QProcess *child, QObject *service) {
    QObject::disconnect(child, nullptr, service, nullptr);
    if (child->state() == QProcess::NotRunning) {
        child->deleteLater();
        return;
    }
    // Guard EOF lets the helper exit normally. Leave only Qt-owned callbacks after effect unload.
    child->setParent(nullptr);
    QObject::connect(child, SIGNAL(finished(int,QProcess::ExitStatus)), child, SLOT(deleteLater()));
    if (child->state() == QProcess::Starting)
        QObject::connect(child, SIGNAL(errorOccurred(QProcess::ProcessError)), child, SLOT(deleteLater()));
    QTimer::singleShot(5000, child, SLOT(kill()));
}

struct Helper {
    KWin::FileDescriptor guard, peer;
    QDBusUnixFileDescriptor png;
    QDBusUnixFileDescriptor clipboardHeic;
    KWin::FileDescriptor control, childControl;
    std::unique_ptr<QSocketNotifier> commands;
    std::unique_ptr<ResultReceipt> result;
    bool copying = false;
    bool excludedWindow = false;
};
}

// Only this object is exported. The session bus cannot address the private
// command handler, request a specific rectangle, choose a path or read pixels.
class CaptureService final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.plasmashot.Plasma1")
public:
    CaptureService() {
        m_shotTimeout.setSingleShot(true);
        m_shotTimeout.setTimerType(Qt::PreciseTimer);
        connect(&m_shotTimeout, &QTimer::timeout, this, [this] { stop(effectText("Screen capture timed out")); });
        m_pull.setSingleShot(true);
        m_pull.setTimerType(Qt::PreciseTimer);
        connect(&m_pull, &QTimer::timeout, this, &CaptureService::sendLiveFrame);
        m_registered = QDBusConnection::sessionBus().registerObject(QString::fromLatin1(objectPath), this,
                                                                    QDBusConnection::ExportScriptableSlots);
        // Status bars read the v1 recording state from the same socket as with the Hyprland plugin.
        if (std::string error; !m_recordingState.start({}, &error)) qWarning("PlasmaShot recording state socket: %s", error.c_str());
    }

    ~CaptureService() override {
        if (m_registered) QDBusConnection::sessionBus().unregisterObject(QString::fromLatin1(objectPath));
        stop(effectText("The KWin screenshot effect was unloaded."));
        revokePins();
    }

public Q_SLOTS:
    Q_SCRIPTABLE QString Start(const QDBusMessage &request) {
        // A second launch during a recording stops and saves it, like the Hyprland record toggle.
        if (m_live && m_live->recording && !m_live->stopped) {
            liveReply({{"kind", "record-toggle"}});
            return {};
        }
        return start(request, {}, false, {});
    }

    Q_SCRIPTABLE QString StartAction(const QString &action, const QString &mode, const QDBusMessage &request) {
        refreshEffectLanguage();
        if ((action != "direct" && action != "quick") ||
            (!mode.isEmpty() && mode != "region" && mode != "window" && mode != "fullscreen"))
            return effectText("Invalid screenshot request.");
        if (action == "quick") {
            const QDir config(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation));
            QSettings settings(config.filePath(QStringLiteral("plasmashot.ini")), QSettings::IniFormat);
            if (settings.value(QStringLiteral("Capture/allow_quick")).toString().compare(QStringLiteral("true"), Qt::CaseInsensitive) != 0)
                return effectText("Quick capture is disabled. Enable allow_quick in the Capture settings.");
        }
        return start(request, mode, false, {}, action);
    }

    Q_SCRIPTABLE QString StartExportPipe(const QString &path, const QDBusUnixFileDescriptor &pin, const QDBusUnixFileDescriptor &peer, const QDBusMessage &request) {
        refreshEffectLanguage();
        if (!fifo::enabled()) return effectText("External FIFO export is disabled.");
        auto target = fifo::Target::resolve(path);
        if (!target.same(pin) || !callerSocket(peer.fileDescriptor(), request.service())) return effectText("Invalid screenshot request.");
        if (m_child) {
            (void)ipc::send(peer.fileDescriptor(), {{"kind", "pipe-error-header"}, {"error", effectText("A screenshot is already active.")}});
            return {};
        }
        const auto error = start(request, QStringLiteral("export-pipe"), false, peer);
        if (error.isEmpty() && m_request && m_channel) {
            m_pipe = std::make_unique<PipeSession>();
            m_pipe->target = std::move(target);
            const auto revoke = [this] { stop(effectText("The screen layout or lock state changed."), false); };
            for (auto *output : KWin::workspace()->outputs()) {
                if (!output) continue;
                connect(output, &KWin::LogicalOutput::aboutToChange, m_pipe.get(), revoke, Qt::DirectConnection);
                connect(output, &KWin::LogicalOutput::geometryChanged, m_pipe.get(), revoke, Qt::DirectConnection);
                connect(output, &KWin::LogicalOutput::scaleChanged, m_pipe.get(), revoke, Qt::DirectConnection);
                connect(output, &KWin::LogicalOutput::transformChanged, m_pipe.get(), revoke, Qt::DirectConnection);
                connect(output, &KWin::LogicalOutput::currentModeChanged, m_pipe.get(), revoke, Qt::DirectConnection);
            }
        }
        return error;
    }

    Q_SCRIPTABLE QString StartShot(const QString &mode, bool editor, const QDBusUnixFileDescriptor &peer, const QDBusMessage &request) {
        if (m_child) return effectText("A screenshot is already active.");
        if ((mode != "region" && mode != "fullscreen" && mode != "window") || !callerSocket(peer.fileDescriptor(), request.service()))
            return effectText("Invalid screenshot request.");
        return start(request, mode, editor, peer);
    }

private:
    QString start(const QDBusMessage &request, const QString &shotMode, bool shotEditor, const QDBusUnixFileDescriptor &shotPeer, const QString &action = {}) {
        using namespace KWin;
        if (m_child) return effectText("A screenshot is already active.");
        refreshEffectLanguage();
        const auto editor = security::trustedExecutablePath(PLASMASHOT_EDITOR_PATH);
        if (!editor) return effectText("Install the matching PlasmaShot editor and start a new Plasma session.");
        // The default-enabled effect can be constructed before Wayland starts.
        if (!m_authority) {
            m_authority = std::make_unique<CaptureAuthority>();
            connect(m_authority.get(), &CaptureAuthority::revoked, this, [this] {
                clearLive();
                if (m_shotPeer.isValid()) stop(effectText("The capture session was cancelled."), false);
            }, Qt::DirectConnection);
        }
        auto lease = m_authority->begin();
        if (!lease.peer) return effectText("KWin could not start an unlocked capture session.");
        int sockets[2];
        if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, sockets)) {
            m_authority->cancel();
            return effectText("Could not create the private editor channel.");
        }
        m_generation = lease.generation;
        m_childGuard = std::move(lease.peer);
        m_channel = FileDescriptor(sockets[0]);
        m_childChannel = FileDescriptor(sockets[1]);
        m_notifier = std::make_unique<QSocketNotifier>(m_channel.get(), QSocketNotifier::Read);
        connect(m_notifier.get(), &QSocketNotifier::activated, this, [this, id = m_generation] {
            if (m_generation == id && m_channel) command();
        });

        m_action = action;
        m_actionMode = action.isEmpty() ? QString{} : shotMode;
        if (shotPeer.isValid()) {
            m_shotMode = shotMode;
            m_shotEditor = shotEditor;
            m_shotPeer = shotPeer;
            m_shotNotifier = new QSocketNotifier(shotPeer.fileDescriptor(), QSocketNotifier::Read, this);
            connect(m_shotNotifier, &QSocketNotifier::activated, this, [this, id = m_generation] {
                if (id == m_generation && m_shotPeer.isValid()) stop(effectText("The capture session was cancelled."), false);
            });
            m_shotTimeout.start(300000);
        }

        auto *child = new QProcess(this);
        m_child = child;
        connect(child, &QProcess::started, this, [this] {
            m_childChannel.reset();
            m_childGuard.reset();
            m_settling.start();
            freezeWhenReady(m_generation);
        });
        connect(child, &QProcess::errorOccurred, this, [this, child](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) stop(effectText("Could not start the installed screenshot editor: %1").arg(child->errorString()));
        });
        connect(child, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
            stop(m_request ? effectText("The screenshot editor exited during startup.") : effectText("The private editor connection closed."),
                 m_request.has_value() || code != 0 || status != QProcess::NormalExit);
        });
        const int peer = m_childChannel.get(), guard = m_childGuard.get();
        request.setDelayedReply(true);
        m_request = request;
        startHelper(child, *editor, {QStringLiteral("--editor"), QString::number(peer), QString::number(guard)}, peer, guard);
        QTimer::singleShot(12000, this, [this, id = m_generation] {
            if (m_request && m_generation == id) stop(effectText("The screenshot editor timed out during startup."));
        });
        return {};
    }

    void discardPin(QProcess *child) {
        if (m_pendingPin == child) m_pendingPin = nullptr;
        m_pins.erase(child); // Guard EOF revokes this one helper.
        releaseHelper(child, this);
    }

    void revokePins() {
        m_pendingResult.reset();
        while (!m_pins.empty()) discardPin(m_pins.begin()->first);
    }

    void pinFailed(QProcess *child, const QString &error) {
        if (!m_pins.contains(child)) return;
        const bool pending = m_pendingPin == child;
        discardPin(child);
        if (pending && (!m_authority->valid(m_generation) ||
            !ipc::send(m_channel.get(), {{"kind", "result"}, {"error", error}}))) stop(error);
    }

    void excludePinWindow(KWin::Window *window) {
        auto *surface = window->surface();
        if (!surface || window->isDeleted()) return;
        // Wayland's peer credential identifies the child even if another client uses the same app id.
        const auto pid = surface->client()->processId();
        const auto found = std::ranges::find_if(m_pins, [pid](const auto &pin) {
            return pid > 0 && pin.first->processId() == pid;
        });
        if (found == m_pins.end()) return;
        auto *child = found->first;
        if (!m_pinWindows.contains(window)) {
            m_pinWindows.insert(window);
            connect(window, &QObject::destroyed, this, [this, window] { m_pinWindows.remove(window); });
            connect(window, &KWin::Window::excludeFromCaptureChanged, this, [this, window, owner = QPointer<QProcess>(child)] {
                if (owner && !window->excludeFromCapture()) pinFailed(owner, effectText("KWin stopped excluding the pin from screenshots."));
            });
        }
        window->setExcludeFromCapture(true);
        if (!window->excludeFromCapture()) {
            pinFailed(child, effectText("KWin could not exclude the pin from future screenshots."));
            return;
        }
        found->second.excludedWindow = true;
        if (child != m_pendingPin || child->state() != QProcess::Running) return;
        if (!m_authority->finishCapture(m_generation) || !ipc::send(m_channel.get(), {{"kind", "result"}, {"error", QString{}}})) {
            stop(effectText("The capture session ended before the pin was ready."));
            return;
        }
        m_pendingPin = nullptr; // Acknowledged pins outlive their editor's capture session.
    }

    bool pinsExcluded() const {
        return std::ranges::all_of(m_pinWindows, &KWin::Window::excludeFromCapture);
    }

    void watchHelpers() {
        using namespace KWin;
        if (m_windowAdded) return;
        m_windowAdded = connect(workspace(), &Workspace::windowAdded, this, &CaptureService::excludePinWindow, Qt::DirectConnection);
        connect(effects, &EffectsHandler::screenAboutToLock, this, &CaptureService::revokePins, Qt::DirectConnection);
        connect(effects, &EffectsHandler::screenLockingChanged, this, [this](bool locked) { if (locked) revokePins(); }, Qt::DirectConnection);
        connect(effects, &QObject::destroyed, this, &CaptureService::revokePins);
        connect(qApp, &QCoreApplication::aboutToQuit, this, &CaptureService::revokePins, Qt::DirectConnection);
        connect(workspace(), &Workspace::outputsChanged, this, [this] {
            m_pendingResult.reset();
            for (auto it = m_pins.begin(); it != m_pins.end();) {
                auto current = it++;
                if (current->second.result) discardPin(current->first);
            }
        }, Qt::DirectConnection);
    }

    QProcess *trackHelper(const QDBusUnixFileDescriptor &png) {
        using namespace KWin;
        watchHelpers();
        int sockets[2];
        if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, sockets))
            return nullptr;
        auto *child = new QProcess(this);
        m_pins.emplace(child, Helper{FileDescriptor(sockets[0]), FileDescriptor(sockets[1]), png});
        connect(child, &QProcess::started, this, [this, child] {
            auto &pin = m_pins.at(child);
            if (!pin.result) pin.png = {};
            pin.peer.reset();
            pin.childControl.reset();
            // The first surface can map before Qt dispatches the started signal.
            for (auto *window : KWin::workspace()->windows()) excludePinWindow(window);
        });
        connect(child, &QProcess::errorOccurred, this, [this, child](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) pinFailed(child, effectText("Could not start the pin helper."));
        });
        connect(child, &QProcess::finished, this, [this, child] { pinFailed(child, effectText("The pin helper closed before it was ready.")); });
        return child;
    }

    QString startPin(const QDBusUnixFileDescriptor &png, const QRect &geometry) {
        if (!m_authority->canSelectWindow(m_generation) || !geometry.isValid() || !ipc::isSealedPng(png.fileDescriptor()))
            return effectText("Invalid or cancelled pin request.");
        const auto executable = security::trustedExecutablePath(PLASMASHOT_EDITOR_PATH);
        if (!executable) return effectText("The installed screenshot helper is unavailable.");
        int sockets[2];
        if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, sockets))
            return effectText("Could not create the pin's private guard.");
        KWin::FileDescriptor control(sockets[0]), peer(sockets[1]);
        auto *child = trackHelper(png);
        if (!child) return effectText("Could not create the pin's private guard.");
        auto &helper = m_pins.at(child);
        helper.control = std::move(control);
        helper.childControl = std::move(peer);
        helper.commands = std::make_unique<QSocketNotifier>(helper.control.get(), QSocketNotifier::Read);
        connect(helper.commands.get(), &QSocketNotifier::activated, this, [this, child] { pinCommand(child); });
        m_pendingPin = child;
        QTimer::singleShot(10000, this, [this, child = QPointer<QProcess>(child)] {
            if (child && m_pendingPin == child) pinFailed(child, effectText("The pin helper timed out during startup."));
        });
        const int fd = png.fileDescriptor(), guard = helper.peer.get(), commands = helper.childControl.get();
        startHelper(child, *executable, {QStringLiteral("--pin"), QString::number(fd), QString::number(guard),
                    QString::number(geometry.x()), QString::number(geometry.y()), QString::number(geometry.width()),
                    QString::number(geometry.height()), QString::number(commands)}, fd, guard, commands);
        return {};
    }

    // A pin outlives its capture generation. Its text reaches the clipboard only while KWin still excludes
    // the pin from capture and the session is unlocked; a lock revokes every pin.
    void pinCommand(QProcess *child) {
        const auto found = m_pins.find(child);
        if (found == m_pins.end()) return;
        auto &helper = found->second;
        const auto packet = ipc::receive(helper.control.get());
        if (!packet || helper.result || !helper.excludedWindow || !m_authority->unlocked() || !idlePeer(helper.guard.get()) ||
            packet->message.value("kind") != QStringLiteral("copy-text") || !packet->fd.isValid()) {
            discardPin(child);
            return;
        }
        const auto error = m_authority->publishPinText(ipc::readSealed(packet->fd.fileDescriptor(), OcrMaxBytes));
        if (!ipc::send(helper.control.get(), {{"kind", "result"}, {"error", error}})) discardPin(child);
    }

    bool feedbackRequested(const QJsonObject &message, int fd, bool copy) const {
        if (!message.value("feedback").toBool() || !message.value("thumbnail").isBool() || !message.value("notify").isBool() ||
            !(message.value("thumbnail").toBool() || message.value("notify").toBool())) return false;
        const auto output = message.value("output").toString();
        if (!std::ranges::any_of(m_outputs, [&](const auto &entry) { return entry.first == output; })) return false;
        if (fd < 0) return !copy && !message.value("thumbnail").toBool() && message.value("notify").toBool();
        return ipc::isSealedPng(fd);
    }

    bool resultLive(QProcess *child) const {
        const auto found = m_pins.find(child);
        if (found == m_pins.end() || !found->second.result || !m_authority->unlocked()) return false;
        return idlePeer(found->second.guard.get());
    }

    void resultCommand(QProcess *child) {
        if (!resultLive(child)) { discardPin(child); return; }
        auto &helper = m_pins.at(child);
        auto packet = ipc::receive(helper.control.get());
        if (!packet || packet->fd.isValid() || helper.copying) { discardPin(child); return; }
        const auto reply = [this, child](const QString &error) {
            const auto it = m_pins.find(child);
            if (it == m_pins.end()) return;
            auto &helper = it->second;
            helper.copying = false;
            if (!ipc::send(helper.control.get(), {{"kind", "result"}, {"error", error}, {"canDelete", helper.result->canDelete()},
                                                  {"canRestore", helper.result->canRestore()}})) discardPin(child);
        };
        const auto kind = packet->message.value("kind").toString();
        if (kind == "delete") { reply(m_authority->undoResult(*helper.result)); return; }
        if (kind != "copy" || !helper.png.isValid()) { discardPin(child); return; }
        if (helper.result->ownsSelection()) { reply({}); return; }
        helper.copying = true;
        helper.result->prepareCopy([this, child, reply] {
            if (!resultLive(child)) { discardPin(child); return; }
            auto &helper = m_pins.at(child);
            const bool hdr = helper.clipboardHeic.isValid();
            const auto &source = hdr ? helper.clipboardHeic : helper.png;
            reply(m_authority->copyResult(*helper.result, ipc::readSealed(source.fileDescriptor(), ipc::maxPngBytes), hdr));
        });
    }

    void startResult(const ipc::Packet &packet, std::unique_ptr<ResultReceipt> result) {
        const auto &png = packet.fd;
        const auto &options = packet.message;
        if (!m_authority->valid(m_generation)) return;
        const auto executable = security::trustedExecutablePath(PLASMASHOT_EDITOR_PATH);
        if (!executable) return;
        int sockets[2];
        if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, sockets)) return;
        KWin::FileDescriptor control(sockets[0]), peer(sockets[1]);
        QJsonObject info{{"kind", "result-info"}, {"path", result->path}, {"output", options.value("output")},
                         {"thumbnail", options.value("thumbnail")}, {"notify", options.value("notify")},
                         {"canDelete", result->canDelete()}, {"canRestore", result->canRestore()}};
        if (options.value("kind") == QStringLiteral("preview")) info.insert(QStringLiteral("previewOnly"), true);
        for (const auto key : {"mode", "windowClass", "windowTitle"}) {
            const auto value = options.value(key);
            if (value.isString() && value.toString().size() <= 256) info.insert(key, value);
        }
        int dragFd = -1;
        if (options.contains("dragFormat") && options.value("thumbnail").toBool()) {
            const bool hdr = options.value("dragFormat") == QStringLiteral("heic");
            info.insert(QStringLiteral("dragMime"), hdr ? QStringLiteral("image/heic") : QStringLiteral("image/png"));
            const auto output = options.value("output").toString();
            const auto it = std::ranges::find_if(m_outputs, [&](const auto &entry) { return entry.first == output; });
            if (it == m_outputs.end()) return;
            const auto path = result->dragPath(hdr ? ".heic" : ".png", displayFileName(it - m_outputs.begin(), output, hdr));
            if (!path.isEmpty()) info.insert(QStringLiteral("dragPath"), path);
            else if (hdr) dragFd = packet.heic.fileDescriptor();
        }
        if (!ipc::send(control.get(), info, dragFd)) return;
        auto *child = trackHelper(png);
        if (!child) return;
        auto &helper = m_pins.at(child);
        if (options.value("clipboardFormat") == QStringLiteral("heic")) helper.clipboardHeic = packet.heic;
        helper.result = std::move(result);
        helper.control = std::move(control);
        helper.childControl = std::move(peer);
        helper.commands = std::make_unique<QSocketNotifier>(sockets[0], QSocketNotifier::Read);
        connect(helper.commands.get(), &QSocketNotifier::activated, this, [this, child] { resultCommand(child); });
        // A hung startup (or notification-only worker) cannot retain undo authority indefinitely.
        QTimer::singleShot(15000, this, [this, child = QPointer<QProcess>(child)] {
            const auto found = m_pins.find(child.data());
            if (found != m_pins.end() && !found->second.excludedWindow) discardPin(child.data());
        });
        const int fd = png.fileDescriptor(), guard = helper.peer.get();
        startHelper(child, *executable, {QStringLiteral("--result"), QString::number(fd), QString::number(sockets[1]), QString::number(guard)}, fd, guard, sockets[1]);
    }

    void freezeWhenReady(quint64 id) {
        if (id != m_generation || !m_channel) return;
        if (!m_authority->valid(id)) { stop(effectText("The capture session was cancelled.")); return; }
        // A closing application menu can still have a fade animation in the
        // paint stack. Wait briefly for natural completion without ever
        // sampling a frame under an unsupported effect or toggling an effect.
        if (m_settling.elapsed() < 1200 && !captureEffectError().isEmpty()) {
            QTimer::singleShot(40, this, [this, id] { freezeWhenReady(id); });
            return;
        }
        const auto error = freeze();
        if (!error.isEmpty()) {
            (void)ipc::send(m_channel.get(), {{"kind", "error"}, {"error", error}});
            stop(error);
            return;
        }
        m_awaitOpen = true;
    }

    QString freeze() {
        using namespace KWin;
        if (!m_authority->valid(m_generation)) return effectText("The capture session was cancelled.");
        if (!pinsExcluded()) return effectText("KWin could not exclude a pinned image from capture.");
        const auto outputs = workspace()->outputs();
        if (outputs.empty() || outputs.size() > ipc::maxOutputs) return effectText("Unsupported number of screens.");
        qsizetype remaining = ipc::maxBytes;
        QSet<QString> names;
        for (const auto *output : outputs) {
            if (!output || !output->backendOutput() || output->isPlaceholder() || output->name().isEmpty() || names.contains(output->name()))
                return effectText("The screen layout is unavailable or ambiguous.");
            names.insert(output->name());
            const auto size = output->pixelSize();
            const qint64 pixels = qint64(size.width()) * size.height();
            const int bytesPerPixel = output->backendOutput()->highDynamicRange() ? 12 : 4;
            if (size.isEmpty() || pixels > 32 * 1024 * 1024 || pixels > remaining / bytesPerPixel)
                return effectText("The screen layout exceeds the capture size limit.");
            remaining -= pixels * bytesPerPixel;
        }
        m_cursor = {};
        const QDir config(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation));
        QSettings settings(config.filePath(QStringLiteral("plasmashot.ini")), QSettings::IniFormat);
        if (settings.value(QStringLiteral("Capture/include_cursor"), false).toBool()) {
            const auto error = freezeCaptureCursor(m_cursor);
            if (!error.isEmpty()) return error;
        }
        // KWin only processes another Wayland commit when this event returns.
        // The editor shows its windows only after receiving the ready packet.
        for (auto *output : outputs) {
            if (!m_authority->valid(m_generation)) return effectText("The screen layout or lock state changed.");
            EditorFrame frame;
            frame.name = output->name();
            frame.logicalGeometry = static_cast<QRect>(output->geometry());
            frame.hdrOutput = output->backendOutput()->highDynamicRange();
            if (m_pipe) {
                auto capture = captureSdrOutput(output, m_cursor);
                if (capture.image.isNull()) return effectText("Could not capture %1: %2").arg(frame.name, capture.error);
                // KWin readback is upright. V1 consumers rotate native pixels and then mirror in logical space.
                const int transform = int(output->transform().kind());
                auto pixels = std::move(capture.image);
                if (transform & 4) pixels = std::move(pixels).flipped(Qt::Horizontal);
                if (transform & 3) pixels = pixels.transformed(QTransform().rotate(-90 * (transform & 3)));
                pixels = std::move(pixels).convertToFormat(QImage::Format_RGBA8888);
                if (pixels.isNull() || pixels.size() != output->modeSize()) return effectText("The screen layout is unavailable or ambiguous.");
                m_pipe->frames.append({frame.name, frame.logicalGeometry, output->scale(), transform, std::move(pixels)});
                continue;
            }
            if (frame.hdrOutput) {
                auto result = captureHdrOutput(output, m_cursor);
                frame.hdr = std::move(result.image);
                frame.referenceWhiteNits = result.referenceWhiteNits;
                frame.hdrError = result.error;
            }
            if (frame.hdr.isNull() && m_authority->valid(m_generation)) {
                auto result = captureSdrOutput(output, m_cursor);
                if (result.image.isNull()) return effectText("Could not capture %1: %2").arg(frame.name, result.error);
                frame.sdr = std::move(result.image);
                frame.referenceWhiteNits = result.referenceWhiteNits;
            }
            if (!m_authority->valid(m_generation) || !ipc::sendFrame(m_channel.get(), frame))
                return effectText("Could not deliver the frozen screen to the editor.");
            m_outputs.append({frame.name, !frame.hdr.isNull()});
        }
        if (m_pipe) {
            QJsonArray outputNames;
            for (const auto &f : m_pipe->frames) outputNames.append(f.name);
            if (!m_authority->valid(m_generation) || !ipc::send(m_channel.get(), {{"kind", "pipe-picker"},
                    {"outputs", outputNames}, {"destination", m_pipe->target.path}})) return effectText("The capture session was cancelled.");
            return {};
        }
        m_windowBudget = remaining;
        const bool windowPicking = snapshotWindowTargets();
        QJsonObject ready{{"kind", "ready"}, {"count", outputs.size()}, {"textClipboard", true}, {"windowPicking", windowPicking},
                          {"displaySet", true}, {"pin", true}, {"resultFeedback", true}, {"outputPreferences", true},
                          {"hdrOutputChoices", true}, {"scrolling", true}, {"recording", true}};
        if (m_shotPeer.isValid()) {
            ready.insert(QStringLiteral("shotMode"), m_shotMode);
            ready.insert(QStringLiteral("shotEditor"), m_shotEditor);
        }
        if (!m_action.isEmpty()) {
            ready.insert("action", m_action);
            ready.insert("actionMode", m_actionMode);
        }
        if (!m_authority->valid(m_generation) || !ipc::send(m_channel.get(), ready))
            return effectText("The capture session ended before the editor was ready.");
        return {};
    }

    bool snapshotWindowTargets() {
        const auto *focused = KWin::workspace()->activeWindow();
        const auto stack = KWin::kwinApp()->scene()->containerItem()->sortedChildItems();
        for (auto it = stack.crbegin(); it != stack.crend(); ++it) {
            auto *item = qobject_cast<KWin::WindowItem *>(*it);
            if (!item) continue;
            auto *w = item->window();
            if (!isCaptureWindowEligible(w)) continue;
            const auto geometry = static_cast<QRect>(w->frameGeometry().toAlignedRect());
            if (!ipc::validGeometry(geometry)) continue;
            if (m_windows.size() == ipc::maxWindowTargets) { m_windows.clear(); return false; }
            WindowTarget target{int(m_windows.size() + 1), geometry, w->caption().left(256), w->isFullScreen(), w->resourceClass().left(256), w == focused};
            m_windows.append({std::move(target), w});
        }
        return true;
    }

    void captureWindow(const QJsonObject &message) {
        const int id = message.value("id").toInt();
        const QString background = message.value("background").toString();
        if (!m_authority->canSelectWindow(m_generation) || !m_windowsListed || id < 1 || id > m_windows.size() || !message.value("border").isBool() ||
            !message.value("shadow").isBool() || (background != "black" && background != "white" &&
            background != "real" && background != "transparent")) {
            stop(effectText("The editor sent an invalid window selection."));
            return;
        }
        m_selectedWindow.reset();
        const auto &candidate = m_windows.at(id - 1);
        auto *w = candidate.window.data();
        EditorFrame frame;
        QString error;
        if (!pinsExcluded()) {
            error = effectText("KWin could not exclude a pinned image from capture.");
        } else if (!w || !isCaptureWindowEligible(w) || static_cast<QRect>(w->frameGeometry().toAlignedRect()) != candidate.target.geometry) {
            error = effectText("The selected window changed or is no longer available. Choose another target or start a new capture.");
        } else if (captureWindowFrame(w, background, message.value("border").toBool(), message.value("shadow").toBool(), frame, error, m_cursor)) {
            const auto size = frame.hdr.isNull() ? frame.sdr.size() : frame.hdr.size();
            if (qint64(size.width()) * size.height() * (frame.hdr.isNull() ? 4 : 12) > m_windowBudget)
                error = effectText("The selected window exceeds the remaining capture memory limit.");
        } else if (error.isEmpty()) error = effectText("Could not capture the selected window.");
        if (!m_authority->valid(m_generation)) { stop(effectText("The capture session was cancelled.")); return; }
        const bool sent = error.isEmpty() ? ipc::sendFrame(m_channel.get(), frame)
                                          : ipc::send(m_channel.get(), {{"kind", "window-error"}, {"error", error}});
        if (!sent) stop(effectText("Could not deliver the selected window to the editor."));
        else if (error.isEmpty()) m_selectedWindow = SelectedWindow{id, frame.logicalGeometry, w->output(), w->targetScale(),
            background, message.value("border").toBool(), message.value("shadow").toBool(), !frame.hdr.isNull()};
    }

    void clearLive() {
        m_pull.stop();
        m_recordingState.clear();
        if (m_live && m_live->recording) m_authority->discardStage(m_generation);
        m_live.reset();
    }

    void liveReply(const QJsonObject &reply, int fd = -1) {
        if (!ipc::send(m_channel.get(), reply, fd)) stop(effectText("The private editor connection closed."));
    }

    void liveError(bool recording, const QString &error) {
        clearLive();
        liveReply({{"kind", recording ? "record-error" : "scroll-error"}, {"error", error}});
    }

    void startLive(const QJsonObject &message, bool recording, int destination) {
        const auto name = message.value("output").toString();
        const auto frozen = std::ranges::find_if(m_outputs, [&](const auto &entry) { return entry.first == name; });
        const auto outputs = KWin::workspace()->outputs();
        const auto current = std::ranges::find_if(outputs, [&](const auto *output) { return output->name() == name; });
        const QRect crop = ipc::readGeometry(message);
        const auto linear = message.value("linear"), id = message.value("window"), solidAlpha = message.value("solidAlpha");
        // Solid alpha keeps the shadow transparent around a window recorded over its white or black background.
        const bool solid = solidAlpha.toBool();
        if (!solidAlpha.isUndefined() && (!solidAlpha.isBool() || !recording || id.isUndefined())) {
            stop(effectText("The editor sent an invalid live capture request."));
            return;
        }
        if (!m_authority->canSelectWindow(m_generation) || frozen == m_outputs.end() || current == outputs.end() ||
            !crop.isValid() || !linear.isBool() || (id.isUndefined() &&
            (!static_cast<QRect>((*current)->geometry()).contains(crop) || (linear.toBool() && !frozen->second)))) {
            liveError(recording, effectText("Select an area within one captured output."));
            return;
        }
        if (!id.isUndefined() && (!m_selectedWindow || id.toInt(-1) != m_selectedWindow->id || m_selectedWindow->output != *current ||
            !m_selectedWindow->geometry.contains(crop) || (linear.toBool() && !m_selectedWindow->linear) ||
            (solid && m_selectedWindow->background != u"white" && m_selectedWindow->background != u"black"))) {
            liveError(recording, effectText("Select an area within the captured window."));
            return;
        }
        KWin::FileDescriptor writer;
        const int fps = recording ? message.value("fps").toInt() : 30;
        if (recording) {
            if (fps < 1 || fps > 60) { liveError(true, effectText("Choose a recording rate between 1 and 60 frames per second.")); return; }
            QString error;
            const auto file = message.value("name").toString();
            writer = m_authority->stageMovie(m_generation, destination, QFile::encodeName(file), error);
            if (!writer) { liveError(true, error); return; }
            // The staged name passed validation; the directory comes from the editor's open descriptor, not a path string.
            const auto directory = QFile::symLinkTarget(QStringLiteral("/proc/self/fd/%1").arg(destination));
            const char *mode = !id.isUndefined() ? "window" : crop == static_cast<QRect>((*current)->geometry()) ? "fullscreen" : "region";
            m_recordingState.begin("compositor", QDir(directory).filePath(file).toStdString(), mode,
                                   QFileInfo(file).suffix().toLower().toStdString());
        }
        m_live.emplace();
        m_live->recording = recording;
        m_live->intervalNs = 1000000000ll / fps;
        m_live->output = *current;
        m_live->outputScale = (*current)->scale();
        m_live->crop = crop;
        m_live->linear = linear.toBool();
        m_live->windowId = id.toInt();
        m_live->solidAlpha = solid;
        m_live->age.start();
        liveReply({{"kind", recording ? "record-started" : "scroll-started"}}, writer.get());
    }

    void sendLiveFrame() {
        if (!m_live || !m_authority->valid(m_generation)) { stop(effectText("The capture session was cancelled.")); return; }
        auto *output = m_live->output.data();
        const auto crop = m_live->crop;
        const bool linear = m_live->linear;
        const auto id = m_live->windowId;
        auto *window = id ? m_windows.at(id - 1).window.data() : nullptr;
        if (!output || output->scale() != m_live->outputScale || !m_child || m_child->processId() <= 0 || !pinsExcluded() ||
            (!m_live->recording && m_live->age.elapsed() >= 300000) ||
            (id && (!isCaptureWindowEligible(window) || window->output() != output || window->targetScale() != m_selectedWindow->scale ||
             static_cast<QRect>(window->frameGeometry().toAlignedRect()) != m_windows.at(id - 1).target.geometry))) {
            liveError(m_live->recording, effectText("The selected source changed or the capture session expired."));
            return;
        }
        m_live->lastFrame.start();
        const qint64 timestampUs = m_live->recording ? audio::monotonicUs() : -1;
        const auto pid = m_child->processId();
        auto result = window ? captureScrollWindow(window, crop.translated(-m_selectedWindow->geometry.topLeft()),
                m_selectedWindow->background, m_selectedWindow->border, m_selectedWindow->shadow, linear, pid, m_live->solidAlpha)
            : captureScrollRegion(output, crop, linear, pid);
        if (!m_live || !m_authority->valid(m_generation)) { stop(effectText("The capture session was cancelled.")); return; }
        if (result.image.isNull()) { liveError(m_live->recording, result.error.isEmpty() ? effectText("Could not capture the selected source.") : result.error); return; }
        EditorFrame frame;
        frame.name = output->name();
        frame.logicalGeometry = crop;
        frame.hdrOutput = output->backendOutput()->highDynamicRange();
        frame.referenceWhiteNits = result.referenceWhiteNits;
        (linear ? frame.hdr : frame.sdr) = std::move(result.image);
        if (!ipc::sendFrame(m_channel.get(), frame, timestampUs)) stop(effectText("Could not deliver the captured frame."));
    }

    void liveCommand(const QString &kind, const QJsonObject &message, int fd) {
        const bool recording = kind.startsWith("record-");
        const auto op = QStringView(kind).sliced(7);
        const bool start = op == u"start";
        if ((fd >= 0) != (recording && start) || (!start && message.size() != 1) ||
            (m_live && (start || m_live->recording != recording))) {
            stop(effectText("The editor sent an invalid live capture request."));
        } else if (start) {
            startLive(message, recording, fd);
        } else if (recording && op == u"cancel") {
            clearLive();
            liveReply({{"kind", "record-cancelled"}});
        } else if (!recording && op == u"stop") {
            clearLive();
            liveReply({{"kind", "scroll-stopped"}});
        } else if (!m_live) {
            liveError(recording, effectText("Live capture is no longer active."));
        } else if (op == u"pull" && !m_live->stopped && !m_pull.isActive()) {
            const qint64 waitNs = m_live->lastFrame.isValid() ? m_live->intervalNs - m_live->lastFrame.nsecsElapsed() : 0;
            m_pull.start(int((std::max<qint64>(0, waitNs) + 999999) / 1000000));
        } else if (recording && op == u"stop" && !m_live->stopped) {
            m_pull.stop();
            m_live->stopped = true;
            m_recordingState.beginFinalizing();
            liveReply({{"kind", "record-stopped"}, {"timestampUs", qint64(audio::monotonicUs())}});
        } else if (recording && op == u"publish" && m_live->stopped && m_live->lastFrame.isValid()) {
            // The trusted encoder has closed its output after writing the trailer.
            const auto error = m_authority->publishFile(m_generation);
            clearLive();
            liveReply({{"kind", "result"}, {"saved", error.isEmpty()}, {"error", error}});
        } else {
            liveError(recording, effectText("The editor sent an out-of-order live capture request."));
        }
    }

    KWin::FileDescriptor stageDisplaySet(int fd, const QJsonObject &message, QString &error) {
        const auto formats = message.value("hdr").toArray();
        if (formats.isEmpty() || formats.size() != m_outputs.size()) { error = effectText("Invalid display set."); return {}; }
        QList<QByteArray> members;
        for (qsizetype i = 0; i < formats.size(); ++i) {
            const auto &[name, hasHdr] = m_outputs.at(i);
            const auto format = formats.at(i);
            if (!format.isBool() || (format.toBool() && !hasHdr)) { error = effectText("Invalid display format."); return {}; }
            members.append(displayFileName(i, name, format.toBool()));
            if (format.toBool() && message.value("companion").toBool()) members.append(displayFileName(i, name, false));
        }
        return m_authority->stageFile(m_generation, fd, QFile::encodeName(message.value("name").toString()), false, error, members);
    }

    void publishWithClipboard(const ipc::Packet &packet, bool save, bool feedback) {
        watchHelpers();
        m_pendingResult = std::make_unique<ResultReceipt>();
        m_pendingResult->prepareCopy([this, id = m_generation, packet, save, feedback] {
            auto result = std::move(m_pendingResult);
            if (!m_authority->valid(id)) { stop(effectText("The capture session was cancelled.")); return; }
            const bool hdr = packet.message.value("clipboardFormat") == QStringLiteral("heic");
            auto bytes = ipc::readSealed((hdr ? packet.heic : packet.fd).fileDescriptor(), ipc::maxPngBytes);
            QJsonObject reply{{"kind", "result"}};
            QString error;
            if (save) {
                auto outcome = m_authority->publishFileAndImage(id, std::move(bytes), *result, hdr);
                reply.insert(QStringLiteral("saved"), outcome.saved);
                error = std::move(outcome.error);
            } else {
                error = m_authority->publishImage(id, std::move(bytes), result.get(), hdr);
            }
            reply.insert(QStringLiteral("error"), error);
            if (error.isEmpty() && feedback) startResult(packet, std::move(result));
            if (!ipc::send(m_channel.get(), reply)) stop(effectText("The private editor connection closed."));
        }, feedback && packet.message.value("thumbnail").toBool());
    }

    void command() {
        if (!m_authority->valid(m_generation) || (m_shotPeer.isValid() && !idlePeer(m_shotPeer.fileDescriptor()))) {
            stop(effectText("The capture session was cancelled."), false);
            return;
        }
        const auto packet = ipc::receive(m_channel.get(), !m_request);
        if (!packet) { stop(effectText("The private editor connection closed."), false); return; }
        const auto &message = packet->message;
        const QString kind = message.value("kind").toString();
        const int fd = packet->fd.fileDescriptor();
        if (m_request) {
            if (m_awaitOpen && kind == QStringLiteral("list-windows") && fd < 0 && !m_windowsListed) {
                QList<WindowTarget> targets;
                targets.reserve(m_windows.size());
                for (const auto &candidate : m_windows) targets.append(candidate.target);
                m_windowsListed = ipc::sendWindowTargets(m_channel.get(), targets, message.value("outputPreferences").toBool());
                if (!m_windowsListed) stop(effectText("Could not deliver the window list to the editor."));
            } else if (m_awaitOpen && kind == QStringLiteral("opened") && fd < 0) {
                m_awaitOpen = false;
                finishStartup({});
            } else if (kind == QStringLiteral("startup-error") && fd < 0 && message.value("error").isString()) {
                stop(effectText("The editor could not open the capture: %1").arg(message.value("error").toString()));
            } else {
                stop(effectText("The editor sent an invalid startup response."));
            }
            return;
        }
        if (m_pipe) {
            if (kind != "pipe-consent" || fd >= 0 || packet->heic.isValid() || message.size() != 1 || m_pipe->worker.joinable() ||
                !fifo::enabled() || m_shotTimeout.remainingTime() <= 0 || !m_authority->finishCapture(m_generation)) {
                stop(effectText("The capture session was cancelled."), false);
                return;
            }
            auto *pipe = m_pipe.get();
            pipe->worker = std::jthread([this, pipe, id = m_generation, requester = m_shotPeer.fileDescriptor(), editor = m_channel.get()](std::stop_token stopToken) {
                const bool ok = fifo::writeFrames(pipe->target, pipe->frames, {}, stopToken, requester, editor);
                QMetaObject::invokeMethod(this, [this, id, ok] {
                    if (!m_pipe || m_generation != id) return;
                    if (ok && m_authority->valid(id) && idlePeer(m_shotPeer.fileDescriptor()) && idlePeer(m_channel.get())) {
                        (void)ipc::send(m_shotPeer.fileDescriptor(), {{"kind", "pipe-written"}});
                        stop({}, false);
                    } else if (!idlePeer(m_channel.get()) || !m_authority->valid(id)) stop(effectText("The capture session was cancelled."), false);
                    else stop(effectText("External FIFO transfer failed."));
                }, Qt::QueuedConnection);
            });
            return;
        }
        if (m_shotPeer.isValid()) {
            if (kind == "capture-window" && m_shotMode == "window" && fd < 0 && !packet->heic.isValid()) {
                captureWindow(message);
                return;
            }
            if (kind == "shot-cancelled" && message.size() == 1 && fd < 0 && !packet->heic.isValid()) {
                stop(effectText("The capture session was cancelled."), false);
                return;
            }
            if (kind == "shot-error" && message.size() == 2 && !message.value("error").toString().isEmpty() && fd < 0 && !packet->heic.isValid()) {
                stop(message.value("error").toString().left(1024));
                return;
            }
            // Only the installed editor has this channel. It submits after the picker gesture
            // (or after a separate editor confirmation); the public peer is output-only.
            if (kind != "shot-png" || message.size() != 1 || packet->heic.isValid() || !ipc::isSealedPng(fd) ||
                (m_shotMode == "window" && !m_selectedWindow)) {
                stop(effectText("Screen capture returned an invalid image"));
                return;
            }
            if (m_shotTimeout.remainingTime() <= 0 || !m_authority->finishCapture(m_generation)) {
                stop(effectText("The capture session was cancelled."), false);
                return;
            }
            if (ipc::send(m_shotPeer.fileDescriptor(), {{"kind", "shot-result"}}, fd))
                (void)ipc::send(m_channel.get(), {{"kind", "result"}, {"error", QString{}}});
            stop({}, false);
            return;
        }
        if (m_pendingPin || m_pendingResult) { stop(effectText("The editor sent another command before its export was ready.")); return; }
        if (kind.startsWith("scroll-") || kind.startsWith("record-")) {
            if (packet->heic.isValid()) { stop(effectText("Unexpected live capture descriptor.")); return; }
            liveCommand(kind, message, fd);
            return;
        }
        if (m_live) { stop(effectText("Finish or cancel the active capture before exporting.")); return; }
        const bool extended = message.contains("clipboardFormat") || message.contains("dragFormat") || packet->heic.isValid();
        if (extended) {
            const auto copy = message.value("clipboardFormat").toString(), drag = message.value("dragFormat").toString();
            const bool thumbnail = message.value("feedback").toBool() && message.value("thumbnail").toBool();
            const bool copying = kind == QStringLiteral("copy") || message.value("clipboard").toBool();
            const bool needsHeic = ((thumbnail || copying) && copy == "heic") || (thumbnail && drag == "heic");
            if ((kind != "copy" && kind != "publish" && kind != "preview") || (copy != "sdr" && copy != "heic") ||
                (drag != "sdr" && drag != "heic") || (needsHeic && !packet->heic.isValid()) ||
                ((thumbnail || copying || fd >= 0) && !ipc::isSealedPng(fd)) ||
                (packet->heic.isValid() && !ipc::isSealedHeic(packet->heic.fileDescriptor()))) {
                m_authority->discardStage(m_generation);
                if (!ipc::send(m_channel.get(), {{"kind", "result"}, {"saved", false}, {"error", effectText("Invalid HDR export payload.")}}))
                    stop(effectText("The private editor connection closed."));
                return;
            }
        }
        if (message.contains("companion") && (!message.value("companion").isBool() || (kind != "stage" && kind != "stage-set"))) {
            stop(effectText("Invalid SDR companion request.")); return;
        }
        if (kind == QStringLiteral("capture-window") && fd < 0) { captureWindow(message); return; }
        QString error;
        KWin::FileDescriptor stage;
        if (kind == QStringLiteral("pin") && fd >= 0) {
            error = startPin(packet->fd, ipc::readGeometry(message));
            if (error.isEmpty()) return; // Exclusion of the mapped helper releases the final result.
        } else if (kind == QStringLiteral("stage") && fd >= 0 && message.value("name").isString() && message.value("replace").isBool()) {
            stage = m_authority->stageFile(m_generation, fd, QFile::encodeName(message.value("name").toString()), message.value("replace").toBool(), error, {}, message.value("companion").toBool());
        } else if (kind == QStringLiteral("stage-set") && fd >= 0 && message.value("name").isString()) {
            stage = stageDisplaySet(fd, message, error);
        } else if (kind == QStringLiteral("discard") && fd < 0) {
            m_authority->discardStage(m_generation);
            return;
        } else if (kind == QStringLiteral("publish") && message.value("clipboard").toBool()) {
            if (ipc::isSealedPng(fd)) {
                publishWithClipboard(*packet, true, feedbackRequested(message, fd, true));
                return;
            }
            m_authority->discardStage(m_generation);
            error = effectText("Invalid clipboard PNG");
        } else if (kind == QStringLiteral("publish") && (!message.contains("clipboard") || message.value("clipboard").isBool()) &&
                   (fd < 0 || message.value("feedback").toBool())) {
            auto result = feedbackRequested(message, fd, false) ? std::make_unique<ResultReceipt>() : nullptr;
            error = m_authority->publishFile(m_generation, result.get());
            if (error.isEmpty() && result) startResult(*packet,std::move(result));
        } else if (kind == QStringLiteral("copy") && fd >= 0) {
            if (feedbackRequested(message, fd, true)) {
                publishWithClipboard(*packet, false, true);
                return;
            }
            const bool hdr = message.value("clipboardFormat") == QStringLiteral("heic");
            error = m_authority->publishImage(m_generation, ipc::readSealed(hdr ? packet->heic.fileDescriptor() : fd, ipc::maxPngBytes), nullptr, hdr);
        } else if (kind == QStringLiteral("preview")) {
            const bool feedback = feedbackRequested(message, fd, false);
            if ((!feedback && (fd >= 0 || message.value("feedback").toBool())) || !m_authority->finishCapture(m_generation))
                error = effectText("Invalid or cancelled Finish request.");
            else if (feedback) startResult(*packet,std::make_unique<ResultReceipt>());
        } else if (kind == QStringLiteral("copy-text") && fd >= 0) {
            error = m_authority->publishText(m_generation, ipc::readSealed(fd, OcrMaxBytes));
        } else {
            stop(effectText("The editor sent an invalid capture command."));
            return;
        }
        const bool staging = kind == QStringLiteral("stage") || kind == QStringLiteral("stage-set");
        QJsonObject reply{{"kind", staging ? QStringLiteral("stage") : QStringLiteral("result")}, {"error", error}};
        if (kind == QStringLiteral("publish") && message.value("clipboard").toBool()) reply.insert(QStringLiteral("saved"), false);
        if (stage) reply.insert(QStringLiteral("directory"), QString::fromLatin1(m_authority->stagingName()));
        if (!ipc::send(m_channel.get(), reply, stage.get()))
            stop(effectText("The private editor connection closed."));
    }

    void finishStartup(const QString &error) {
        if (m_request) {
            QDBusConnection::sessionBus().send(m_request->createReply(error));
            m_request.reset();
        }
    }
    void stop(const QString &reason, bool shotFailure = true) {
        if (!m_channel) return;
        // Request stop and join before closing any borrowed fd, sending status or releasing the next session.
        const bool pipe = bool(m_pipe);
        m_pipe.reset();
        if (m_shotPeer.isValid()) {
            if (!reason.isEmpty()) {
                const QJsonObject status = shotFailure && m_authority->valid(m_generation)
                    ? QJsonObject{{"kind", "shot-error"}, {"error", reason}}
                    : QJsonObject{{"kind", "shot-cancelled"}};
                (void)ipc::send(m_shotPeer.fileDescriptor(), status);
            }
            m_shotTimeout.stop();
            m_shotNotifier->setEnabled(false);
            m_shotNotifier->deleteLater();
            m_shotNotifier = nullptr;
            m_shotPeer = {};
            m_shotMode.clear();
            m_shotEditor = false;
        }
        finishStartup(pipe ? QString{} : reason); // FIFO status is delivered over the caller-bound peer.
        m_awaitOpen = false;
        clearLive();
        m_selectedWindow.reset();
        m_windows.clear();
        m_outputs.clear();
        m_cursor = {};
        m_pendingResult.reset();
        m_windowsListed = false;
        if (m_authority) m_authority->cancel();
        if (m_notifier) {
            m_notifier->setEnabled(false);
            m_notifier.release()->deleteLater();
        }
        m_channel.reset();
        m_childChannel.reset();
        m_childGuard.reset();
        if (m_pendingPin) discardPin(m_pendingPin);
        releaseHelper(m_child.data(), this);
    }

    struct Candidate { WindowTarget target; QPointer<KWin::Window> window; };
    struct SelectedWindow {
        int id;
        QRect geometry;
        QPointer<KWin::LogicalOutput> output;
        qreal scale;
        QString background;
        bool border, shadow, linear;
    };
    struct LiveSource {
        QPointer<KWin::LogicalOutput> output;
        qreal outputScale = 1;
        QRect crop;
        int windowId = 0;
        bool linear = false, recording = false, stopped = false, solidAlpha = false;
        qint64 intervalNs = 0;
        QElapsedTimer age, lastFrame;
    };
    struct PipeSession : QObject {
        fifo::Target target;
        QList<fifo::Frame> frames;
        std::jthread worker; // Destroy first: the worker borrows target and frames.
    };
    std::unique_ptr<PipeSession> m_pipe;
    QDBusUnixFileDescriptor m_shotPeer;
    QString m_action, m_actionMode;
    QString m_shotMode;
    bool m_shotEditor = false;
    QSocketNotifier *m_shotNotifier = nullptr;
    QTimer m_shotTimeout;
    QTimer m_pull;
    std::optional<LiveSource> m_live;
    std::optional<SelectedWindow> m_selectedWindow;
    QList<Candidate> m_windows;
    QList<QPair<QString, bool>> m_outputs; // Frozen frame order and HDR availability.
    FrozenCursor m_cursor;
    qsizetype m_windowBudget = 0;
    bool m_windowsListed = false;
    bool m_registered = false;
    plasmashot::RecordingStateServer m_recordingState;
    bool m_awaitOpen = false;
    QElapsedTimer m_settling;
    std::unique_ptr<CaptureAuthority> m_authority;
    quint64 m_generation = 0;
    std::optional<QDBusMessage> m_request;
    KWin::FileDescriptor m_channel, m_childChannel, m_childGuard;
    std::unique_ptr<QSocketNotifier> m_notifier;
    QPointer<QProcess> m_child;
    QProcess *m_pendingPin = nullptr;
    std::map<QProcess *, Helper> m_pins;
    std::unique_ptr<ResultReceipt> m_pendingResult;
    QSet<KWin::Window *> m_pinWindows;
    QMetaObject::Connection m_windowAdded;
};
} // namespace plasmashot::plasma

namespace KWin {
class PlasmaShotEffect final : public Effect {
public:
    bool isActive() const override { return false; }
private:
    plasmashot::plasma::CaptureService service;
};
KWIN_EFFECT_FACTORY_SUPPORTED(PlasmaShotEffect, "effect.json",
    return QCoreApplication::applicationVersion() == KWIN_VERSION_STRING && waylandServer();)
} // namespace KWin
#include "effect.moc"
