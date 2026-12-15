#include "editor.hpp"
#include "editor_hdr_preview.hpp"
#include "shortcut_settings.hpp"
#include "record_controls.hpp"
#include "media_encoder.hpp"
#include "shared/ocr_engine.hpp"
#include "ui/annotation_editor.hpp"
#include "ui/hdr_image.hpp"
#include "ui/overlay_paint.hpp"
#include "ui/overlay_screen.hpp"
#include "ui/remembered_settings.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QColorSpace>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPlatformSurfaceEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QStyle>
#include <QStyleHints>
#include <QToolButton>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

namespace plasmashot::plasma {
namespace {
class NewFolderDialog final : public QFileDialog {
public:
    using QFileDialog::QFileDialog;
    void accept() override {
        // The Save action normally navigates into an existing folder. Submit its name for the collision message instead.
        if (QFileInfo(selectedFiles().value(0)).isDir()) QDialog::accept();
        else QFileDialog::accept();
    }
};

QString prepareFrame(EditorFrame &frame) {
    if (!frame.logicalGeometry.isValid() ||
        (!frame.hdr.isNull() && (!ui::isHdrImage(frame.hdr) || !frame.hdrOutput)) ||
        (!frame.sdr.isNull() && (ui::isHdrImage(frame.sdr) || (!frame.hdr.isNull() && frame.sdr.size() != frame.hdr.size()))) ||
        !std::isfinite(frame.referenceWhiteNits) || frame.referenceWhiteNits <= 0)
        return EditorSession::tr("The captured image format is invalid.");
    if (frame.sdr.isNull()) frame.sdr = ui::hdrToSdr(frame.hdr, frame.referenceWhiteNits);
    if (frame.sdr.isNull()) return EditorSession::tr("The capture has no image.");
    frame.sdr.setDevicePixelRatio(1.0);
    if (!frame.hdr.isNull()) frame.hdr.setDevicePixelRatio(1.0);
    return {};
}

QString missingHdrReason(const EditorFrame &frame) {
    if (!frame.hdrOutput || !frame.hdr.isNull()) return {};
    return frame.hdrError.isEmpty() ? frame.name : EditorSession::tr("%1: %2").arg(frame.name, frame.hdrError);
}

QString composeDesktop(const QList<EditorFrame> &frames, float annotationWhite, EditorFrame &desktop) {
    QRectF bounds;
    double scale = 0;
    QStringList missing;
    for (const auto &frame : frames) {
        const QRectF rect(frame.logicalGeometry);
        bounds = bounds.united(rect);
        scale = std::max({scale, frame.sdr.width() / rect.width(), frame.sdr.height() / rect.height()});
        desktop.hdrOutput |= frame.hdrOutput;
        if (const auto reason = missingHdrReason(frame); !reason.isEmpty()) missing.append(reason);
    }
    // Bound the whole desktop, including empty space, before rounding to int or allocating either plane.
    const QSizeF scaled = bounds.size() * scale;
    const auto tooLarge = EditorSession::tr("The combined desktop exceeds the capture size limit. Choose a single display.");
    if (bounds.width() > INT_MAX || bounds.height() > INT_MAX || scaled.width() > 32768 || scaled.height() > 32768) return tooLarge;
    const auto size = scaled.toSize();
    if (size.isEmpty() || qint64(size.width()) * size.height() > 32 * 1024 * 1024) return tooLarge;
    const auto allocate = [&](QImage::Format format, QColorSpace color) {
        QImage image(size, format);
        image.setColorSpace(color);
        image.fill(Qt::transparent);
        return image;
    };
    desktop.logicalGeometry = QRect(bounds.topLeft().toPoint(), bounds.size().toSize());
    desktop.referenceWhiteNits = annotationWhite;
    desktop.hdrError = missing.join(QLatin1Char('\n'));
    desktop.sdr = allocate(QImage::Format_ARGB32_Premultiplied, QColorSpace::SRgb);
    const bool linear = desktop.hdrOutput && missing.isEmpty();
    if (linear) desktop.hdr = allocate(QImage::Format_RGBA16FPx4_Premultiplied, QColorSpace::SRgbLinear);
    if (desktop.sdr.isNull() || (linear && desktop.hdr.isNull())) return EditorSession::tr("Could not allocate the combined desktop.");
    QPainter sdr(&desktop.sdr);
    QPainter hdr;
    if (linear) hdr.begin(&desktop.hdr);
    for (const auto &frame : frames) {
        const QRectF part = QRectF(frame.logicalGeometry).translated(-bounds.topLeft());
        // Round shared edges once in desktop coordinates; adjacent fractional outputs meet exactly.
        const QPoint start = (part.topLeft() * scale).toPoint();
        const QPoint end = (part.bottomRight() * scale).toPoint();
        const QRect target(start, QSize(end.x() - start.x(), end.y() - start.y()));
        sdr.drawImage(target, frame.sdr, frame.sdr.rect());
        if (linear) {
            const auto image = frame.hdr.isNull() ? ui::sdrToHdr(frame.sdr, frame.referenceWhiteNits) : frame.hdr;
            if (image.isNull()) return EditorSession::tr("Could not prepare %1 for the HDR desktop.").arg(frame.name);
            hdr.drawImage(target, image, image.rect());
        }
    }
    return {};
}

QString renderBackground(WindowBackground background) {
    if (background == WindowBackground::FollowSystem) {
        const auto scheme = QGuiApplication::styleHints()->colorScheme();
        const bool dark = scheme == Qt::ColorScheme::Dark ||
            (scheme == Qt::ColorScheme::Unknown && qGray(QApplication::palette().color(QPalette::Window).rgb()) < 128);
        background = dark ? WindowBackground::Black : WindowBackground::White;
    }
    return QString::fromStdString(toString(background));
}
}

struct EditorSession::Impl {
    struct Window final : QWidget {
        Window(Impl &session, const EditorFrame &data, QScreen *screen) : session(session), frame(data) {
            setObjectName(QStringLiteral("plasmaScreen-") + frame.name);
            setWindowFlags(Qt::FramelessWindowHint | Qt::Tool);
            // The picker and preview share a Wayland surface. Request alpha before bindCaptureScreen creates it.
            setAttribute(Qt::WA_TranslucentBackground);
            setFocusPolicy(Qt::StrongFocus);
            setMouseTracking(session.selectionGuides || session.targets.has_value());
            setCursor(Qt::CrossCursor);
            setGeometry(screen->geometry());
            ui::bindCaptureScreen(*this, screen);
            if (windowHandle()) windowHandle()->installEventFilter(this);
            pickerBar = new QWidget(this);
            auto *controls = new QHBoxLayout;
            controls->setContentsMargins(0, 0, 0, 0);
            if (session.pickerMode) {
                auto *box = new QVBoxLayout(pickerBar);
                box->setContentsMargins(0, 0, 0, 0);
                auto *notice = new QLabel(session.configuredAction ? tr("Select to apply the configured output actions") :
                                          session.shotEditor ? tr("Select to edit before sending PNG to the requesting script") :
                                                              tr("Select to send PNG to the requesting script"), pickerBar);
                notice->setObjectName(session.configuredAction ? QStringLiteral("plasmaActionNotice") : QStringLiteral("plasmaShotNotice"));
                notice->setWordWrap(true);
                notice->setAutoFillBackground(true);
                notice->setMargin(4);
                pickerBar->setFixedWidth(qMin(400, screen->size().width()));
                box->addWidget(notice);
                box->addLayout(controls);
            } else pickerBar->setLayout(controls);
            hint = new QLabel(pickerBar);
            hint->setTextFormat(Qt::PlainText);
            hint->setAutoFillBackground(true);
            hint->setMargin(3);
            controls->addWidget(hint, 1);
            const bool optionsAvailable = !session.pickerMode && (session.targets || session.frames.size() > 1);
            if (optionsAvailable) {
                hint->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                if (session.targets && !session.fusion) {
                    windowMode = new QToolButton(pickerBar);
                    windowMode->setText(tr("Window (W)"));
                    windowMode->setObjectName(QStringLiteral("plasmaWindowMode"));
                    windowMode->setCheckable(true);
                    controls->addWidget(windowMode);
                    connect(windowMode, &QToolButton::clicked, this, [this](bool active) {
                        for (const auto &w : this->session.windows) {
                            w->windowMode->setChecked(active);
                            w->pointAt(std::nullopt);
                        }
                    });
                }
                auto *options = new QToolButton(pickerBar);
                options->setText(tr("Options"));
                options->setObjectName(QStringLiteral("plasmaWindowOptions"));
                controls->addWidget(options);
                connect(options, &QToolButton::clicked, this, &Window::toggleOptions);
            }
            updateHint();
            auto *wholeDisplay = new QPushButton(tr("Display (F)"), pickerBar);
            wholeDisplay->setObjectName(QStringLiteral("plasmaCaptureDisplay"));
            wholeDisplay->setCursor(Qt::ArrowCursor);
            controls->addWidget(wholeDisplay);
            wholeDisplay->setVisible(!session.pickerMode || (session.scriptShot() && session.pickerMode == CaptureMode::Fullscreen));
            pickerBar->adjustSize();
            if (optionsAvailable) pickerBar->setFixedWidth(qMin(250, screen->size().width()));
            if (!session.configuredAction) connect(wholeDisplay, &QPushButton::clicked, this, [this] { captureDisplay(this->session.defaults.fullscreenScope); });
            connect(screen, &QScreen::geometryChanged, this, [this] { this->session.owner.cancel(); });
        }
        bool picksWindows() const {
            if (session.pickerMode) return session.pickerMode == CaptureMode::Window && session.targets.has_value();
            return session.targets && (session.fusion || windowMode->isChecked());
        }
        void updateHint() {
            QString text;
            if (hovered >= 0) text = session.targets->at(hovered).title;
            if (text.isEmpty()) {
                if (session.pickerMode == CaptureMode::Fullscreen) text = session.configuredAction ? tr("Click this display or press F") : frame.name;
                else if (picksWindows()) text = !session.pickerMode && session.fusion ? tr("Click or drag") : tr("Click a window");
                else if (frame.hdrOutput) text = nativeReady ? tr("HDR preview · Drag to select") : tr("SDR preview · Drag to select");
                else text = tr("Drag to select");
            }
            hint->setText(hovered >= 0 ? hint->fontMetrics().elidedText(text, Qt::ElideRight, qMax(1, hint->width() - 6)) : text);
            hint->setAccessibleName(text);
        }
        void toggleOptions() {
            if (session.selected || session.closed) return;
            if (pickerPopup) { closePickerPopup(); return; }
            for (auto &w : session.windows) w->closePickerPopup();
            pickerPopup = new QWidget(this);
            pickerPopup->setAttribute(Qt::WA_NoMousePropagation);
            pickerPopup->setAutoFillBackground(true);
            pickerPopup->setCursor(Qt::ArrowCursor);
            auto *box = new QVBoxLayout(pickerPopup);
            if (session.frames.size() > 1) {
                const auto scope = [this](FullscreenScope value) {
                    captureDisplay(value);
                    if (session.selected != this) return;  // Not captured, for example above the size limit.
                    session.remembered.fullscreenScope = value;
                    session.remember();
                };
                auto *current = new QPushButton(tr("This display"), pickerPopup);
                current->setObjectName(QStringLiteral("plasmaThisDisplay"));
                current->setAccessibleName(current->text());
                current->setToolTip(tr("Edit this display at its native resolution"));
                box->addWidget(current);
                connect(current, &QPushButton::clicked, this, [scope] { scope(FullscreenScope::Current); });
                auto *all = new QPushButton(tr("All displays"), pickerPopup);
                all->setObjectName(QStringLiteral("plasmaAllDisplays"));
                all->setAccessibleName(all->text());
                all->setToolTip(tr("Edit one image of the entire desktop"));
                box->addWidget(all);
                connect(all, &QPushButton::clicked, this, [scope] { scope(FullscreenScope::All); });
                auto *each = new QPushButton(tr("Each display"), pickerPopup);
                each->setObjectName(QStringLiteral("plasmaEachDisplay"));
                each->setAccessibleName(each->text());
                each->setEnabled(session.displaySetSupported);
                each->setToolTip(session.displaySetSupported ? tr("Edit this display and save one image per display") :
                                                               tr("Reload the updated PlasmaShot effect to save one image per display."));
                box->addWidget(each);
                connect(each, &QPushButton::clicked, this, [scope] { scope(FullscreenScope::PerMonitor); });
            }
            if (!session.targets) { showPickerPopup(); return; }
            auto *help = new QLabel(session.fusion ? tr("Click a window or the desktop. Drag to select a region.") :
                                                    tr("Use Window (W) to switch between windows and regions."), pickerPopup);
            if (session.wheelScroll) help->setText(help->text() + tr(" Scroll to choose another window."));
            help->setText(help->text() + tr(" Press Enter to capture the highlighted window."));
            help->setWordWrap(true);
            box->addWidget(help);
            auto *background = new QComboBox(pickerPopup);
            background->setObjectName(QStringLiteral("plasmaWindowBackground"));
            background->setAccessibleName(tr("Window background"));
            for (const auto &[label, value] : {std::pair{tr("System background"), WindowBackground::FollowSystem},
                                               {tr("White background"), WindowBackground::White}, {tr("Black background"), WindowBackground::Black},
                                               {tr("Real background"), WindowBackground::Real}, {tr("Transparent background"), WindowBackground::Transparent}})
                background->addItem(label, int(value));
            background->setCurrentIndex(background->findData(int(session.defaults.windowBackground)));
            box->addWidget(background);
            connect(background, &QComboBox::currentIndexChanged, this, [this, background] {
                session.defaults.windowBackground = session.remembered.windowBackground =
                    static_cast<WindowBackground>(background->currentData().toInt());
                session.remember();
            });
            const auto check = [&](const QString &label, bool &option) {
                auto *button = new QCheckBox(label, pickerPopup);
                button->setChecked(option);
                connect(button, &QCheckBox::toggled, this, [&option](bool checked) { option = checked; });
                box->addWidget(button);
            };
            check(tr("Keep border"), session.border);
            check(tr("Keep shadow"), session.shadow);
            check(tr("Fullscreen as display"), session.fullscreenAsMonitor);
            showPickerPopup();
        }
        void closePickerPopup() {
            if (!pickerPopup) return;
            pickerPopup->hide();
            pickerPopup->deleteLater();
            pickerPopup = nullptr;
        }
        void showPickerPopup() {
            const int top = pickerBar->geometry().bottom() + 1;
            const int popupWidth = qMin(280, width());
            pickerPopup->setFixedWidth(popupWidth);
            pickerPopup->adjustSize();
            if (pickerPopup->height() > height() - top) {
                auto *scroll = new QScrollArea(this);
                scroll->setFrameShape(QFrame::NoFrame);
                scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
                scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
                scroll->resize(popupWidth, qMax(1, height() - top));
                pickerPopup->setFixedWidth(popupWidth - style()->pixelMetric(QStyle::PM_ScrollBarExtent));
                pickerPopup->adjustSize();
                scroll->setWidget(pickerPopup);
                pickerPopup = scroll;
            }
            pickerPopup->move((width() - popupWidth) / 2, top);
            pickerPopup->show();
            pickerPopup->raise();
        }
        void pickerError(const QString &message) {
            closePickerPopup();
            auto *label = new QLabel(message, this);
            label->setTextFormat(Qt::PlainText);
            label->setAutoFillBackground(true);
            label->setWordWrap(true);
            label->setMargin(5);
            label->setAttribute(Qt::WA_TransparentForMouseEvents);
            pickerPopup = label;
            pickerBar->show();
            showPickerPopup();
            setFocus();
        }
        QList<int> candidates(QPoint point, bool underCursor) const {
            QList<int> indices;
            const QPoint global = frame.logicalGeometry.topLeft() + point;
            for (int i = 0; i < session.targets->size(); ++i) {
                const auto &geometry = session.targets->at(i).geometry;
                if (geometry.intersects(frame.logicalGeometry) && (!underCursor || geometry.contains(global))) indices.append(i);
            }
            return indices;
        }
        void setHover(int index) {
            if (index == hovered) return;
            const auto outline = [&](int i) {
                if (i < 0) return;
                const QRect bounds = session.targets->at(i).geometry.translated(-frame.logicalGeometry.topLeft());
                update(QRegion(bounds).subtracted(bounds.adjusted(2, 2, -2, -2)));
            };
            outline(hovered);
            hovered = index;
            outline(hovered);
            updateHint();
        }
        void pointAt(std::optional<QPoint> point) {
            if (point) session.pointed = this;
            else if (session.pointed == this) session.pointed = nullptr;
            if (point && hoverPoint && (*point == *hoverPoint || (wheelSelected && (*point - *hoverPoint).manhattanLength() < QApplication::startDragDistance()))) return;
            hoverPoint = point;
            wheelSelected = false;
            wheelState = {};
            setHover(point && picksWindows() ? candidates(*point, true).value(0, -1) : -1);
            if (!point) updateHint();
        }
        void wheelEvent(QWheelEvent *event) override {
            if (!picksWindows() || !session.wheelScroll || session.selected || session.closed) return;
            const QPoint pos = event->position().toPoint();
            pointAt(pos);
            const auto order = candidates(pos, session.wheelUnderCursor);
            if (order.size() < 2) return;
            if (event->phase() == Qt::ScrollBegin) wheelState = {};
            const int steps = ui::consumeWindowWheelSteps(event->angleDelta(), event->pixelDelta(), event->inverted(), wheelState);
            if (steps) {
                const int position = qMax(0, int(order.indexOf(hovered)));
                setHover(order.at(ui::stepWindowSelectionPosition(position, steps, int(order.size()))));
                wheelSelected = true;
            }
            event->accept();
        }
        void clearPresentation() {
            preview.clear();
            nativeReady = false;
            if (editor) editor->setExternalImagePresentation(false);
        }
        void syncPresentation() {
            const bool wasReady = nativeReady;
            const bool wantHdr = !session.scriptShot() && frame.hdrOutput && (page ? heicSelected : session.defaults.screenshotFormat != "png");
            if (!wantHdr || panelDialog || scrollPanel || recordControls || session.closed) {
                nativeReady = preview.present({}, 0, {}, {});
            } else if (adjustment && adjustmentCanvas) {
                const auto dest = QRect(adjustmentCanvas->mapTo(this, QPoint{}), adjustmentCanvas->size());
                const auto *parent = adjustmentCanvas->parentWidget();
                const auto clip = QRect(parent->mapTo(this, QPoint{}), parent->size()).intersected(rect());
                nativeReady = preview.present(source().hdr, source().referenceWhiteNits, dest, clip, nullptr, 0, adjustmentRender);
            } else if (page && editor) {
                const auto offset = editor->mapTo(this, QPoint{});
                nativeReady = preview.present(hdrCrop, source().referenceWhiteNits, editor->canvasGeometry().translated(offset),
                                              editor->rect().translated(offset).intersected(rect()), editor, inkRevision);
            } else if (!page) {
                nativeReady = preview.present(frame.hdr, frame.referenceWhiteNits, rect(), rect());
            }
            if (editor) editor->setExternalImagePresentation(nativeReady && !adjustment, nativeReady && editor->needsHdrAnnotationComposition());
            if (wasReady != nativeReady) {
                if (previewLabel && !eachDisplay) previewLabel->setText(nativeReady ? tr("HDR preview") : tr("SDR preview"));
                if (adjustmentCanvas) adjustmentCanvas->update();
                if (!page) updateHint();
            }
        }
        bool eventFilter(QObject *object, QEvent *event) override {
            if (object == windowHandle()) {
                if (event->type() == QEvent::Expose) update();
                if (event->type() == QEvent::PlatformSurface && static_cast<QPlatformSurfaceEvent *>(event)->surfaceEventType() ==
                    QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed) clearPresentation();
            }
            return QWidget::eventFilter(object, event);
        }
        void hideEvent(QHideEvent *event) override {
            clearPresentation();
            QWidget::hideEvent(event);
        }
        void paintEvent(QPaintEvent *event) override {
            syncPresentation();
            if (pendingPanelOffset) {
                panelOffset = placePanel(size(), *pendingPanelOffset);
                pendingPanelOffset.reset();
            }
            QPainter p(this);
            if (page) {
                // Erase old picker pixels and dismissed menus, including their alpha.
                p.setCompositionMode(QPainter::CompositionMode_Source);
                p.fillRect(event->rect(), Qt::transparent);
                return;
            }
            if (nativeReady) {
                p.setCompositionMode(QPainter::CompositionMode_Source);
                p.fillRect(event->rect(), Qt::transparent);
                p.setCompositionMode(QPainter::CompositionMode_SourceOver);
                p.setClipRegion(QRegion(rect()).subtracted(selection));
            } else {
                if (frame.sdr.hasAlphaChannel()) p.fillRect(event->rect(), Qt::black);
                p.drawImage(rect(), frame.sdr);
            }
            p.fillRect(rect(), QColor(0, 0, 0, 95));
            p.setClipping(false);
            if (!selection.isEmpty()) {
                if (!nativeReady) ui::paintClippedImage(p, selection, rect(), frame.sdr);
                p.setPen(QPen(Qt::white, 1));
                p.drawRect(selection.adjusted(0, 0, -1, -1));
            }
            if (hovered >= 0 && selection.isEmpty()) {
                p.setPen(QPen(palette().highlight(), 2));
                const QRect bounds = session.targets->at(hovered).geometry.translated(-frame.logicalGeometry.topLeft());
                p.drawRect(bounds.adjusted(1, 1, -1, -1));
            }
            if (guide) ui::paintSelectionGuides(p, rect(), *guide);
            if (const QRect box = readoutBox(); !box.isNull()) ui::paintPointerReadout(p, box, readoutText());
        }
        // Desktop coordinates of the pixel under the pointer, plus the selection size while dragging.
        QString readoutText() const {
            const QPoint global = frame.logicalGeometry.topLeft() + *guide;
            QString text = QStringLiteral("%1, %2").arg(global.x()).arg(global.y());
            if (dragging && !selection.isEmpty()) text += QStringLiteral("  ·  %1 × %2").arg(selection.width()).arg(selection.height());
            return text;
        }
        QRect readoutBox() const {
            if (!guide || !rect().contains(*guide)) return {};
            return ui::pointerReadoutRect(rect(), *guide, fontMetrics().size(Qt::TextSingleLine, readoutText()));
        }
        void setGuide(std::optional<QPoint> point) {
            if (!session.selectionGuides || page || guide == point) return;
            QRegion dirty = readoutBox();
            if (guide) dirty |= ui::selectionGuideDamage(rect(), *guide);
            guide = point;
            dirty |= readoutBox();
            if (guide) dirty |= ui::selectionGuideDamage(rect(), *guide);
            update(dirty);
        }
        void enterEvent(QEnterEvent *event) override {
            setGuide(event->position().toPoint());
            if (!session.selected) pointAt(event->position().toPoint());
            QWidget::enterEvent(event);
        }
        void leaveEvent(QEvent *event) override {
            setGuide(std::nullopt);
            if (!session.selected) pointAt(std::nullopt);
            QWidget::leaveEvent(event);
        }
        void mousePressEvent(QMouseEvent *event) override {
            if (event->button() != Qt::LeftButton || session.closed || adjustment) return;
            if (page) {
                if (editor->isEnabled() && !panelDialog) panelGrab = event->position();
                return;
            }
            if (session.selected || (session.scriptShot() && session.pickerMode == CaptureMode::Fullscreen)) return;
            anchor = event->position().toPoint();
            pointAt(anchor);
            for (auto &window : session.windows) window->closePickerPopup();
            session.selected = this;
            pickerBar->hide();
            dragging = true;
        }
        void track(QPoint point) {
            // Treat the pointer endpoints as edges. Clamp before constructing the rectangle
            // so drags in either direction can reach the last native row or column.
            point.setX(std::clamp(point.x(), 0, width()));
            point.setY(std::clamp(point.y(), 0, height()));
            selection = QRect(std::min(anchor.x(), point.x()), std::min(anchor.y(), point.y()),
                              std::abs(anchor.x() - point.x()), std::abs(anchor.y() - point.y()));
            update();
        }
        void mouseMoveEvent(QMouseEvent *event) override {
            setGuide(event->position().toPoint());
            if (dragging && session.pickerMode != CaptureMode::Fullscreen && session.pickerMode != CaptureMode::Window && !(windowMode && windowMode->isChecked())) track(event->position().toPoint());
            else if (!session.selected) pointAt(event->position().toPoint());
            if (panelGrab && event->buttons().testFlag(Qt::LeftButton)) {
                // Wayland motion is relative to the moving surface. Keep the original
                // point under the pointer without relying on a global pointer position.
                pendingPanelOffset = panelOffset + (event->position() - *panelGrab).toPoint();
                // Commit one position with the next buffer, using the latest motion
                // received against the previous surface position.
                update(QRect(0, 0, 1, 1));
            }
        }
        void mouseReleaseEvent(QMouseEvent *event) override {
            if (event->button() != Qt::LeftButton) return;
            panelGrab.reset();
            if (!dragging || session.closed) return;
            dragging = false;
            const QPoint pos = event->position().toPoint();
            if (session.pickerMode == CaptureMode::Fullscreen) {
                session.selected = nullptr;
                if ((pos - anchor).manhattanLength() < QApplication::startDragDistance()) captureDisplay(session.defaults.fullscreenScope);
                else pickerBar->show();
                return;
            }
            track(pos);
            if (session.pickerMode == CaptureMode::Window && (pos - anchor).manhattanLength() >= QApplication::startDragDistance()) {
                selection = {};
            } else if (picksWindows() && (session.pickerMode || !session.fusion || selection.width() <= 4 || selection.height() <= 4)) {
                selection = {};
                pointAt(pos);
                if (hovered >= 0) { captureHoveredWindow(); return; }
                if (!session.pickerMode && session.fusion) { editFullscreen(session.defaults.fullscreenScope); return; }
            }
            if (selection.isEmpty()) { session.selected = nullptr; pickerBar->show(); return; }
            edit(CaptureMode::Region);
        }
        void captureHoveredWindow() {
            session.selected = this;
            const auto &target = session.targets->at(hovered);
            if (!session.pickerMode && target.fullscreen && session.fullscreenAsMonitor) {
                selection = rect();
                edit(CaptureMode::Fullscreen, &target);
                return;
            }
            session.awaitingWindow = true;
            for (const auto &w : session.windows) {
                w->closePickerPopup();
                w->pickerBar->setEnabled(false);
            }
            hint->setText(tr("Capturing…"));
            pickerBar->show();
            Q_EMIT session.owner.windowCaptureRequested(target.id, renderBackground(session.defaults.windowBackground), session.border, session.shadow);
        }
        void captureDisplay(FullscreenScope scope) {
            if (session.selected || session.closed || page || (session.pickerMode && session.pickerMode != CaptureMode::Fullscreen)) return;
            session.selected = this;
            editFullscreen(scope);
        }
        // fullscreen_scope chooses the displays behind Full display, F, a desktop click and the fullscreen action.
        // A script shot writes one image, so `per-monitor` uses the chosen display there, as on Hyprland.
        void editFullscreen(FullscreenScope scope) {
            if (session.frames.size() > 1 && scope == FullscreenScope::All) {
                EditorFrame desktop;
                if (const auto error = composeDesktop(session.frames, frame.referenceWhiteNits, desktop); !error.isEmpty()) {
                    session.selected = nullptr;
                    pickerError(error);
                    return;
                }
                editFrame = std::move(desktop);
            }
            eachDisplay = scope == FullscreenScope::PerMonitor && session.frames.size() > 1 && session.displaySetSupported && !session.scriptShot();
            selection = QRect(QPoint{}, source().logicalGeometry.size());
            edit(CaptureMode::Fullscreen);
        }
        void keyPressEvent(QKeyEvent *event) override {
            if (session.pickerMode && !page && event->isAutoRepeat()) return;
            if (recordControls) {
                if (event->key() == Qt::Key_Escape) recordControls->findChild<QPushButton *>("plasmaRecordCancel")->click();
                else QWidget::keyPressEvent(event);
                return;
            }
            if (scrollPanel) {
                if (event->key() == Qt::Key_Escape) stopScroll(false);
                else if (event->key() == Qt::Key_Enter || event->key() == Qt::Key_Return) scrollFinish->click();
                else QWidget::keyPressEvent(event);
                return;
            }
            if (!page && event->key() == Qt::Key_F && event->modifiers() == Qt::NoModifier) captureDisplay(session.defaults.fullscreenScope);
            else if ((event->key() == Qt::Key_Enter || event->key() == Qt::Key_Return) &&
                     (event->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier) {
                if (confirmButton) confirmButton->click();
                else if (finish && page && page->isVisible() && finish->isEnabled()) finish->click();
                else if (!session.selected && !session.closed && session.pointed && session.pointed->hovered >= 0)
                    session.pointed->captureHoveredWindow();
                else QWidget::keyPressEvent(event);
            }
            else if (!page && !session.selected && event->key() == Qt::Key_W && event->modifiers() == Qt::NoModifier && windowMode) windowMode->click();
            else if (event->key() == Qt::Key_Escape && pickerPopup) closePickerPopup();
            else if (event->key() == Qt::Key_Escape) session.owner.cancel();
            else QWidget::keyPressEvent(event);
        }
        void closeEvent(QCloseEvent *event) override {
            event->ignore();
            session.owner.cancel();
        }
        void resizeEvent(QResizeEvent *event) override {
            QWidget::resizeEvent(event);
            if (pickerBar) pickerBar->move(qMax(0, (width() - pickerBar->width()) / 2), 6);
            if (page) page->setGeometry(rect());
            if (panelDialog) panelDialog->setGeometry(rect());
            if (scrollPanel) scrollPanel->setGeometry(rect());
            if (recordControls) recordControls->setGeometry(rect());
            if (adjustment) adjustment->setGeometry(rect());
        }
        void reselect() {
            if (session.pending || session.closed) return;
            clearPresentation();
            if (page) { page->hide(); page->deleteLater(); page = nullptr; }
            previewLabel = nullptr;
            editor = nullptr;
            finish = nullptr;
            selection = {};
            for (const auto &window : session.windows) {
                window->guide.reset();
                window->pointAt(std::nullopt);
            }
            editFrame.reset();
            eachDisplay = false;
            stitched = false;
            windowId = 0;
            hdrCrop = {};
            rawCrop = {};
            session.selected = nullptr;
            pendingPanelOffset.reset();
            panelGrab.reset();
            setGeometry(screen()->geometry());
            ui::bindCaptureScreen(*this, screen());
            pickerBar->show();
            for (const auto &window : session.windows) window->show();
            setCursor(Qt::CrossCursor);
            setFocus();
            update();
        }
        QPoint placePanel(QSize panelSize, QPoint offset) {
            const QRect work = screen()->availableGeometry();
            offset.setX(std::clamp(offset.x(), 0, std::max(0, work.width() - panelSize.width())));
            offset.setY(std::clamp(offset.y(), 0, std::max(0, work.height() - panelSize.height())));
            const QPoint origin = work.topLeft() + offset;
            if (auto *layer = LayerShellQt::Window::get(windowHandle())) {
                const QPoint margin = origin - screen()->geometry().topLeft();
                layer->setMargins(QMargins(margin.x(), margin.y(), 0, 0));
            }
            setGeometry(QRect(origin, panelSize));
            return offset;
        }
        void sizePanel(QSize requested, bool center = false) {
            const QSize work = screen()->availableGeometry().size();
            const QSize panelSize = requested.boundedTo(work * 0.875);
            if (auto *layer = LayerShellQt::Window::get(windowHandle())) {
                layer->setDesiredSize(panelSize);
                using Layer = LayerShellQt::Window;
                layer->setAnchors(Layer::Anchors{Layer::AnchorLeft} | Layer::AnchorTop);
                // Margins are output-relative. The Qt work area is already included in the origin.
                layer->setExclusiveZone(-1);
                layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityOnDemand);
            }
            if (center) panelOffset = QPoint((work.width() - panelSize.width()) / 2, (work.height() - panelSize.height()) / 2);
            placePanel(panelSize, panelOffset);
        }
        void showStatus(const QString &message) {
            if (!page) { reselect(); pickerError(message); return; }
            status->setText(message);
            status->setVisible(!message.isEmpty());
            page->layout()->activate();
        }
        const EditorFrame &source() const { return editFrame ? *editFrame : frame; }
        QSize cropPanelSize() const {
            return (selection.size() + QSize(32, (eachDisplay || source().hdrOutput) ? 112 : 88)).expandedTo(QSize(560, 160));
        }
        QRect nativeCrop(const QRect &region) const {
            return ui::mapLogicalRectToPixels(region, QRect(QPoint{}, source().logicalGeometry.size()), source().sdr.rect());
        }
        static QImage crop(const QImage &plane, QRect pixels) {
            return plane.isNull() || plane.rect() == pixels ? plane : plane.copy(pixels);
        }
        void hideForLiveCapture() {
            session.pending = true;
            clearPresentation();
            page->hide();
            liveReturnSize = size();
            liveReturnOffset = panelOffset;
            pendingPanelOffset.reset();
            panelGrab.reset();
        }
        void placeLiveControls(const QRect &target, QSize requested) {
            const QSize work = screen()->availableGeometry().size();
            const QSize controls = requested.boundedTo(work * .875);
            const auto center = target.center() - frame.logicalGeometry.topLeft();
            panelOffset = {center.x() < frame.logicalGeometry.width() / 2 ? work.width() - controls.width() : 0,
                           center.y() < frame.logicalGeometry.height() / 2 ? work.height() - controls.height() : 0};
            sizePanel(controls);
        }
        void restoreEditorPanel() {
            session.pending = false;
            panelOffset = liveReturnOffset;
            sizePanel(liveReturnSize);
        }
        void openRecording() {
            if (session.closed || session.pending || stitched) return;
            hideForLiveCapture();
            const bool transparent = windowId && session.defaults.windowBackground == WindowBackground::Transparent;
            recordControls = new RecordControls(session.defaults, metadata, transparent, this);
            sizePanel(QSize(420, 300), true);
            recordControls->setGeometry(rect());
            recordControls->show();
            connect(recordControls, &RecordControls::startRequested, this, [this, transparent](EditorRecordRequest request) {
                session.rememberRecording(request.defaults, transparent);
                request.output = source().name;
                request.logicalGeometry = selection.translated(source().logicalGeometry.topLeft());
                request.nativeSize = nativeCrop(selection).size();
                request.windowId = windowId;
                request.linear = !hdrCrop.isNull();
                const auto background = windowId ? session.defaults.windowBackground : WindowBackground::Real;
                const bool solid = background == WindowBackground::FollowSystem || background == WindowBackground::White ||
                                   background == WindowBackground::Black;
                request.defaults.windowBackground = background;
                // Without an alpha-capable format and codec, solid alpha falls back to the opaque solid background.
                request.alpha = (transparent || (solid && request.defaults.recordSolidAlpha)) &&
                    recordKeepsAlpha(QString::fromStdString(request.defaults.recordFormat), recordCodecFamily(request.defaults.recordCodec));
                recordRunning = true;
                placeLiveControls(request.logicalGeometry, {320, 82});
                Q_EMIT session.owner.recordingRequested(request);
            });
            connect(recordControls, &RecordControls::stopRequested, this, [this, transparent](bool save) {
                if (recordRunning) { Q_EMIT session.owner.recordingStopRequested(save); return; }
                session.rememberRecording(recordControls->choices(), transparent);
                finishRecording({});
            });
        }
        void finishRecording(const QString &error) {
            if (!recordControls) return;
            recordControls->hide();
            recordControls->deleteLater();
            recordControls = nullptr;
            recordRunning = false;
            restoreEditorPanel();
            page->show();
            showStatus(error.isEmpty() ? session.ocrError : error);
            editor->setFocus();
            update();
        }
        void beginScroll() {
            if (session.closed || session.pending || scrollPanel || stitched) return;
            const auto &capture = source();
            const QRect pixels = nativeCrop(selection);
            if (pixels.width() < 64 || pixels.height() < 96) {
                showStatus(tr("Scrolling screenshots need a selection at least 64 × 96 pixels."));
                return;
            }
            EditorFrame initial = capture;
            initial.logicalGeometry = selection.translated(capture.logicalGeometry.topLeft());
            initial.sdr = crop(capture.sdr, pixels);
            initial.hdr = hdrCrop;
            if (initial.sdr.isNull()) { showStatus(tr("Could not prepare the scrolling selection.")); return; }

            hideForLiveCapture();
            scrollPanel = new QWidget(this);
            scrollPanel->setObjectName(QStringLiteral("plasmaScrollControls"));
            scrollPanel->setAutoFillBackground(true);
            auto *box = new QVBoxLayout(scrollPanel);
            box->setContentsMargins(5, 3, 5, 3);
            box->setSpacing(2);
            scrollStatus = new QLabel(tr("Starting scrolling screenshot…"), scrollPanel);
            scrollStatus->setTextFormat(Qt::PlainText);
            scrollStatus->setWordWrap(true);
            box->addWidget(scrollStatus);
            auto *actions = new QHBoxLayout;
            scrollPreview = new QLabel(scrollPanel);
            scrollPreview->setAlignment(Qt::AlignCenter);
            scrollPreview->setAccessibleName(tr("Scrolling preview"));
            scrollPreview->setFixedSize(54, 28);
            actions->addWidget(scrollPreview);
            scrollFinish = new QPushButton(tr("Finish"), scrollPanel);
            scrollFinish->setObjectName(QStringLiteral("scrollCaptureFinish"));
            scrollFinish->setEnabled(false);
            actions->addWidget(scrollFinish);
            auto *cancel = new QPushButton(tr("Cancel"), scrollPanel);
            cancel->setObjectName(QStringLiteral("scrollCaptureCancel"));
            actions->addWidget(cancel);
            box->addLayout(actions);
            connect(scrollFinish, &QPushButton::clicked, this, [this] { stopScroll(true); });
            connect(cancel, &QPushButton::clicked, this, [this] { stopScroll(false); });
            placeLiveControls(initial.logicalGeometry, {248, 80});
            scrollPanel->setGeometry(rect());
            scrollPanel->show();
            cancel->setFocus();
            Q_EMIT session.owner.scrollStartRequested(initial, windowId);
        }
        void stopScroll(bool keep) {
            if (!scrollPanel || !scrollPanel->isEnabled()) return;
            scrollPanel->setEnabled(false);
            scrollStatus->setText(keep ? tr("Finishing scrolling screenshot…") : tr("Cancelling…"));
            Q_EMIT session.owner.scrollStopRequested(keep);
        }
        void finishScroll(const QImage &sdr, const QImage &hdr, const ui::ScrollLayout &layout, const QString &error) {
            if (!scrollPanel) return;
            scrollPanel->hide();
            scrollPanel->deleteLater();
            scrollPanel = nullptr;
            restoreEditorPanel();
            if (!sdr.isNull()) {
                stitched = true;
                hdrCrop = hdr;
                editor->setScrollImage(sdr, layout, false);
                editor->fitImage();
                scrollAction->setEnabled(false);
                adjustAction->setEnabled(false);
                if (recordAction) recordAction->setEnabled(false);
            }
            page->show();
            showStatus(error.isEmpty() ? session.ocrError : error);
            editor->setFocus();
            update();
        }
        void adjustCrop() {
            if (stitched || adjustment || session.pending || session.closed) return;
            panelGrab.reset();
            pendingPanelOffset.reset();
            page->hide();
            setGeometry(screen()->geometry());
            ui::bindCaptureScreen(*this, screen());
            clearPresentation();
            const auto pixels = nativeCrop(selection);
            if (!hdrCrop.isNull()) adjustmentRender = editor->cropAdjustmentRenderer(source().hdr, hdrCrop, pixels.topLeft(), source().referenceWhiteNits);
            auto *surface = editor->createCropAdjustment(source().sdr, selection, pixels, this, [this] { return nativeReady; });
            adjustmentCanvas = surface;
            adjustment = surface;
            if (editFrame) {
                // A window or combined desktop can extend beyond the output hosting the editor.
                auto *scroll = new QScrollArea(this);
                scroll->setObjectName(QStringLiteral("plasmaWindowCrop"));
                scroll->setAlignment(Qt::AlignCenter);
                surface->resize(source().logicalGeometry.size());
                scroll->setWidget(surface);
                scroll->viewport()->setAutoFillBackground(false);
                surface->setAutoFillBackground(false);
                connect(scroll->horizontalScrollBar(), &QScrollBar::valueChanged, this, [this] { update(); });
                connect(scroll->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { update(); });
                adjustment = scroll;
            }
            adjustment->setGeometry(rect());
            adjustment->show();
            surface->setFocus();
        }
        void finishAdjustment(const QRect &region) {
            if (!adjustment || session.closed) return;
            clearPresentation();
            adjustmentCanvas = nullptr;
            adjustmentRender = {};
            adjustment->hide();
            adjustment->deleteLater();
            adjustment = nullptr;
            const auto &capture = source();
            if (region != selection && QRect(QPoint{}, capture.logicalGeometry.size()).contains(region) && region.isValid()) {
                const auto pixels = nativeCrop(region);
                const QImage sdr = crop(capture.sdr, pixels);
                const QImage hdr = crop(capture.hdr, pixels);
                if (!sdr.isNull() && (capture.hdr.isNull() || !hdr.isNull())) {
                    const QPoint offset = nativeCrop(selection).topLeft() - pixels.topLeft();
                    editor->replaceFrozenCrop(sdr, offset, region.size());
                    hdrCrop = hdr;
                    selection = region;
                    previewSize = cropPanelSize();
                } else showStatus(tr("Could not resize the selected region."));
            }
            sizePanel(previewSize);
            page->show();
            editor->setFocus();
        }
        FilenameMetadata filenameMetadata(CaptureMode mode, const WindowTarget *selected) const {
            const auto fields = [](const WindowTarget *window) -> FilenameMetadata {
                return window ? FilenameMetadata{window->windowClass.toStdString(), window->title.toStdString()} : FilenameMetadata{};
            };
            const WindowTarget *focused = nullptr;
            const WindowTarget *single = nullptr;
            size_t count = 0;
            if (session.targets) {
                for (const auto &target : *session.targets) {
                    if (target.focused) focused = &target;
                    if (mode != CaptureMode::Fullscreen) continue;
                    const bool inScope = eachDisplay || editFrame
                        ? std::ranges::any_of(session.frames, [&](const auto &display) { return display.logicalGeometry.intersects(target.geometry); })
                        : frame.logicalGeometry.intersects(target.geometry);
                    if (inScope) { ++count; single = &target; }
                }
            }
            return resolveFilenameMetadata(session.defaults.dynamicWindowMetadata, mode, fields(selected),
                                           fields(selected ? selected : focused), count, fields(single));
        }
        void edit(CaptureMode mode, const WindowTarget *selected = nullptr) {
            session.defaults.mode = mode;
            windowId = mode == CaptureMode::Window && selected ? selected->id : 0;
            metadata = filenameMetadata(mode, selected);
            pickerBar->hide();
            const auto &capture = source();
            const auto pixels = nativeCrop(selection);
            const auto sdr = pixels.isEmpty() ? QImage{} : crop(capture.sdr, pixels);
            hdrCrop = session.scriptShot() ? QImage{} : crop(capture.hdr, pixels);
            if (sdr.isNull() || (!session.scriptShot() && !capture.hdr.isNull() && hdrCrop.isNull())) {
                reselect();
                pickerError(tr("Could not allocate the selected region. Choose a smaller region."));
                return;
            }
            for (const auto &window : session.windows) {
                window->closePickerPopup();
                if (window.get() != this) window->hide();
            }
            if (session.configuredAction) {
                const bool wantHeic = session.defaults.screenshotFormat == "heic" && !hdrCrop.isNull();
                if ((capture.hdrOutput && hdrCrop.isNull()) || (wantHeic && !ui::hdrHeicAvailable())) {
                    const QString reason = hdrCrop.isNull() ? tr("HDR frame unavailable. %1").arg(capture.hdrError) : tr("The HDR HEIC encoder is unavailable.");
                    reselect();
                    pickerError(reason);
                    return;
                }
                heicSelected = wantHeic;
                rawCrop = sdr;
                if (!session.confirmAction) { finishConfigured(); return; }
                confirmButton = new QPushButton(tr("Capture"), this);
                confirmButton->setFocusPolicy(Qt::NoFocus);
                confirmButton->adjustSize();
                confirmButton->move((width() - confirmButton->width()) / 2, 6);
                connect(confirmButton, &QPushButton::clicked, this, [this] {
                    confirmButton->hide(); confirmButton->deleteLater(); confirmButton = nullptr;
                    finishConfigured();
                });
                confirmButton->show();
                setFocus();
                return;
            }
            if (session.scriptShot() && !session.shotEditor) { sendShot(sdr); return; }
            clearPresentation();
            previewSize = cropPanelSize();
            sizePanel(previewSize, true);
            setCursor(Qt::ArrowCursor);
            page = new QWidget(this);
            page->setGeometry(rect());
            auto *layout = new QVBoxLayout(page);
            layout->setContentsMargins(0, 0, 0, 0);
            layout->setSpacing(0);
            const bool lostSource = capture.hdrOutput && hdrCrop.isNull();
            QStringList missing;
            bool hasLinear = !hdrCrop.isNull();
            if (eachDisplay) {
                for (const auto &display : std::as_const(session.frames)) {
                    hasLinear |= !display.hdr.isNull();
                    if (const auto reason = missingHdrReason(display); !reason.isEmpty()) missing.append(reason);
                }
            } else if (lostSource) {
                missing.append(capture.hdrError);
            }
            const bool haveHeic = hasLinear && ui::hdrHeicAvailable();
            auto *context = new QWidget(page);
            auto *bar = new QHBoxLayout(context);
            bar->setContentsMargins(10, 2, 8, 2);
            previewLabel = new QLabel(tr("SDR preview"), context);
            previewLabel->setTextFormat(Qt::PlainText);
            previewLabel->setAutoFillBackground(true);
            previewLabel->setMargin(3);
            bar->addWidget(previewLabel);
            bar->addStretch();
            heicSelected = haveHeic && session.defaults.screenshotFormat == "heic";
            QComboBox *format = nullptr;
            if (haveHeic && session.defaults.showHdrControl) {
                format = new QComboBox(context);
                format->setObjectName(QStringLiteral("plasmaFormat"));
                format->setAccessibleName(tr("Save format"));
                format->addItem(eachDisplay ? tr("HEIC for HDR displays") : tr("HDR HEIC"), true);
                format->addItem(tr("SDR PNG"), false);
                format->setCurrentIndex(format->findData(heicSelected));
                bar->addWidget(format);
            }
            layout->addWidget(context);
            context->setVisible(eachDisplay || capture.hdrOutput);
            if (eachDisplay) {
                previewLabel->setText(tr("Save all displays"));
                previewLabel->setToolTip(tr("Edits and Copy apply to %1.").arg(frame.name));
            }
            status = new QLabel(page);
            status->setAutoFillBackground(true);
            status->setTextFormat(Qt::PlainText);
            status->setWordWrap(true);
            status->setMargin(5);
            status->setObjectName(QStringLiteral("plasmaStatus"));
            layout->addWidget(status);
            status->hide();
            editor = new AnnotationEditor(AnnotationEditor::OutputActions::ProvidedByHost, page);
            editor->setTextPublisher([this](const QString &text, ui::TextCopyResult done) {
                if (session.closed || session.pending || session.selected != this) return;
                session.pending = true;
                session.textDone = [focus = QPointer(page->focusWidget()), done = std::move(done)](const QString &error) {
                    if (focus) focus->setFocus();
                    done(error);
                };
                page->setEnabled(false);
                setFocus();
                Q_EMIT session.owner.textCopyRequested(text);
            });
            configureOcr(!session.pickerMode && missing.isEmpty());
            editor->setScrollEnabled(false);
            editor->setHdrEnabled(haveHeic && !hdrCrop.isNull());
            editor->setPinActionAvailable(!session.pickerMode && session.pinSupported && !lostSource);
            editor->setInitialPreviewSize(selection.size());
            editor->setImage(sdr);
            layout->addWidget(editor, 1);
            connect(editor, &AnnotationEditor::imageDisplayGeometryChanged, this, [this] { update(); });
            connect(editor, &AnnotationEditor::previewChanged, this, [this] { ++inkRevision; update(); });
            connect(editor, &AnnotationEditor::cancelRequested, this, [this] { session.owner.cancel(); });
            connect(editor, &AnnotationEditor::reselectRequested, this, &Window::reselect);
            connect(editor, &AnnotationEditor::pinRequested, this, [this] { submit(EditorAction::Pin, {}, false); });
            connect(editor, &AnnotationEditor::captureRectChangeRequested, this, &Window::finishAdjustment);
            using Placement = AnnotationEditor::Placement;
            const auto button = [&](const QString &label, const char *name, Placement placement, std::string_view icon, auto callback,
                                    std::string_view shortcut = {}) {
                auto *b = new QPushButton(label, page);
                b->setObjectName(QString::fromLatin1(name));
                b->setAccessibleName(label);
                editor->addOutputButton(b, placement, icon, shortcut);
                connect(b, &QPushButton::clicked, this, callback);
                return b;
            };
            if (session.pickerMode) {
                button(tr("Send"), "plasmaSendPng", Placement::Toolbar, "send", [this] { sendShot(editor->resultImage()); });
                page->show();
                editor->setFocus();
                return;
            }
            // The editor's Pin precedes these; Copy, the most frequent action, ends the toolbar.
            auto *save = button(tr("Save"), "plasmaSave", Placement::Toolbar, "save", [this] { saveDefault(false); }, "save");
            auto *copy = button(tr("Copy"), "plasmaCopy", Placement::Primary, "content_copy", [this] { submit(EditorAction::Copy, {}, false); }, "copy");
            const auto updateCopyFormat = [this, copy] {
                const bool heic = session.hdrOutputSupported && heicSelected && !hdrCrop.isNull() &&
                                  session.defaults.hdrClipboardFormat == "heic";
                const auto key = editor->shortcutText("copy");
                copy->setToolTip((heic ? tr("Copy as HDR HEIC") : tr("Copy as SDR PNG")) + (key.isEmpty() ? QString() : " (" + key + ")"));
            };
            if (format) connect(format, &QComboBox::currentIndexChanged, copy, [this, format, updateCopyFormat] {
                heicSelected = format->currentData().toBool();
                updateCopyFormat();
                update();
            });
            updateCopyFormat();
            // More lists the remaining actions from most to least frequently used.
            auto *saveAs = button(tr("Save As"), "plasmaSaveAs", Placement::MoreMenu, "save_as", [this] { choosePath(); });
            scrollAction = nullptr;
            if (session.scrollingSupported && !eachDisplay && !capture.name.isEmpty()) {
                scrollAction = button(tr("Scroll"), "plasmaScrollingScreenshot", Placement::MoreMenu, "swipe_vertical", [this] { beginScroll(); });
                scrollAction->setEnabled(!lostSource);
            }
            recordAction = nullptr;
            if (session.recordingSupported && !eachDisplay && !capture.name.isEmpty()) {
                recordAction = button(tr("Record"), "plasmaRecord", Placement::MoreMenu, "radio_button_checked", [this] { openRecording(); });
                recordAction->setEnabled(!lostSource);
            }
            adjustAction = button(tr("Adjust"), "plasmaAdjustCrop", Placement::MoreMenu, "crop", [this] { adjustCrop(); });
            if (session.outputPreferencesSupported) {
                finish = button(tr("Finish"), "plasmaFinish", Placement::MoreMenu, "done_all", [this] { finishConfigured(); });
                finish->setToolTip(tr("Apply the configured output actions (Enter)"));
            }
            button(tr("Shortcuts"), "plasmaShortcuts", Placement::MoreMenu, "keyboard", [this] { openShortcuts(); });
            const bool missingEncoder = hasLinear && !haveHeic && session.defaults.screenshotFormat == "heic";
            if (!missing.isEmpty() || missingEncoder) {
                showStatus(missing.isEmpty() ? tr("The HDR HEIC encoder is unavailable.") : tr("HDR frame unavailable. %1").arg(missing.join(QLatin1Char('\n'))));
                const bool needsHdrCopy = session.hdrOutputSupported && missingEncoder && !hdrCrop.isNull() &&
                                          session.defaults.hdrClipboardFormat == "heic";
                copy->setEnabled(!lostSource && !needsHdrCopy);
                if (finish) finish->setEnabled(!session.defaults.save && !lostSource && !needsHdrCopy);
                save->setEnabled(false);
                saveAs->setEnabled(false);
                auto *allow = new QPushButton(tr("Use SDR"), page);
                allow->setObjectName(QStringLiteral("plasmaContinueSdr"));
                bar->addWidget(allow);
                connect(allow, &QPushButton::clicked, page, [this, copy, save, saveAs, allow] {
                    copy->setEnabled(true); save->setEnabled(true); saveAs->setEnabled(true);
                    if (finish) finish->setEnabled(true);
                    editor->setPinActionAvailable(session.pinSupported);
                    if (scrollAction) scrollAction->setEnabled(true);
                    if (recordAction) recordAction->setEnabled(true);
                    configureOcr(true);
                    allow->hide(); showStatus(session.ocrError);
                });
            } else if (!session.ocrError.isEmpty()) {
                showStatus(session.ocrError);
            }
            page->show();
            editor->setFocus();
        }
        void sendShot(const QImage &sdr) {
            if (session.closed || session.pending || session.selected != this) return;
            if (sdr.isNull()) { showStatus(tr("Could not render the selected region.")); return; }
            session.pending = true;
            if (page) page->setEnabled(false);
            setFocus();
            Q_EMIT session.owner.shotPngRequested(sdr);
        }
        void configureOcr(bool allowed) {
            editor->setOcrConfig(session.ocr, NotificationBackend::System, allowed);
            editor->setOcrPreviewSelectionEnabled(allowed && ocrSupportsPreviewSelection(session.ocr));
        }
        QString defaultPath() const {
            return plasmaOutputPath(session.defaults, metadata, heicSelected, eachDisplay);
        }
        void finishConfigured() {
            if (session.defaults.save) saveDefault(session.defaults.clipboard);
            else if (session.defaults.clipboard) submit(EditorAction::Copy, {}, false);
            else submit(EditorAction::Preview, {}, false);
        }
        void saveDefault(bool alsoCopy) {
            const auto path = defaultPath();
            if (path.isEmpty()) showStatus(tr("The output directory is unavailable. Choose Save As."));
            else submit(EditorAction::Save, path, false, alsoCopy);
        }
        void choosePath() {
            if (session.pending || session.closed || panelDialog) return;
            const bool heic = heicSelected;
            QPointer<QFileDialog> chooser = eachDisplay ? new NewFolderDialog(this, tr("Save displays in a new folder")) : new QFileDialog(this, tr("Save As"));
            chooser->setOption(QFileDialog::DontUseNativeDialog);
            chooser->setOption(QFileDialog::DontConfirmOverwrite);
            chooser->setAcceptMode(QFileDialog::AcceptSave);
            if (eachDisplay) {
                chooser->setOption(QFileDialog::ReadOnly);
                chooser->setLabelText(QFileDialog::FileName, tr("New folder name"));
            } else {
                chooser->setDefaultSuffix(heic ? QStringLiteral("heic") : QStringLiteral("png"));
                chooser->setNameFilter(heic ? tr("HDR image (*.heic)") : tr("PNG image (*.png)"));
            }
            const QFileInfo suggested(defaultPath());
            if (suggested.isAbsolute() && QDir().mkpath(suggested.absolutePath(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner)) {
                chooser->setDirectory(suggested.absolutePath());
                chooser->selectFile(suggested.fileName());
            }
            connect(chooser, &QDialog::rejected, this, [this] { closePanelDialog(); });
            connect(chooser, &QDialog::accepted, this, [this, chooser, heic] {
                const auto path = chooser->selectedFiles().value(0);
                closePanelDialog();
                if (session.closed || path.isEmpty()) return;
                const QFileInfo file(path);
                if (eachDisplay) {
                    if (!file.isAbsolute() || file.fileName().isEmpty() || file.exists() || file.isSymLink())
                        showStatus(tr("Choose a new folder name. An existing file or folder cannot be replaced."));
                    else submit(EditorAction::SaveAs, path, false);
                    return;
                }
                if (!file.isAbsolute() || file.suffix().compare(heic ? "heic" : "png", Qt::CaseInsensitive) != 0) {
                    showStatus(tr("The filename extension must match the selected save format."));
                    return;
                }
                if (!file.exists() && !file.isSymLink()) { submit(EditorAction::SaveAs, path, false); return; }
                confirmReplacement(path);
            });
            showPanelDialog(chooser, QSize(560, 300));
        }
        // The settings sit in this surface like Save As, so the capture stays open; the next capture loads the new keys.
        void openShortcuts() {
            if (session.pending || session.closed || panelDialog) return;
            auto *settings = createShortcutSettings(this);
            connect(settings, &QDialog::finished, this, [this] { closePanelDialog(); });
            showPanelDialog(settings, QSize(460, 560));
        }
        // Dialogs are embedded in the layer surface. They follow this output and
        // get hidden immediately when the session guard revokes the editor.
        void showPanelDialog(QDialog *dialog, QSize minimum) {
            if (pendingPanelOffset) panelOffset = placePanel(size(), *pendingPanelOffset);
            pendingPanelOffset.reset();
            panelGrab.reset();
            panelDialog = dialog;
            dialog->setWindowFlags(Qt::Widget);
            dialog->setAutoFillBackground(true);
            page->hide();
            sizePanel(previewSize.expandedTo(dialog->minimumSizeHint()).expandedTo(minimum));
            dialog->setGeometry(rect());
            dialog->show();
            dialog->raise();
        }
        void closePanelDialog() {
            if (!panelDialog) return;
            panelDialog->hide();
            panelDialog->deleteLater();
            panelDialog = nullptr;
            if (!session.closed) {
                sizePanel(previewSize);
                page->show();
                editor->setFocus();
            }
        }
        void confirmReplacement(const QString &path) {
            auto *prompt = new QWidget(page);
            prompt->setAutoFillBackground(true);
            auto *row = new QHBoxLayout(prompt);
            auto *question = new QLabel(tr("Replace %1?").arg(path), prompt);
            question->setTextFormat(Qt::PlainText);
            question->setWordWrap(true);
            row->addWidget(question, 1);
            auto *replace = new QPushButton(tr("Replace"), prompt);
            auto *back = new QPushButton(tr("Cancel"), prompt);
            replace->setObjectName(QStringLiteral("plasmaReplace"));
            back->setObjectName(QStringLiteral("plasmaKeepFile"));
            row->addWidget(replace); row->addWidget(back);
            // Temporarily replace the whole action row so no second export or
            // chooser can race this confirmation. Retain edits underneath.
            for (auto *w : page->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly))
                if (w != prompt) w->setEnabled(false);
            const auto dismiss = [this, prompt] {
                for (auto *w : page->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly))
                    if (w != prompt) w->setEnabled(true);
                prompt->hide(); prompt->deleteLater();
            };
            connect(back, &QPushButton::clicked, prompt, dismiss);
            connect(replace, &QPushButton::clicked, prompt, [this, dismiss, path] { dismiss(); submit(EditorAction::SaveAs, path, true); });
            static_cast<QVBoxLayout *>(page->layout())->insertWidget(0, prompt);
            prompt->show();
            back->setFocus();
        }
        void submit(EditorAction action, QString path, bool replace, bool copyOnSave = false) {
            if (session.closed || session.pending || (!editor && rawCrop.isNull())) return;
            const bool saving = action == EditorAction::Save || action == EditorAction::SaveAs;
            const bool heic = heicSelected;
            const auto &defaults = session.defaults;
            const bool copyHeic = defaults.hdrClipboardFormat == "heic";
            const bool cardHeic = defaults.showThumbnail && (copyHeic || defaults.hdrDragFormat == "heic");
            const bool transferHeic = session.hdrOutputSupported && action != EditorAction::Pin &&
                                      ((action == EditorAction::Copy && copyHeic) || cardHeic);
            const bool hdrSelected = heic && !hdrCrop.isNull();
            const bool renderHdr = hdrSelected && (saving || transferHeic);
            EditorExport request{action, std::move(path), replace, editor ? editor->resultImage() : rawCrop, {}, {}, {}, frame.name,
                                 session.defaults, metadata, source().referenceWhiteNits, copyOnSave};
            request.defaults.screenshotFormat = hdrSelected ? "heic" : "png";
            if (action == EditorAction::Pin) {
                const QRect preview = editor->canvasGeometry();
                // Layer surfaces have output-relative margins. Qt's Wayland global widget position may omit them.
                const QPoint panelOrigin = screen()->availableGeometry().topLeft() + panelOffset;
                request.pinGeometry = QRect(panelOrigin + editor->mapTo(this, preview.topLeft()), preview.size());
            }
            if (renderHdr) request.hdr = editor ? editor->resultImageOn(hdrCrop, source().referenceWhiteNits) : hdrCrop;
            if (request.sdr.isNull() || (renderHdr && !ui::isHdrImage(request.hdr))) {
                showStatus(tr("Could not render the selected region."));
                return;
            }
            if (eachDisplay && saving) {
                for (const auto &display : std::as_const(session.frames)) {
                    if (&display == &frame) request.displays.append({frame.name, request.sdr, request.hdr, request.referenceWhiteNits});
                    else request.displays.append({display.name, display.sdr, heic ? display.hdr : QImage{}, display.referenceWhiteNits});
                }
            }
            session.pending = true;
            if (page) page->setEnabled(false);
            setFocus();
            Q_EMIT session.owner.exportRequested(request);
        }
        Impl &session;
        const EditorFrame &frame;
        std::optional<EditorFrame> editFrame;
        bool eachDisplay = false;
        int windowId = 0;
        bool stitched = false;
        QWidget *scrollPanel = nullptr;
        QLabel *scrollStatus = nullptr, *scrollPreview = nullptr;
        QPushButton *scrollAction = nullptr, *scrollFinish = nullptr, *adjustAction = nullptr;
        QSize liveReturnSize;
        QPoint liveReturnOffset;
        RecordControls *recordControls = nullptr;
        QPushButton *recordAction = nullptr;
        bool recordRunning = false;
        QWidget *pickerBar = nullptr;
        QLabel *hint = nullptr;
        QWidget *pickerPopup = nullptr;
        QToolButton *windowMode = nullptr;
        std::optional<QPoint> hoverPoint;
        int hovered = -1;
        bool wheelSelected = false;
        ui::WindowWheelStepState wheelState;
        std::optional<QPoint> guide;
        QPoint anchor;
        QRect selection;
        bool dragging = false;
        QSize previewSize;
        QPoint panelOffset;
        std::optional<QPoint> pendingPanelOffset;
        std::optional<QPointF> panelGrab;
        QImage hdrCrop;
        EditorHdrPreview preview{*this};
        bool nativeReady = false;
        quint64 inkRevision = 0;
        QLabel *previewLabel = nullptr;
        QWidget *adjustmentCanvas = nullptr;
        std::function<QImage()> adjustmentRender;
        QWidget *page = nullptr;
        QWidget *adjustment = nullptr;
        AnnotationEditor *editor = nullptr;
        QLabel *status = nullptr;
        bool heicSelected = false;
        QPushButton *finish = nullptr, *confirmButton = nullptr;
        QImage rawCrop;
        FilenameMetadata metadata;
        QPointer<QDialog> panelDialog; // Save As or Shortcuts
    };
    explicit Impl(EditorSession &owner) : owner(owner) {
        const QDir config(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation));
        QSettings settings(config.filePath(QStringLiteral("plasmashot.ini")), QSettings::IniFormat);
        settings.beginGroup(QStringLiteral("Capture"));
        selectionGuides = settings.value("selection_guides", true).toBool();
        fusion = settings.value("fusion_mode", true).toBool();
        fullscreenAsMonitor = settings.value("capture_fullscreen_clients_as_monitor", false).toBool();
        wheelScroll = settings.value("window_wheel_scroll", true).toBool();
        const auto value = [&](const char *key) { return settings.value(key).toString().toStdString(); };
        border = parseDecorationPolicy(value("window_border")) == DecorationPolicy::Keep;
        shadow = parseDecorationPolicy(value("window_shadow")) == DecorationPolicy::Keep;
        wheelUnderCursor = parseWindowWheelScope(value("window_wheel_scope")) == WindowWheelScope::UnderCursor;
        settings.endGroup();
        ui::restoreSettings(defaults);  // remember_settings: saved dropdown choices override the configured ones.
        remembered = defaults;
        ocr = readPlasmaOcrConfig(&ocrError);
    }
    EditorSession &owner;
    bool selectionGuides = true;
    bool fusion, fullscreenAsMonitor, wheelScroll, wheelUnderCursor, border, shadow;
    std::optional<QList<WindowTarget>> targets;
    std::optional<CaptureMode> pickerMode;
    bool configuredAction = false, confirmAction = false;
    bool scriptShot() const { return pickerMode.has_value() && !configuredAction; }
    bool shotEditor = false;
    bool awaitingWindow = false;
    OcrConfig ocr;
    QString ocrError;
    bool displaySetSupported = false;
    bool pinSupported = false;
    bool outputPreferencesSupported = false;
    bool hdrOutputSupported = false;
    bool scrollingSupported = false;
    bool recordingSupported = false;
    CaptureDefaults defaults = plasmaOutputDefaults();
    // remember_settings writes these choices to last-settings.ini. Scope and recording choices apply from the next
    // session, so a reopened record panel or F in this session still starts from the configured values.
    CaptureDefaults remembered;
    void remember() { (void)ui::saveSettings(remembered); }  // No-op unless remember_settings is enabled.
    // A transparent window has its own remembered format and codec. The animation duration also caps
    // video recordings in CaptureDefaults, so it is not remembered.
    void rememberRecording(const CaptureDefaults &choice, bool transparent) {
        const bool animation = recordFormatIsImageAnimation(choice.recordFormat);
        (transparent ? remembered.recordTransparentFormat : remembered.recordFormat) = choice.recordFormat;
        if (animation) remembered.recordAnimationSeconds = choice.recordMaxSeconds;
        if (!animation) {
            (transparent ? remembered.recordTransparentCodec : remembered.recordCodec) = choice.recordCodec;
            remembered.recordAudio = choice.recordAudio;
        }
        remembered.recordFps = choice.recordFps;
        remembered.recordAudioOutput = choice.recordAudioOutput;
        remembered.recordAudioInput = choice.recordAudioInput;
        remembered.recordAudioMix = choice.recordAudioMix;
        remember();
    }
    QList<EditorFrame> frames;
    std::vector<std::unique_ptr<Window>> windows;
    Window *pointed = nullptr;
    Window *selected = nullptr;
    ui::TextCopyResult textDone;
    bool pending = false;
    bool closed = false;
};

