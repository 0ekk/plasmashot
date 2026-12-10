#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <functional>
#include <memory>
#include <utils/filedescriptor.h>

class QMimeData;

namespace hyprcapture::plasma {
// Held only for the lifetime of one guarded result helper.
class ResultReceipt final : public QObject {
public:
    ResultReceipt();
    ~ResultReceipt() override;
    QString path;
    QString dragPath(const QByteArray &suffix, const QByteArray &setMember) const;
    [[nodiscard]] bool canDelete() const;
    [[nodiscard]] bool canRestore() const;
    [[nodiscard]] bool ownsSelection() const;
    void prepareCopy(std::function<void()> ready, bool retainPrevious = true);

private:
    friend class CaptureAuthority;
    struct Transfer;
    void finishTransfer(bool complete);
    bool selectionUnchanged() const;
    QString undo();
    static QString setClipboard(std::unique_ptr<QMimeData> mime, ResultReceipt *owner = nullptr);
    KWin::FileDescriptor m_directory, m_original, m_companion;
    QByteArray m_name, m_companionName;
    QList<QByteArray> m_members;
    QPointer<QObject> m_expected, m_owned;
    QMetaObject::Connection m_selectionChanged;
    bool m_hadSelection = false, m_restoreEmpty = false;
    QString m_format;
    QByteArray m_previous;
    std::unique_ptr<Transfer> m_transfer;
};
} // namespace hyprcapture::plasma
