#include "editor_recording.hpp"
#include "media_encoder.hpp"
#include "shared/audio_timeline.hpp"
#include "ui/session_lock_guard.hpp"
#include <QDir>
#include <QFileInfo>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace hyprcapture::plasma {
namespace {
using audio::monotonicUs;

bool isEmptyMovieFile(int fd) {
    struct stat st{};
    return fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == geteuid() &&
           !(st.st_mode & 0077) && st.st_size == 0 && (fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDWR;
}
}

EditorRecording::EditorRecording(EditorSession &editor, ui::SessionLockGuard &guard, Sender send)
    : m_editor(editor), m_guard(guard), m_send(std::move(send)) {
    m_worker.setMaxThreadCount(1);
    m_statusTimer.setInterval(100);
    connect(&m_statusTimer, &QTimer::timeout, this, &EditorRecording::updateStatus);
}
EditorRecording::~EditorRecording() {
    discard();
    m_worker.waitForDone();
}

bool EditorRecording::active() const { return m_phase != Phase::Idle; }

void EditorRecording::discard() {
    m_statusTimer.stop();
    if (m_encoder) m_encoder->cancel();
    m_worker.clear();
    m_encoder.reset();
    m_file = {};
    m_phase = Phase::Idle;
}
void EditorRecording::complete(const QString &error, bool published) {
    discard();
    if (!m_guard.cancelled()) m_editor.completeRecording(error, published);
}
void EditorRecording::start(const EditorRecordRequest &request) {
    if (active() || m_guard.cancelled()) return;
    m_request = request;
    m_firstUs = m_lastUs = m_stopUs = 0;
    m_cancelRequested = false;
    m_error.clear();
    m_phase = Phase::Countdown;
    m_countdownEnd = monotonicUs() + request.defaults.recordCountdownSeconds * 1000000;
    m_statusTimer.start();
    updateStatus();
}
void EditorRecording::updateStatus() {
    if (m_guard.cancelled()) return;
    const qint64 now = monotonicUs();
    if (m_phase == Phase::Countdown) {
        if (now >= m_countdownEnd) { startCapture(); return; }
        m_editor.recordingStatus(tr("Countdown: %1").arg((m_countdownEnd - now + 999999) / 1000000), false);
    } else if ((m_phase == Phase::WaitingFrame || m_phase == Phase::Appending) && !m_stopUs && !m_cancelRequested && m_firstUs) {
        const auto seconds = (now - m_firstUs) / 1000000;
        if (m_request.defaults.recordMaxSeconds && seconds >= m_request.defaults.recordMaxSeconds) {
            stop(true);
            return;
        }
        m_editor.recordingStatus(tr("Recording · %1:%2").arg(seconds / 60).arg(seconds % 60, 2, 10, QLatin1Char('0')), true);
    }
}
void EditorRecording::startCapture() {
    const QFileInfo path(m_request.path);
    if (!path.isAbsolute() || path.fileName().isEmpty() || !QDir().mkpath(path.absolutePath(), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner)) {
        complete(tr("Could not create the recording directory."));
        return;
    }
    QDBusUnixFileDescriptor directory;
    directory.giveFileDescriptor(open(QFile::encodeName(path.absolutePath()), O_DIRECTORY | O_RDONLY | O_CLOEXEC));
    if (!directory.isValid()) { complete(tr("Could not open the recording directory.")); return; }
    const auto r = m_request.logicalGeometry;
    QJsonObject request{{"kind", "record-start"}, {"name", path.fileName()}, {"output", m_request.output},
                        {"x", r.x()}, {"y", r.y()}, {"w", r.width()}, {"h", r.height()},
                        {"linear", m_request.linear}, {"fps", int(m_request.defaults.recordFps)}};
    if (m_request.windowId) request.insert("window", m_request.windowId);
    if (m_request.alpha && m_request.defaults.windowBackground != WindowBackground::Transparent) request.insert("solidAlpha", true);
    m_phase = Phase::Starting;
    m_editor.recordingStatus(tr("Starting recording…"), false);
    m_send(request, directory.fileDescriptor());
}
void EditorRecording::pull() {
    m_phase = Phase::WaitingFrame;
    m_send({{"kind", "record-pull"}}, -1);
}
void EditorRecording::endCapture() {
    m_phase = Phase::Stopping;
    m_send({{"kind", "record-stop"}}, -1);
}
void EditorRecording::cancelCapture(const QString &error) {
    if (!error.isEmpty()) m_error = error;
    m_phase = Phase::Cancelling;
    if (m_encoder) m_encoder->cancel();
    m_editor.recordingStatus(tr("Cancelling recording…"), false, false);
    m_send({{"kind", "record-cancel"}}, -1);
}
void EditorRecording::stop(bool save) {
    if (!active() || m_guard.cancelled() || m_phase == Phase::Publishing || m_phase == Phase::Cancelling) return;
    if (!save) {
        if (m_phase == Phase::Countdown) { complete({}); return; }
        m_cancelRequested = true;
        m_editor.recordingStatus(tr("Cancelling recording…"), false, false);
        if (m_phase != Phase::Starting && m_phase != Phase::WaitingFrame && m_phase != Phase::Stopping) cancelCapture();
    } else if (m_firstUs && !m_stopUs && !m_cancelRequested) {
        m_stopUs = monotonicUs();
        if (m_request.defaults.recordMaxSeconds)
            m_stopUs = std::min<qint64>(m_stopUs, m_firstUs + m_request.defaults.recordMaxSeconds * 1000000);
        m_editor.recordingStatus(tr("Finishing recording…"), false);
    }
}

// Every encoder operation, including final muxing, runs on the same worker thread.
void EditorRecording::runWorker(Phase phase, std::function<QString(MediaEncoder &)> operation) {
    m_phase = phase;
    m_worker.start([this, encoder = m_encoder, phase, operation = std::move(operation)]() mutable {
        const auto error = operation(*encoder);
        operation = {}; // Release the finalizer's writable FD before the GUI can request publication.
        QMetaObject::invokeMethod(this, [this, encoder, phase, error] {
            if (encoder != m_encoder || m_phase != phase || m_guard.cancelled()) return;
            if (!error.isEmpty()) { cancelCapture(error); return; }
            if (phase == Phase::Finalizing) {
                m_file = {};
                m_phase = Phase::Publishing;
                m_editor.recordingStatus(tr("Saving recording…"), false, false);
                m_send({{"kind", "record-publish"}}, -1);
            } else if (m_stopUs) endCapture();
            else pull();
        }, Qt::QueuedConnection);
    });
}
bool EditorRecording::receive(const ipc::Packet &packet) {
    const auto &message = packet.message;
    const auto kind = message.value("kind").toString();
    if (kind == "record-error" && !packet.fd.isValid() && !message.value("error").toString().isEmpty()) {
        complete(message.value("error").toString());
        return true;
    }
    if (kind == "record-started" && m_phase == Phase::Starting) {
        if (!isEmptyMovieFile(packet.fd.fileDescriptor())) return false;
        m_file = packet.fd;
        if (m_cancelRequested) { cancelCapture(); return true; }
        m_encoder = std::make_shared<MediaEncoder>(m_request.defaults, m_request.alpha);
        runWorker(Phase::EncoderStart, [](MediaEncoder &encoder) { return encoder.start(); });
        return true;
    }
    if (kind == "frame" && m_phase == Phase::WaitingFrame) {
        if (m_cancelRequested) { cancelCapture(); return true; }
        EditorFrame frame;
        qsizetype budget = ipc::maxBytes;
        const auto timestamp = message.value("timestampUs").toInteger(-1);
        if (timestamp <= m_lastUs || !ipc::decodeFrame(packet, frame, budget)) return false;
        if (frame.name != m_request.output || frame.logicalGeometry != m_request.logicalGeometry ||
            frame.hdr.isNull() == m_request.linear || (m_request.linear ? frame.hdr : frame.sdr).size() != m_request.nativeSize) {
            cancelCapture(tr("The recording source changed."));
            return true;
        }
        if (!m_firstUs) m_firstUs = timestamp;
        if (m_request.defaults.recordMaxSeconds && timestamp >= m_firstUs + m_request.defaults.recordMaxSeconds * 1000000)
            stop(true);
        if (m_stopUs && timestamp >= m_stopUs) { endCapture(); return true; }
        m_lastUs = timestamp;
        runWorker(Phase::Appending, [frame = std::move(frame), timestamp](MediaEncoder &encoder) { return encoder.append(frame, timestamp); });
        updateStatus();
        return true;
    }
    if (packet.fd.isValid()) return false;
    // A second launch stops and saves; before the first frame there is nothing to save.
    if (kind == "record-toggle" && message.size() == 1 && active()) {
        stop(m_firstUs != 0);
        return true;
    }
    if (kind == "record-stopped" && m_phase == Phase::Stopping) {
        if (m_cancelRequested) { cancelCapture(); return true; }
        const auto timestamp = message.value("timestampUs").toInteger(-1);
        if (!m_lastUs || timestamp < m_lastUs) return false;
        const auto end = std::max(m_lastUs + 1, std::min(timestamp, m_stopUs));
        runWorker(Phase::Finalizing, [file = m_file, end](MediaEncoder &encoder) { return encoder.finish(end, file.fileDescriptor()); });
        return true;
    }
    if (kind == "record-cancelled" && m_phase == Phase::Cancelling) { complete(m_error); return true; }
    if (kind == "result" && m_phase == Phase::Publishing && message.value("saved").isBool() && message.value("error").isString()) {
        const auto error = message.value("error").toString();
        if (message.value("saved").toBool() != error.isEmpty()) return false;
        complete(error, error.isEmpty());
        return true;
    }
    return false;
}
} // namespace hyprcapture::plasma
