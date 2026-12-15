#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>
#include <memory>

class QMimeData;
class QSocketNotifier;
#include <utils/filedescriptor.h>

namespace plasmashot::plasma {

// Owned by the effect. All methods run on the compositor thread. The editor
// receives only the peer FD, where EOF permanently cancels that capture.
struct CaptureLease {
    quint64 generation = 0;
    KWin::FileDescriptor peer;
};

struct SaveCopyResult {
    QString error;
    bool saved = false;
};

class ResultReceipt;
class CaptureAuthority final : public QObject {
    Q_OBJECT
public:
    CaptureAuthority();
    ~CaptureAuthority() override;
    [[nodiscard]] CaptureLease begin();
    [[nodiscard]] bool valid(quint64 generation) const;
    [[nodiscard]] bool canSelectWindow(quint64 generation) const;
    [[nodiscard]] bool finishCapture(quint64 generation);
    void cancel();

    // A single export writes "image". A display set writes the listed files
    // under "set". KWin owns cleanup even if the editor dies during encoding.
    [[nodiscard]] KWin::FileDescriptor stageFile(quint64 generation, int destinationDir, const QByteArray &name,
                                                 bool replaceConfirmed, QString &error, const QList<QByteArray> &members = {}, bool companion = false);
    // Only the seekable data FD leaves KWin. Revocation unlinks its private staging name.
    [[nodiscard]] KWin::FileDescriptor stageMovie(quint64 generation, int destinationDir, const QByteArray &name, QString &error);
    [[nodiscard]] QString publishFile(quint64 generation, ResultReceipt *result = nullptr);
    [[nodiscard]] SaveCopyResult publishFileAndImage(quint64 generation, QByteArray image, ResultReceipt &result, bool heic = false);
    void discardStage(quint64 generation);
    [[nodiscard]] QByteArray stagingName() const;
    [[nodiscard]] QString publishImage(quint64 generation, QByteArray image, ResultReceipt *result = nullptr, bool heic = false);
    [[nodiscard]] bool unlocked() const;
    [[nodiscard]] QString copyResult(ResultReceipt &result, QByteArray image, bool heic = false);
    [[nodiscard]] QString undoResult(ResultReceipt &result);
    [[nodiscard]] QString publishText(quint64 generation, QByteArray utf8);
    // Pins outlive their capture generation: text is accepted only while the session is unlocked.
    [[nodiscard]] QString publishPinText(QByteArray utf8);

Q_SIGNALS:
    void revoked();

private:
    QString publishClipboard(quint64 generation, std::unique_ptr<QMimeData> data, bool finalExport, ResultReceipt *result = nullptr);
    struct PendingSave;
    std::unique_ptr<PendingSave> m_save;
    std::unique_ptr<QSocketNotifier> m_notifier;
    quint64 m_generation = 0;
    KWin::FileDescriptor m_guard;
    bool m_locked = true;
    bool m_committed = false;
};

} // namespace plasmashot::plasma
