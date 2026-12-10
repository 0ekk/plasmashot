#pragma once

#include <QString>
#include <QStringList>
#include <memory>
#include <string>
#include <stop_token>

namespace hyprcapture { struct CaptureDefaults; }
namespace hyprcapture::plasma {
struct EditorFrame;

// start, append and finish are serialized by the recording worker. Absolute timestamps
// use CLOCK_MONOTONIC for alignment with the audio capture. Only cancel is concurrent.
class MediaEncoder {
public:
    // alpha keeps straight alpha; the format and codec family must satisfy recordKeepsAlpha.
    explicit MediaEncoder(const CaptureDefaults &defaults, bool alpha = false);
    ~MediaEncoder();
    QString start();
    QString append(const EditorFrame &frame, qint64 captureMonotonicUs);
    // The caller owns the empty private staging fd and publishes only after success.
    QString finish(qint64 stopMonotonicUs, int outputFd);
    void cancel();
private:
    struct Impl;
    std::stop_source m_stop;
    std::unique_ptr<Impl> m_impl;
};

// Codec family (auto, h264, h265, av1, vp9 or ffv1) for a configured or legacy codec name.
QString recordCodecFamily(const std::string &codec);
// Families a video container accepts, or only those that keep alpha; empty for image animations.
QStringList recordCodecFamilies(const QString &format, bool alpha = false);
// Whether the format and codec family keep straight alpha: APNG, WebP, WebM/VP9 and MKV/FFV1.
bool recordKeepsAlpha(const QString &format, const QString &family);

// Private subprocess dispatch, before constructing the editor's QApplication.
int runMediaAudioHelper(int argc, char **argv);
}
