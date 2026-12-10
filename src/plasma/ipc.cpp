#include "ipc.hpp"
#include "image_format.hpp"
#include "editor.hpp"

#include <QColorSpace>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtEndian>
#include <array>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace hyprcapture::plasma::ipc {
namespace {
constexpr qsizetype metadataLimit = 8192;
constexpr int seals = F_SEAL_WRITE | F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL;
qsizetype sealedSize(int fd, qsizetype limit) {
    struct stat st{};
    const int flags = fcntl(fd, F_GET_SEALS);
    if (flags < 0 || (flags & seals) != seals || fstat(fd, &st) || !S_ISREG(st.st_mode) ||
        st.st_size <= 0 || st.st_size > limit) return -1;
    return st.st_size;
}
struct Mapping {
    void *data;
    size_t length;
    ~Mapping() { munmap(data, length); }
};
bool validGeometry(int x, int y, int w, int h) {
    return w > 0 && h > 0 && w <= 65536 && h <= 65536 && std::abs(qint64(x)) <= (1 << 24) && std::abs(qint64(y)) <= (1 << 24);
}
}

QRect readGeometry(const QJsonObject &row) {
    const int x = row.value("x").toInt(INT_MAX), y = row.value("y").toInt(INT_MAX);
    const int w = row.value("w").toInt(), h = row.value("h").toInt();
    return validGeometry(x, y, w, h) ? QRect(x, y, w, h) : QRect{};
}

bool isSealedPng(int fd) {
    // KWin checks immutable storage and the decoded dimensions. The helper decodes off the compositor thread.
    std::array<uchar, 24> header{};
    if (sealedSize(fd, maxPngBytes) < 33 || pread(fd, header.data(), header.size(), 0) != ssize_t(header.size()) ||
        std::memcmp(header.data(), "\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR", 16)) return false;
    const auto w = qFromBigEndian<quint32>(header.data() + 16), h = qFromBigEndian<quint32>(header.data() + 20);
    return w > 0 && h > 0 && w <= 32768 && h <= 32768 && quint64(w) * h <= 32 * 1024 * 1024;
}

bool isSealedHeic(int fd) {
    if (sealedSize(fd, maxPngBytes) < 16) return false;
    char bytes[256];
    const auto n = pread(fd, bytes, sizeof(bytes), 0);
    return n > 0 && heicHeader(QByteArrayView(bytes, n));
}

bool validGeometry(const QRect &r) { return validGeometry(r.x(), r.y(), r.width(), r.height()); }

bool isPrivateSocket(int fd) {
    int type = 0;
    socklen_t n = sizeof(type);
    if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &n) || type != SOCK_SEQPACKET) return false;
    sockaddr_un address{};
    n = sizeof(address);
    if (getpeername(fd, reinterpret_cast<sockaddr *>(&address), &n) || address.sun_family != AF_UNIX || n != offsetof(sockaddr_un, sun_path)) return false;
    ucred peer{};
    n = sizeof(peer);
    return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &n) == 0 && peer.uid == geteuid();
}

bool send(int channel, const QJsonObject &message, int fd, int heicFd) {
    if (heicFd >= 0 && fd < 0) return false;
    auto bytes = QJsonDocument(message).toJson(QJsonDocument::Compact);
    if (bytes.size() > metadataLimit) return false;
    iovec io{bytes.data(), size_t(bytes.size())};
    msghdr msg{};
    msg.msg_iov = &io;
    msg.msg_iovlen = 1;
    const int descriptors[]{fd, heicFd};
    const size_t count = heicFd >= 0 ? 2 : 1;
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(descriptors))]{};
    if (fd >= 0) {
        msg.msg_control = control;
        msg.msg_controllen = CMSG_SPACE(count * sizeof(int));
        auto *c = CMSG_FIRSTHDR(&msg);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(count * sizeof(int));
        std::memcpy(CMSG_DATA(c), descriptors, count * sizeof(int));
    }
    ssize_t written;
    do { written = sendmsg(channel, &msg, MSG_NOSIGNAL | MSG_DONTWAIT); } while (written < 0 && errno == EINTR);
    return written == bytes.size();
}

