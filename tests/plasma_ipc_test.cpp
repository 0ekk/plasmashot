#include "plasma/editor.hpp"
#include "plasma/ipc.hpp"
#include <QBuffer>
#include <QColorSpace>
#include <QDir>
#include <QtTest>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace hyprcapture::plasma;
class PlasmaIpcTest : public QObject {
    Q_OBJECT
    int channels[2];
private Q_SLOTS:
    void init() { QVERIFY(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, channels) == 0); }
    void cleanup() { for (int fd : channels) close(fd); }
    void frames() {
        QVERIFY(ipc::isPrivateSocket(channels[0]));
        EditorFrame source;
        source.name = QStringLiteral("portrait");
        source.logicalGeometry = QRect(-32, -16, 32, 16);
        source.hdrOutput = true;
        source.hdr = QImage(48, 24, QImage::Format_RGBA16FPx4);
        source.hdr.fill(QColor::fromRgbF(1, .5, .25));
        source.hdr.setColorSpace(QColorSpace::SRgbLinear);
        QVERIFY(ipc::sendFrame(channels[0], source));
        auto packet = ipc::receive(channels[1]);
        QVERIFY(packet && packet->fd.isValid());
        QVERIFY(fcntl(packet->fd.fileDescriptor(), F_GETFD) & FD_CLOEXEC);
        EditorFrame out;
        qsizetype remaining = ipc::maxBytes;
        QVERIFY(ipc::decodeFrame(*packet, out, remaining));
        QCOMPARE(out.hdr, source.hdr);
        QCOMPARE(out.logicalGeometry, source.logicalGeometry);
        QCOMPARE(remaining, ipc::maxBytes - 48 * 24 * 12);
        qsizetype tooSmall = 48 * 24 * 8;
        QVERIFY(!ipc::decodeFrame(*packet, out, tooSmall));
        packet->message["width"] = 47;
        QVERIFY(!ipc::decodeFrame(*packet, out, remaining));
        packet->message["width"] = 48;
        packet->message["hdrOutput"] = false;
        QVERIFY(!ipc::decodeFrame(*packet, out, remaining));
        packet->message["hdrOutput"] = true;
        packet->fd.giveFileDescriptor(memfd_create("unsealed-test", MFD_ALLOW_SEALING | MFD_CLOEXEC));
        QVERIFY(ftruncate(packet->fd.fileDescriptor(), 48 * 24 * 8) == 0);
        QVERIFY(!ipc::decodeFrame(*packet, out, remaining));
        QVERIFY(ipc::readSealed(packet->fd.fileDescriptor(), ipc::maxPngBytes).isEmpty());
    }
    void windowTargets() {
        const QList<WindowTarget> targets{{1, {-12, 5, 20, 10}, QStringLiteral("Top"), false},
                                          {2, {0, 0, 800, 600}, QStringLiteral("Full"), true, QStringLiteral("org.example.Full"), true}};
        QVERIFY(ipc::sendWindowTargets(channels[0], targets, true));
        auto packet = ipc::receive(channels[1]);
        QVERIFY(packet && packet->fd.isValid());
        const auto list = ipc::decodeWindowTargets(*packet);
        QVERIFY(list && list->size() == targets.size());
        QCOMPARE(list->first().geometry, targets.first().geometry);
        QCOMPARE(list->last().id, 2);
        QCOMPARE(list->last().title, QStringLiteral("Full"));
        QVERIFY(list->last().fullscreen);
        QCOMPARE(list->last().windowClass, targets.last().windowClass);
        QVERIFY(!list->first().focused && list->last().focused);
        QVERIFY(ipc::sendWindowTargets(channels[0], targets));
        const auto legacy = ipc::decodeWindowTargets(*ipc::receive(channels[1]));
        QVERIFY(legacy && legacy->last().windowClass.isEmpty() && !legacy->last().focused);
        auto oversized = targets;
        oversized.last().windowClass = QString(257, u'W');
        QVERIFY(!ipc::sendWindowTargets(channels[0], oversized, true));
        QVERIFY(ipc::sendWindowTargets(channels[0], {}));
        const auto empty = ipc::decodeWindowTargets(*ipc::receive(channels[1]));
        QVERIFY(empty && empty->isEmpty());
        QList<WindowTarget> many;
        const QString escaped(256, QChar(1));
        for (int i = 1; i <= ipc::maxWindowTargets; ++i) many.append({i, {0, 0, 800, 600}, escaped, false, escaped});
        QVERIFY(ipc::sendWindowTargets(channels[0], many, true));
        auto large = ipc::receive(channels[1]);
        QVERIFY(large);
        const auto decoded = ipc::decodeWindowTargets(*large);
        QVERIFY(decoded && decoded->size() == many.size());
        QCOMPARE(decoded->last().windowClass, escaped);
        packet->fd = ipc::seal("[{\"id\":1,\"x\":0,\"y\":0,\"w\":10,\"h\":10,\"title\":\"ok\",\"fullscreen\":false,\"windowClass\":true}]");
        QVERIFY(!ipc::decodeWindowTargets(*packet));
        packet->fd = ipc::seal("[{\"id\":1,\"x\":0,\"y\":0,\"w\":10,\"h\":10,\"title\":\"ok\",\"fullscreen\":false,\"focused\":1}]");
        QVERIFY(!ipc::decodeWindowTargets(*packet));
        packet->fd = ipc::seal("[{\"id\":1,\"x\":0,\"y\":0,\"w\":0,\"h\":10,\"title\":\"bad\",\"fullscreen\":false}]");
        QVERIFY(!ipc::decodeWindowTargets(*packet));
    }
    void pinPayload() {
        QImage input(4, 3, QImage::Format_RGBA8888);
        input.fill(Qt::red);
        QBuffer bytes;
        QVERIFY(bytes.open(QIODevice::WriteOnly));
        QVERIFY(input.save(&bytes, "PNG"));
        QVERIFY(ipc::isSealedPng(ipc::seal(bytes.data()).fileDescriptor()));
        QDBusUnixFileDescriptor writable;
        writable.giveFileDescriptor(memfd_create("unsealed-pin-test", MFD_ALLOW_SEALING | MFD_CLOEXEC));
        QCOMPARE(write(writable.fileDescriptor(), bytes.data().constData(), bytes.size()), bytes.size());
        QVERIFY(!ipc::isSealedPng(writable.fileDescriptor()));
        QVERIFY(!ipc::isSealedPng(ipc::seal(bytes.data().first(24)).fileDescriptor()));
        auto oversized = bytes.data();
        oversized.replace(16, 8, QByteArray::fromHex("0000800000008000")); // 32768 x 32768
        QVERIFY(!ipc::isSealedPng(ipc::seal(oversized).fileDescriptor()));
        QJsonObject rect{{"x", -100}, {"y", 80}, {"w", 4}, {"h", 3}};
        QCOMPARE(ipc::readGeometry(rect), QRect(-100, 80, 4, 3));
        rect["x"] = 0.5;
        QVERIFY(!ipc::readGeometry(rect).isValid());
        rect.remove("x");
        QVERIFY(!ipc::readGeometry(rect).isValid());
        rect["x"] = 1 << 25;
        QVERIFY(!ipc::readGeometry(rect).isValid());
    }
    void negotiatedHeic() {
        const auto hdr = ipc::seal(QByteArray::fromHex("00000018667479706d696631000000006d69663168656963"));
        const auto invalid = ipc::seal(QByteArray::fromHex("000000186674797061766966000000006d69663161766966"));
        QVERIFY(ipc::isSealedHeic(hdr.fileDescriptor()));
        QVERIFY(!ipc::isSealedHeic(invalid.fileDescriptor()));
        QJsonObject copy{{"kind", "copy"}};
        QVERIFY(ipc::send(channels[0], copy, invalid.fileDescriptor(), hdr.fileDescriptor()));
        QVERIFY(!ipc::receive(channels[1])); // Legacy peers accept only one descriptor.
        QVERIFY(ipc::send(channels[0], copy, invalid.fileDescriptor(), hdr.fileDescriptor()));
        const auto packet = ipc::receive(channels[1], true);
        QVERIFY(packet && !ipc::isSealedHeic(packet->fd.fileDescriptor()) && ipc::isSealedHeic(packet->heic.fileDescriptor()));
    }
    void excessDescriptorsAreClosed() {
        const QByteArray json = "{\"kind\":\"copy\"}";
        iovec io{const_cast<char *>(json.constData()), size_t(json.size())};
        msghdr msg{};
        msg.msg_iov = &io;
        msg.msg_iovlen = 1;
        int extra[]{channels[0], channels[0], channels[0], channels[0]};
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(extra))]{};
        msg.msg_control = control;
        msg.msg_controllen = sizeof(control);
        auto *c = CMSG_FIRSTHDR(&msg);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(extra));
        std::memcpy(CMSG_DATA(c), extra, sizeof(extra));
        const auto count = [] { return QDir("/proc/self/fd").entryList(QDir::AllEntries | QDir::NoDotAndDotDot).size(); };
        const auto before = count();
        QVERIFY(sendmsg(channels[0], &msg, MSG_NOSIGNAL) == json.size());
        QVERIFY(!ipc::receive(channels[1]));
        QCOMPARE(count(), before);
        QVERIFY(!ipc::send(channels[0], {{"error", QString(8192, QChar('x'))}}));
    }
};
QTEST_GUILESS_MAIN(PlasmaIpcTest)
#include "plasma_ipc_test.moc"
