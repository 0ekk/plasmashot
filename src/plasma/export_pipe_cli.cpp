#include "export_pipe_cli.hpp"
#include "export_pipe.hpp"
#include "ipc.hpp"
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDeadlineTimer>
#include <QFile>
#include <QJsonDocument>
#include <cstdio>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace hyprcapture::plasma {
namespace {
int fail(QString why) {
    for (auto &c : why) if (!c.isPrint()) c = ' ';
    fprintf(stderr,"hyprcapture-plasma: %s\n", qPrintable(why));
    return 2;
}
QJsonObject readRequest(const fifo::Target &from) {
    const auto reader = from.open(O_RDONLY);
    if (!reader.isValid()) return {};
    QByteArray line;
    QDeadlineTimer deadline(2000);
    pollfd p{reader.fileDescriptor(), POLLIN, 0};
    while (!deadline.hasExpired()) {
        const int ready = poll(&p, 1, int(deadline.remainingTime()));
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) break;
        char bytes[4096];
        const auto n = read(p.fd, bytes, sizeof(bytes));
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (n <= 0 || line.size() + n > 65536) break;
        line.append(bytes, n);
        const auto pos = line.indexOf('\n');
        if (pos >= 0) return QJsonDocument::fromJson(line.first(pos)).object();
    }
    return {};
}
}
int runExportPipeCli(int argc, char **argv) {
    if (argc == 3 && QByteArray(argv[2]) == "--help") { puts(exportPipeUsage); return 0; }
    if (argc != 3) { fprintf(stderr,"%s\n",exportPipeUsage); return 64; }
    QCoreApplication app(argc,argv);
    if (!fifo::enabled()) return fail("External FIFO export is disabled.");
    auto from = fifo::Target::resolve(QFile::decodeName(argv[2]));
    if (!from.pin.isValid()) return fail("Invalid private request FIFO.");
    const auto request = readRequest(from);
    if (request.isEmpty()) return fail("Invalid or incomplete FIFO request.");
    const auto response = fifo::Target::resolve(request.value("responseFifo").toString());
    if (!response.pin.isValid() || response.same(from.pin)) return fail("Invalid private response FIFO.");
    auto reject = [&](const QString &why) {
        (void)fifo::writeFrames(response, {}, why);
        return fail(why);
    };
    if (request.contains("version") && request.value("version").toInt(-1) != 1) return reject("Unsupported FIFO protocol version.");
    if ((request.contains("mode") && request.value("mode") != QJsonValue("fullscreen")) ||
        (request.contains("fullscreenScope") && request.value("fullscreenScope") != QJsonValue("all"))) return reject("FIFO export requires fullscreen mode and all displays.");
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, pair)) return fail("Cannot create private export channel.");
    QDBusUnixFileDescriptor channel, peer;
    channel.giveFileDescriptor(pair[0]); peer.giveFileDescriptor(pair[1]);
    {
        auto call = QDBusMessage::createMethodCall("org.kde.KWin", "/org/hyprcapture/Plasma", "org.hyprcapture.Plasma1", "StartExportPipe");
        call << response.path << QVariant::fromValue(response.pin) << QVariant::fromValue(peer);
        QDBusReply<QString> reply = QDBusConnection::sessionBus().call(call,QDBus::Block,20000);
        if (!reply.isValid()) return fail(reply.error().message());
        if (!reply.value().isEmpty()) return fail(reply.value());
    }
    peer = {};
    pollfd p{channel.fileDescriptor(), POLLIN, 0};
    int ready;
    do { ready = poll(&p, 1, 305000); } while (ready < 0 && errno == EINTR);
    auto packet = ready > 0 ? ipc::receive(p.fd) : std::nullopt;
    if (!packet || packet->fd.isValid() || packet->heic.isValid()) return fail("Export service disconnected.");
    const auto kind = packet->message.value("kind");
    if (kind == "pipe-written") return 0;
    if (kind == "shot-cancelled") return 1;
    const auto why = packet->message.value("error").toString("External FIFO transfer failed.");
    return kind == "pipe-error-header" ? reject(why) : fail(why);
}
}
