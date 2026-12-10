#include "result_feedback.hpp"
#include "ipc.hpp"
#include "output_preferences.hpp"
#include "ui/pinned_image.hpp"
#include "ui/result_thumbnail.hpp"
#include "ui/session_lock_guard.hpp"

#include <QBuffer>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDir>
#include <QFileInfo>
#include <QScreen>
#include <QSocketNotifier>
#include <QTemporaryFile>
#include <QTimer>
#include <algorithm>
#include <cerrno>
#include <sys/sendfile.h>
#include <sys/stat.h>
#include <unistd.h>

namespace hyprcapture::plasma {
namespace {
constexpr int notificationMs = 5000;

QString prepareDragFile(std::unique_ptr<QTemporaryFile> &file, int source, bool heic, ui::SessionLockGuard &guard) {
    if (guard.cancelled()) return {};
    if (file) return file->fileName();
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    struct stat dir{}, data{};
    if (!QDir::isAbsolutePath(runtime) || lstat(QFile::encodeName(runtime), &dir) || !S_ISDIR(dir.st_mode) ||
        dir.st_uid != geteuid() || (dir.st_mode & 0077) || fstat(source, &data) || data.st_size <= 0 || data.st_size > ipc::maxPngBytes) return {};
    const QString name = heic ? QStringLiteral("Screenshot-XXXXXX.heic") : QStringLiteral("Screenshot-XXXXXX.png");
    auto output = std::make_unique<QTemporaryFile>(QDir(runtime).filePath(name));
    if (!output->open()) return {};
    off_t offset = 0;
    while (offset < data.st_size) {
        if (guard.cancelled()) return {};
        const auto count = sendfile(output->handle(), source, &offset, std::min<off_t>(data.st_size - offset, 1024 * 1024));
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return {};
    }
    if (guard.cancelled()) return {};
    file = std::move(output);
    return file->fileName();
}

QDBusMessage notificationCall(const QString &method) {
    return QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.Notifications"),
        QStringLiteral("/org/freedesktop/Notifications"), QStringLiteral("org.freedesktop.Notifications"), method);
}

uint notifyCapture(const QString &path, const QJsonObject &info, const CaptureDefaults &defaults, ui::SessionLockGuard &guard) {
    const QString filename = QFileInfo(path).fileName();
    const auto mode = parseCaptureMode(info.value("mode").toString().toStdString());
    const auto format = [&](const std::string &pattern) {
        return QString::fromStdString(formatScreenshotNotificationTemplate(pattern, mode,
            info.value("windowClass").toString().toStdString(), info.value("windowTitle").toString().toStdString(),
            filename.toStdString(), path.toStdString()));
    };
    const QString title = defaults.notificationTitleTemplate.empty()
        ? (path.isEmpty() ? QObject::tr("Screenshot captured") : QObject::tr("Screenshot saved")) : format(defaults.notificationTitleTemplate);
    const QString body = defaults.notificationBodyTemplate.empty() ? filename : format(defaults.notificationBodyTemplate);
    auto message = notificationCall(QStringLiteral("Notify"));
    const QVariantMap hints{{QStringLiteral("desktop-entry"), QStringLiteral("org.hyprcapture.Plasma")},
                            {QStringLiteral("transient"), true}};
    message << QStringLiteral("HyprCapture") << uint(0) << QStringLiteral("camera-photo") << title
            << body.toHtmlEscaped() << QStringList{} << hints << notificationMs;
    const auto bus = QDBusConnection::sessionBus();
    if (guard.cancelled()) return 0;
    const QDBusReply<uint> reply = bus.call(message, QDBus::Block, 1500);
    return reply.isValid() ? reply.value() : 0;
}
}

