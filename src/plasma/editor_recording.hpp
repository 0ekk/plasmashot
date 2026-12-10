#pragma once

#include "editor.hpp"
#include "ipc.hpp"
#include <QThreadPool>
#include <QTimer>
#include <functional>

namespace hyprcapture::ui { class SessionLockGuard; }
namespace hyprcapture::plasma {
class MediaEncoder;

class EditorRecording final : public QObject {
public:
    using Sender = std::function<bool(const QJsonObject &, int)>;
    EditorRecording(EditorSession &editor, ui::SessionLockGuard &guard, Sender send);
    ~EditorRecording() override;
    bool active() const;
    void start(const EditorRecordRequest &request);
    void stop(bool save);
    void discard();
    bool receive(const ipc::Packet &packet);
private:
    enum class Phase { Idle, Countdown, Starting, EncoderStart, WaitingFrame, Appending, Stopping, Finalizing, Publishing, Cancelling };
    void startCapture();
    void updateStatus();
    void pull();
    void endCapture();
    void cancelCapture(const QString &error = {});
    void complete(const QString &error, bool published = false);
    void runWorker(Phase phase, std::function<QString(MediaEncoder &)> operation);
    EditorSession &m_editor;
    ui::SessionLockGuard &m_guard;
    Sender m_send;
    QTimer m_statusTimer;
    QThreadPool m_worker;
    std::shared_ptr<MediaEncoder> m_encoder;
    QDBusUnixFileDescriptor m_file;
    EditorRecordRequest m_request;
    Phase m_phase = Phase::Idle;
    qint64 m_countdownEnd = 0, m_firstUs = 0, m_lastUs = 0, m_stopUs = 0;
    bool m_cancelRequested = false;
    QString m_error;
};
} // namespace hyprcapture::plasma
