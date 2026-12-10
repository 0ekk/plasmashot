#include "export_pipe.hpp"
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QStandardPaths>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

namespace hyprcapture::plasma::fifo {
namespace {
QDBusUnixFileDescriptor owned(int fd) {
    QDBusUnixFileDescriptor value;
    if (fd >= 0) value.giveFileDescriptor(fd);
    return value;
}
bool privateObject(int fd, mode_t kind) {
    struct stat s{};
    return !fstat(fd, &s) && (s.st_mode & S_IFMT) == kind && s.st_uid == geteuid() && !(s.st_mode & 0077) &&
           (kind != S_IFIFO || s.st_nlink == 1);
}
}
bool enabled() {
    QSettings settings(QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)).filePath("hyprcapture-plasma.ini"), QSettings::IniFormat);
    return settings.value("Capture/allow_external_stream").toString().compare("true", Qt::CaseInsensitive) == 0 && settings.status() == QSettings::NoError;
}
Target Target::resolve(const QString &path) {
    const auto bytes = QFile::encodeName(path);
    if (bytes.size() > 4095 || bytes.contains('\0') || QFile::decodeName(bytes) != path ||
        !std::ranges::all_of(path, [](QChar c) { return c.isPrint() && c.category() != QChar::Other_Format; })) return {};
    const QByteArray base = bytes.startsWith("/dev/shm/") ? "/dev/shm" : "/tmp";
    const QByteArray root = "hyprcapture-" + QByteArray::number(geteuid());
    if (!bytes.startsWith(base + '/' + root + '/')) return {};
    auto dir = owned(::open(base.constData(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    const auto parts = bytes.sliced(base.size() + 1).split('/');
    for (qsizetype i = 0; i < parts.size(); ++i) {
        const auto &part = parts[i];
        if (!dir.isValid() || part.isEmpty() || part == "." || part == "..") return {};
        const bool last = i + 1 == parts.size();
        dir = owned(openat(dir.fileDescriptor(), part.constData(), O_PATH | O_NOFOLLOW | O_CLOEXEC | (last ? 0 : O_DIRECTORY)));
        if (!privateObject(dir.fileDescriptor(), last ? S_IFIFO : S_IFDIR)) return {};
    }
    return {path, dir};
}
bool Target::same(const QDBusUnixFileDescriptor &other) const {
    struct stat a{}, b{};
    return !fstat(pin.fileDescriptor(), &a) && !fstat(other.fileDescriptor(), &b) && a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}
QDBusUnixFileDescriptor Target::open(int access) const {
    if (!same(resolve(path).pin)) { errno = ESTALE; return {}; }
    // Never open the pathname with write access; re-open the validated inode with independent flags.
    return owned(::open(("/proc/self/fd/" + QByteArray::number(pin.fileDescriptor())).constData(), access | O_NONBLOCK | O_CLOEXEC));
}

bool writeFrames(const Target &to, const QList<Frame> &frames, const QString &error, std::stop_token stop, int requester, int editor) {
    // This routine runs on a dedicated worker (or the short-lived CLI for an error header).
    sigset_t mask;
    sigemptyset(&mask); sigaddset(&mask, SIGPIPE);
    if (pthread_sigmask(SIG_BLOCK, &mask, nullptr)) return false;
    pollfd fds[] = {{requester, POLLIN, 0}, {editor, POLLIN, 0}, {-1, POLLOUT, 0}};
    auto wait = [&](int ms) {
        int n;
        do { n = poll(fds, 3, ms); } while (n < 0 && errno == EINTR && !stop.stop_requested());
        return n >= 0 && !stop.stop_requested() && !fds[0].revents && !fds[1].revents && !(fds[2].revents & (POLLERR | POLLNVAL | POLLHUP));
    };
    QJsonObject header{{"ok", error.isEmpty()}, {"version", 1}};
    if (error.isEmpty()) {
        if (frames.isEmpty()) return false;
        QJsonArray monitors;
        for (const auto &f : frames) {
            if (f.pixels.isNull() || f.pixels.format() != QImage::Format_RGBA8888 || f.pixels.bytesPerLine() != f.pixels.width()*4) return false;
            const auto r = f.geometry;
            monitors.append(QJsonObject{{"name", f.name}, {"geometry", QJsonObject{{"x",r.x()},{"y",r.y()},{"width",r.width()},{"height",r.height()}}},
                {"scale", f.scale}, {"transform", f.transform}, {"artifactWidth", f.pixels.width()}, {"artifactHeight", f.pixels.height()}, {"byteLength", qint64(f.pixels.sizeInBytes())}});
        }
        header.insert("monitors", monitors); header.insert("format", "rgba8888"); header.insert("topDown", true);
    } else header.insert("error", error.left(1024));
    const auto json = QJsonDocument(header).toJson(QJsonDocument::Compact);
    const auto prefix = "HYPRCAP_PIPE_V1\n" + QByteArray::number(json.size()) + '\n' + json;
    QDeadlineTimer deadline(5000);
    QDBusUnixFileDescriptor writer;
    while (!deadline.hasExpired() && wait(0)) {
        writer = to.open(O_WRONLY);
        if (writer.isValid()) break;
        if ((errno != ENXIO && errno != EINTR) || !wait(10)) return false;
    }
    if (!writer.isValid()) return false;
    fds[2].fd = writer.fileDescriptor();
    deadline.setRemainingTime(30000);
    auto writeAll = [&](const uchar *p, qsizetype left) {
        while (left > 0 && !deadline.hasExpired() && wait(10)) {
            if (!(fds[2].revents & POLLOUT)) continue;
            const auto n = ::write(fds[2].fd, p, std::min<qsizetype>(65536, left));
            if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
            if (n <= 0) return false;
            p += n; left -= n;
        }
        return left == 0;
    };
    if (!writeAll(reinterpret_cast<const uchar *>(prefix.constData()), prefix.size())) return false;
    for (const auto &f : frames) if (!writeAll(f.pixels.constBits(), f.pixels.sizeInBytes())) return false;
    return true;
}
}
