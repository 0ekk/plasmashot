#pragma once

#include <QDBusUnixFileDescriptor>
#include <QJsonObject>
#include <QRect>
#include <optional>

namespace hyprcapture::plasma {
struct EditorFrame;
struct WindowTarget;
namespace ipc {
inline constexpr int maxWindowTargets = 1024;
inline constexpr qsizetype maxBytes = 512ll * 1024 * 1024;
inline constexpr int maxOutputs = 16;
inline constexpr qsizetype maxPngBytes = 160ll * 1024 * 1024;
struct Packet {
    QJsonObject message;
    QDBusUnixFileDescriptor fd, heic;
};
[[nodiscard]] bool send(int channel, const QJsonObject &message, int fd = -1, int heicFd = -1);
[[nodiscard]] std::optional<Packet> receive(int channel, bool allowHeic = false);
[[nodiscard]] QDBusUnixFileDescriptor seal(QByteArrayView bytes);
[[nodiscard]] QByteArray readSealed(int fd, qsizetype limit);
[[nodiscard]] bool isSealedPng(int fd);
[[nodiscard]] bool isSealedHeic(int fd);
[[nodiscard]] QRect readGeometry(const QJsonObject &row);
[[nodiscard]] bool sendFrame(int channel, const EditorFrame &frame, qint64 timestampUs = -1);
[[nodiscard]] bool decodeFrame(const Packet &packet, EditorFrame &frame, qsizetype &remainingBytes);
[[nodiscard]] bool validGeometry(const QRect &rect);
[[nodiscard]] bool sendWindowTargets(int channel, const QList<WindowTarget> &targets, bool includeMetadata = false);
[[nodiscard]] std::optional<QList<WindowTarget>> decodeWindowTargets(const Packet &packet);
[[nodiscard]] bool isPrivateSocket(int fd);
}
} // namespace hyprcapture::plasma
