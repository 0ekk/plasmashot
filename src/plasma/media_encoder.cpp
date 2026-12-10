#include "media_encoder.hpp"
#include "editor.hpp"
#include "audio/helper.hpp"
#include "plugin/recording_codec.hpp"
#include "plugin/timestamped_rgba.hpp"
#include "shared/audio_timeline.hpp"
#include "shared/sdr_video.hpp"
#include "ui/clipboard_utils.hpp"
#include "ui/hdr_image.hpp"

#include <QDir>
#include <QFile>
#include <QtEndian>
#include <QFileInfo>
#include <QTemporaryDir>
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>

namespace hyprcapture::plasma {
namespace {
using namespace std::chrono_literals;
QString cancelled() { return QObject::tr("Recording cancelled."); }

// A separate group also owns the audio helper's FFmpeg and echo-processing children.
// Only the worker touches a Child. cancel() wakes its writes and waits via the stop token.
struct Child {
    pid_t pid = -1;
    int input = -1;
    void closeInput() { if (input >= 0) close(std::exchange(input, -1)); }
    ~Child() {
        closeInput();
        if (pid > 0) {
            kill(-pid, SIGKILL);
            while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
        }
    }

    QString start(const QString &program, const QStringList &args) {
        int pair[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair)) return QString::fromLocal8Bit(strerror(errno));
        int error = 0;
        if (fcntl(pair[0], F_SETFL, O_NONBLOCK) < 0) error = errno;
        QList<QByteArray> strings{QFile::encodeName(program)};
        for (const auto &arg : args) strings << QFile::encodeName(arg);
        std::vector<char *> argv, envp;
        for (auto &s : strings) argv.push_back(s.data());
        argv.push_back(nullptr);
        QList<QByteArray> environment;
        for (const auto &s : ui::trustedProcessEnvironment().toStringList()) environment << s.toLocal8Bit();
        for (auto &s : environment) envp.push_back(s.data());
        envp.push_back(nullptr);

        posix_spawn_file_actions_t actions;
        posix_spawnattr_t attributes;
        const int actionError = posix_spawn_file_actions_init(&actions);
        const int attrError = posix_spawnattr_init(&attributes);
        if (!error) error = actionError ? actionError : attrError;
        if (!error) error = posix_spawn_file_actions_adddup2(&actions, pair[1], STDIN_FILENO);
        if (!error) error = posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
        if (!error) error = posix_spawn_file_actions_addclosefrom_np(&actions, 3);
        if (!error) error = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
        if (!error) error = posix_spawnattr_setpgroup(&attributes, 0);
        pid_t child = -1;
        if (!error) error = posix_spawn(&child, argv[0], &actions, &attributes, argv.data(), envp.data());
        if (!actionError) posix_spawn_file_actions_destroy(&actions);
        if (!attrError) posix_spawnattr_destroy(&attributes);
        close(pair[1]);
        if (error) { close(pair[0]); return QString::fromLocal8Bit(strerror(error)); }
        pid = child;
        input = pair[0];
        return {};
    }

