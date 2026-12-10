#pragma once

#include <QDBusUnixFileDescriptor>
#include <QImage>
#include <QJsonObject>
#include <QRect>
#include <stop_token>

namespace hyprcapture::plasma {
namespace fifo {
// O_PATH pins the object without activating a FIFO or opening a substituted device.
struct Target {
    QString path;
    QDBusUnixFileDescriptor pin;
    static Target resolve(const QString &path);
    bool same(const QDBusUnixFileDescriptor &other) const;
    QDBusUnixFileDescriptor open(int access) const;
};
bool enabled();
struct Frame { QString name; QRect geometry; double scale; int transform; QImage pixels; };
// Both peer descriptors are borrowed until the synchronous worker join at revocation.
bool writeFrames(const Target &, const QList<Frame> &, const QString &error = {}, std::stop_token stop = {}, int requester = -1, int editor = -1);
}
}
