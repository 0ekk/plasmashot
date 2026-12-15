#include "ui/pinned_image.hpp"

#include "shared/ocr_engine.hpp"
#include "ui/clipboard_utils.hpp"
#include "ui/i18n.hpp"
#include "ui/live_text_layer.hpp"

#include <LayerShellQt/Window>

#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QCursor>
#include <QFile>
#include <QFontMetricsF>
#include <QImageReader>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPointer>
#include <QRegion>
#include <QScreen>
#include <QTimer>
#include <QTransform>
#include <QWheelEvent>
#include <QWidget>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <memory>
#include <thread>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

namespace {

constexpr qint64 kMaxSourceBytes = 128LL * 1024 * 1024;
constexpr qint64 kMaxImagePixels = 64LL * 1024 * 1024;
constexpr int kMaxDimension = 32768;
constexpr int kCloseButtonSize = 28;

QString pinText(const char* text) {
    return QCoreApplication::translate("PinnedImage", text);
}

class PinSurface;

struct PinState : std::enable_shared_from_this<PinState> {
    QImage image;
    QPointF origin;
    qreal zoom = 1.0;
    QSizeF logicalImageSize;
    std::vector<QPointer<PinSurface>> surfaces;
    bool closing = false;
    // Recognized text in image pixels. anchor and caret are offsets into text.text.
    plasmashot::ui::LiveTextLayout text;
    plasmashot::ui::TextPublisher publish;
    int anchor = -1, caret = -1;
    bool copying = false;
    QString notice;
    QTimer noticeTimer;
    std::jthread recognition; // Declared last: it stops and joins before the members above are destroyed.

    QRectF imageRect() const {
        return QRectF(origin, logicalImageSize * zoom);
    }
    QRectF closeRect() const {
        const auto image = imageRect();
        return QRectF(image.right() - kCloseButtonSize - 4, image.top() + 4, kCloseButtonSize, kCloseButtonSize);
    }
    QTransform imageTransform() const {
        const QRectF target = imageRect();
        return QTransform::fromTranslate(target.x(), target.y()).scale(target.width() / image.width(), target.height() / image.height());
    }
    QPointF imagePoint(const QPointF& desktop) const { return imageTransform().inverted().map(desktop); }
    // Spaces between words and lines stay free for moving the pin.
    bool textAt(const QPointF& desktop) const { return text.contains(imagePoint(desktop), false); }
    QString selectedText() const { return anchor < 0 || caret < 0 ? QString{} : text.copiedText(anchor, caret); }
    void select(int begin, int end);
    void copy(bool all);
    void showNotice(const QString& message);
    void repaint();
    void refresh();
    void close();
};

// Layer-shell surfaces cannot be freely moved between outputs. Each pin has a
// transparent surface on each output; every surface paints the same image in
// desktop coordinates and limits input to the image's local visible portion.
// This also allows one image to straddle two outputs while being dragged.
class PinSurface final : public QWidget {
  public:
    PinSurface(std::shared_ptr<PinState> state, QScreen* screen, QWidget* owner = nullptr)
        : QWidget(owner, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint), m_state(std::move(state)) {
        setObjectName(QStringLiteral("plasmashotPinnedImage"));
        setWindowTitle(pinText("Pinned image"));
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
        setAccessibleDescription(pinText("Drag to move · Scroll to zoom · Esc to close"));
        setTargetScreen(screen);
    }

    void refresh() {
        if (!m_screen)
            return;
        const QRectF localImage = m_state->imageRect().translated(-m_screen->geometry().topLeft());
        const QRect visibleImage = localImage.toAlignedRect().intersected(rect());
        const QRect visibleClose = m_state->closeRect().translated(-m_screen->geometry().topLeft()).toAlignedRect().intersected(rect());
        // An empty window mask clears the mask and would accept input across
        // the entire output. Use a nonempty region outside the surface instead.
        const QRegion input = QRegion(visibleImage) | QRegion(visibleClose);
        // Set QWindow's input region directly. A QWidget mask also clips the
        // backing-store repaint, preventing us from clearing the old position.
        const QRegion mask = input.isEmpty() ? QRegion(QRect(-2, -2, 1, 1)) : input;
        if (windowHandle()->mask() != mask) windowHandle()->setMask(mask);
        const QRect painted = input.isEmpty() ? QRect() : visibleImage.united(visibleClose).adjusted(-2, -2, 2, 2).intersected(rect());
        const QRegion damage = QRegion(m_paintedBounds) | QRegion(painted);
        m_paintedBounds = painted;
        if (!damage.isEmpty()) update(damage);
    }