OcrConfig readPlasmaOcrConfig(QString *error) {
    OcrConfig ocr;
    ocr.mode = "text_layer";
    QString reason;
    const QDir config(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation));
    QSettings settings(config.filePath(QStringLiteral("plasmashot.ini")), QSettings::IniFormat);
    settings.beginGroup(QStringLiteral("OCR"));
    for (const auto &key : settings.childKeys()) {
        std::string invalid;
        if (!setOcrConfigValue(ocr, key.toStdString(), settings.value(key).toString().toStdString(), invalid)) {
            reason = EditorSession::tr("Invalid OCR configuration in plasmashot.ini: %1").arg(QString::fromStdString(invalid));
            break;
        }
    }
    if (settings.status() != QSettings::NoError) reason = EditorSession::tr("Could not read plasmashot.ini.");
    if (!reason.isEmpty()) ocr.mode = "off";
    if (error) *error = reason;
    return ocr;
}

EditorSession::EditorSession(QObject *parent) : QObject(parent), d(std::make_unique<Impl>(*this)) {
    connect(qApp, &QGuiApplication::screenAdded, this, &EditorSession::cancel);
    connect(qApp, &QGuiApplication::screenRemoved, this, &EditorSession::cancel);
}
EditorSession::~EditorSession() = default;

