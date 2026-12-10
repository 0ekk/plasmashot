#pragma once

#include "ui/annotation_editor.hpp"
#include "ui/hdr_backdrop.hpp"
#include <QCoreApplication>
#include <QGuiApplication>
#include <QPointer>
#include <QThreadPool>
#include <QWindow>
#include <utility>

namespace hyprcapture::plasma {

// One synchronized, color-managed subsurface below the Qt controls. The parent
// keeps painting its SDR image until the child has a buffer and a color description.
class EditorHdrPreview final : public QObject {
public:
    explicit EditorHdrPreview(QWidget &parent) : window(parent) {}

    void clear() {
        ++generation;
        render = {};
        surface.reset();
        imageKey = 0;
    }

    bool present(const QImage &image, float reference, const QRect &destination, const QRect &clip,
                 AnnotationEditor *editor = nullptr, quint64 revision = 0, const std::function<QImage()> &adjusted = {}) {
        auto *handle = window.windowHandle();
        if (image.isNull() || !handle || !handle->isExposed() || !destination.intersects(clip) ||
            !QGuiApplication::platformName().startsWith(QStringLiteral("wayland"))) {
            if (imageKey) clear();
            return false;
        }
        target = destination;
        viewport = clip;
        const bool ink = editor && editor->needsHdrAnnotationComposition();
        if (!ink) revision = 0;
        if (image.cacheKey() != imageKey || reference != white || ink != composite || revision != inkRevision) {
            if (image.cacheKey() != imageKey || reference != white || ink != composite) surface.reset();
            imageKey = image.cacheKey();
            white = reference;
            composite = ink;
            inkRevision = revision;
            ++generation;
            if (editor) render = editor->pqPreviewFrameRendererOn(image, reference, !ink, reference);
            else render = [image, reference, adjusted] {
                HdrAnnotationPreview frame;
                frame.pixels = ui::hdrToPq10(adjusted ? adjusted() : image, &frame.peakNits, reference);
                return frame;
            };
            dispatch();
        }
        if (!surface) return false;
        surface->setClipRect(viewport);
        surface->setGeometry(target);
        surface->setVisible(true);
        return surface->ready();
    }

private:
    void dispatch() {
        if (busy || !render) return;
        busy = true;
        // Ink snapshots contain owned images and annotations. A later crop, undo,
        // hide or reselect supersedes pending work before it can attach a buffer.
        QThreadPool::globalInstance()->start([self = QPointer(this), job = std::exchange(render, {}), id = generation] {
            auto result = job();
            QMetaObject::invokeMethod(QCoreApplication::instance(), [self, id, result = std::move(result)] {
                if (!self) return;
                self->busy = false;
                const auto *handle = self->window.windowHandle();
                if (id == self->generation && (!self->window.isVisible() || !handle || !handle->isExposed())) {
                    // A layer resize can temporarily unexpose a visible widget. The next expose must retry this frame.
                    self->clear();
                } else if (id == self->generation && !result.pixels.isNull()) {
                    if (!self->surface) {
                        self->surface = std::make_unique<ui::HdrBackdrop>(self->window.windowHandle(), false, true);
                        self->surface->setReadyCallback([self](bool) { if (self) self->window.update(); });
                    }
                    self->surface->setClipRect(self->viewport);
                    // A coalesced worker result can include changes from several snapshots.
                    if (!self->surface->setPqImage(result.pixels, self->target, result.peakNits, self->white)) self->surface.reset();
                    self->window.update();
                }
                self->dispatch();
            }, Qt::QueuedConnection);
        });
    }
    QWidget &window;
    std::unique_ptr<ui::HdrBackdrop> surface;
    std::function<HdrAnnotationPreview()> render;
    QRect target, viewport;
    qint64 imageKey = 0;
    quint64 generation = 0, inkRevision = 0;
    float white = 0;
    bool composite = false, busy = false;
};

} // namespace hyprcapture::plasma