    void repaintImage() {
        if (!m_paintedBounds.isEmpty()) update(m_paintedBounds);
    }

    QScreen* targetScreen() const { return m_screen.data(); }

    void setTargetScreen(QScreen* screen) {
        QObject::disconnect(m_geometryConnection);
        m_screen = screen;
        configureScreen();
        m_geometryConnection = connect(screen, &QScreen::geometryChanged, this, [this] {
            configureScreen();
            refresh();
        });
    }

  protected:
    void paintEvent(QPaintEvent* event) override {
        if (!m_screen)
            return;
        QPainter painter(this);
        painter.setClipRegion(event->region());
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(rect(), Qt::transparent);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.translate(-m_screen->geometry().topLeft());
        painter.drawImage(m_state->imageRect(), m_state->image);
        painter.setRenderHint(QPainter::Antialiasing);
        if (m_state->anchor >= 0 && m_state->anchor != m_state->caret) {
            QColor selected = palette().color(QPalette::Highlight);
            selected.setAlphaF(.45);
            painter.fillPath(m_state->imageTransform().map(m_state->text.selection(m_state->anchor, m_state->caret)), selected);
        }

        const QRectF close = m_state->closeRect();
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_hoverClose ? QColor(210, 45, 55, 235) : QColor(30, 32, 36, 205));
        painter.drawRoundedRect(close, 7, 7);
        painter.setPen(QPen(Qt::white, 1.8, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(close.topLeft() + QPointF(9, 9), close.bottomRight() - QPointF(9, 9));
        painter.drawLine(close.topRight() + QPointF(-9, 9), close.bottomLeft() + QPointF(9, -9));

        if (!m_state->notice.isEmpty()) {
            const QRectF image = m_state->imageRect();
            const QFontMetricsF metrics(font());
            const qreal width = std::min(image.width() - 8, metrics.horizontalAdvance(m_state->notice) + 24);
            const QRectF pill(image.center().x() - width / 2, image.bottom() - 40, width, 32);
            painter.setClipRect(image, Qt::IntersectClip);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(30, 32, 36, 220));
            painter.drawRoundedRect(pill, 16, 16);
            painter.setPen(Qt::white);
            painter.drawText(pill, Qt::AlignCenter, metrics.elidedText(m_state->notice, Qt::ElideRight, width - 16));
        }
    }

    void mousePressEvent(QMouseEvent* event) override {
        const QPointF position = desktopPosition(event->position());
        // Qt sends no context menu event for an accepted press, so the right press opens the menu itself.
        if (event->button() == Qt::RightButton && (m_state->textAt(position) || !m_state->selectedText().isEmpty())) {
            activateKeyboard();
            showTextMenu(event->globalPosition().toPoint());
            event->accept();
            return;
        }
        if (event->button() != Qt::LeftButton) {
            QWidget::mousePressEvent(event);
            return;
        }
        activateKeyboard();
        m_pressClose = m_state->closeRect().contains(position);
        m_selecting = !m_pressClose && m_state->textAt(position);
        if (m_selecting) {
            const int offset = m_state->text.hit(m_state->imagePoint(position));
            m_state->select(offset, offset);
            event->accept();
            return;
        }
        m_state->select(-1, -1);
        m_dragging = !m_pressClose;
        m_dragOffset = position - m_state->origin;
        if (m_dragging)
            setCursor(Qt::ClosedHandCursor);
        event->accept();
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override {
        const QPointF position = desktopPosition(event->position());
        if (event->button() == Qt::LeftButton && m_state->textAt(position)) {
            const auto [begin, end] = m_state->text.wordAt(m_state->imagePoint(position));
            if (begin >= 0) {
                m_selecting = false;
                m_state->select(begin, end);
                event->accept();
                return;
            }
        }
        mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        const QPointF position = desktopPosition(event->position());
        if (m_selecting && (event->buttons() & Qt::LeftButton)) {
            m_state->select(m_state->anchor, m_state->text.hit(m_state->imagePoint(position), 0, true));
        } else if (m_dragging && (event->buttons() & Qt::LeftButton)) {
            m_state->origin = position - m_dragOffset;
            m_state->refresh();
        } else {
            const bool hoverClose = m_state->closeRect().contains(position);
            setCursor(hoverClose ? Qt::ArrowCursor : m_state->textAt(position) ? Qt::IBeamCursor : Qt::OpenHandCursor);
            if (hoverClose != m_hoverClose) {
                m_hoverClose = hoverClose;
                update(closeDamage());
            }
        }
        event->accept();
    }

    void leaveEvent(QEvent* event) override {
        if (m_hoverClose) { m_hoverClose = false; update(closeDamage()); }
        if (!m_dragging && !m_selecting && !menuOpen()) {
            if (auto* layer = LayerShellQt::Window::get(windowHandle()))
                layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
        }
        QWidget::leaveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton) {
            QWidget::mouseReleaseEvent(event);
            return;
        }
        const bool closeRequested = m_pressClose && m_state->closeRect().contains(desktopPosition(event->position()));
        m_pressClose = false;
        m_dragging = false;
        m_selecting = false;
        unsetCursor();
        if (closeRequested)
            m_state->close();
        event->accept();
    }