bool EditorSession::open(QList<EditorFrame> frames, QString *error) {
    const auto fail = [&](const QString &reason) { if (error) *error = reason; return false; };
    if (d->closed || !d->windows.empty()) return fail(tr("This capture session has already been used."));
    if (d->pickerMode == CaptureMode::Window && !d->targets) return fail(tr("The compositor sent an invalid window list."));
    const auto screens = QGuiApplication::screens();
    if (frames.isEmpty() || frames.size() != screens.size()) return fail(tr("The display configuration changed."));
    QList<QScreen *> targets;
    for (auto &f : frames) {
        QScreen *screen = nullptr;
        for (auto *s : screens) if (s->name() == f.name) {
            if (screen) return fail(tr("The selected display name is ambiguous."));
            screen = s;
        }
        if (!screen || targets.contains(screen) || screen->size() != f.logicalGeometry.size())
            return fail(tr("The selected display no longer matches the captured geometry."));
        targets.append(screen);
        if (const auto reason = prepareFrame(f); !reason.isEmpty()) return fail(reason);
    }
    d->frames = std::move(frames);
    for (qsizetype i = 0; i < d->frames.size(); ++i)
        d->windows.push_back(std::make_unique<Impl::Window>(*d, d->frames.at(i), targets[i]));
    for (auto &window : d->windows) window->show();
    return true;
}

