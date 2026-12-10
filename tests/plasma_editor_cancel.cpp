// Compile the private production EditorConnection in this test TU. This lets
// the event filter identify its real queued worker completion by receiver,
// without adding test controls to the installed binary or its protocol.
#define main plasmaApplicationMain
#include "plasma/main.cpp"
#undef main

#include "ui/annotation_editor.hpp"
#include <QAbstractButton>
#include <QClipboard>
#include <QLabel>
#include <QFileDialog>
#include <QPushButton>
#include <QScreen>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/socket.h>

using namespace hyprcapture;
using namespace hyprcapture::plasma;

namespace {
void check(bool ok, const char *what) {
    if (!ok) qFatal("Cancellation test failed: %s", what);
}

// Runs inside QApplication::notify, *after* the outer guard check but before
// the actual queued encoding callback. Its own guard check must still stop it.
class CompletionBarrier final : public QObject {
public:
    CompletionBarrier(EditorConnection &connection, std::function<void()> revoke)
        : receiver(connection), revoke(std::move(revoke)) {}
    bool armed = false;
protected:
    bool eventFilter(QObject *object, QEvent *event) override {
        if (armed && object == &receiver && event->type() == QEvent::MetaCall) {
            armed = false;
            revoke();
        }
        return false;
    }
private:
    EditorConnection &receiver;
    std::function<void()> revoke;
};
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    const QByteArray point(argv[1]);
    QTemporaryDir home;
    check(home.isValid(), "create private HOME");
    QDir directory(home.path());
    check(directory.mkdir("runtime", QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner), "create runtime");
    for (const auto *name : {"DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "QT_PLUGIN_PATH", "QT_QPA_PLATFORMTHEME"}) qunsetenv(name);
    for (const auto *name : {"HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "TMPDIR"}) qputenv(name, QFile::encodeName(home.path()));
    qputenv("XDG_RUNTIME_DIR", QFile::encodeName(home.filePath("runtime")));
    qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=" + QFile::encodeName(home.filePath("no-session-bus")));
    qputenv("DBUS_SYSTEM_BUS_ADDRESS", "unix:path=" + QFile::encodeName(home.filePath("no-system-bus")));
    qputenv("QT_QPA_PLATFORM", "offscreen:configfile=" + QByteArray(argv[2]));
    ui::SessionLockApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    auto *clipboard = app.clipboard();
    clipboard->setText(QStringLiteral("clipboard sentinel"));
    QSignalSpy clipboardChanges(clipboard, &QClipboard::dataChanged);

    const QString outputDir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation) + "/Screenshots";
    check(QDir().mkpath(outputDir), "create private output directory");
    QFile existing(QDir(outputDir).filePath("previous.png"));
    check(existing.open(QIODevice::WriteOnly | QIODevice::NewOnly) && existing.write("previous file") == 13, "create output sentinel");
    existing.close();
    const bool shotSend = point == "shot-send", shotCancel = point == "shot-cancel";
    const bool scriptShot = shotSend || shotCancel || point == "encoded-shot";
    const bool writing = point == "writing-file";
    const bool displaySet = point == "encoded-set";
    const bool mixedSet = displaySet && ui::hdrHeicAvailable();
    const bool hasStage = writing || point == "encoded-file" || displaySet;
    QTemporaryDir stage(hasStage ? QDir(outputDir).filePath(".hyprcapture-XXXXXX") : home.filePath("stage-XXXXXX"));
    check(stage.isValid(), "create private staging directory");
    int wire[2], guardSocket[2];
    check(!socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, wire), "create private frame connection");
    check(!socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, guardSocket), "create private lock connection");
    ui::SessionLockGuard guard(guardSocket[1]);
    auto connection = std::make_unique<EditorConnection>(wire[1], guard);
    bool revoked = false, opened = false, acknowledged = false;
    QWidget *surface = nullptr;
    const auto revoke = [&] {
        check(!revoked, "single revocation per generation");
        revoked = true;
        check(!close(guardSocket[0]), "close original lease");
    };
    // Observe creation of the actual PNG. A larger deterministic noise frame
    // keeps the writer active. Require additional bytes after EOF as evidence
    // that cancellation happened during the write, without a timing sleep.
    QDBusUnixFileDescriptor inotify;
    std::unique_ptr<QSocketNotifier> created;
    qint64 bytesAtLock = -1;
    if (writing) {
        inotify.giveFileDescriptor(inotify_init1(IN_NONBLOCK | IN_CLOEXEC));
        check(inotify.isValid() && inotify_add_watch(inotify.fileDescriptor(), QFile::encodeName(stage.path()), IN_CREATE | IN_CLOSE_WRITE) >= 0,
              "watch the isolated encoder output");
        created = std::make_unique<QSocketNotifier>(inotify.fileDescriptor(), QSocketNotifier::Read);
        QObject::connect(created.get(), &QSocketNotifier::activated, &app, [&] {
            alignas(inotify_event) char bytes[4096];
            const auto length = read(inotify.fileDescriptor(), bytes, sizeof(bytes));
            check(length >= ssize_t(sizeof(inotify_event)), "read create notification");
            const auto *e = reinterpret_cast<const inotify_event *>(bytes);
            check(e->mask & IN_CREATE && QByteArray(e->name) == "image", "worker created the staged image");
            created->setEnabled(false);
            revoke();
            bytesAtLock = QFileInfo(stage.filePath("image")).size();
        });
    }
    CompletionBarrier barrier(*connection, [&] {
        if (point == "encoded-file") {
            const QImage staged(stage.filePath("image"));
            check(staged.size() == QSize(100, 60) && staged.pixelColor(0, 0) == QColor(Qt::green), "encoder completed the private PNG");
        } else if (displaySet) {
            const QDir files(stage.filePath("set"));
            const QString portrait = mixedSet ? "02-Portrait.heic" : "02-Portrait.png";
            check(files.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden) == QStringList{"01-Wide.png", portrait}, "both private display files completed");
            check(QImage(files.filePath("01-Wide.png")).pixelColor(0, 0) == QColor(Qt::green), "first display encoded as PNG");
            QFile second(files.filePath(portrait));
            check(second.open(QIODevice::ReadOnly) && (mixedSet ? second.read(12).mid(4, 4) == "ftyp" : QImage(second.fileName()).pixelColor(0, 0) == QColor(Qt::red)), "second display used its own pixels and format");
            qInfo().noquote() << "Encoded private display files" << files.entryList(QDir::Files).join(", ");
        } else check(point == "encoded-copy" || point == "encoded-pin" || point == "encoded-shot" || point == "legacy-effect", "in-memory PNG completion reached");
        revoke();
    });
    app.installEventFilter(&barrier);