int runResultHelper(int imageFd, int controlFd, ui::SessionLockGuard &guard) {
    QDBusUnixFileDescriptor source, channel;
    if (imageFd >= 0) source.giveFileDescriptor(imageFd);
    channel.giveFileDescriptor(controlFd);
    QSocketNotifier events(controlFd, QSocketNotifier::Read);
    QTimer deadline;
    deadline.setSingleShot(true);
    QObject::connect(&deadline, &QTimer::timeout, qApp, [] { QCoreApplication::exit(1); });
    deadline.start(15000);
    QDBusUnixFileDescriptor dragSource;
    std::unique_ptr<QTemporaryFile> dragFile;
    std::unique_ptr<ResultThumbnailCollection> thumbnail;
    bool receivedInfo = false;
    uint notification = 0;
    QObject::connect(&events, &QSocketNotifier::activated, qApp, [&] {
        if (guard.cancelled()) return;
        const auto packet = ipc::receive(controlFd);
        if (!packet || (receivedInfo && packet->fd.isValid())) { QCoreApplication::exit(1); return; }
        const auto &info = packet->message;
        if (receivedInfo) {
            if (!thumbnail || info.value("kind") != "result" || !info.value("error").isString()) { QCoreApplication::exit(1); return; }
            deadline.stop();
            if (info.value("canDelete").isBool() && info.value("canRestore").isBool())
                thumbnail->setPublishedActions(info.value("canDelete").toBool(), info.value("canRestore").toBool());
            thumbnail->completePublishedAction(info.value("error").toString());
            return;
        }
        if (info.value("kind") != "result-info" || !info.value("path").isString() || !info.value("output").isString() ||
            !info.value("thumbnail").isBool() || !info.value("notify").isBool() || !info.value("canDelete").isBool() || !info.value("canRestore").isBool()) {
            QCoreApplication::exit(1); return;
        }
        const QString path = info.value("path").toString();
        const QString dragPath = info.value("dragPath").toString();
        const QString dragMime = info.value("dragMime").toString();
        const bool heicDrag = dragMime == QStringLiteral("image/heic");
        const auto validPath = [](const QString &value) { return value.isEmpty() || (QDir::isAbsolutePath(value) && !value.contains(QChar::Null)); };
        const bool needsHeicFd = heicDrag && dragPath.isEmpty();
        if (!validPath(path) || !validPath(dragPath) || (!dragPath.isEmpty() && dragMime.isEmpty()) ||
            (!dragMime.isEmpty() && !heicDrag && dragMime != QStringLiteral("image/png")) || packet->fd.isValid() != needsHeicFd ||
            (needsHeicFd && !ipc::isSealedHeic(packet->fd.fileDescriptor()))) { QCoreApplication::exit(1); return; }
        if (!dragMime.isEmpty() && dragPath.isEmpty())
            dragSource = heicDrag ? packet->fd : source;
        receivedInfo = true;
        deadline.stop();
        const auto defaults = plasmaOutputDefaults();
        if (info.value("notify").toBool() && (!path.isEmpty() || info.value("previewOnly").toBool()))
            notification = notifyCapture(path, info, defaults, guard);
        if (guard.cancelled()) return;
        QScreen *screen = nullptr;  // The captured output stands in for Hyprland's pointer monitor.
        for (auto *s : QGuiApplication::screens()) if (s->name() == info.value("output").toString()) screen = s;
        if (screen && source.isValid() && info.value("thumbnail").toBool()) {
            auto bytes = ipc::readSealed(source.fileDescriptor(), ipc::maxPngBytes);
            QBuffer buffer(&bytes);
            if (buffer.open(QIODevice::ReadOnly)) {
                const auto image = readPinPng(buffer);
                if (guard.cancelled()) return;
                if (!image.isNull()) {
                    thumbnail = std::make_unique<ResultThumbnailCollection>(QPixmap::fromImage(image), path, QString{}, QString{},
                        static_cast<int>(defaults.thumbnailTimeoutMs), false,
                        thumbnailScreens(QString::fromStdString(defaults.thumbnailMonitor), screen), defaults);
                    thumbnail->setPublishedActions(info.value("canDelete").toBool(), info.value("canRestore").toBool());
                    if (!dragPath.isEmpty()) thumbnail->setDragPath(dragPath);
                    else if (!dragMime.isEmpty()) {
                        thumbnail->setDragPathProvider([&, heicDrag] { return prepareDragFile(dragFile, dragSource.fileDescriptor(), heicDrag, guard); });
                    }
                    for (const auto &card : thumbnail->thumbnails()) {
                        QObject::connect(card.get(), &ResultThumbnail::fileDropped, card.get(), [&] {
                            // A target may open the dropped URI after the helper exits. XDG_RUNTIME_DIR expires at logout.
                            if (dragFile && !guard.cancelled()) dragFile->setAutoRemove(false);
                        });
                        QObject::connect(card.get(), &ResultThumbnail::publishedActionRequested, card.get(), [&](ResultThumbnail::PublishedAction action) {
                            if (guard.cancelled()) return;
                            if (!ipc::send(controlFd, {{"kind", action == ResultThumbnail::PublishedAction::Delete ? "delete" : "copy"}})) {
                                QCoreApplication::exit(1); return;
                            }
                            deadline.start(15000);
                        });
                    }
                    thumbnail->show();
                }
            }
        }
        source = {};
        if (!thumbnail) {
            if (notification) QTimer::singleShot(notificationMs, qApp, &QCoreApplication::quit);
            else QCoreApplication::quit();
        }
    });
    const int status = qApp->exec();
    if (notification) {
        auto close = notificationCall(QStringLiteral("CloseNotification"));
        close << notification;
        QDBusConnection::sessionBus().send(close);
    }
    return status;
}
}