void EditorSession::setPinSupported(bool supported) {
    if (!d->closed && d->windows.empty()) d->pinSupported = supported;
}

void EditorSession::setOutputPreferencesSupported(bool supported) {
    if (!d->closed && d->windows.empty()) d->outputPreferencesSupported = supported;
}

void EditorSession::setHdrOutputSupported(bool supported) {
    if (!d->closed && d->windows.empty()) d->hdrOutputSupported = supported;
}

void EditorSession::setRecordingSupported(bool supported) {
    if (!d->closed && d->windows.empty()) d->recordingSupported = supported;
}

void EditorSession::recordingStatus(const QString &status, bool canStop, bool canCancel) {
    if (!d->closed && d->selected && d->selected->recordControls)
        d->selected->recordControls->setStatus(status, canStop, canCancel);
}

void EditorSession::completeRecording(const QString &error, bool published) {
    if (d->closed || !d->selected || !d->selected->recordControls) return;
    if (published) cancel();
    else d->selected->finishRecording(error);
}

void EditorSession::setScrollingSupported(bool supported) {
    if (!d->closed && d->windows.empty()) d->scrollingSupported = supported;
}

void EditorSession::scrollProgress(const QString &status, bool canFinish, const QImage &preview) {
    auto *w = d->selected;
    if (d->closed || !w || !w->scrollPanel || !w->scrollPanel->isEnabled()) return;
    w->scrollStatus->setText(status);
    w->scrollFinish->setEnabled(canFinish);
    if (!preview.isNull()) w->scrollPreview->setPixmap(QPixmap::fromImage(preview));
}