    QString wait(std::stop_token stop, const QString &name,
                 std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::time_point::max()) {
        closeInput();
        while (!stop.stop_requested()) {
            if (std::chrono::steady_clock::now() >= deadline) return QObject::tr("%1 failed.").arg(name);
            int status = 0;
            const auto result = waitpid(pid, &status, WNOHANG);
            if (result == pid) {
                pid = -1;
                if (WIFEXITED(status) && !WEXITSTATUS(status)) return {};
                return QObject::tr("%1 failed.").arg(name);
            }
            if (result < 0 && errno != EINTR) return QObject::tr("Could not wait for %1.").arg(name);
            std::this_thread::sleep_for(10ms);
        }
        return cancelled();
    }
};

QStringList strings(const std::vector<std::string> &input) {
    QStringList result;
    for (const auto &s : input) result << QString::fromStdString(s);
    return result;
}

// Video codec options shared by the encoder probe and the recording, so a probe proves the real arguments.
QStringList videoCodecArgs(const QString &format, const QString &codec, const QSize &size, const QString &preset, bool alpha = false) {
    if (codec == "ffv1") return {"-c:v", "ffv1", "-level", "3", "-pix_fmt", alpha ? "bgra" : "rgb24"};
    QStringList args;
    const auto name = codec.toStdString();
    if (codec.endsWith("_vaapi")) args << "-vf" << QString::fromStdString(sdrVaapiFilter(name));
    else args << "-vf" << sdrVideoFilter << "-pix_fmt" << (alpha ? "yuva420p" : (size.width() % 2 || size.height() % 2) ? "yuv444p" : "yuv420p");
    args << "-color_primaries" << "bt709" << "-color_trc" << "iec61966-2-1" << "-colorspace" << sdrColorMatrix(name)
         << "-color_range" << "tv" << "-c:v" << codec;
    if (codec == "libvpx-vp9") args << "-deadline" << "realtime" << "-cpu-used" << "6" << "-crf" << "32" << "-b:v" << "0";
    else if (codec == "libx264" || codec == "libx265") args << "-preset" << preset << "-crf" << "23";
    else if (codec == "libsvtav1") args << "-preset" << "8" << "-crf" << "32";
    else if (codec.endsWith("_nvenc")) args << "-preset" << "p1" << "-cq" << "23";
    else if (codec.endsWith("_vaapi")) args << "-qp" << "23" << "-quality" << "7";
    // QuickTime and Safari play HEVC only with the hvc1 sample entry.
    if ((format == "mp4" || format == "mov") && (codec == "libx265" || codec.startsWith("hevc_"))) args << "-tag:v" << "hvc1";
    return args;
}

QStringList encoderArgs(const QString &format, const QString &codec, const QString &device, const QSize &size,
                        const QString &preset, bool alpha, const QString &path) {
    QStringList args{"-nostdin", "-hide_banner", "-loglevel", "error", "-y"};
    if (!device.isEmpty()) args << "-vaapi_device" << device;
    args << strings(timestampedRgbaInputArgs());
    if (recordFormatIsImageAnimation(format.toStdString())) {
        if (format == "gif") {
            // GIF delays below two centiseconds are commonly played as 100 ms.
            args << "-fps_mode" << "vfr" << "-enc_time_base" << "1:50" << "-c:v" << "gif" << "-loop" << "0" << "-final_delay" << "2";
        } else {
            args << "-fps_mode" << "passthrough" << "-enc_time_base" << "1:1000";
            if (format == "apng") args << "-c:v" << "apng" << "-pix_fmt" << "rgba" << "-plays" << "0" << "-final_delay" << "1/1000";
            // Mux individually encoded frames. libwebp_anim collapses a still scene into a timeless image.
            else args << "-c:v" << "libwebp" << "-lossless" << "1" << "-loop" << "0";
        }
    } else {
        args << videoCodecArgs(format, codec, size, preset, alpha) << strings(timestampedRgbaOutputArgs());
    }
    // Each sample holds until the next PTS. finish() places the terminal sample one millisecond before Stop.
    if (format != "gif" && format != "apng") args << "-bsf:v" << "setts=duration='if(gt(NEXT_PTS,PTS),NEXT_PTS-PTS,0.001/TB)'";
    return args << path;
}

bool probeEncoder(const QString &ffmpeg, const QString &format, const QString &codec, const QString &device,
                  const QSize &size, const QString &preset, std::stop_token stop) {
    QStringList args{"-nostdin", "-hide_banner", "-loglevel", "quiet"};
    if (!device.isEmpty()) args << "-vaapi_device" << device;
    args << "-f" << "lavfi" << "-i" << QStringLiteral("color=c=black:s=%1x%2:r=1,format=rgba").arg(size.width()).arg(size.height())
         << "-frames:v" << "1" << videoCodecArgs(format, codec, size, preset) << "-f" << "null" << "-";
    Child probe;
    // A hung driver must not stall the recording indefinitely; try the next candidate instead.
    return probe.start(ffmpeg, args).isEmpty() && probe.wait(stop, {}, std::chrono::steady_clock::now() + 10s).isEmpty();
}

QStringList vaapiDevices() {
    QStringList devices;
    for (int minor = 128; minor <= 143; ++minor) {
        const auto path = QStringLiteral("/dev/dri/renderD%1").arg(minor);
        if (access(QFile::encodeName(path).constData(), R_OK | W_OK) == 0) devices << path;
    }
    return devices;
}

// FFmpeg's WebP muxer marks every full-canvas frame for alpha blending, which smears translucent pixels
// into the next frame. Mark each ANMF frame "do not blend" so it replaces the canvas.
bool replaceWebpFrames(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite)) return false;
    auto data = file.readAll();
    if (data.size() < 12 || !data.startsWith("RIFF") || data.mid(8, 4) != "WEBP") return false;
    for (qsizetype i = 12; i + 8 <= data.size();) {
        const quint32 size = qFromLittleEndian<quint32>(data.constData() + i + 4);
        if (size > quint64(data.size() - i - 8)) return false;
        if (data.mid(i, 4) == "ANMF") {
            if (size < 16) return false;
            data[i + 8 + 15] = char(data[i + 8 + 15] | 0x02);
        }
        i += 8 + size + (size & 1);
    }
    return file.seek(0) && file.write(data) == data.size();
}