std::optional<Packet> receive(int channel, bool allowHeic) {
    std::array<char, metadataLimit> bytes;
    iovec io{bytes.data(), bytes.size()};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * 2)]{};
    msghdr msg{};
    msg.msg_iov = &io;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof(control);
    ssize_t count;
    do { count = recvmsg(channel, &msg, MSG_CMSG_CLOEXEC | MSG_DONTWAIT); } while (count < 0 && errno == EINTR);
    if (count < 0) return {};
    Packet packet;
    bool valid = count > 0 && !(msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC));
    for (auto *c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) { valid = false; continue; }
        const auto length = c->cmsg_len - CMSG_LEN(0);
        for (size_t off = 0; off + sizeof(int) <= length; off += sizeof(int)) {
            int fd;
            std::memcpy(&fd, CMSG_DATA(c) + off, sizeof(fd));
            if (!packet.fd.isValid()) packet.fd.giveFileDescriptor(fd);
            else if (allowHeic && !packet.heic.isValid()) packet.heic.giveFileDescriptor(fd);
            else { close(fd); valid = false; }
        }
    }
    if (!valid) return {};
    const auto doc = QJsonDocument::fromJson(QByteArray::fromRawData(bytes.data(), count));
    if (!doc.isObject()) return {};
    packet.message = doc.object();
    return packet;
}

QDBusUnixFileDescriptor seal(QByteArrayView bytes) {
    if (bytes.isEmpty() || bytes.size() > maxBytes) return {};
    QDBusUnixFileDescriptor fd;
    fd.giveFileDescriptor(memfd_create("hyprcapture-plasma", MFD_CLOEXEC | MFD_ALLOW_SEALING));
    if (!fd.isValid()) return {};
    while (!bytes.empty()) {
        const auto n = write(fd.fileDescriptor(), bytes.data(), bytes.size());
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return {};
        bytes = bytes.sliced(n);
    }
    if (fcntl(fd.fileDescriptor(), F_ADD_SEALS, seals)) return {};
    return fd;
}

