#pragma once

#include "editor.hpp"
#include "ipc.hpp"
#include <QThreadPool>
#include <QTimer>
#include <functional>
#include <memory>

namespace hyprcapture::ui { class SessionLockGuard; }
namespace hyprcapture::plasma {

// Pull one live frame only after the previous match has completed.
class EditorScroll final : public QObject {
public:
    using Sender = std::function<bool(const QJsonObject &)>;
    EditorScroll(EditorSession &editor, ui::SessionLockGuard &guard, Sender send);
    ~EditorScroll() override;
    bool active() const;
    void start(const EditorFrame &initial, int windowId);
    void stop(bool keep);
    void discard();
    bool receive(const ipc::Packet &packet);
private:
    enum class Phase { Idle, Starting, Waiting, Matching, Ready, Ending, Rendering };
    enum class Stop { None, Cancel, Finish, FinalPullSent };
    struct Work;
    void request();
    void match(EditorFrame frame);
    void end();
    void complete(const QString &error = {});
    EditorSession &m_editor;
    ui::SessionLockGuard &m_guard;
    Sender m_send;
    QThreadPool m_workers;
    QTimer m_next;
    std::shared_ptr<Work> m_work;
    Phase m_phase = Phase::Idle;
    Stop m_stop = Stop::None;
    QString m_error;
};
} // namespace hyprcapture::plasma
