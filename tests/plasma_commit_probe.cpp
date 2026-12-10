#include "plasma/capture_authority.hpp"
#include "plasma/result_receipt.hpp"
#include "shared/ocr_result.hpp"
#include <core/backendoutput.h>
#include <core/output.h>
#include <core/outputbackend.h>
#include <main.h>
#include <effect/effect.h>
#include <effect/effecthandler.h>
#include <wayland/seat.h>
#include <wayland_server.h>
#include <QBuffer>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>
#include <QPointer>
#include <QTemporaryDir>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace KWin {
class CaptureCommitProbe final : public Effect {
public:
    CaptureCommitProbe() {
        const auto outputs = effects->screens();
        if (outputs.size() != 1 || outputs.front()->name() != QStringLiteral("Virtual-0") ||
            !outputs.front()->backendOutput() || outputs.front()->backendOutput()->highDynamicRange()) return;
        const auto mode = qgetenv("HYPRCAPTURE_TEST_COMMIT");
        if (mode != "copy-first" && mode != "save-first" && mode != "lock-first" && mode != "lock-before-new" && mode != "topology") return;
        auto stale = authority.begin();
        if (!stale.peer || !authority.finishCapture(stale.generation) || authority.finishCapture(stale.generation)) return;
        stale.peer.reset();
        lease = authority.begin();
        if (!lease.peer || authority.valid(stale.generation) || authority.finishCapture(stale.generation) ||
            !authority.canSelectWindow(lease.generation) || authority.begin().peer) return;

        // Fixed test pixels, independent of screen contents.
        QImage image(4, 4, QImage::Format_RGB32);
        image.fill(Qt::green);
        QBuffer buffer(&png);
        if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) return;
        auto *clipboard = QGuiApplication::clipboard();
        clipboard->setText(QStringLiteral("previous clipboard"));
        auto *seat = waylandServer()->seat();
        if (!root.isValid()) return;
        dest = FileDescriptor(open(QFile::encodeName(root.path()), O_DIRECTORY | O_RDONLY | O_CLOEXEC));
        if (!dest || !writePrivate(root.filePath(QStringLiteral("output.png")), "previous file")) return;
        if (mode == "save-first" && (!verifyReceipts() || !verifySetPublication() || !verifyConfiguredFinish() || !verifyPairedPublication())) return;
        connect(seat, &SeatInterface::selectionChanged, this, [this] { ++changes; });
        if (mode == "topology") {
            // This fixture adds an output only to the private --virtual process
            // owning the harness socket and both of its isolated bus addresses.
            const QString home = qEnvironmentVariable("HOME");
            const QFileInfo privateHome(home);
            if (!privateHome.fileName().startsWith(QStringLiteral("kwin-capture-test-")) || privateHome.canonicalFilePath() != home ||
                privateHome.ownerId() != geteuid() || !qEnvironmentVariableIsEmpty("DISPLAY") ||
                qEnvironmentVariable("XDG_RUNTIME_DIR") != home + "/runtime" ||
                qEnvironmentVariable("DBUS_SYSTEM_BUS_ADDRESS") != "unix:path=" + home + "/no-system-bus" ||
                waylandServer()->socketName() != QStringLiteral("hc-test")) {
                qWarning("Hotplug test requires the private virtual fixture"); return;
            }
            auto *backend = kwinApp()->outputBackend();
            if (!backend || !prepare("output.png", true)) { qWarning("Hotplug test could not stage the first file"); return; }
            const auto invalidated = [this] {
                char marker;
                return !authority.valid(lease.generation) && !authority.finishCapture(lease.generation) &&
                    recv(lease.peer.get(), &marker, 1, MSG_DONTWAIT) == 0 &&
                    !authority.publishFile(lease.generation).isEmpty() && !authority.publishImage(lease.generation, png).isEmpty() &&
                    read(QStringLiteral("output.png")) == "previous file" &&
                    QDir(root.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden) == QStringList{"output.png"};
            };
            const quint64 original = lease.generation;
            auto *extra = backend->createVirtualOutput("CaptureTest", "Capture hotplug test", {480, 320}, 1.0);
            if (!extra || effects->screens().size() != 2 || !invalidated()) {
                qWarning() << "Adding output, observed screens and valid lease:" << effects->screens().size() << authority.valid(lease.generation);
                return;
            }
            lease = authority.begin();
            if (!lease.peer || lease.generation == original || authority.valid(original) || !prepareSet("displays")) {
                qWarning("Hotplug test could not stage the display set for the new generation"); return;
            }
            backend->removeVirtualOutput(extra);
            if (effects->screens().size() == 1 && invalidated() && changes == 0 && clipboard->text() == "previous clipboard")
                qInfo("HC_COMMIT_RESULT: topology");
            else qWarning() << "Removing output, observed screens and valid lease:" << effects->screens().size() << authority.valid(lease.generation);
            return;
        }
        const auto text = QStringLiteral("Café\n漢字");
        if (mode == "save-first") {
            if (authority.publishText(stale.generation, "stale").isEmpty() || authority.publishText(lease.generation, {}).isEmpty() ||
                authority.publishText(lease.generation, "\xff").isEmpty() ||
                authority.publishText(lease.generation, QByteArray(hyprcapture::OcrMaxBytes + 1, 'a')).isEmpty() ||
                changes || clipboard->text() != QStringLiteral("previous clipboard")) return;
            if (!authority.publishText(lease.generation, "first selection").isEmpty() || changes != 1) return;
            QPointer<const QMimeData> firstCopy(clipboard->mimeData());
            if (!authority.publishText(lease.generation, text.toUtf8()).isEmpty() || firstCopy || changes != 2 ||
                clipboard->text() != text || clipboard->mimeData()->data("text/plain") != text.toUtf8() ||
                clipboard->mimeData()->data("text/plain;charset=utf-8") != text.toUtf8()) return;
        }
        if (mode == "copy-first") {
            if (!authority.publishImage(lease.generation, png).isEmpty() || changes != 1) return;
            QPointer<const QMimeData> firstCopy(clipboard->mimeData());
            lease.peer.reset();
            lease = authority.begin();
            if (!lease.peer || !firstCopy || firstCopy->data(QStringLiteral("image/png")) != png ||
                !authority.publishImage(lease.generation, png).isEmpty()) return;
            if (firstCopy) {
                qWarning("Replacing the clipboard kept the previous screenshot MIME data alive");
                return;
            }
        } else {
            const bool staged = mode == "lock-before-new" ? prepareSet("displays") : mode == "lock-first" ? preparePair("locked.heic") : prepare("output.png", false);
            if (!staged || authority.canSelectWindow(lease.generation) || authority.finishCapture(lease.generation)) return;
            if (mode == "save-first") {
                if (authority.publishFile(lease.generation).isEmpty() || read(QStringLiteral("output.png")) != "previous file" ||
                    !prepare("output.png", true) || !authority.publishFile(lease.generation).isEmpty()) return;
            }
        }
        if ((mode == "save-first" || mode == "copy-first") && (authority.canSelectWindow(lease.generation) ||
            authority.finishCapture(lease.generation) || authority.publishText(lease.generation, "after export").isEmpty())) return;
        connect(effects, &EffectsHandler::screenAboutToLock, this, [this] {
            char byte;
            sawRevocation = !authority.valid(lease.generation) && !authority.finishCapture(lease.generation) && !authority.begin().peer &&
                recv(lease.peer.get(), &byte, 1, MSG_DONTWAIT) == 0 &&
                !authority.publishImage(lease.generation, png).isEmpty() &&
                !authority.publishText(lease.generation, "locked").isEmpty() &&
                !authority.publishFile(lease.generation).isEmpty();
        });
        connect(effects, &EffectsHandler::screenLockingChanged, this, [this, mode, clipboard, text](bool locked) {
            if (!locked || !waylandServer()->isScreenLocked() || !sawRevocation) return;
            const bool copied = mode == "copy-first";
            const bool saved = mode == "save-first";
            if (changes != (copied || saved ? 2 : 0) || !waylandServer()->seat()->selection() ||
                (copied ? clipboard->mimeData()->formats() != QStringList{QStringLiteral("image/png")} ||
                          clipboard->mimeData()->data(QStringLiteral("image/png")) != png
                        : clipboard->text() != (saved ? text : QStringLiteral("previous clipboard"))) ||
                read(QStringLiteral("output.png")) != (saved ? png : QByteArrayLiteral("previous file")) ||
                QDir(root.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden) != QStringList{QStringLiteral("output.png")}) return;
            qInfo().noquote() << "HC_COMMIT_RESULT:" << mode;
        });
        qInfo("HC_COMMIT_READY");
    }
    bool isActive() const override { return false; }
