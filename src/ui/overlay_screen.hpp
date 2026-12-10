#pragma once

#include <LayerShellQt/Window>
#include <QScreen>
#include <QWidget>
#include <QWindow>

namespace hyprcapture::ui {

// Bind before show: the layer-shell surface must be created for this output.
inline void bindCaptureScreen(QWidget &widget, QScreen *screen) {
    widget.winId();
    auto *window = widget.windowHandle();
    if (!window) return;
    if (screen) window->setScreen(screen);
    if (auto *layer = LayerShellQt::Window::get(window)) {
        using Layer = LayerShellQt::Window;
        layer->setScope(QStringLiteral("hyprcapture-ui"));
        layer->setLayer(Layer::LayerOverlay);
        if (screen) layer->setScreen(screen);
        layer->setAnchors(Layer::Anchors{Layer::AnchorTop} | Layer::AnchorBottom | Layer::AnchorLeft | Layer::AnchorRight);
        layer->setMargins({});
        layer->setExclusiveZone(-1);
        layer->setKeyboardInteractivity(Layer::KeyboardInteractivityExclusive);
        layer->setActivateOnShow(true);
        layer->setDesiredSize(QSize(0, 0));
    }
}

} // namespace hyprcapture::ui
