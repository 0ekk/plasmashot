#include "audio/helper.hpp"
#include "shot_cli.hpp"
#include "export_pipe_cli.hpp"
#include "export_pipe_picker.hpp"
#include "editor.hpp"
#include "editor_scroll.hpp"
#include "editor_recording.hpp"
#include "media_encoder.hpp"
#include "ipc.hpp"
#include "result_feedback.hpp"
#include "save_stage.hpp"
#include "shortcut_settings.hpp"
#include "shared/ocr_result.hpp"
#include "ui/clipboard_utils.hpp"
#include "ui/hdr_image.hpp"
#include "ui/i18n.hpp"
#include "ui/pinned_image.hpp"
#include "ui/session_lock_guard.hpp"

#include <QBuffer>
#include <QDialog>
#include <QDBusInterface>
#include <QDBusReply>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QMessageBox>
#include <QScreen>
#include <QStringList>
#include <QSocketNotifier>
#include <QThreadPool>
#include <QTimer>
#include <algorithm>
#include <memory>
#include <utility>
#include <fcntl.h>
#include <unistd.h>

namespace plasmashot::plasma {
namespace {
QRect pinBounds(char **args) {
    QJsonObject geometry;
    for (const auto *field : {"x", "y", "w", "h"}) {
        bool ok;
        const int value = QByteArray(*args++).toInt(&ok);
        if (!ok) return {};
        geometry.insert(field, value);
    }
    return ipc::readGeometry(geometry);
}

// A pin copies recognized text only through KWin, which publishes it while the session stays unlocked.
class PinTextChannel final : public QObject {
public:
    explicit PinTextChannel(int fd) : m_events(fd, QSocketNotifier::Read) {
        m_channel.giveFileDescriptor(fd);
        connect(&m_events, &QSocketNotifier::activated, this, &PinTextChannel::receive);
    }
    void publish(const QString &text, ui::TextCopyResult done) {
        const auto bytes = text.toUtf8();
        if (bytes.isEmpty() || bytes.size() > qsizetype(OcrMaxBytes)) {
            done(tr("The clipboard text is empty or exceeds the OCR size limit."));
            return;
        }
        const auto payload = ipc::seal(bytes);
        if (m_done || !payload.isValid() || !ipc::send(m_channel.fileDescriptor(), {{"kind", "copy-text"}}, payload.fileDescriptor())) {
            done(tr("Could not prepare the clipboard text."));
            return;
        }
        m_done = std::move(done);
    }

private:
    void receive() {
        const auto packet = ipc::receive(m_channel.fileDescriptor());
        // KWin answers each copy exactly once. Anything else ends the helper.
        if (!packet || packet->fd.isValid() || !m_done || packet->message.value("kind") != QStringLiteral("result") ||
            !packet->message.value("error").isString()) {
            QCoreApplication::exit(1);
            return;
        }
        std::exchange(m_done, {})(packet->message.value("error").toString());
    }
    QDBusUnixFileDescriptor m_channel;
    QSocketNotifier m_events;
    ui::TextCopyResult m_done;
};

// control is -1 when an older effect started the pin; such a pin cannot copy text.
std::unique_ptr<QWidget> openPin(int fd, int control, const QRect &bounds, ui::SessionLockGuard &guard) {
    std::unique_ptr<PinTextChannel> channel(control >= 0 ? new PinTextChannel(control) : nullptr);
    auto png = ipc::readSealed(fd, ipc::maxPngBytes);
    close(fd);
    QBuffer buffer(&png);
    if (png.isEmpty() || guard.cancelled() || !buffer.open(QIODevice::ReadOnly)) return {};
    auto image = readPinPng(buffer);
    if (image.isNull() || guard.cancelled()) return {};
    PinnedText text;
    if (channel) {
        text.ocr = readPlasmaOcrConfig();
        text.publish = [publisher = channel.get()](const QString &value, ui::TextCopyResult done) { publisher->publish(value, std::move(done)); };
    }
    std::unique_ptr<QWidget> pin(createPinnedImage(std::move(image), nullptr, QGuiApplication::screenAt(bounds.center()), bounds, std::move(text)));
    if (pin && channel) channel.release()->setParent(pin.get());
    return pin;
}

QDBusUnixFileDescriptor sealPng(const QImage &image) {
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (image.isNull() || !buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG") || bytes.size() > ipc::maxPngBytes) return {};
    return ipc::seal(bytes);
}

QString writeStagedImages(EditorExport &request, int stage, bool companion, QString &activeHeicPath) {
    const auto base = QStringLiteral("/proc/self/fd/%1/").arg(stage);
    QString error;
    const auto write = [&](const QString &name, const QString &pngName, const QImage &sdr, const QImage &hdr, bool active) {
        if (!hdr.isNull()) {
            if (!ui::saveHdrHeic(hdr, base + name, &error, sdr)) return false;
            if (active) activeHeicPath = base + name;
            if (!companion) return true;
        }
        if (ui::savePrivatePng(sdr, base + pngName)) return true;
        error = QObject::tr("Could not write the screenshot PNG to the destination directory.");
        return false;
    };
    if (request.displays.isEmpty()) {
        write(QStringLiteral("image"), request.hdr.isNull() ? QStringLiteral("image") : QStringLiteral("companion"), request.sdr, request.hdr, true);
    } else {
        for (qsizetype i = 0; i < request.displays.size(); ++i) {
            auto &display = request.displays[i];
            const bool active = display.name == request.output;
            if (active) {
                display.sdr = request.sdr;
                display.hdr = request.hdr;
            } else applyPlasmaWatermark(display.sdr, display.hdr, display.referenceWhiteNits, request.defaults);
            const auto name = QStringLiteral("set/") + QString::fromLatin1(displayFileName(i, display.name, !display.hdr.isNull()));
            const auto pngName = QStringLiteral("set/") + QString::fromLatin1(displayFileName(i, display.name, false));
            if (!write(name, pngName, display.sdr, display.hdr, active)) break;
        }
    }
    return error;
}

QDBusUnixFileDescriptor sealHeic(const EditorExport &request, const QString &stagedPath, QString &error) {
    QDBusUnixFileDescriptor result;
    const auto seal = [&](QByteArrayView bytes) {
        if (bytes.size() <= ipc::maxPngBytes) result = ipc::seal(bytes);
        if (!result.isValid()) error = QObject::tr("Could not prepare the screenshot HEIC.");
        return result.isValid();
    };
    if (stagedPath.isEmpty()) ui::encodeHdrHeic(request.hdr, request.sdr, &error, seal);
    else {
        QFile file(stagedPath);
        if (file.open(QIODevice::ReadOnly) && file.size() > 0 && file.size() <= ipc::maxPngBytes) {
            const auto bytes = file.readAll();
            if (bytes.size() == file.size()) seal(bytes);
        }
        if (!result.isValid()) error = QObject::tr("Could not read the staged screenshot HEIC.");
    }
    return result;
}

class EditorConnection final : public QObject {
public:
    EditorConnection(int channel, ui::SessionLockGuard &guard)
        : m_guard(guard), m_events(channel, QSocketNotifier::Read),
          m_scroll(m_editor, guard, [this](const QJsonObject &command) { return sendLive(command); }),
          m_recording(m_editor, guard, [this](const QJsonObject &command, int fd) { return sendLive(command, fd); }) {
        m_channel.giveFileDescriptor(channel);
        m_workers.setMaxThreadCount(1);
        m_timeout.setSingleShot(true);
        connect(&m_timeout, &QTimer::timeout, this, [this] { fail(tr("The capture service timed out.")); });
        connect(&m_events, &QSocketNotifier::activated, this, [this] { receive(); });
        connect(&m_editor, &EditorSession::exportRequested, this, &EditorConnection::exportImage);
        connect(&m_editor, &EditorSession::shotPngRequested, this, &EditorConnection::sendShotPng);
        connect(&m_editor, &EditorSession::windowCaptureRequested, this, [this](int id, const QString &background, bool border, bool shadow) {
            if (m_state != State::Editing || m_guard.cancelled()) return;
            m_state = State::Window;
            m_timeout.start(15000);
            send({{"kind", "capture-window"}, {"id", id}, {"background", background}, {"border", border}, {"shadow", shadow}});
        });
        connect(&m_editor, &EditorSession::recordingRequested, &m_recording, &EditorRecording::start);
        connect(&m_editor, &EditorSession::recordingStopRequested, &m_recording, &EditorRecording::stop);
        connect(&m_editor, &EditorSession::finished, &m_recording, &EditorRecording::discard);
        connect(&m_editor, &EditorSession::scrollStartRequested, &m_scroll, &EditorScroll::start);
        connect(&m_editor, &EditorSession::scrollStopRequested, &m_scroll, &EditorScroll::stop);
        connect(&m_editor, &EditorSession::textCopyRequested, this, &EditorConnection::copyText);
        connect(&m_editor, &EditorSession::finished, this, [this] {
            if (m_scriptShot) {
                if (m_state != State::Closed && !m_guard.cancelled())
                    (void)ipc::send(m_channel.fileDescriptor(), {{"kind", "shot-cancelled"}});
                m_state = State::Closed;
                m_timeout.stop();
                m_events.setEnabled(false);
                m_channel = {};
            }
            qApp->quit();
        });
        m_timeout.start(20000);
    }
    ~EditorConnection() override {
        m_events.setEnabled(false);
        m_channel = {};
        m_workers.waitForDone();
        cleanupStage();
    }
private:
    void cleanupStage() {
        removeSaveStage(m_destination.fileDescriptor(), m_stageName, m_stage.fileDescriptor(), m_members);
        m_members.clear();
        m_destination = {};
        m_stage = {};
        m_stageName.clear();
    }
    enum class State { Frames, Targets, Editing, Window, Stage, Encoding, Result, Closed };
    void fail(const QString &reason) {
        if (m_state == State::Closed) return;
        const bool starting = m_state == State::Frames || m_state == State::Targets;
        if (starting && !m_guard.cancelled())
            (void)ipc::send(m_channel.fileDescriptor(), {{"kind", "startup-error"}, {"error", reason}});
        m_state = State::Closed;
        if (m_scroll.active() || m_recording.active()) {
            m_scroll.discard();
            m_recording.discard();
            m_editor.cancel();
        }
        m_timeout.stop();
        m_events.setEnabled(false);
        m_channel = {};
        if (!starting && !m_guard.cancelled()) QMessageBox::warning(nullptr, tr("PlasmaShot"), reason);
        qApp->quit();
    }
    bool send(const QJsonObject &message, int fd = -1, int heicFd = -1) {
        if (m_guard.cancelled()) return false;
        if (ipc::send(m_channel.fileDescriptor(), message, fd, heicFd)) return true;
        if (m_scriptShot) m_editor.cancel();
        else fail(tr("The capture service disconnected."));
        return false;
    }
    bool sendLive(const QJsonObject &message, int fd = -1) {
        m_timeout.start(15000);
        return send(message, fd);
    }
    void complete(const QString &error, bool saved = false) {
        m_timeout.stop();
        cleanupStage();
        m_export = {};
        m_state = State::Editing;
        m_editor.complete(error, saved);
    }
    void openPicker() {
        if (m_guard.cancelled()) return;
        m_timeout.stop();
        QString error;
        if (!m_editor.open(std::move(m_frames), &error)) { fail(error); return; }
        if (send({{"kind", "opened"}})) m_state = State::Editing;
    }
    void receive() {
        if (m_guard.cancelled()) return;
        auto packet = ipc::receive(m_channel.fileDescriptor());
        if (!packet) {
            if (m_pipePicker) qApp->quit();
            else if (m_scriptShot) m_editor.cancel(); // The requester can cancel while picking or encoding.
            else fail(tr("The capture service disconnected."));
            return;
        }
        const auto &m = packet->message;
        const auto kind = m.value("kind").toString();
        if (kind == "error") { fail(m.value("error").toString()); return; }
        if (m_state == State::Editing && m_recording.active()) {
            m_timeout.stop();
            if (!m_recording.receive(*packet)) fail(tr("The compositor sent an invalid recording response."));
            return;
        }
        if (m_state == State::Editing && m_scroll.active()) {
            m_timeout.stop();
            if (!m_scroll.receive(*packet)) fail(tr("The compositor sent an invalid scrolling response."));
            return;
        }
        if (m_state == State::Frames && kind == "pipe-picker" && !packet->fd.isValid() && m_frames.isEmpty()) {
            const auto outputs = m.value("outputs").toVariant().toStringList();
            const auto path = m.value("destination").toString();
            if (outputs.isEmpty() || path.isEmpty()) { fail(tr("The compositor and editor disagree about the capture session.")); return; }
            m_timeout.stop();
            m_pipePicker = std::make_unique<PipePicker>(outputs, path,
                [this] { if (!m_guard.cancelled()) send({{"kind", "pipe-consent"}}); },
                [this] { if (!m_guard.cancelled()) send({{"kind", "shot-cancelled"}}); qApp->quit(); });
            m_pipePicker->show();
            if (send({{"kind", "opened"}})) m_state = State::Editing;
            return;
        }
        if (m_pipePicker) { qApp->quit(); return; }
        if (m_state == State::Frames && kind == "frame") {
            EditorFrame frame;
            if (m_frames.size() >= ipc::maxOutputs || !ipc::decodeFrame(*packet, frame, m_remaining) || m_names.contains(frame.name)) {
                fail(tr("The compositor sent an invalid output frame.")); return;
            }
            if (!frame.hdr.isNull()) frame.sdr = ui::hdrToSdr(frame.hdr, frame.referenceWhiteNits);
            if (frame.sdr.isNull()) { fail(tr("Could not prepare the screen preview.")); return; }
            m_names.append(frame.name);
            m_frames.append(std::move(frame));
            return;
        }
        if (m_state == State::Frames && kind == "ready" && !packet->fd.isValid() && !m_frames.isEmpty() &&
            m.value("count").toInt(-1) == m_frames.size()) {
            m_scriptShot = m.contains("shotMode") || m.contains("shotEditor");
            if (m_scriptShot) {
                const auto mode = m.value("shotMode").toString();
                if (!m.value("shotEditor").isBool() || (mode != "region" && mode != "window" && mode != "fullscreen") ||
                    (mode == "window" && !m.value("windowPicking").toBool())) {
                    fail(tr("The compositor and editor disagree about the capture session.")); return;
                }
                m_editor.setScriptShot(parseCaptureMode(mode.toStdString()), m.value("shotEditor").toBool());
            }
            if (m.contains("action") || m.contains("actionMode")) {
                const auto action = m.value("action").toString();
                const auto mode = m.value("actionMode").toString();
                if (m_scriptShot || (action != "direct" && action != "quick") || !m.value("actionMode").isString() ||
                    (!mode.isEmpty() && mode != "region" && mode != "window" && mode != "fullscreen") || !m.value("outputPreferences").toBool()) {
                    fail(tr("The compositor and editor disagree about the capture session.")); return;
                }
                m_editor.setConfiguredAction(mode, action == "quick");
            }
            m_textClipboard = m.value("textClipboard").toBool(false);
            m_resultFeedback = m.value("resultFeedback").toBool(false);
            m_outputPreferences = m.value("outputPreferences").toBool(false);
            m_editor.setOutputPreferencesSupported(m_outputPreferences);
            m_hdrOutput = m.value("hdrOutputChoices").toBool();
            m_editor.setHdrOutputSupported(m_hdrOutput);
            m_displaySet = m.value("displaySet").toBool(false);
            m_editor.setDisplaySetSupported(m_displaySet);
            m_editor.setScrollingSupported(m.value("scrolling").toBool());
            m_editor.setRecordingSupported(m.value("recording").toBool());
            m_editor.setPinSupported(m.value("pin").toBool(false));
            if (m.value("windowPicking").toBool()) {
                m_state = State::Targets;
                QJsonObject list{{"kind", "list-windows"}};
                if (m_outputPreferences) list.insert("outputPreferences", true);
                send(list);
            } else openPicker();
            return;
        }
        if (m_state == State::Targets) {
            auto targets = ipc::decodeWindowTargets(*packet);
            if (!targets) { fail(tr("The compositor sent an invalid window list.")); return; }
            m_editor.setWindowTargets(std::move(*targets));
            openPicker();
            return;
        }
        if (m_state == State::Window) {
            EditorFrame frame;
            QString error;
            if (kind == "window-error" && !packet->fd.isValid() && !m.value("error").toString().isEmpty()) {
                error = m.value("error").toString();
            } else {
                auto budget = m_remaining; // Only one selected window is retained alongside the frozen outputs.
                if (!ipc::decodeFrame(*packet, frame, budget) || !m_names.contains(frame.name)) {
                    fail(tr("The compositor sent an invalid window frame.")); return;
                }
            }
            m_timeout.stop();
            m_state = State::Editing;
            m_editor.completeWindow(std::move(frame), error);
            return;
        }
        if (m_state == State::Stage && kind == "stage" && m.value("error").isString()) {
            const auto error = m.value("error").toString();
            if (!error.isEmpty()) { complete(error); return; }
            if (packet->fd.isValid()) {
                m_stage = packet->fd;
                m_stageName = m.value("directory").toString().toLatin1();
                if (!isSaveStage(m_destination.fileDescriptor(), m_stageName, m_stage.fileDescriptor())) {
                    fail(tr("The capture service returned an invalid staging directory.")); return;
                }
                encode(m_stage);
                return;
            }
        }
        if (m_state == State::Result && kind == "result" && !packet->fd.isValid() && m.value("error").isString()) {
            if (m_scriptShot && m.value("error").toString().isEmpty()) {
                m_state = State::Closed;
                m_editor.cancel();
            } else complete(m.value("error").toString(), !m_scriptShot && m.value("saved").toBool());
            return;
        }
        fail(tr("The compositor and editor disagree about the capture session."));
    }
    void sendShotPng(const QImage &sdr) {
        if (!m_scriptShot || m_state != State::Editing || m_guard.cancelled()) return;
        m_state = State::Encoding;
        m_workers.start([this, sdr] {
            auto payload = sealPng(sdr);
            QMetaObject::invokeMethod(this, [this, payload = std::move(payload)] {
                if (m_state != State::Encoding || m_guard.cancelled()) return;
                if (!payload.isValid()) {
                    m_state = State::Closed;
                    (void)ipc::send(m_channel.fileDescriptor(), {{"kind", "shot-error"}, {"error", tr("Could not prepare the screenshot PNG.")}});
                    m_editor.cancel();
                    return;
                }
                m_state = State::Result;
                m_timeout.start(15000);
                send({{"kind", "shot-png"}}, payload.fileDescriptor());
            }, Qt::QueuedConnection);
        });
    }
    void copyText(const QString &text) {
        if (m_scriptShot || m_state != State::Editing || m_guard.cancelled()) return;
        if (!m_textClipboard) {
            complete(tr("This KWin effect does not support text copying. You can still export your screenshot. After closing the editor, reload the PlasmaShot effect."));
            return;
        }
        const auto bytes = text.toUtf8();
        if (bytes.isEmpty() || bytes.size() > qsizetype(OcrMaxBytes)) {
            complete(tr("The clipboard text is empty or exceeds the OCR size limit."));
            return;
        }
        const auto payload = ipc::seal(bytes);
        if (!payload.isValid()) { complete(tr("Could not prepare the clipboard text.")); return; }
        m_state = State::Result;
        m_timeout.start(15000);
        send({{"kind", "copy-text"}}, payload.fileDescriptor());
    }
    void addFeedback(QJsonObject &message, const EditorExport &request, bool thumbnail, bool notify) const {
        if (!m_resultFeedback || (!thumbnail && !notify)) return;
        message.insert("feedback", true);
        message.insert("output", request.output);
        message.insert("thumbnail", thumbnail);
        message.insert("notify", notify);
        if (m_outputPreferences) {
            message.insert("mode", QString::fromStdString(toString(request.defaults.mode)));
            message.insert("windowClass", QString::fromStdString(request.metadata.windowClass));
            message.insert("windowTitle", QString::fromStdString(request.metadata.windowTitle));
        }
    }
    void exportImage(const EditorExport &request) {
        if (m_scriptShot || m_state != State::Editing || m_guard.cancelled()) return;
        m_export = request;
        if (request.action == EditorAction::Pin && !ipc::validGeometry(request.pinGeometry)) {
            complete(tr("The pin position is outside the supported desktop bounds.")); return;
        }
        if (request.action == EditorAction::Preview && (!m_resultFeedback || !request.defaults.showThumbnail)) {
            m_state = State::Result;
            m_timeout.start(15000);
            QJsonObject message{{"kind", "preview"}};
            addFeedback(message, request, false, request.defaults.screenshotNotification);
            send(message);
            return;
        }
        const bool saving = request.action == EditorAction::Save || request.action == EditorAction::SaveAs;
        QJsonObject message;
        if (!request.displays.isEmpty()) {
            if (!m_displaySet || !saving || request.replaceConfirmed || request.displays.size() != m_names.size()) {
                complete(tr("This display set cannot be saved.")); return;
            }
            QJsonArray formats;
            m_export.displays.clear();
            for (const QString &name : std::as_const(m_names)) {
                const auto found = std::find_if(request.displays.cbegin(), request.displays.cend(), [&](const auto &display) { return display.name == name; });
                if (found == request.displays.cend()) { complete(tr("The display set does not match the captured screens.")); return; }
                const bool hdr = !found->hdr.isNull();
                m_members.append(displayFileName(formats.size(), name, hdr));
                if (m_hdrOutput && request.defaults.hdrSaveSdr && hdr)
                    m_members.append(displayFileName(formats.size(), name, false));
                formats.append(hdr);
                m_export.displays.append(*found);
            }
            message = {{"kind", "stage-set"}, {"hdr", formats}};
            if (m_members.size() > formats.size()) message.insert("companion", true);
        } else {
            if (!saving) { encode({}); return; }
            message = {{"kind", "stage"}, {"replace", request.replaceConfirmed}};
            if (m_hdrOutput && request.defaults.hdrSaveSdr && !request.hdr.isNull()) message.insert("companion", true);
        }
        const QFileInfo target(request.path);
        if (!target.isAbsolute() || target.fileName().isEmpty()) { complete(tr("Select a destination.")); return; }
        if (request.action == EditorAction::Save && !QDir().mkpath(target.absolutePath(), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner)) {
            complete(tr("Could not create the Screenshots directory.")); return;
        }
        QDBusUnixFileDescriptor dir;
        dir.giveFileDescriptor(open(QFile::encodeName(target.absolutePath()), O_CLOEXEC | O_RDONLY | O_DIRECTORY));
        if (!dir.isValid()) { complete(tr("Could not open the destination directory.")); return; }
        m_destination = dir;
        m_state = State::Stage;
        m_timeout.start(15000);
        message.insert("name", target.fileName());
        send(message, dir.fileDescriptor());
    }
    void encode(QDBusUnixFileDescriptor stage) {
        m_timeout.stop();
        m_state = State::Encoding;
        m_workers.start([this, request = std::move(m_export), stage = std::move(stage)]() mutable {
            applyPlasmaWatermark(request.sdr, request.hdr, request.referenceWhiteNits, request.defaults);
            const bool saving = stage.isValid();
            const bool pin = request.action == EditorAction::Pin;
            const bool copying = request.action == EditorAction::Copy || request.copyOnSave;
            const bool notify = (saving || request.action == EditorAction::Preview) && request.defaults.screenshotNotification;
            bool thumbnail = m_resultFeedback && !pin && request.defaults.showThumbnail;
            const bool hdr = m_hdrOutput && request.defaults.screenshotFormat == "heic";
            const bool heicCopy = hdr && request.defaults.hdrClipboardFormat == "heic";
            const bool heicDrag = hdr && request.defaults.hdrDragFormat == "heic";
            QString error, stagedHeic;
            QJsonObject message{{"kind", saving ? "publish" : pin ? "pin" : copying ? "copy" : "preview"}};
            if (saving) error = writeStagedImages(request, stage.fileDescriptor(), m_hdrOutput && request.defaults.hdrSaveSdr, stagedHeic);
            if (request.copyOnSave) message.insert("clipboard", true);
            if (pin) {
                const auto r = request.pinGeometry;
                message = {{"kind", "pin"}, {"x", r.x()}, {"y", r.y()}, {"w", r.width()}, {"h", r.height()}};
            }
            QDBusUnixFileDescriptor payload, heic;
            if (error.isEmpty() && (pin || copying || thumbnail)) {
                payload = sealPng(request.sdr);
                if (!payload.isValid()) {
                    if (pin || copying || !saving) error = tr("Could not prepare the screenshot PNG.");
                    thumbnail = false;
                }
            }
            if (error.isEmpty() && ((copying && heicCopy) || (thumbnail && (heicCopy || heicDrag))))
                heic = sealHeic(request, stagedHeic, error);
            if (hdr && (copying || thumbnail)) {
                message.insert("clipboardFormat", heicCopy ? "heic" : "sdr");
                message.insert("dragFormat", heicDrag ? "heic" : "sdr");
            }
            if (!pin) addFeedback(message, request, thumbnail, notify);
            QMetaObject::invokeMethod(this, [this, error, message = std::move(message), payload = std::move(payload), heic = std::move(heic)] {
                if (m_state != State::Encoding || m_guard.cancelled()) return;
                if (!error.isEmpty()) {
                    if (send({{"kind", "discard"}})) complete(error);
                    return;
                }
                m_state = State::Result;
                m_timeout.start(15000);
                send(message, payload.fileDescriptor(), heic.fileDescriptor());
            }, Qt::QueuedConnection);
        });
    }
    ui::SessionLockGuard &m_guard;
    QDBusUnixFileDescriptor m_channel, m_destination, m_stage;
    QByteArray m_stageName;
    QSocketNotifier m_events;
    QTimer m_timeout;
    QThreadPool m_workers;
    EditorSession m_editor;
    EditorScroll m_scroll;
    EditorRecording m_recording;
    std::unique_ptr<PipePicker> m_pipePicker;
    EditorExport m_export{};
    QList<EditorFrame> m_frames;
    QStringList m_names;
    QList<QByteArray> m_members;
    bool m_displaySet = false;
    bool m_resultFeedback = false;
    bool m_outputPreferences = false;
    bool m_hdrOutput = false;
    qsizetype m_remaining = ipc::maxBytes;
    State m_state = State::Frames;
    bool m_textClipboard = false;
    bool m_scriptShot = false;
};
}
} // namespace plasmashot::plasma

int main(int argc, char **argv) {
    using namespace plasmashot;
    if (argc >= 2 && (qstrcmp(argv[1], "--direct") == 0 || qstrcmp(argv[1], "--quick") == 0)) {
        const QString mode = argc == 3 ? QString::fromLocal8Bit(argv[2]) : QString{};
        if (argc > 3 || (argc == 3 && mode != "region" && mode != "window" && mode != "fullscreen")) return 2;
        QCoreApplication app(argc, argv);
        QDBusInterface service(QStringLiteral("org.kde.KWin"), QStringLiteral("/org/plasmashot/Plasma"),
                               QStringLiteral("org.plasmashot.Plasma1"), QDBusConnection::sessionBus());
        const QDBusReply<QString> reply = service.call(QStringLiteral("StartAction"), QString::fromLatin1(argv[1] + 2), mode);
        if (reply.isValid() && reply.value().isEmpty()) return 0;
        fprintf(stderr, "%s\n", qPrintable(reply.isValid() ? reply.value() : reply.error().message()));
        return 1;
    }
    if (argc >= 2 && qstrcmp(argv[1], "--shot") == 0) return plasma::runShotCli(argc, argv);
    if (argc >= 2 && qstrcmp(argv[1], "--export-pipe") == 0) return plasma::runExportPipeCli(argc, argv);
    if (argc >= 2 && qstrcmp(argv[1], "--media-audio") == 0) return plasma::runMediaAudioHelper(argc, argv);
    if (argc == 2 && qstrcmp(argv[1], "--sound-list-devices") == 0) return audio::runHelper(argc, argv);
    if (argc == 2 && (qstrcmp(argv[1], "--help") == 0 || qstrcmp(argv[1], "-h") == 0)) {
        puts("Usage: plasmashot\nSelect a window, region or display to capture in KDE Plasma Wayland.\nScript output:");
        puts(plasma::shotUsage);
        puts(plasma::exportPipeUsage);
        puts("Configured output: plasmashot --direct|--quick [region|window|fullscreen]");
        puts("Editor shortcuts: plasmashot --shortcuts");
        return 0;
    }
    const bool editor = argc == 4 && qstrcmp(argv[1], "--editor") == 0;
    const bool pin = (argc == 8 || argc == 9) && qstrcmp(argv[1], "--pin") == 0;
    const bool result = argc == 5 && qstrcmp(argv[1], "--result") == 0;
    const bool shortcuts = argc == 2 && qstrcmp(argv[1], "--shortcuts") == 0;
    const QRect bounds = pin ? plasma::pinBounds(argv + 4) : QRect{};
    if ((argc != 1 && !editor && !pin && !result && !shortcuts) || (pin && !bounds.isValid())) return 2;
    int channel = -1, peer = -1, control = -1;
    if (editor || pin || result) {
        const auto descriptor = [](const char *arg) {
            bool ok;
            const int fd = QByteArray(arg).toInt(&ok);
            return ok && fd >= 3 && !fcntl(fd, F_SETFD, FD_CLOEXEC) ? fd : -1;
        };
        channel = descriptor(argv[2]);
        peer = descriptor(argv[result ? 4 : 3]);
        if ((channel < 0 && !(result && qstrcmp(argv[2], "-1") == 0)) || channel == peer ||
            !plasma::ipc::isPrivateSocket(peer) || (editor && !plasma::ipc::isPrivateSocket(channel))) return 2;
        if (result || (pin && argc == 9)) {
            control = descriptor(argv[result ? 3 : 8]);
            if (control == peer || control == channel || !plasma::ipc::isPrivateSocket(control)) return 2;
        }
        // The picker uses KWin's per-output logical coordinates for layer surfaces and input.
        qunsetenv("QT_SCALE_FACTOR");
        // Each layer window opts in with LayerShellQt::Window::get() before it is shown. The process-wide
        // layer-shell integration would also turn combo lists, menus and tooltips into layer surfaces
        // anchored to every edge, which KWin sizes to the whole output.
    }
    ui::SessionLockApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("plasmashot"));
    app.setDesktopFileName(QStringLiteral("org.plasmashot.Plasma"));
    ui::installUiTranslations(QString::fromStdString(plasma::plasmaOutputDefaults().language));
    if (shortcuts) {
        std::unique_ptr<QDialog> dialog(plasma::createShortcutSettings());
        dialog->exec();
        return 0;
    }
    if (!editor && !pin && !result) {
        QDBusInterface service(QStringLiteral("org.kde.KWin"), QStringLiteral("/org/plasmashot/Plasma"),
                               QStringLiteral("org.plasmashot.Plasma1"), QDBusConnection::sessionBus());
        const QDBusReply<QString> reply = service.call(QStringLiteral("Start"));
        if (reply.isValid() && reply.value().isEmpty()) return 0;
        const auto reason = reply.isValid() ? reply.value() : QObject::tr("The PlasmaShot effect is unavailable. Check Desktop Effects and install a PlasmaShot build for the running KWin version. After a KWin upgrade, start the updated Plasma session. You do not need to hold back system updates.");
        QMessageBox::warning(nullptr, QObject::tr("PlasmaShot"), reason);
        return 1;
    }
    app.setQuitOnLastWindowClosed(false);
    ui::SessionLockGuard guard(peer);
    if (guard.cancelled()) return 1;
    if (result) return plasma::runResultHelper(channel, control, guard);
    if (pin) {
        auto window = plasma::openPin(channel, control, bounds, guard);
        if (!window || guard.cancelled()) return 1;
        return app.exec();
    }
    plasma::EditorConnection connection(channel, guard);
    return app.exec();
}