bool copyToStage(const QString &path, int fd, std::stop_token stop) {
    struct stat st{};
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size || st.st_uid != geteuid() || (st.st_mode & 0077)) return false;
    QFile source(path);
    if (!source.open(QIODevice::ReadOnly) || source.size() <= 0) return false;
    std::array<char, 128 * 1024> buffer;
    qint64 offset = 0;
    while (!stop.stop_requested() && offset < source.size()) {
        const auto count = source.read(buffer.data(), buffer.size());
        if (count <= 0) break;
        qint64 written = 0;
        while (written < count && !stop.stop_requested()) {
            const auto n = pwrite(fd, buffer.data() + written, count - written, offset + written);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            written += n;
        }
        if (written != count) break;
        offset += written;
    }
    if (!stop.stop_requested() && offset == source.size()) return true;
    (void)!ftruncate(fd, 0);
    return false;
}
}

struct MediaEncoder::Impl {
    Impl(const CaptureDefaults &settings, bool keepAlpha) : defaults(settings), format(QString::fromStdString(normalizeRecordFormat(settings.recordFormat))),
        terminalRate(format == "gif" ? 50 : 1000), alpha(keepAlpha) {}
    CaptureDefaults defaults;
    QString format, ffmpeg, videoPath, audioPath, codec, device;
    // Acquisition sets the actual FPS. The last packet holds for one muxer tick, even for a one-FPS source.
    int terminalRate;
    bool alpha;
    std::unique_ptr<QTemporaryDir> work;
    Child video, audioChild;
    TimestampedRgbaWriter writer;
    QImage lastFrame;
    qint64 firstUs = 0, lastUs = 0;
    bool ended = false;

    bool hasAudio() const { return defaults.recordAudio != RecordAudio::Off && !recordFormatIsImageAnimation(defaults.recordFormat); }
    bool hasSelectedSamples() const {
        const auto mode = defaults.recordAudio;
        const auto present = [&](const char *name) { return QFileInfo(audioPath + name).size() >= audio::frameBytes; };
        return ((mode == RecordAudio::Microphone) || present("/system.f32")) && ((mode == RecordAudio::System) || present("/microphone.f32"));
    }
    QString startAudio(std::stop_token stop) {
        if (::mkdir(QFile::encodeName(audioPath).constData(), 0700)) return QObject::tr("Could not create the private audio directory.");
        const auto &d = defaults;
        const QStringList args{"--media-audio", "--sound-capture", QString::fromStdString(toString(d.recordAudio)), QString::fromStdString(d.recordAudioOutput),
            QString::fromStdString(d.recordAudioInput), audioPath, QString::fromStdString(d.recordAudioMix), QString::number(d.recordAudioSystemGain),
            QString::number(d.recordAudioMicGain), QString::number(d.recordAudioEchoCancellation), QString::fromStdString(d.recordAudioEchoBackend)};
        if (auto error = audioChild.start("/proc/self/exe", args); !error.isEmpty()) return error;
        // Wait for actual PCM from each selected source, including a system-only monitor.
        const auto deadline = std::chrono::steady_clock::now() + 8s;
        while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline) {
            if (hasSelectedSamples()) return {};
            std::this_thread::sleep_for(20ms);
        }
        return stop.stop_requested() ? cancelled() : QObject::tr("The selected recording audio source did not provide samples.");
    }
    // Hardware encoders are probed at the actual frame size; the family's software encoder is the last candidate.
    QString selectEncoder(const QSize &size, std::stop_token stop) {
        auto family = recordCodecFamily(defaults.recordCodec);
        if (!recordCodecFamilies(format).contains(family)) family = QStringLiteral("auto");
        if (format == "webm" && family == "auto") family = QStringLiteral("vp9");
        // No FFmpeg hardware encoder writes alpha; VP9 and FFV1 keep it in software.
        if (alpha) {
            codec = format == "webm" ? QStringLiteral("libvpx-vp9") : QStringLiteral("ffv1");
            return {};
        }
        auto preset = QString::fromStdString(defaults.recordPreset);
        if (preset.isEmpty() || !std::ranges::all_of(preset, [](QChar c) { return c >= 'a' && c <= 'z'; })) preset = QStringLiteral("veryfast");
        for (const auto &candidate : recordingCodecCandidates(family.toStdString(), size.width(), size.height())) {
            const auto name = QString::fromStdString(candidate);
            for (const auto &node : name.endsWith("_vaapi") ? vaapiDevices() : QStringList{QString{}}) {
                if (probeEncoder(ffmpeg, format, name, node, size, preset, stop)) {
                    codec = name;
                    device = node;
                    defaults.recordPreset = preset.toStdString();
                    return {};
                }
                if (stop.stop_requested()) return cancelled();
            }
        }
        return QObject::tr("No %1 encoder can record %2 × %3 frames.").arg(family).arg(size.width()).arg(size.height());
    }
    bool writeFrame(qint64 pts) {
        return writer.write({lastFrame.constBits(), size_t(lastFrame.sizeInBytes())}, pts);
    }
};