    void wheelEvent(QWheelEvent* event) override {
        qreal delta = event->angleDelta().y() / 120.0;
        if (qFuzzyIsNull(delta))
            delta = event->pixelDelta().y() / 80.0;
        if (qFuzzyIsNull(delta)) {
            event->ignore();
            return;
        }
        const qreal longestSide = std::max(m_state->logicalImageSize.width(), m_state->logicalImageSize.height());
        const qreal minimumZoom = std::min<qreal>(1, 48.0 / longestSide);
        const qreal zoom = std::clamp(m_state->zoom * std::pow(1.15, delta), minimumZoom, qreal{8.0});
        const QPointF anchor = desktopPosition(event->position());
        m_state->origin = anchor - (anchor - m_state->origin) * (zoom / m_state->zoom);
        m_state->zoom = zoom;
        m_state->refresh();
        event->accept();
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Escape) {
            m_state->close();
            event->accept();
            return;
        }
        if (event->matches(QKeySequence::Copy)) {
            m_state->copy(false);
            event->accept();
            return;
        }
        if (event->matches(QKeySequence::SelectAll) && !m_state->text.text.isEmpty()) {
            m_state->select(0, m_state->text.text.size());
            event->accept();
            return;
        }
        QWidget::keyPressEvent(event);
    }

    void closeEvent(QCloseEvent* event) override {
        m_state->close();
        event->accept();
    }

  private:
    // Hover must not steal focus from the desktop behind the pin.
    // Explicit clicks opt in so Esc and Ctrl+C remain available after interaction.
    void activateKeyboard() {
        if (auto* layer = LayerShellQt::Window::get(windowHandle()))
            layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityOnDemand);
        windowHandle()->requestActivate();
        setFocus(Qt::MouseFocusReason);
    }
    bool menuOpen() const {
        const auto menus = findChildren<QMenu*>(QStringLiteral("pinTextMenu"), Qt::FindDirectChildrenOnly);
        return std::ranges::any_of(menus, &QWidget::isVisible);
    }
    void showTextMenu(QPoint globalPos) {
        if (menuOpen())
            return;
        auto* menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->setObjectName(QStringLiteral("pinTextMenu"));
        const auto state = m_state;
        const bool recognized = !state->text.text.isEmpty();
        using plasmashot::ui::uiText;
        menu->addAction(uiText("Copy"), this, [state] { state->copy(false); })->setEnabled(!state->copying && !state->selectedText().isEmpty());
        menu->addAction(uiText("Copy text"), this, [state] { state->copy(true); })->setEnabled(!state->copying && recognized);
        menu->addAction(uiText("Select all"), this, [state] { state->select(0, state->text.text.size()); })->setEnabled(recognized);
        menu->popup(globalPos);
    }
    QRect closeDamage() const {
        if (!m_screen) return {};
        return m_state->closeRect().translated(-m_screen->geometry().topLeft()).toAlignedRect().adjusted(-2, -2, 2, 2).intersected(rect());
    }
    QPointF desktopPosition(const QPointF& local) const {
        return local + (m_screen ? m_screen->geometry().topLeft() : QPoint());
    }

    void configureScreen() {
        if (!m_screen)
            return;
        resize(m_screen->geometry().size());
        winId();
        windowHandle()->setScreen(m_screen);
        if (auto* layer = LayerShellQt::Window::get(windowHandle())) {
            layer->setScreen(m_screen);
            layer->setScope(QStringLiteral("plasmashot-pin"));
            layer->setLayer(LayerShellQt::Window::LayerOverlay);
            layer->setAnchors(LayerShellQt::Window::Anchors{LayerShellQt::Window::AnchorTop} |
                              LayerShellQt::Window::AnchorBottom | LayerShellQt::Window::AnchorLeft | LayerShellQt::Window::AnchorRight);
            layer->setExclusiveZone(-1);
            layer->setMargins(QMargins());
            layer->setDesiredSize(QSize(0, 0));
            layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
            layer->setActivateOnShow(false);
            layer->setCloseOnDismissed(false);
        }
    }

    std::shared_ptr<PinState> m_state;
    QPointer<QScreen> m_screen;
    QMetaObject::Connection m_geometryConnection;
    QPointF m_dragOffset;
    QRect m_paintedBounds;
    bool m_dragging = false;
    bool m_selecting = false;
    bool m_pressClose = false;
    bool m_hoverClose = false;
};

