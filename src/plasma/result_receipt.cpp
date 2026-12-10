#include "effect_text.hpp"
#include "result_receipt.hpp"
#include "save_stage.hpp"
#include "image_format.hpp"

#if __has_include(<wayland/abstract_data_source.h>)
#include <wayland/abstract_data_source.h>
#else
#include "kwin-6.8.3/abstract_data_source.h"
#endif
#include <wayland/seat.h>
#include <wayland_server.h>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QMimeData>
#include <QSocketNotifier>
#include <QTimer>
#include <QUuid>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace hyprcapture::plasma {
namespace {
KWin::SeatInterface *seat() {
    auto *server = KWin::waylandServer();
    return server && QGuiApplication::platformName() == QStringLiteral("wayland-org.kde.kwin.qpa") ? server->seat() : nullptr;
}

// Retain the richest supported representation. Unknown formats may carry a
// password-manager or clipboard-history exclusion hint: never read that offer.
QString snapshotFormat(const QStringList &formats) {
    if (formats.size() > 32) return {};
    const QStringList ordered{"image/heic", "image/png", "text/uri-list", "text/plain;charset=utf-8", "text/plain"};
    QString best;
    int priority = ordered.size();
    for (const auto &format : formats) {
        if (format.size() > 64) return {};
        const auto index = ordered.indexOf(format.toLower());
        if (index >= 0 && index < priority) { priority = index; best = format; }
        if (index < 0 && format != "UTF8_STRING" && format != "STRING" && format != "TEXT" && format != "text/html") return {};
    }
    return best;
}

bool usable(const QString &format, const QByteArray &bytes, qsizetype limit) {
    if (bytes.isEmpty() || bytes.size() > limit) return false;
    if (format.compare("image/heic", Qt::CaseInsensitive) == 0) return heicHeader(bytes);
    if (format.compare("image/png", Qt::CaseInsensitive) == 0) return bytes.startsWith("\x89PNG\r\n\x1a\n");
    return bytes.isValidUtf8();
}

}

struct ResultReceipt::Transfer {
    KWin::FileDescriptor reader;
    std::unique_ptr<QSocketNotifier> notifier;
    QTimer timer;
    QByteArray bytes;
    qsizetype limit;
    std::function<void()> ready;
};

ResultReceipt::ResultReceipt() = default;
ResultReceipt::~ResultReceipt() = default;

QString ResultReceipt::dragPath(const QByteArray &suffix, const QByteArray &setMember) const {
    if (path.isEmpty()) return {};
    if (!m_members.isEmpty()) return m_members.contains(setMember) ? QDir(path).filePath(QFile::decodeName(setMember)) : QString{};
    if (path.endsWith(QString::fromLatin1(suffix), Qt::CaseInsensitive) && sameFile(m_directory.get(), m_name, m_original.get())) return path;
    if (suffix == ".png" && m_companion && sameFile(m_directory.get(), m_companionName, m_companion.get()))
        return QFileInfo(path).dir().filePath(QFile::decodeName(m_companionName));
    return {};
}

bool ResultReceipt::canDelete() const {
    return protectsStageName(m_directory.get()) && (sameFile(m_directory.get(), m_name, m_original.get()) ||
           sameFile(m_directory.get(), m_companionName, m_companion.get()));
}
bool ResultReceipt::ownsSelection() const { return m_owned && seat() && m_owned == seat()->selection(); }
bool ResultReceipt::canRestore() const { return ownsSelection() && (m_restoreEmpty || !m_previous.isEmpty()); }
bool ResultReceipt::selectionUnchanged() const {
    return seat() && (!m_hadSelection || m_expected) && m_expected == seat()->selection();
}