void EditorSession::completeScroll(const QImage &sdr, const QImage &hdr, const ui::ScrollLayout &layout, const QString &error) {
    if (!d->closed && d->selected) d->selected->finishScroll(sdr, hdr, layout, error);
}

void EditorSession::setDisplaySetSupported(bool supported) {
    if (!d->closed && d->windows.empty()) d->displaySetSupported = supported;
}

void EditorSession::setConfiguredAction(const QString &mode, bool quick) {
    if (d->closed || !d->windows.empty()) return;
    d->configuredAction = true;
    d->confirmAction = !quick && d->defaults.confirmBeforeCapture;
    d->pickerMode = parseCaptureMode(mode.toStdString(), d->defaults.mode);
}

void EditorSession::setScriptShot(CaptureMode mode, bool edit) {
    if (d->closed || !d->windows.empty()) return;
    d->pickerMode = mode;
    d->shotEditor = edit;
}

void EditorSession::setWindowTargets(QList<WindowTarget> targets) {
    if (!d->closed && d->windows.empty()) d->targets = std::move(targets);
}

void EditorSession::completeWindow(EditorFrame source, const QString &error) {
    if (d->closed || !d->awaitingWindow) return;
    d->awaitingWindow = false;
    auto *picker = d->selected;
    for (const auto &w : d->windows) w->pickerBar->setEnabled(true);
    picker->updateHint();
    const auto reason = error.isEmpty() ? prepareFrame(source) : error;
    if (!reason.isEmpty()) {
        d->selected = nullptr;
        picker->pickerError(reason);
        return;
    }
    picker->selection = QRect(QPoint{}, source.logicalGeometry.size());
    picker->editFrame = std::move(source);
    const auto &target = d->targets->at(picker->hovered);
    picker->edit(CaptureMode::Window, &target);
}