void PinState::repaint() {
    for (const auto& surface : surfaces) {
        if (surface)
            surface->repaintImage();
    }
}

void PinState::select(int begin, int end) {
    if (anchor == begin && caret == end)
        return;
    anchor = begin;
    caret = end;
    repaint();
}

void PinState::copy(bool all) {
    const QString value = all ? text.copiedText(0, text.text.size()) : selectedText();
    if (value.isEmpty() || copying || !publish)
        return;
    copying = true;
    publish(value, [weak = weak_from_this()](const QString& error) {
        const auto state = weak.lock();
        if (!state || state->closing)
            return;
        state->copying = false;
        state->showNotice(error.isEmpty() ? plasmashot::ui::uiText("Copied") : error);
    });
}

void PinState::showNotice(const QString& message) {
    notice = message;
    repaint();
    noticeTimer.start();
}

void PinState::refresh() {
    for (const auto& surface : surfaces) {
        if (surface)
            surface->refresh();
    }
}

void PinState::close() {
    if (closing)
        return;
    closing = true;
    for (const auto& surface : surfaces) {
        if (surface)
            surface->hide();
    }
    qApp->quit();
}

bool consumeImageSource(const QString& path, const struct stat& opened) {
    if (!plasmashot::ui::isPrivateRuntimePath(path) || opened.st_uid != geteuid())
        return false;
    struct stat current {};
    const QByteArray native = QFile::encodeName(path);
    if (lstat(native.constData(), &current) != 0 || !S_ISREG(current.st_mode) || current.st_uid != geteuid() ||
        current.st_dev != opened.st_dev || current.st_ino != opened.st_ino || current.st_nlink != 1)
        return false;
    return QFile::remove(path);
}

} // namespace

QImage readPinPng(QIODevice& source, QString* error) {
    QImageReader reader(&source, "png");
    reader.setAutoTransform(true);
    const QSize imageSize = reader.size();
    if (imageSize.isEmpty() || imageSize.width() > kMaxDimension || imageSize.height() > kMaxDimension ||
        qint64(imageSize.width()) * imageSize.height() > kMaxImagePixels) {
        if (error) *error = pinText("Invalid pinned image dimensions");
        return {};
    }
    auto image = reader.read();
    if (error) *error = image.isNull() ? pinText("Unable to read pinned image") : QString{};
    return image;
}

QWidget* createPinnedImage(const QString& path, bool consumePrivateRuntimeSource, QString* error, QScreen* targetScreen, const QRect& initialGeometry) {
    if (error)
        error->clear();
    const auto fail = [error](const char* message) -> QWidget* {
        if (error)
            *error = pinText(message);
        return nullptr;
    };
    QFile source(path);
    if (!source.open(QIODevice::ReadOnly))
        return fail("Unable to open pinned image");
    struct stat opened {};
    if (fstat(source.handle(), &opened) != 0 || !S_ISREG(opened.st_mode) || opened.st_size < 1 || opened.st_size > kMaxSourceBytes)
        return fail("Invalid pinned image");
    auto image = readPinPng(source, error);
    if (image.isNull()) return nullptr;
    auto* pin = createPinnedImage(std::move(image), error, targetScreen, initialGeometry);
    if (pin && consumePrivateRuntimeSource) consumeImageSource(path, opened);
    return pin;
}

