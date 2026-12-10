#include "editor_scroll.hpp"
#include "ui/hdr_image.hpp"
#include "ui/scroll_stitcher.hpp"
#include "ui/session_lock_guard.hpp"
#include <QColorSpace>
#include <utility>

namespace hyprcapture::plasma {
using ui::ScrollStitcher;
struct EditorScroll::Work {
    EditorFrame initial;
    ScrollStitcher stitcher;
};

EditorScroll::EditorScroll(EditorSession &editor, ui::SessionLockGuard &guard, Sender send)
    : m_editor(editor), m_guard(guard), m_send(std::move(send)) {
    m_workers.setMaxThreadCount(1);
    m_next.setSingleShot(true);
    connect(&m_next, &QTimer::timeout, this, &EditorScroll::request);
}
EditorScroll::~EditorScroll() {
    m_next.stop();
    m_workers.waitForDone();
}

bool EditorScroll::active() const { return m_phase != Phase::Idle; }

void EditorScroll::start(const EditorFrame &initial, int windowId) {
    if (active() || m_guard.cancelled()) return;
    m_work = std::make_shared<Work>();
    m_work->initial = initial;
    m_stop = Stop::None;
    m_error.clear();
    m_phase = Phase::Starting;
    const auto r = initial.logicalGeometry;
    QJsonObject command{{"kind", "scroll-start"}, {"output", initial.name}, {"x", r.x()}, {"y", r.y()},
                        {"w", r.width()}, {"h", r.height()}, {"linear", !initial.hdr.isNull()}};
    if (windowId) command.insert("window", windowId);
    m_send(command);
}

void EditorScroll::request() {
    if (m_guard.cancelled() || m_phase != Phase::Ready) return;
    m_phase = Phase::Waiting;
    if (m_stop == Stop::Finish) m_stop = Stop::FinalPullSent;
    m_send({{"kind", "scroll-pull"}});
}

void EditorScroll::stop(bool keep) {
    if (!active() || m_stop != Stop::None) return;
    m_stop = keep ? Stop::Finish : Stop::Cancel;
    m_next.stop();
    if (keep && m_phase == Phase::Ready) request();
    else if (!keep && (m_phase == Phase::Ready || m_phase == Phase::Matching)) end();
}

void EditorScroll::end() {
    m_next.stop();
    m_phase = Phase::Ending;
    m_send({{"kind", "scroll-stop"}});
}

void EditorScroll::discard() {
    m_next.stop();
    m_workers.clear();
    m_work.reset();
    m_phase = Phase::Idle;
}

void EditorScroll::complete(const QString &error) {
    discard();
    if (!m_guard.cancelled()) m_editor.completeScroll({}, {}, {}, error);
}

bool EditorScroll::receive(const ipc::Packet &packet) {
    const auto kind = packet.message.value("kind").toString();
    if (!packet.fd.isValid() && kind == "scroll-error" && packet.message.value("error").isString()) {
        complete(packet.message.value("error").toString());
        return true;
    }
    if (!packet.fd.isValid() && kind == "scroll-started" && m_phase == Phase::Starting) {
        m_phase = Phase::Ready;
        if (m_stop == Stop::Cancel) end(); else request();
        return true;
    }
    if (kind == "frame" && m_phase == Phase::Waiting) {
        EditorFrame frame;
        qsizetype budget = ipc::maxBytes;
        if (!ipc::decodeFrame(packet, frame, budget)) return false;
        const auto &initial = m_work->initial;
        const bool linear = !initial.hdr.isNull();
        if (frame.name != initial.name || frame.logicalGeometry != initial.logicalGeometry ||
            frame.hdr.isNull() != initial.hdr.isNull() || (linear ? frame.hdr : frame.sdr).size() != initial.sdr.size() ||
            (linear && frame.referenceWhiteNits != initial.referenceWhiteNits)) {
            m_error = tr("The scrolling source changed. Your original selection is restored.");
            m_stop = Stop::Cancel;
            end();
        } else if (m_stop == Stop::Cancel) end();
        else match(std::move(frame));
        return true;
    }
    if (!packet.fd.isValid() && kind == "scroll-stopped" && m_phase == Phase::Ending) {
        if (m_stop == Stop::Cancel) { complete(m_error); return true; }
        m_phase = Phase::Rendering;
        m_workers.start([this, work = m_work] {
            auto image = work->stitcher.image();
            image.setColorSpace(work->initial.sdr.colorSpace());
            const auto hdr = work->stitcher.hdrImage();
            const auto layout = work->stitcher.layout();
            QMetaObject::invokeMethod(this, [this, work, image, hdr, layout] {
                if (work != m_work || m_guard.cancelled()) return;
                if (image.isNull() || (!work->initial.hdr.isNull() && hdr.isNull())) {
                    complete(tr("Could not allocate the stitched screenshot. Your original selection is restored."));
                    return;
                }
                m_work.reset();
                m_phase = Phase::Idle;
                m_editor.completeScroll(image, hdr, layout, {});
            }, Qt::QueuedConnection);
        });
        return true;
    }
    return false;
}

void EditorScroll::match(EditorFrame frame) {
    m_phase = Phase::Matching;
    m_workers.start([this, work = m_work, frame = std::move(frame)]() mutable {
        auto &stitcher = work->stitcher;
        const auto append = [&](const EditorFrame &f) {
            const auto sdr = f.sdr.isNull() ? ui::hdrToSdr(f.hdr, f.referenceWhiteNits) : f.sdr;
            const auto hdr = f.hdr.convertToFormat(QImage::Format_RGBA16FPx4_Premultiplied);
            return stitcher.append(sdr, {}, hdr);
        };
        const bool first = stitcher.empty();
        auto result = first ? append(work->initial) : ScrollStitcher::Result{};
        if (!first || result.status == ScrollStitcher::Status::Started) result = append(frame);
        const auto size = stitcher.size();
        const auto preview = (first || result.status == ScrollStitcher::Status::Appended) ? stitcher.preview({54, 28}) : QImage{};
        QMetaObject::invokeMethod(this, [this, work, status = result.status, size, preview] {
            if (work != m_work || m_phase != Phase::Matching || m_guard.cancelled()) return;
            using Status = ScrollStitcher::Status;
            m_phase = Phase::Ready;
            if (size.isEmpty() || status == Status::SizeChanged || status == Status::InvalidFrame) {
                m_stop = Stop::Cancel;
                m_error = tr("The scrolling frame could not be matched. Your original selection is restored.");
                end();
                return;
            }
            // A frame already in flight when Finish was clicked may predate the last wheel input.
            if (m_stop == Stop::Finish) { request(); return; }
            if (m_stop == Stop::FinalPullSent) { end(); return; }
            QString message = tr("%1 × %2 · Scroll either way").arg(size.width()).arg(size.height());
            if (status == Status::NoOverlap || status == Status::Ambiguous)
                message = tr("No reliable overlap. Scroll back toward the last match.");
            if (status == Status::LimitReached) message = tr("Capture limit reached. Finish or cancel.");
            m_editor.scrollProgress(message, true, preview);
            if (status != Status::LimitReached) m_next.start(45);
        }, Qt::QueuedConnection);
    });
}
} // namespace hyprcapture::plasma
