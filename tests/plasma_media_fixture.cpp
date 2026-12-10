#include "plasma/editor.hpp"
#include "plasma/media_encoder.hpp"
#include "shared/audio_timeline.hpp"
#include <QCoreApplication>
#include <QFile>
#include <QImageReader>
#include <QtCore/qfloat16.h>
#include <array>
#include <chrono>
#include <csignal>
#include <thread>
#include <unistd.h>

using namespace hyprcapture;
using namespace std::chrono_literals;

int main(int argc, char **argv) {
    if (argc > 1 && qstrcmp(argv[1], "--media-audio") == 0) return plasma::runMediaAudioHelper(argc, argv);
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() == 3 && args[1] == "--decode-webp") {
        QImageReader reader(args[2], "webp");
        if (!reader.supportsAnimation() || reader.imageCount() < 2) return 1;
        for (int i = 0; i < reader.imageCount(); ++i) {
            const auto frame = reader.read();
            if (frame.isNull()) return 1;
            const auto color = frame.pixelColor(8, 8);
            printf("%d %d %d %d %d %d\n", frame.width(), frame.height(), reader.nextImageDelay(), color.red(), color.green(), color.blue());
        }
        return 0;
    }
    if (args.size() == 3 && args[1] == "--decode-webp-alpha") {
        QImageReader reader(args[2], "webp");
        if (!reader.supportsAnimation() || reader.imageCount() < 2) return 1;
        for (int i = 0; i < reader.imageCount(); ++i) {
            const auto frame = reader.read().convertToFormat(QImage::Format_RGBA8888);
            if (frame.isNull()) return 1;
            for (const int x : {10, 45, 61}) {
                const auto *p = frame.constScanLine(24) + 4 * x;
                printf("%d %d %d %d ", p[0], p[1], p[2], p[3]);
            }
            printf("\n");
        }
        return 0;
    }
    if (args.size() != 5) return 2;
    const auto scenario = args[3];
    CaptureDefaults defaults;
    defaults.recordFormat = args[1].toStdString();
    defaults.recordFps = scenario == "still" ? 1 : 20;
    if (const auto codec = qgetenv("HC_RECORD_CODEC"); !codec.isEmpty()) defaults.recordCodec = codec.toStdString();
    defaults.recordAudio = parseRecordAudio(args[4].toStdString());
    if (defaults.recordAudio != RecordAudio::Off) {
        // Never attach this fixture to a desktop's normal audio server.
        if (qgetenv("PULSE_SERVER") != "unix:" + qgetenv("XDG_RUNTIME_DIR") + "/pulse/native" ||
            !qgetenv("XDG_RUNTIME_DIR").contains("/hc-installed-app-")) return 2;
        defaults.recordAudioOutput = "hc_system";
        defaults.recordAudioInput = "hc_microphone";
        defaults.recordAudioEchoCancellation = 0;
        defaults.recordAudioMix = "manual";
    }
    QFile stage(args[2]);
    if (!stage.open(QIODevice::ReadWrite | QIODevice::NewOnly, QFileDevice::ReadOwner | QFileDevice::WriteOwner)) return 2;
    const auto check = [](const QString &error) { if (error.isEmpty()) return true; qWarning("%s", qPrintable(error)); return false; };
    plasma::MediaEncoder encoder(defaults, qgetenv("HC_RECORD_ALPHA") == "1");
    if (!check(encoder.start())) return 1;
    const qint64 origin = audio::monotonicUs();
    plasma::EditorFrame frame;
    // Hardware encoders need even sizes above their minimums (NVENC rejects 64x48, Intel HEVC VA-API heights below 128).
    // The odd default exercises the software fallback.
    frame.sdr = scenario == "even" ? QImage(320, 240, QImage::Format_RGBA8888) : QImage(65, 49, QImage::Format_RGBA8888);
    if (scenario == "hdr") {
        frame.referenceWhiteNits = 203;
        frame.hdrOutput = true;
        frame.hdr = QImage(frame.sdr.size(), QImage::Format_RGBA16FPx4);
        for (int y = 0; y < frame.hdr.height(); ++y) {
            auto *line = reinterpret_cast<qfloat16 *>(frame.hdr.scanLine(y));
            for (int x = 0; x < frame.hdr.width(); ++x) {
                const float linear = x < 20 ? 0.25f : x < 45 ? 1.f : 4.f;
                for (int c = 0; c < 3; ++c) line[4*x+c] = qfloat16(linear);
                line[4*x+3] = qfloat16(1.f);
            }
        }
        frame.sdr.fill(Qt::magenta);
    }
    const std::array<qint64, 4> times{0, 100000, 350000, 750000};
    const std::array<Qt::GlobalColor, 4> colors{Qt::red, Qt::green, Qt::blue, Qt::yellow};
    for (size_t i = 0; i < times.size(); ++i) {
        if ((scenario == "early" && i > 1) || (scenario == "still" && i > 0)) break;
        if (scenario == "audio") std::this_thread::sleep_until(std::chrono::steady_clock::time_point(std::chrono::microseconds(origin + times[i])));
        if (scenario != "hdr") frame.sdr.fill(colors[i]);
        if (scenario == "alpha") {
            // Straight alpha: opaque, half-covered and fully transparent columns.
            const QColor color(colors[i]), half(color.red(), color.green(), color.blue(), 128);
            for (int y = 0; y < frame.sdr.height(); ++y)
                for (int x = 32; x < frame.sdr.width(); ++x) frame.sdr.setPixelColor(x, y, x < 58 ? half : QColor(0, 0, 0, 0));
        }
        if (!check(encoder.append(frame, origin + times[i]))) return 1;
        if (scenario == "resize" && i == 0) {
            frame.sdr = QImage(64, 48, QImage::Format_RGBA8888);
            return encoder.append(frame, origin + 1000).isEmpty() ? 1 : 0;
        }
    }
    if (scenario == "cancel") {
        // Hold our own encoder so finish() is genuinely in flight when the guard is revoked.
        QFile children(QString("/proc/self/task/%1/children").arg(getpid()));
        if (!children.open(QIODevice::ReadOnly)) return 1;
        bool ok;
        const int child = children.readAll().trimmed().toInt(&ok);
        if (!ok || child < 2 || kill(child, SIGSTOP)) return 1;
        std::jthread revoke([&encoder] { std::this_thread::sleep_for(100ms); encoder.cancel(); });
        return encoder.finish(origin + 1500000, stage.handle()).isEmpty() ? 1 : 0;
    }
    const auto duration = (scenario == "early" || scenario == "still") ? 425000 : 1500000;
    if (scenario == "audio") std::this_thread::sleep_until(std::chrono::steady_clock::time_point(std::chrono::microseconds(origin + duration)));
    return check(encoder.finish(origin + duration, stage.handle())) ? 0 : 1;
}