void ResultReceipt::prepareCopy(std::function<void()> ready, bool retainPrevious) {
    auto *source = seat() ? seat()->selection() : nullptr;
    disconnect(m_selectionChanged);
    m_owned.clear();
    m_expected = source;
    m_hadSelection = source != nullptr;
    m_restoreEmpty = retainPrevious && !source;
    m_previous.clear();
    m_format = retainPrevious && source ? snapshotFormat(source->mimeTypes()) : QString{};
    if (m_format.isEmpty()) { ready(); return; }
    const qsizetype limit = m_format.startsWith("image/", Qt::CaseInsensitive) ? 8 * 1024 * 1024 : 1024 * 1024;
    auto *clipboard = QGuiApplication::clipboard();
    if (clipboard->ownsClipboard()) {
        const auto *mime = clipboard->mimeData();
        if (mime && typeid(*mime) == typeid(QMimeData)) {
            const auto bytes = mime->data(m_format);
            if (usable(m_format, bytes, limit)) m_previous = bytes;
        }
        ready();
        return;
    }
    // QPA's external QMimeData::data() blocks the compositor in poll(). Use
    // the Wayland offer directly and return to the compositor between reads.
    int pipe[2];
    if (!source->client() || pipe2(pipe, O_CLOEXEC)) { ready(); return; }
    KWin::FileDescriptor reader(pipe[0]), writer(pipe[1]);
    if (fcntl(reader.get(), F_SETFL, O_NONBLOCK)) { ready(); return; }
    m_transfer = std::make_unique<Transfer>();
    m_transfer->reader = std::move(reader);
    m_transfer->ready = std::move(ready);
    m_transfer->limit = limit;
    m_transfer->notifier = std::make_unique<QSocketNotifier>(pipe[0], QSocketNotifier::Read);
    connect(m_transfer->notifier.get(), &QSocketNotifier::activated, this, [this] {
        char chunk[16384];
        for (int i = 0; i < 8; ++i) {
            const auto n = read(m_transfer->reader.get(), chunk, sizeof(chunk));
            if (n < 0 && (errno == EINTR || errno == EAGAIN)) return;
            if (n <= 0 || m_transfer->bytes.size() + n > m_transfer->limit) { finishTransfer(n == 0); return; }
            m_transfer->bytes.append(chunk, n);
        }
    });
    connect(&m_transfer->timer, &QTimer::timeout, this, [this] { finishTransfer(false); });
    m_transfer->timer.start(500);
    source->requestData(m_format, std::move(writer));
}

void ResultReceipt::finishTransfer(bool complete) {
    if (complete && usable(m_format, m_transfer->bytes, m_transfer->limit)) m_previous = std::move(m_transfer->bytes);
    auto ready = std::move(m_transfer->ready);
    m_transfer.reset();
    ready();
}

QString ResultReceipt::setClipboard(std::unique_ptr<QMimeData> data, ResultReceipt *owner) {
    if (!seat()) return effectText("KWin clipboard integration is unavailable");
    if (owner && !owner->selectionUnchanged()) return effectText("The clipboard changed. Try copying again.");
    auto *clipboard = QGuiApplication::clipboard();
    const auto displacedName = QStringLiteral("hyprcaptureDisplacedClipboardPng");
    auto *displaced = clipboard->findChild<QMimeData *>(displacedName, Qt::FindDirectChildrenOnly);
    auto *mime = data.release();
    clipboard->setMimeData(mime);
    // QPA's internal source stores a raw MIME pointer. Keep a synchronously
    // displaced object until the next copy, and parent accepted data to its seat source.
    delete displaced;
    if (!clipboard->ownsClipboard() || clipboard->mimeData() != mime) {
        mime->setObjectName(displacedName);
        mime->setParent(clipboard);
        return effectText("KWin did not retain the clipboard selection");
    }
    mime->setParent(seat()->selection());
    if (owner) {
        owner->m_owned = seat()->selection();
        owner->m_selectionChanged = connect(seat(), &KWin::SeatInterface::selectionChanged, owner, [owner](auto *source) {
            if (owner->m_owned && source == owner->m_owned) return;
            owner->m_owned.clear();
            owner->m_previous.clear();
            owner->m_restoreEmpty = false;
            disconnect(owner->m_selectionChanged);
        });
    }
    return {};
}

QString ResultReceipt::undo() {
    bool changed = false;
    const auto remove = [&](const QByteArray &name, KWin::FileDescriptor &original) -> QString {
        if (!sameFile(m_directory.get(), name, original.get())) return {};
        const auto error = removePublishedFile(m_directory.get(), name, original.get());
        if (error.isEmpty()) { original.reset(); changed = true; }
        return error;
    };
    if (canDelete()) {
        if (auto error = remove(m_name, m_original); !error.isEmpty()) return error;
        if (auto error = remove(m_companionName, m_companion); !error.isEmpty()) return error;
    }
    if (canRestore()) {
        if (m_restoreEmpty) QGuiApplication::clipboard()->clear();
        else {
            auto previous = std::make_unique<QMimeData>();
            previous->setData(m_format, m_previous);
            if (m_format.startsWith("text/plain", Qt::CaseInsensitive)) previous->setData("text/plain", m_previous);
            if (const auto error = setClipboard(std::move(previous)); !error.isEmpty()) return error;
        }
        m_previous.clear();
        m_owned.clear();
        changed = true;
    }
    return changed ? QString{} : effectText("The original file or clipboard selection is no longer available.");
}
} // namespace hyprcapture::plasma