MediaEncoder::MediaEncoder(const CaptureDefaults &defaults, bool alpha) : m_impl(std::make_unique<Impl>(defaults, alpha)) {}
MediaEncoder::~MediaEncoder() = default;
void MediaEncoder::cancel() { m_stop.request_stop(); }

QString MediaEncoder::start() {
    auto &s = *m_impl;
    if (m_stop.stop_requested()) return cancelled();
    if (s.work) return QObject::tr("Recording already started.");
    if (s.alpha && !recordKeepsAlpha(s.format, recordCodecFamily(s.defaults.recordCodec)))
        return QObject::tr("This format cannot keep transparency.");
    s.ffmpeg = ui::trustedSystemProgram("ffmpeg");
    if (s.ffmpeg.isEmpty()) return QObject::tr("Could not find FFmpeg.");
    s.work = std::make_unique<QTemporaryDir>(QDir::temp().filePath(".hyprcapture-media-XXXXXX"));
    if (!s.work->isValid()) return QObject::tr("Could not create the private recording directory.");
    s.videoPath = s.work->filePath("video." + s.format);
    QFile output(s.videoPath);
    if (!output.open(QIODevice::WriteOnly | QIODevice::NewOnly, QFileDevice::ReadOwner | QFileDevice::WriteOwner)) return output.errorString();
    s.audioPath = s.work->filePath("audio");
    return s.hasAudio() ? s.startAudio(m_stop.get_token()) : QString{};
}

QString MediaEncoder::append(const EditorFrame &frame, qint64 captureMonotonicUs) {
    auto &s = *m_impl;
    if (m_stop.stop_requested()) return cancelled();
    if (!s.work || s.ended || captureMonotonicUs <= s.lastUs) return QObject::tr("Invalid recording frame timestamp.");
    QImage image = frame.sdr;
    if (!frame.hdr.isNull()) {
        if (!ui::isHdrImage(frame.hdr) || !std::isfinite(frame.referenceWhiteNits) || frame.referenceWhiteNits <= 0)
            return QObject::tr("Invalid HDR recording frame.");
        image = ui::hdrToSdr(frame.hdr, frame.referenceWhiteNits);
    }
    image = image.convertToFormat(QImage::Format_RGBA8888);
    if (image.isNull()) return QObject::tr("The recording frame has no pixels.");
    if (image.bytesPerLine() != qint64(image.width()) * 4) image = image.copy();
    if (!s.firstUs) {
        if (!recordFormatIsImageAnimation(s.format.toStdString()))
            if (auto error = s.selectEncoder(image.size(), m_stop.get_token()); !error.isEmpty()) return error;
        const auto args = encoderArgs(s.format, s.codec, s.device, image.size(), QString::fromStdString(s.defaults.recordPreset), s.alpha, s.videoPath);
        if (auto error = s.video.start(s.ffmpeg, args); !error.isEmpty()) return error;
        if (!s.writer.open(s.video.input, image.width(), image.height(), int(std::clamp<qint64>(s.defaults.recordFps, 1, 60)), m_stop.get_token())) return QString::fromStdString(s.writer.error());
        s.firstUs = captureMonotonicUs;
    } else if (image.size() != s.lastFrame.size()) return QObject::tr("The recording frame size changed.");
    s.lastFrame = std::move(image);
    s.lastUs = captureMonotonicUs;
    return s.writeFrame(s.lastUs - s.firstUs) ? QString{} : QString::fromStdString(s.writer.error());
}

