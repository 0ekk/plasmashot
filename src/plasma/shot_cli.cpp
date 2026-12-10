#include "shot_cli.hpp"
#include "ipc.hpp"
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryFile>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace hyprcapture::plasma {
namespace {
int diagnostic(int status, QString text) {
    for (auto &c : text) if (!c.isPrint()) c = ' ';
    std::fprintf(stderr, "hyprcapture-plasma: %s\n", qPrintable(text));
    return status;
}

int publish(const QString &path, const QByteArray &png) {
    if (path == "-") {
        qsizetype offset = 0;
        while (offset < png.size()) {
            const auto n = write(STDOUT_FILENO, png.constData() + offset, png.size() - offset);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return diagnostic(2, "Could not write PNG to stdout.");
            offset += n;
        }
        return 0;
    }
    QFileInfo target(path);
    if (target.isSymLink() || (target.exists() && !target.isFile())) return diagnostic(2, "Output is not a regular file.");
    QTemporaryFile stage(target.absoluteDir().filePath(".hyprcapture-shot-XXXXXX"));
    if (!stage.open() || stage.write(png) != png.size() || !stage.flush() || fsync(stage.handle()))
        return diagnostic(2, "Could not stage the complete PNG.");
    if (::rename(QFile::encodeName(stage.fileName()).constData(), QFile::encodeName(target.absoluteFilePath()).constData()))
        return diagnostic(2, "Could not publish the PNG.");
    stage.setAutoRemove(false);
    return 0;
}
}

int runShotCli(int argc, char **argv) {
    QString mode, output;
    bool edit = false;
    int timeoutMs = -1;
    for (int i = 2; i < argc; ++i) {
        const QByteArray arg(argv[i]);
        if (arg == "--help" && argc == 3) { puts(shotUsage); return 0; }
        if (arg == "--editor" && !edit) edit = true;
        else if (arg == "-o" && output.isNull() && i + 1 < argc) {
            output = QFile::decodeName(argv[++i]);
            if (output.isEmpty()) return diagnostic(64, "Output path must not be empty.");
        } else if (arg == "--timeout" && timeoutMs < 0 && i + 1 < argc) {
            bool ok;
            const double seconds = QByteArray(argv[++i]).toDouble(&ok);
            if (!ok || !std::isfinite(seconds) || seconds <= 0 || seconds > INT_MAX / 1000.0)
                return diagnostic(64, "Timeout must be a positive finite number of seconds within range.");
            timeoutMs = int(std::ceil(seconds * 1000));
        } else if (mode.isNull() && (arg == "region" || arg == "fullscreen" || arg == "window")) mode = QString::fromLatin1(arg);
        else return diagnostic(64, QString::fromLatin1(shotUsage));
    }
    if (mode.isNull()) mode = "region";
    if (output.isNull()) output = "-";
    if (output == "-" && isatty(STDOUT_FILENO)) return diagnostic(64, "Refusing to write PNG to a terminal; use -o PATH.");
    QCoreApplication app(argc, argv);
    QDeadlineTimer deadline(timeoutMs, Qt::PreciseTimer);
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, pair)) return diagnostic(2, "Cannot create private shot channel.");
    QDBusUnixFileDescriptor channel, peer;
    channel.giveFileDescriptor(pair[0]);
    peer.giveFileDescriptor(pair[1]);
    {
        auto call = QDBusMessage::createMethodCall("org.kde.KWin", "/org/hyprcapture/Plasma", "org.hyprcapture.Plasma1", "StartShot");
        call << mode << edit << QVariant::fromValue(peer);
        QDBusReply<QString> reply = QDBusConnection::sessionBus().call(call, QDBus::Block, timeoutMs < 0 ? 20000 : std::min(timeoutMs, 20000));
        if (deadline.hasExpired()) return diagnostic(124, "Capture timed out.");
        if (!reply.isValid()) return diagnostic(2, reply.error().message());
        if (!reply.value().isEmpty()) return diagnostic(2, reply.value());
    }
    peer = {};
    pollfd poller{channel.fileDescriptor(), POLLIN, 0};
    int ready;
    do { ready = poll(&poller, 1, int(deadline.remainingTime())); } while (ready < 0 && errno == EINTR && !deadline.hasExpired());
    if (!ready || deadline.hasExpired()) return diagnostic(124, "Capture timed out.");
    if (ready < 0) return diagnostic(2, "Cannot wait for capture.");
    const auto packet = ipc::receive(channel.fileDescriptor());
    if (!packet) return diagnostic(2, "Capture service disconnected without a result.");
    const auto kind = packet->message.value("kind").toString();
    if (kind == "shot-cancelled" && !packet->fd.isValid()) return 1;
    if (kind == "shot-error" && !packet->fd.isValid()) return diagnostic(2, packet->message.value("error").toString());
    if (kind != "shot-result" || !ipc::isSealedPng(packet->fd.fileDescriptor())) return diagnostic(2, "Invalid private PNG result.");
    const auto png = ipc::readSealed(packet->fd.fileDescriptor(), ipc::maxPngBytes);
    if (!png.endsWith(QByteArray("\0\0\0\0IEND\xae\x42\x60\x82", 12))) return diagnostic(2, "Incomplete PNG result.");
    if (deadline.hasExpired()) return diagnostic(124, "Capture timed out.");
    return publish(output, png);
}
}