    QSocketNotifier requests(wire[0], QSocketNotifier::Read);
    QObject::connect(&requests, &QSocketNotifier::activated, &app, [&] {
        auto packet = ipc::receive(wire[0]);
        check(bool(packet), "well-formed editor request");
        const auto kind = packet->message.value("kind").toString();
        if (kind == "shot-png") {
            check(shotSend && opened && !acknowledged && packet->message.size() == 1, "single, explicitly requested script PNG");
            const auto bytes = ipc::readSealed(packet->fd.fileDescriptor(), ipc::maxPngBytes);
            const auto png = QImage::fromData(bytes, "PNG");
            check(png.size() == QSize(100, 60) && png.pixelColor(0, 0) == QColor(Qt::green), "sealed PNG has the selected pixels");
            acknowledged = true;
            requests.setEnabled(false);
            check(ipc::send(wire[0], {{"kind", "result"}, {"error", ""}}), "acknowledge the script delivery");
            return;
        }
        if (kind == "list-windows") {
            check(!opened && point == "window-reply" && !packet->fd.isValid(), "window list negotiated at startup");
            check(ipc::sendWindowTargets(wire[0], {{1, {-780, 20, 200, 150}, QStringLiteral("Window"), false}}), "send synthetic window target");
            return;
        }
        if (kind == "capture-window") {
            check(opened && point == "window-reply" && packet->message.value("id").toInt() == 1 && !packet->fd.isValid(), "user picked the synthetic window");
            QImage image(200, 150, QImage::Format_RGBA8888);
            image.fill(Qt::red);
            revoke();
            check(ipc::sendFrame(wire[0], {QStringLiteral("Wide"), {-780, 20, 200, 150}, image, {}, false, 203.0f, {}}), "queue window pixels after guard EOF");
            return;
        }
        if (kind == "scroll-start") {
            check(point == "scroll-reply" && ipc::readGeometry(packet->message) == QRect(-770, 20, 100, 120), "scrolling uses the selected desktop region");
            check(ipc::send(wire[0], {{"kind", "scroll-started"}}), "acknowledge the scrolling request");
            return;
        }
        if (kind == "scroll-pull") {
            check(point == "scroll-reply", "one live frame requested");
            QImage image(100, 120, QImage::Format_RGBA8888);
            image.fill(Qt::red);
            revoke();
            check(ipc::sendFrame(wire[0], {QStringLiteral("Wide"), {-770, 20, 100, 120}, image, {}, false, 203.f, {}}), "queue scrolling pixels after guard EOF");
            return;
        }
        if (kind == "stage" || kind == "stage-set") {
            check((kind == "stage-set") == displaySet, "negotiated staging command");
            if (displaySet) {
                check(packet->message.value("hdr").toArray() == QJsonArray{false, mixedSet}, "one format per frozen display");
                check(QDir(stage.path()).mkdir("set", QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner), "create private display set payload");
            }
            check(opened && (point == "stage-reply" || hasStage) && packet->fd.isValid(), "only a private staging request arrived");
            const QByteArray dirPath = "/proc/self/fd/" + QByteArray::number(packet->fd.fileDescriptor());
            check(QFileInfo(QString::fromLatin1(dirPath)).canonicalFilePath() == outputDir && !packet->message.value("replace").toBool(), "expected destination and no overwrite");
            QDBusUnixFileDescriptor stageFd;
            stageFd.giveFileDescriptor(open(QFile::encodeName(stage.path()), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
            check(stageFd.isValid(), "opened private stage");
            if (point == "stage-reply") revoke();
            else barrier.armed = !writing;
            check(ipc::send(wire[0], {{"kind", "stage"}, {"error", ""}, {"directory", QFileInfo(stage.path()).fileName()}}, stageFd.fileDescriptor()), "send real stage FD");
            return;
        }
        check(kind == "opened" && !opened, "no copy, publication, duplicate or unexpected request");
        opened = true;
        for (auto *w : app.topLevelWidgets()) if (w->objectName() == "plasmaScreen-Wide" && w->isVisible()) surface = w;
        check(surface, "editor opened on named synthetic output");
        if (point == "window-reply") { QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, {80, 80}); return; }
        if (displaySet) {
            for (const auto *name : {"plasmaWindowOptions", "plasmaEachDisplay", "plasmaSave"}) {
                auto *b = surface->findChild<QAbstractButton *>(name);
                check(b && b->isVisible() && b->isEnabled(), "display set action available");
                b->click();
            }
            return;
        }
        if (point == "encoded-shot") barrier.armed = true;
        QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, {30, 20});
        if (point == "selection") revoke();
        QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, writing ? QPoint(799, 599) : QPoint(130, point == "scroll-reply" ? 140 : 80));
        if (scriptShot) {
            if (shotCancel) {
                auto *action = surface->findChild<QPushButton *>("plasmaSendPng");
                check(action && action->isVisible(), "explicit Send offered before cancellation");
                QTest::keyClick(surface, Qt::Key_Escape);
                requests.setEnabled(false);
            }
            return;
        }
        if (point == "selection") {
            check(!surface->findChild<QPushButton *>("plasmaCopy"), "queued release did not start editing");
            return;
        }
        const auto click = [&](const char *name) {
            auto *b = surface->findChild<QPushButton *>(name);
            check(b && b->isVisible() && b->isEnabled(), "real editor action available");
            b->click();
        };
        if (point == "scroll-reply") {
            click("annotationMore");
            click("plasmaScrollingScreenshot");
        } else if (point == "save-as") {
            click("annotationMore");
            click("plasmaSaveAs");
            auto *chooser = surface->findChild<QFileDialog *>();
            check(chooser && chooser->isVisible(), "path chooser visible at lock");
            chooser->selectFile(existing.fileName());
            revoke();
            QTest::keyClick(chooser, Qt::Key_Return);
        } else if (point == "encoded-pin") {
            barrier.armed = true;
            click("annotationPin");
        } else if (point == "encoded-copy" || point == "legacy-effect") {
            if (point == "legacy-effect") {
                // The old ready packet below has no text capability. Do not send an
                // unknown command: an older effect would terminate the active edit.
                check(!surface->findChild<QPushButton *>("plasmaScrollingScreenshot"), "legacy effect exposes no scrolling action");
                auto *editor = surface->findChild<AnnotationEditor *>();
                auto *status = surface->findChild<QLabel *>("plasmaStatus");
                auto *ocr = surface->findChild<QAbstractButton *>("annotationLiveText");
                check(editor && status && ocr, "OCR controls available");
                OcrConfig config;
                config.mode = "capture"; config.engine = "command"; config.command = "printf 'legacy text'";
                editor->setOcrConfig(config, NotificationBackend::System);
                ocr->click();
                check(QTest::qWaitFor([&] { return status->isVisible() && status->text().contains("reload"); }, 5000), "missing text capability gives reload instructions");
                check(editor->isEnabled() && editor->resultImage().size() == QSize(100, 60), "legacy effect preserves the edit");
            }
            barrier.armed = true;
            click("plasmaCopy");
        } else click("plasmaSave");
    });
    auto screens = app.screens();
    // The fixture's frozen order is Wide then Portrait, independent of Qt's primary screen.
    if (displaySet) std::ranges::sort(screens, std::greater{}, &QScreen::name);
    for (auto *screen : screens) {
        QImage pixels(screen->size() * (writing ? 2 : 1), QImage::Format_RGBA8888);
        pixels.fill(displaySet && screen->name() == "Portrait" ? Qt::red : Qt::green);
        if (writing) {
            quint32 seed = 42;
            for (int y = 0; y < pixels.height(); ++y) {
                auto *row = reinterpret_cast<quint32 *>(pixels.scanLine(y));
                for (int x = 0; x < pixels.width(); ++x) {
                    seed = seed * 1664525u + 1013904223u;
                    row[x] = 0xff000000u | (seed >> 8);
                }
            }
        }
        EditorFrame frame{screen->name(), screen->geometry(), pixels, {}, false, 203.0f, {}};
        if (mixedSet && frame.name == "Portrait") {
            frame.hdr = pixels.convertToFormat(QImage::Format_RGBA16FPx4);
            frame.hdrOutput = true;
        }
        check(ipc::sendFrame(wire[0], frame), "send fixed synthetic pixels as sealed FD");
    }
    QJsonObject ready{{"kind", "ready"}, {"count", int(app.screens().size())}};
    if (scriptShot) { ready.insert("shotMode", "region"); ready.insert("shotEditor", shotCancel); }
    if (point == "window-reply") ready.insert("windowPicking", true);
    if (point == "scroll-reply") ready.insert("scrolling", true);
    if (displaySet) ready.insert("displaySet", true);
    if (point == "encoded-pin") ready.insert("pin", true);
    check(ipc::send(wire[0], ready), "send frame-set completion");
    const int result = app.exec();
    const bool closedNormally = shotSend || shotCancel;
    check(!result && opened && !barrier.armed && revoked == !closedNormally && guard.cancelled() == revoked && acknowledged == shotSend,
          "editor quit only at the expected revocation, acknowledgement or cancellation");
    check(!surface->isVisible() && !surface->isEnabled(), "editor hidden and disabled");
    if (shotCancel) {
        const auto cancelled = ipc::receive(wire[0]);
        check(cancelled && cancelled->message == QJsonObject{{"kind", "shot-cancelled"}} && !cancelled->fd.isValid(),
              "explicit cancellation sends no pixels");
    }
    char byte;
    const auto remaining = recv(wire[0], &byte, 1, MSG_PEEK | MSG_DONTWAIT);
    check(closedNormally ? remaining == 0 : (remaining < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)), "no queued publication message");
    if (closedNormally) close(guardSocket[0]);
    if (writing) {
        pollfd output{inotify.fileDescriptor(), POLLIN, 0};
        check(poll(&output, 1, 8000) == 1, "encoder closed its output after lock");
        alignas(inotify_event) char bytes[4096];
        check(read(output.fd, bytes, sizeof(bytes)) >= ssize_t(sizeof(inotify_event)) &&
              reinterpret_cast<const inotify_event *>(bytes)->mask & IN_CLOSE_WRITE && bytesAtLock >= 0 &&
              QFileInfo(stage.filePath("image")).size() > bytesAtLock, "more bytes were encoded after revocation");
    }
    // Simulate the compositor having exited without cleanup. The real editor
    // destructor waits for its worker, then removes the authenticated stage.
    connection.reset();
    if (hasStage) check(!QFileInfo::exists(stage.path()), "editor removed orphaned staging directory after guard EOF");
    check(clipboardChanges.isEmpty() && clipboard->text() == "clipboard sentinel", "clipboard retained its previous selection");
    check(existing.open(QIODevice::ReadOnly) && existing.readAll() == "previous file", "existing output retained its contents");
    check(QDir(outputDir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden) == QStringList{"previous.png"}, "no new output file");
    if (!hasStage) check(QDir(stage.path()).isEmpty(), "no image written to an unaccepted stage");
    close(wire[0]);
    qInfo().noquote() << "Revoked editor at" << point << "with no clipboard or file publication";
}
