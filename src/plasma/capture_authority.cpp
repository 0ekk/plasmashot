#include "effect_text.hpp"
#include "capture_authority.hpp"
#include "save_stage.hpp"
#include "result_receipt.hpp"
#include "ipc.hpp"
#include "image_format.hpp"
#include "shared/ocr_result.hpp"

#include <config-kwin.h>
#include <effect/effecthandler.h>
#include <main.h>
#if __has_include(<wayland/abstract_data_source.h>)
#include <wayland/abstract_data_source.h>
#else
#include "kwin-6.8.3/abstract_data_source.h"
#endif
#include <wayland/display.h>
#include <wayland/seat.h>
#include <wayland_server.h>
#include <workspace.h>

#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMimeData>
#include <QSet>
#include <QSocketNotifier>
#include <QThread>
#include <QUuid>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace plasmashot::plasma {
namespace {
bool hasLocker() {
    using namespace KWin;
    auto *app = qobject_cast<Application *>(QCoreApplication::instance());
    if (!app || QThread::currentThread() != app->thread()) return false;
    auto *server = waylandServer();
    return KWIN_BUILD_SCREENLOCKER && app->supportsLockScreen() && !app->isTerminating() &&
           app->applicationVersion() == KWIN_VERSION_STRING && server && server->display() &&
           server->display()->isRunning() && effects && workspace();
}

bool isLeaf(const QByteArray &name) {
    return !name.isEmpty() && name != "." && name != ".." && !name.contains('/') && !name.contains('\0');
}

bool validClipboardImage(const QByteArray &image, bool heic) {
    return image.size() <= ipc::maxPngBytes && (heic ? heicHeader(image) : image.startsWith(QByteArrayLiteral("\x89PNG\r\n\x1a\n")));
}

std::unique_ptr<QMimeData> imageMime(QByteArray image, bool heic) {
    auto mime = std::make_unique<QMimeData>();
    mime->setData(heic ? QStringLiteral("image/heic") : QStringLiteral("image/png"), std::move(image));
    return mime;
}

bool isPrivateFile(int directory, const QByteArray &name) {
    struct stat image{};
    return !fstatat(directory, name.constData(), &image, AT_SYMLINK_NOFOLLOW) && S_ISREG(image.st_mode) &&
           image.st_uid == geteuid() && (image.st_mode & 07777) == 0600 && image.st_nlink == 1 && image.st_size > 0;
}

KWin::FileDescriptor openImage(int directory, const QByteArray &name, bool heic) {
    if (!isPrivateFile(directory, name)) return {};
    KWin::FileDescriptor fd(openat(directory, name.constData(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    char header[256];
    const auto count = fd ? pread(fd.get(), header, sizeof(header), 0) : -1;
    if (count < 12 || (heic ? !heicHeader(QByteArrayView(header, count)) : std::memcmp(header, "\x89PNG\r\n\x1a\n", 8) != 0)) return {};
    return fd;
}

bool validDisplaySet(int stage, QList<QByteArray> expected) {
    KWin::FileDescriptor set(openat(stage, "set", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    struct stat info{};
    if (!set || fstat(set.get(), &info) || info.st_uid != geteuid() || (info.st_mode & 0077)) return false;
    const int fd = set.get();
    auto *entries = fdopendir(fd);
    if (!entries) return false;
    set.take(); // closedir owns the descriptor from here on.
    bool valid = false;
    for (;;) {
        errno = 0;
        const auto *entry = readdir(entries);
        if (!entry) { valid = errno == 0 && expected.isEmpty(); break; }
        const QByteArray name(entry->d_name);
        if (name == "." || name == "..") continue;
        if (!expected.removeOne(name) || !openImage(fd, name, name.endsWith(".heic"))) break;
    }
    closedir(entries);
    return valid;
}
}

CaptureAuthority::CaptureAuthority() {
    using namespace KWin;
    if (!hasLocker()) return;
    connect(effects, &EffectsHandler::screenAboutToLock, this, [this] {
        m_locked = true;
        cancel();
    }, Qt::DirectConnection);
    connect(effects, &EffectsHandler::screenLockingChanged, this, [this](bool locked) {
        m_locked = locked;
        if (locked) cancel();
    }, Qt::DirectConnection);
    connect(effects, &QObject::destroyed, this, [this] { m_locked = true; cancel(); });
    connect(workspace(), &Workspace::outputsChanged, this, &CaptureAuthority::cancel, Qt::DirectConnection);
    connect(qApp, &QCoreApplication::aboutToQuit, this, &CaptureAuthority::cancel, Qt::DirectConnection);
    m_locked = waylandServer()->isScreenLocked();
}

struct CaptureAuthority::PendingSave {
    KWin::FileDescriptor destination;
    KWin::FileDescriptor directory, movie;
    QByteArray stagingName;
    QByteArray name, companion;
    bool replace = false;
    QList<QByteArray> members;
    ~PendingSave() { removeSaveStage(destination.get(), stagingName, directory.get(), members); }
};

CaptureAuthority::~CaptureAuthority() = default;

CaptureLease CaptureAuthority::begin() {
    if (!hasLocker() || m_locked || KWin::waylandServer()->isScreenLocked()) return {};
    if (valid(m_generation)) return {};
    cancel();
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, sockets) != 0) return {};
    m_guard = KWin::FileDescriptor(sockets[0]);
    if (++m_generation == 0) ++m_generation;
    m_committed = false;
    m_notifier = std::make_unique<QSocketNotifier>(m_guard.get(), QSocketNotifier::Read);
    connect(m_notifier.get(), &QSocketNotifier::activated, this, [this, id = m_generation] {
        if (m_generation == id && !valid(id)) cancel();
    });
    return {m_generation, KWin::FileDescriptor(sockets[1])};
}

bool CaptureAuthority::valid(quint64 generation) const {
    if (!hasLocker() || m_locked || !m_guard || m_generation != generation || KWin::waylandServer()->isScreenLocked()) return false;
    char byte;
    ssize_t count;
    do {
        count = recv(m_guard.get(), &byte, 1, MSG_PEEK | MSG_DONTWAIT);
    } while (count < 0 && errno == EINTR);
    return count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
}

bool CaptureAuthority::canSelectWindow(quint64 generation) const {
    return !m_save && !m_committed && valid(generation);
}

bool CaptureAuthority::finishCapture(quint64 generation) {
    if (!canSelectWindow(generation)) return false;
    m_committed = true;
    return true;
}

void CaptureAuthority::cancel() {
    if (m_notifier) {
        m_notifier->setEnabled(false);
        m_notifier.release()->deleteLater();
    }
    const bool active = bool(m_guard);
    m_guard.reset();
    m_save.reset();
    if (active) Q_EMIT revoked();
}

KWin::FileDescriptor CaptureAuthority::stageFile(quint64 generation, int destinationDir, const QByteArray &name,
                                                bool replaceConfirmed, QString &error, const QList<QByteArray> &members, bool companion) {
    error.clear();
    QSet<QByteArray> seen;
    if (members.size() > 2 * ipc::maxOutputs || (!members.isEmpty() && (replaceConfirmed || companion)) ||
        (companion && (name.size() <= 5 || !name.toLower().endsWith(".heic")))) {
        error = effectText("Invalid display set");
        return {};
    }
    for (const auto &member : members) {
        if (!isLeaf(member) || member.size() > 80 || !(member.endsWith(".png") || member.endsWith(".heic")) || seen.contains(member)) {
            error = effectText("Invalid display filename");
            return {};
        }
        seen.insert(member);
    }
    if (!valid(generation) || m_committed || !isLeaf(name)) {
        error = effectText("Invalid or cancelled save request");
        return {};
    }
    m_save.reset();
    auto save = std::make_unique<PendingSave>();
    save->destination = KWin::FileDescriptor(fcntl(destinationDir, F_DUPFD_CLOEXEC, 0));
    if ((companion || !members.isEmpty()) && !protectsStageName(save->destination.get())) {
        error = effectText("Select a destination directory where other users cannot rename your staging folder");
        return {};
    }
    const auto staging = ".plasmashot-" + QUuid::createUuid().toByteArray(QUuid::Id128);
    if (!save->destination || mkdirat(save->destination.get(), staging.constData(), 0700)) {
        error = QString::fromLocal8Bit(std::strerror(errno));
        return {};
    }
    save->stagingName = staging;
    save->directory = KWin::FileDescriptor(openat(save->destination.get(), staging.constData(), O_DIRECTORY | O_NOFOLLOW | O_RDONLY | O_CLOEXEC));
    if (!save->directory) {
        error = QString::fromLocal8Bit(std::strerror(errno));
        if (protectsStageName(save->destination.get())) unlinkat(save->destination.get(), staging.constData(), AT_REMOVEDIR);
        return {};
    }
    auto writer = save->directory.duplicate();
    if (!writer) {
        error = QString::fromLocal8Bit(std::strerror(errno));
        return {};
    }
    struct stat directory{};
    if (fstat(writer.get(), &directory) || directory.st_uid != geteuid() || (directory.st_mode & 0077)) {
        error = effectText("Destination does not support private screenshot staging");
        return {};
    }
    save->members = members;
    if (!members.isEmpty() && mkdirat(save->directory.get(), "set", 0700)) {
        error = QString::fromLocal8Bit(std::strerror(errno));
        return {};
    }
    save->name = name;
    if (companion) save->companion = name.chopped(5) + ".png";
    save->replace = replaceConfirmed;
    m_save = std::move(save);
    return writer;
}

KWin::FileDescriptor CaptureAuthority::stageMovie(quint64 generation, int destinationDir, const QByteArray &name, QString &error) {
    static const QList<QByteArray> suffixes{"mp4", "mov", "mkv", "webm", "gif", "apng", "webp"};
    const auto dot = name.lastIndexOf('.');
    if (!canSelectWindow(generation) || !protectsStageName(destinationDir) || !isLeaf(name) || dot <= 0 || !suffixes.contains(name.mid(dot + 1).toLower())) {
        error = effectText("Select a private recording destination and a supported movie format.");
        return {};
    }
    struct stat existing{};
    if (!fstatat(destinationDir, name.constData(), &existing, AT_SYMLINK_NOFOLLOW) || errno != ENOENT) {
        error = effectText("The recording destination is occupied or unavailable.");
        return {};
    }
    auto directory = stageFile(generation, destinationDir, name, false, error);
    if (!directory) return {};
    m_save->movie = KWin::FileDescriptor(openat(directory.get(), "image", O_CREAT | O_EXCL | O_NOFOLLOW | O_RDWR | O_CLOEXEC, 0600));
    auto writer = m_save->movie.duplicate();
    if (!writer) {
        error = QString::fromLocal8Bit(std::strerror(errno));
        discardStage(generation);
    }
    return writer;
}

QByteArray CaptureAuthority::stagingName() const {
    return m_save ? m_save->stagingName : QByteArray{};
}

void CaptureAuthority::discardStage(quint64 generation) {
    if (m_generation == generation) m_save.reset();
}

QString CaptureAuthority::publishFile(quint64 generation, ResultReceipt *result) {
    if (m_generation != generation || m_committed || !m_save) return effectText("Capture is no longer active");
    auto save = std::move(m_save);
    if (!valid(generation)) return effectText("Capture is no longer active");
    const bool set = !save->members.isEmpty();
    if (!isSaveStage(save->destination.get(), save->stagingName, save->directory.get()) ||
        !(set ? validDisplaySet(save->directory.get(), save->members) : isPrivateFile(save->directory.get(), "image")) ||
        (save->movie && (!protectsStageName(save->destination.get()) || !sameFile(save->directory.get(), "image", save->movie.get()))))
        return effectText("The staged capture is incomplete or changed.");
    KWin::FileDescriptor original, sdr;
    const int parent = save->destination.get(), stage = save->directory.get();
    if (!save->companion.isEmpty()) {
        original = openImage(stage, "image", true);
        sdr = openImage(stage, "companion", false);
        if (!original || !sdr) return effectText("The staged HEIC or SDR companion is invalid.");
    } else if (result && !set && protectsStageName(parent)) {
        original = KWin::FileDescriptor(openat(stage, "image", O_PATH | O_NOFOLLOW | O_CLOEXEC));
    }
    // The sibling PNG is never replaceable. The primary rename commits the pair;
    // if it fails (including revocation), remove only the PNG inode we published.
    if (!valid(generation)) return effectText("Capture is no longer active");
    if (sdr && renameat2(stage, "companion", parent, save->companion.constData(), RENAME_NOREPLACE)) {
        const auto diagnostic = QString::fromLocal8Bit(std::strerror(errno));
        return effectText("Could not publish the SDR companion: %1").arg(diagnostic);
    }
    QString error;
    if (sdr && (!valid(generation) || !sameFile(parent, save->companion, sdr.get()) || !sameFile(stage, "image", original.get())))
        error = effectText("The capture or its staged images changed before publication.");
    else if (renameat2(stage, set ? "set" : "image", parent, save->name.constData(), save->replace ? 0 : RENAME_NOREPLACE))
        error = QString::fromLocal8Bit(std::strerror(errno));
    if (!error.isEmpty()) {
        if (sdr) {
            const auto rollback = removePublishedFile(parent, save->companion, sdr.get());
            if (!rollback.isEmpty()) return error + QStringLiteral(" ") + rollback;
        }
        return error;
    }
    m_committed = true;
    if (result) {
        const auto parent = QFileInfo(QStringLiteral("/proc/self/fd/%1").arg(save->destination.get())).symLinkTarget();
        if (QDir::isAbsolutePath(parent)) result->path = QDir(parent).filePath(QFile::decodeName(save->name));
        result->m_members = save->members;
        if (original) {
            result->m_directory = save->destination.duplicate();
            result->m_original = std::move(original);
            result->m_name = save->name;
            result->m_companion = std::move(sdr);
            result->m_companionName = save->companion;
        }
    }
    return {};
}

SaveCopyResult CaptureAuthority::publishFileAndImage(quint64 generation, QByteArray image, ResultReceipt &result, bool heic) {
    if (!validClipboardImage(image, heic)) {
        discardStage(generation);
        return {effectText("Invalid clipboard image")};
    }
    if (auto error = publishFile(generation, &result); !error.isEmpty()) return {error};
    // The rename is final. Keep the generation consumed even if the seat or guard changed.
    if (!valid(generation)) return {effectText("The capture session ended before the image could be copied."), true};
    return {copyResult(result, std::move(image), heic), true};
}

QString CaptureAuthority::publishImage(quint64 generation, QByteArray image, ResultReceipt *result, bool heic) {
    if (!validClipboardImage(image, heic)) return effectText("Invalid clipboard image");
    return publishClipboard(generation, imageMime(std::move(image), heic), true, result);
}

namespace {
std::unique_ptr<QMimeData> textMime(QByteArray utf8) {
    if (utf8.isEmpty() || utf8.size() > qsizetype(OcrMaxBytes) || !utf8.isValidUtf8()) return {};
    auto mime = std::make_unique<QMimeData>();
    mime->setData(QStringLiteral("text/plain;charset=utf-8"), utf8);
    mime->setData(QStringLiteral("text/plain"), std::move(utf8));
    return mime;
}
} // namespace

QString CaptureAuthority::publishText(quint64 generation, QByteArray utf8) {
    auto mime = textMime(std::move(utf8));
    if (!mime) return effectText("Invalid clipboard text");
    return publishClipboard(generation, std::move(mime), false);
}

QString CaptureAuthority::publishPinText(QByteArray utf8) {
    auto mime = textMime(std::move(utf8));
    if (!mime) return effectText("Invalid clipboard text");
    if (!unlocked()) return effectText("Result is no longer available.");
    return ResultReceipt::setClipboard(std::move(mime), nullptr);
}

QString CaptureAuthority::publishClipboard(quint64 generation, std::unique_ptr<QMimeData> data, bool finalExport, ResultReceipt *result) {
    if (!valid(generation) || m_committed) return effectText("Capture is no longer active");
    if (QGuiApplication::platformName() != QStringLiteral("wayland-org.kde.kwin.qpa") || !KWin::waylandServer()->seat())
        return effectText("KWin clipboard integration is unavailable");
    if (result && !result->selectionUnchanged()) return effectText("The clipboard changed. Try copying again.");
    m_committed = finalExport;
    return ResultReceipt::setClipboard(std::move(data), result);
}

bool CaptureAuthority::unlocked() const {
    return hasLocker() && !m_locked && !KWin::waylandServer()->isScreenLocked();
}

QString CaptureAuthority::copyResult(ResultReceipt &result, QByteArray image, bool heic) {
    if (!unlocked() || !validClipboardImage(image, heic)) return effectText("Result is no longer available.");
    return ResultReceipt::setClipboard(imageMime(std::move(image), heic), &result);
}

QString CaptureAuthority::undoResult(ResultReceipt &result) {
    return unlocked() ? result.undo() : effectText("Result is no longer available.");
}
} // namespace plasmashot::plasma