void EditorSession::complete(const QString &error, bool saved) {
    if (d->closed || !d->pending) return;
    if (saved && !error.isEmpty()) {
        // This generation already published the file. Only dismissal is valid.
        auto *window = d->selected;
        if (!window->page) {
            window->pickerError(tr("Screenshot saved. Could not copy it to the clipboard. %1").arg(error));
            return; // Escape dismisses; the completed file must not be published again.
        }
        window->editor->setEnabled(false);
        window->page->setEnabled(true);
        window->showStatus(tr("Screenshot saved. Could not copy it to the clipboard. %1").arg(error));
        auto *close = new QPushButton(tr("Close"), window->page);
        window->page->layout()->addWidget(close);
        connect(close, &QPushButton::clicked, this, &EditorSession::cancel);
        close->setFocus();
        return;
    }
    auto textDone = std::exchange(d->textDone, {});
    if (!textDone && error.isEmpty()) { cancel(); return; }
    d->pending = false;
    if (!d->selected->page) {
        auto *picker = d->selected;
        picker->reselect();
        picker->pickerError(error);
        return;
    }
    d->selected->page->setEnabled(true);
    if (!error.isEmpty()) d->selected->showStatus(error);
    if (textDone) { textDone(error); return; }
    d->selected->editor->setFocus();
}

void EditorSession::cancel() {
    if (d->closed) return;
    d->closed = true;
    d->pending = false;
    d->textDone = {};
    for (auto &window : d->windows) { window->setEnabled(false); window->hide(); }
    Q_EMIT finished();
}
} // namespace plasmashot::plasma