private:
    // Header-only fixture: the installed HDR tests decode the full gain-map image.
    const QByteArray heic = QByteArray::fromHex("00000018667479706d696631000000006d69663168656963");
    const QList<QByteArray> members{"01-Left.png", "02-Right.heic", "02-Right.png"};
    bool preparePair(const QByteArray &name, bool replace = false) {
        QString error;
        stage = authority.stageFile(lease.generation, dest.get(), name, replace, error, {}, true);
        if (!stage || !error.isEmpty()) return false;
        const auto prefix = QStringLiteral("/proc/self/fd/%1/").arg(stage.get());
        return writePrivate(prefix + "image", heic) && writePrivate(prefix + "companion", png);
    }
    bool verifyPairedPublication() {
        using hyprcapture::plasma::ResultReceipt;
        const auto primary = root.filePath("pair.heic"), companion = root.filePath("pair.png");
        if (!writePrivate(primary, "existing primary") || !preparePair("pair.heic") ||
            authority.publishFile(lease.generation).isEmpty() || read("pair.heic") != "existing primary" || QFile::exists(companion)) return false;
        if (!writePrivate(companion, "unrelated PNG") || !preparePair("pair.heic", true) ||
            authority.publishFile(lease.generation).isEmpty() || read("pair.heic") != "existing primary" || read("pair.png") != "unrelated PNG") return false;
        if (!QFile::remove(companion) || !preparePair("pair.heic", true) || unlinkat(stage.get(), "companion", 0) ||
            authority.publishFile(lease.generation).isEmpty() || read("pair.heic") != "existing primary" || QFile::exists(companion)) return false;
        ResultReceipt receipt;
        bool ready = false;
        receipt.prepareCopy([&] { ready = true; });
        if (!ready || !preparePair("pair.heic", true)) return false;
        const auto result = authority.publishFileAndImage(lease.generation, heic, receipt, true);
        auto *clipboard = QGuiApplication::clipboard();
        if (!result.saved || !result.error.isEmpty() || read("pair.heic") != heic || read("pair.png") != png ||
            receipt.dragPath(".heic", {}) != primary || receipt.dragPath(".png", {}) != companion ||
            clipboard->mimeData()->formats() != QStringList{"image/heic"} || clipboard->mimeData()->data("image/heic") != heic || !receipt.canRestore()) return false;
        // A second receipt can independently restore the exact prior HEIC and its MIME.
        ResultReceipt later;
        ready = false;
        later.prepareCopy([&] { ready = true; });
        if (!ready || !authority.copyResult(later, png).isEmpty() || !later.canRestore() ||
            !authority.undoResult(later).isEmpty() || clipboard->mimeData()->formats() != QStringList{"image/heic"} ||
            clipboard->mimeData()->data("image/heic") != heic || receipt.ownsSelection()) return false;
        clipboard->setText("newer owner");
        if (!QFile::remove(companion) || !writePrivate(companion, "replacement") || !receipt.dragPath(".png", {}).isEmpty() ||
            !authority.undoResult(receipt).isEmpty() || QFile::exists(primary) || read("pair.png") != "replacement" ||
            clipboard->text() != "newer owner" || !QFile::remove(companion)) return false;
        clipboard->setText("previous clipboard");
        lease.peer.reset(); lease = authority.begin();
        if (!lease.peer || !preparePair("pair.heic") || !authority.publishFile(lease.generation, &receipt).isEmpty() ||
            !authority.undoResult(receipt).isEmpty() || QFile::exists(primary) || QFile::exists(companion)) return false;
        lease.peer.reset(); lease = authority.begin();
        if (!lease.peer || !preparePair("pair.heic") || !authority.publishFile(lease.generation, &receipt).isEmpty() ||
            !QFile::remove(primary) || !writePrivate(primary, "new primary") || !receipt.dragPath(".heic", {}).isEmpty() ||
            !authority.undoResult(receipt).isEmpty() || read("pair.heic") != "new primary" || QFile::exists(companion) || !QFile::remove(primary)) return false;
        lease.peer.reset(); lease = authority.begin();
        return bool(lease.peer);
    }
    bool prepareSet(const QByteArray &name) {
        QString error;
        stage = authority.stageFile(lease.generation, dest.get(), name, false, error, members);
        if (!stage || !error.isEmpty()) return false;
        for (const auto &member : members) {
            if (!writePrivate(QStringLiteral("/proc/self/fd/%1/set/%2").arg(stage.get()).arg(QString::fromLatin1(member)), member.endsWith(".heic") ? heic : png)) return false;
        }
        return true;
    }
    bool verifySetPublication() {
        QDir output(root.path());
        if (!output.mkdir("collision") || !prepareSet("collision")) return false;
        if (authority.publishFile(lease.generation).isEmpty() || !QDir(root.filePath("collision")).isEmpty() || !output.rmdir("collision")) {
            qWarning("Display set publication failed to preserve the existing empty directory"); return false;
        }
        if (!prepareSet("displays") || unlinkat(stage.get(), "set/02-Right.png", 0) || authority.publishFile(lease.generation).isEmpty() ||
            output.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot) != QStringList{"output.png"}) return false;
        hyprcapture::plasma::ResultReceipt folder;
        if (!prepareSet("displays") || output.exists("displays") || !authority.publishFile(lease.generation, &folder).isEmpty() ||
            folder.path != root.filePath("displays") || folder.canDelete() || authority.undoResult(folder).isEmpty()) return false;
        QDir saved(root.filePath("displays"));
        if (saved.entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot) != QStringList{"01-Left.png", "02-Right.heic", "02-Right.png"} ||
            read("displays/01-Left.png") != png || read("displays/02-Right.png") != png || read("displays/02-Right.heic") != heic ||
            folder.dragPath(".png", "02-Right.png") != saved.filePath("02-Right.png") || !saved.removeRecursively()) return false;
        lease.peer.reset();
        lease = authority.begin();
        return bool(lease.peer);
    }
    bool verifyConfiguredFinish() {
        using hyprcapture::plasma::ResultReceipt;
        auto *clipboard = QGuiApplication::clipboard();
        const auto beginNext = [this] {
            lease.peer.reset();
            lease = authority.begin();
            return bool(lease.peer);
        };
        ResultReceipt combined;
        bool ready = false;
        combined.prepareCopy([&] { ready = true; });
        if (!ready || !prepare("combined.png", false)) return false;
        const auto invalid = authority.publishFileAndImage(lease.generation, {}, combined);
        if (invalid.saved || invalid.error.isEmpty() || !authority.canSelectWindow(lease.generation) ||
            QFile::exists(root.filePath("combined.png")) || !prepare("output.png", false)) return false;
        const auto collision = authority.publishFileAndImage(lease.generation, png, combined);
        if (collision.saved || collision.error.isEmpty() || clipboard->text() != "previous clipboard" ||
            read("output.png") != "previous file" || !prepare("combined.png", false)) return false;
        const auto success = authority.publishFileAndImage(lease.generation, png, combined);
        if (!success.saved || !success.error.isEmpty() || read("combined.png") != png ||
            clipboard->mimeData()->data("image/png") != png || !combined.canRestore() || !combined.canDelete() ||
            !authority.undoResult(combined).isEmpty() || QFile::exists(combined.path) || clipboard->text() != "previous clipboard" || !beginNext()) return false;

        ResultReceipt partial;
        ready = false;
        partial.prepareCopy([&] { ready = true; }, false);
        if (!ready || !prepare("partial.png", false)) return false;
        clipboard->setText(QStringLiteral("new owner"));
        const auto failedCopy = authority.publishFileAndImage(lease.generation, png, partial);
        if (!failedCopy.saved || failedCopy.error.isEmpty() || read("partial.png") != png || partial.canRestore() ||
            clipboard->text() != "new owner" || prepare("duplicate.png", false) || authority.publishImage(lease.generation, png).isEmpty() ||
            !authority.undoResult(partial).isEmpty() || QFile::exists(partial.path) || clipboard->text() != "new owner") return false;
        clipboard->setText(QStringLiteral("previous clipboard"));
        if (!beginNext() || !authority.finishCapture(lease.generation) || authority.finishCapture(lease.generation) ||
            prepare("quiet.png", false) || clipboard->text() != "previous clipboard") return false;
        return beginNext();
    }
    bool verifyReceipts() {
        using hyprcapture::plasma::ResultReceipt;
        auto *clipboard = QGuiApplication::clipboard();
        ResultReceipt saved;
        if (!prepare("feedback.png", false) || !authority.publishFile(lease.generation, &saved).isEmpty() ||
            !saved.canDelete() || saved.path != root.filePath("feedback.png") || saved.canRestore() || clipboard->text() != "previous clipboard") return false;
        bool ready = false;
        saved.prepareCopy([&] { ready = true; });
        if (!ready || !authority.copyResult(saved, png).isEmpty() || !saved.canRestore() || !authority.undoResult(saved).isEmpty() ||
            QFile::exists(saved.path) || clipboard->text() != "previous clipboard") return false;

        ResultReceipt sensitive;
        auto *secret = new QMimeData;
        secret->setText("fixture text");
        secret->setData("application/x-kde-passwordManagerHint", "secret");
        clipboard->setMimeData(secret);
        secret->setParent(this);
        ready = false;
        sensitive.prepareCopy([&] { ready = true; });
        if (!ready || !authority.copyResult(sensitive, png).isEmpty() || sensitive.canRestore() || authority.undoResult(sensitive).isEmpty()) return false;
        clipboard->setText(QStringLiteral("previous clipboard"));
        lease.peer.reset();
        lease = authority.begin();
        return bool(lease.peer);
    }
    bool prepare(const QByteArray &name, bool replace) {
        QString error;
        stage = authority.stageFile(lease.generation, dest.get(), name, replace, error);
        return stage && error.isEmpty() && writePrivate(QStringLiteral("/proc/self/fd/%1/image").arg(stage.get()), png);
    }
    bool writePrivate(const QString &path, const QByteArray &bytes) {
        QFile f(path);
        return f.open(QIODevice::WriteOnly | QIODevice::NewOnly, QFileDevice::ReadOwner | QFileDevice::WriteOwner) &&
               f.write(bytes) == bytes.size() && f.flush();
    }
    QByteArray read(const QString &name) const {
        QFile f(root.filePath(name));
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
    }
    hyprcapture::plasma::CaptureAuthority authority;
    hyprcapture::plasma::CaptureLease lease;
    QTemporaryDir root;
    FileDescriptor dest, stage;
    QByteArray png;
    int changes = 0;
    bool sawRevocation = false;
};
KWIN_EFFECT_FACTORY_SUPPORTED_ENABLED(CaptureCommitProbe, "plasma_commit_probe.json",
    return QCoreApplication::arguments().contains(QStringLiteral("--virtual")) && !qEnvironmentVariableIsEmpty("HYPRCAPTURE_TEST_COMMIT");, return false;)
} // namespace KWin
#include "plasma_commit_probe.moc"