QWidget* createPinnedImage(QImage image, QString* error, QScreen* targetScreen, const QRect& initialGeometry, PinnedText text) {
    if (error) error->clear();
    if (image.isNull()) {
        if (error) *error = pinText("Invalid pinned image");
        return nullptr;
    }
    const auto screens = QGuiApplication::screens();
    if (screens.isEmpty()) {
        if (error) *error = pinText("No screen available for pinned image");
        return nullptr;
    }
    if (!screens.contains(targetScreen))
        targetScreen = QGuiApplication::screenAt(QCursor::pos());
    if (!targetScreen)
        targetScreen = QGuiApplication::primaryScreen();
    if (!targetScreen)
        targetScreen = screens.front();

    auto state = std::make_shared<PinState>();
    state->image = std::move(image);
    if (initialGeometry.isValid()) {
        state->logicalImageSize = initialGeometry.size();
        state->origin = initialGeometry.topLeft();
    } else {
        // Saved screenshots contain physical pixels but PNG need not retain Qt's
        // DPR. Start at the target output's native pixel density, then fit as needed.
        state->logicalImageSize = QSizeF(state->image.size()) / std::max<qreal>(1, targetScreen->devicePixelRatio());
        const QRect available = targetScreen->availableGeometry();
        state->zoom = std::min({qreal{1}, available.width() * 0.65 / state->logicalImageSize.width(),
                               available.height() * 0.65 / state->logicalImageSize.height()});
        state->origin = QPointF(available.center()) - QPointF(state->logicalImageSize.width(), state->logicalImageSize.height()) * (state->zoom / 2);
    }

    state->noticeTimer.setSingleShot(true);
    state->noticeTimer.setInterval(1500);
    QObject::connect(&state->noticeTimer, &QTimer::timeout, [raw = state.get()] {
        raw->notice.clear();
        raw->repaint();
    });
    if (text.publish && plasmashot::ocrSupportsPreviewSelection(text.ocr)) {
        state->publish = std::move(text.publish);
        state->recognition = std::jthread([weak = std::weak_ptr(state), image = state->image, config = std::move(text.ocr)](std::stop_token stop) {
            auto result = plasmashot::ui::recognizeLiveText(image, config, true, stop);
            if (stop.stop_requested())
                return;
            QMetaObject::invokeMethod(qApp, [weak, result = std::move(result)]() mutable {
                const auto state = weak.lock();
                // Without positioned text every drag keeps moving the pin.
                if (!state || state->closing || !result.response || !plasmashot::ocrSupportsTextLayer(result.response.results))
                    return;
                state->text = std::move(result.layout);
            }, Qt::QueuedConnection);
        });
    }

    auto* root = new PinSurface(state, targetScreen);
    state->surfaces.emplace_back(root);
    for (QScreen* screen : screens) {
        if (screen != targetScreen)
            state->surfaces.emplace_back(new PinSurface(state, screen, root));
    }
    QObject::connect(qApp, &QGuiApplication::screenAdded, root, [state, root](QScreen* screen) {
        for (const auto& existing : state->surfaces) {
            if (existing && existing->targetScreen() == screen && existing->isVisible())
                return;
        }
        auto* surface = new PinSurface(state, screen, root);
        state->surfaces.emplace_back(surface);
        surface->refresh();
        surface->show();
    });
    QObject::connect(qApp, &QGuiApplication::screenRemoved, root, [state, root](QScreen* screen) {
        const auto remaining = QGuiApplication::screens();
        if (root->targetScreen() == screen && !remaining.isEmpty()) {
            QScreen* replacement = remaining.front();
            for (const auto& surface : state->surfaces) {
                if (surface && surface != root && surface->targetScreen() == replacement)
                    surface->hide();
            }
            root->setTargetScreen(replacement);
            root->show();
        }
        for (const auto& surface : state->surfaces) {
            if (surface && surface->targetScreen() == screen)
                surface->hide();
        }
        if (!remaining.isEmpty() && !remaining.front()->geometry().intersects(state->imageRect().toAlignedRect())) {
            bool visibleOnRemaining = false;
            for (QScreen* output : remaining)
                visibleOnRemaining = visibleOnRemaining || output->geometry().intersects(state->imageRect().toAlignedRect());
            if (!visibleOnRemaining)
                state->origin = remaining.front()->geometry().topLeft() + QPoint(24, 24);
        }
        state->refresh();
    });
    state->refresh();
    for (const auto& surface : state->surfaces) {
        if (surface)
            surface->show();
    }
    return root;
}