QByteArray readSealed(int fd, qsizetype limit) {
    const auto size = sealedSize(fd, limit);
    if (size <= 0) return {};
    QByteArray data(size, Qt::Uninitialized);
    for (qsizetype offset = 0; offset < size;) {
        const auto n = pread(fd, data.data() + offset, size - offset, offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return {};
        offset += n;
    }
    return data;
}

bool sendWindowTargets(int channel, const QList<WindowTarget> &targets, bool includeMetadata) {
    if (targets.size() > maxWindowTargets) return false;
    QJsonArray rows;
    for (const auto &t : targets) {
        if (t.id != rows.size() + 1 || !validGeometry(t.geometry) || t.title.size() > 256 || (includeMetadata && t.windowClass.size() > 256)) return false;
        QJsonObject row{{"id", t.id}, {"x", t.geometry.x()}, {"y", t.geometry.y()}, {"w", t.geometry.width()},
                        {"h", t.geometry.height()}, {"title", t.title}, {"fullscreen", t.fullscreen}};
        if (includeMetadata) {
            row.insert(QStringLiteral("windowClass"), t.windowClass);
            row.insert(QStringLiteral("focused"), t.focused);
        }
        rows.append(row);
    }
    auto fd = seal(QJsonDocument(rows).toJson(QJsonDocument::Compact));
    return fd.isValid() && send(channel, {{"kind", "window-targets"}}, fd.fileDescriptor());
}

std::optional<QList<WindowTarget>> decodeWindowTargets(const Packet &packet) {
    if (packet.message.value("kind") != QStringLiteral("window-targets") || !packet.fd.isValid()) return {};
    // Allow JSON escaping for 256 UTF-16 code units each in the title and resource class.
    const auto doc = QJsonDocument::fromJson(readSealed(packet.fd.fileDescriptor(), 4096 * maxWindowTargets));
    if (!doc.isArray() || doc.array().size() > maxWindowTargets) return {};
    QList<WindowTarget> targets;
    for (const auto &entry : doc.array()) {
        const auto row = entry.toObject();
        const int id = row.value("id").toInt();
        const auto geometry = readGeometry(row);
        const auto windowClass = row.value("windowClass");
        const auto focused = row.value("focused");
        if (id != targets.size() + 1 || !geometry.isValid() || !row.value("title").isString() ||
            row.value("title").toString().size() > 256 || !row.value("fullscreen").isBool() ||
            (!windowClass.isUndefined() && (!windowClass.isString() || windowClass.toString().size() > 256)) ||
            (!focused.isUndefined() && !focused.isBool())) return {};
        targets.append({id, geometry, row.value("title").toString(), row.value("fullscreen").toBool(), windowClass.toString(), focused.toBool()});
    }
    return targets;
}

bool sendFrame(int channel, const EditorFrame &frame, qint64 timestampUs) {
    const bool hdr = !frame.hdr.isNull();
    const auto image = hdr ? frame.hdr : frame.sdr.convertToFormat(QImage::Format_RGBA8888);
    if (image.isNull() || (hdr && image.format() != QImage::Format_RGBA16FPx4) || !validGeometry(frame.logicalGeometry) ||
        image.bytesPerLine() != qint64(image.width()) * (hdr ? 8 : 4)) return false;
    auto fd = seal(QByteArrayView(reinterpret_cast<const char *>(image.constBits()), image.sizeInBytes()));
    if (!fd.isValid()) return false;
    const auto &rect = frame.logicalGeometry;
    QJsonObject message{{"kind", "frame"}, {"name", frame.name}, {"x", rect.x()}, {"y", rect.y()},
                        {"w", rect.width()}, {"h", rect.height()}, {"width", image.width()}, {"height", image.height()},
                        {"linear", hdr}, {"hdrOutput", frame.hdrOutput}, {"white", frame.referenceWhiteNits}, {"hdrError", frame.hdrError}};
    if (timestampUs >= 0) message.insert(QStringLiteral("timestampUs"), timestampUs);
    return send(channel, message, fd.fileDescriptor());
}

bool decodeFrame(const Packet &packet, EditorFrame &frame, qsizetype &remainingBytes) {
    const auto &m = packet.message;
    const int width = m.value("width").toInt(), height = m.value("height").toInt();
    const auto geometry = readGeometry(m);
    if (!geometry.isValid()) return false;
    const QString name = m.value("name").toString();
    const auto white = m.value("white").toDouble();
    if (!packet.fd.isValid() || m.value("kind") != QStringLiteral("frame") || name.isEmpty() || name.size() > 256 ||
        width <= 0 || height <= 0 || width > 32768 || height > 32768 || !m.value("linear").isBool() ||
        !m.value("hdrOutput").isBool() || !std::isfinite(white) || white <= 0 || white > 10000) return false;
    const bool hdr = m.value("linear").toBool(), hdrOutput = m.value("hdrOutput").toBool();
    if (hdr && !hdrOutput) return false;
    const qsizetype pixels = qsizetype(width) * height;
    const qsizetype size = pixels * (hdr ? 8 : 4);
    const qsizetype total = hdr ? size + pixels * 4 : size;
    if (pixels > 32 * 1024 * 1024 || total > remainingBytes || sealedSize(packet.fd.fileDescriptor(), size) != size) return false;
    void *data = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, packet.fd.fileDescriptor(), 0);
    if (data == MAP_FAILED) return false;
    QImage image(static_cast<const uchar *>(data), width, height, width * (hdr ? 8 : 4),
                 hdr ? QImage::Format_RGBA16FPx4 : QImage::Format_RGBA8888,
                 [](void *mapping) { delete static_cast<Mapping *>(mapping); }, new Mapping{data, size_t(size)});
    image.setColorSpace(hdr ? QColorSpace::SRgbLinear : QColorSpace::SRgb);
    frame.name = name;
    frame.logicalGeometry = geometry;
    frame.referenceWhiteNits = white;
    frame.hdrOutput = hdrOutput;
    frame.hdrError = m.value("hdrError").toString();
    if (image.isNull()) return false;
    if (hdr) frame.hdr = std::move(image);
    else frame.sdr = std::move(image);
    remainingBytes -= total;
    return true;
}
} // namespace hyprcapture::plasma::ipc