QString MediaEncoder::finish(qint64 stopMonotonicUs, int outputFd) {
    auto &s = *m_impl;
    const auto stop = m_stop.get_token();
    if (stop.stop_requested()) return cancelled();
    if (s.ended || !s.firstUs || stopMonotonicUs < s.lastUs) return QObject::tr("Invalid recording stop time.");
    s.ended = true;
    s.audioChild.closeInput();
    const auto lastPts = s.lastUs - s.firstUs;
    const auto tail = recordingTailPts(lastPts, stopMonotonicUs - s.firstUs, s.terminalRate);
    if ((tail > lastPts && !s.writeFrame(tail)) || !s.writer.finish()) return QString::fromStdString(s.writer.error());
    s.lastFrame = {};
    if (auto error = s.video.wait(stop, QObject::tr("Video encoder")); !error.isEmpty()) return error;
    if (s.format == "webp" && !replaceWebpFrames(s.videoPath)) return QObject::tr("Could not finish the private recording file.");
    if (s.hasAudio()) {
        if (auto error = s.audioChild.wait(stop, QObject::tr("Audio capture")); !error.isEmpty()) return error;
        if (!s.hasSelectedSamples()) return QObject::tr("The selected recording audio source supplied no samples.");
        const QStringList args{"--media-audio", "--sound-finalize", s.audioPath, s.videoPath, QString::number(s.firstUs), s.format};
        if (auto error = s.audioChild.start("/proc/self/exe", args); !error.isEmpty()) return error;
        if (auto error = s.audioChild.wait(stop, QObject::tr("Audio muxer")); !error.isEmpty()) return error;
    }
    return copyToStage(s.videoPath, outputFd, stop) ? QString{} : QObject::tr("Could not finish the private recording file.");
}

QString recordCodecFamily(const std::string &codec) {
    auto value = QString::fromStdString(codec).toLower();
    value.replace('_', '-').replace('.', '-');
    // Legacy implementation names from older configurations fold into their family.
    if (value == "h264" || value == "libx264" || value == "libx264rgb" || value == "h264-vaapi" || value == "h264-nvenc") return QStringLiteral("h264");
    if (value == "h265" || value == "hevc" || value == "libx265" || value == "h265-vaapi" || value == "hevc-vaapi" ||
        value == "h265-nvenc" || value == "hevc-nvenc") return QStringLiteral("h265");
    if (value == "av1" || value == "libaom-av1" || value == "librav1e" || value == "libsvtav1" || value == "av1-vaapi" ||
        value == "av1-nvenc") return QStringLiteral("av1");
    if (value == "vp9" || value == "libvpx-vp9" || value == "vp9-vaapi") return QStringLiteral("vp9");
    if (value == "ffv1") return QStringLiteral("ffv1");
    return QStringLiteral("auto");
}

QStringList recordCodecFamilies(const QString &format, bool alpha) {
    if (alpha) return format == "webm" ? QStringList{"auto", "vp9"} : format == "mkv" ? QStringList{"auto", "ffv1"} : QStringList{};
    if (format == "mp4" || format == "mov") return {"auto", "h264", "h265", "av1"};
    if (format == "webm") return {"auto", "vp9", "av1"};
    if (format == "mkv") return {"auto", "h264", "h265", "av1", "vp9", "ffv1"};
    return {};
}

bool recordKeepsAlpha(const QString &format, const QString &family) {
    return format == "apng" || format == "webp" || recordCodecFamilies(format, true).contains(family);
}

int runMediaAudioHelper(int argc, char **argv) {
    if (argc < 3 || (qstrcmp(argv[2], "--sound-capture") && qstrcmp(argv[2], "--sound-finalize"))) return 2;
    ucred peer{};
    socklen_t length = sizeof(peer);
    struct stat parent{}, self{};
    if (getsockopt(STDIN_FILENO, SOL_SOCKET, SO_PEERCRED, &peer, &length) || peer.uid != geteuid() || peer.pid != getppid()) return 2;
    const auto parentExe = "/proc/" + QByteArray::number(peer.pid) + "/exe";
    if (stat(parentExe.constData(), &parent) || stat("/proc/self/exe", &self) || parent.st_dev != self.st_dev || parent.st_ino != self.st_ino) return 2;
    return audio::runHelper(argc - 1, argv + 1);
}
} // namespace hyprcapture::plasma
