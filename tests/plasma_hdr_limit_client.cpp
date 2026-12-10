// A real color-managed Wayland surface, not an injected capture failure. Its
// finite BT.2020 red exceeds the half-float transport only after conversion to scRGB.
#include "color-management-client.h"
#include <LayerShellQt/Window>
#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QTimer>
#include <QWidget>
#include <QWindow>
#include <qpa/qplatformnativeinterface.h>
#include <wayland-client.h>
#include <cstring>
#include <type_traits>

struct Globals {
    wl_compositor *compositor = nullptr;
    wl_subcompositor *subcompositor = nullptr;
    wl_shm *shm = nullptr;
    wp_color_manager_v1 *color = nullptr;
};

static bool attachLimitPixel(QWindow *window) {
    auto *native = QGuiApplication::platformNativeInterface();
    if (!native) return false;
    auto *display = static_cast<wl_display *>(native->nativeResourceForIntegration("wl_display"));
    auto *parent = static_cast<wl_surface *>(native->nativeResourceForWindow("surface", window));
    if (!display || !parent) return false;
    Globals g;
    const wl_registry_listener listener{
        [](void *data, wl_registry *registry, uint32_t id, const char *name, uint32_t) {
            auto *g = static_cast<Globals *>(data);
            auto bind = [&](auto *&result, const wl_interface &iface) {
                if (!std::strcmp(iface.name, name)) result = static_cast<std::remove_reference_t<decltype(result)>>(wl_registry_bind(registry, id, &iface, 1));
            };
            bind(g->compositor, wl_compositor_interface);
            bind(g->subcompositor, wl_subcompositor_interface);
            bind(g->shm, wl_shm_interface);
            bind(g->color, wp_color_manager_v1_interface);
        }, [](void *, wl_registry *, uint32_t) {}};
    auto *registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &listener, &g);
    if (wl_display_roundtrip(display) < 0 || !g.compositor || !g.subcompositor || !g.shm || !g.color) return false;
    wl_registry_destroy(registry);
    auto *params = wp_color_manager_v1_create_parametric_creator(g.color);
    wp_image_description_creator_params_v1_set_primaries_named(params, WP_COLOR_MANAGER_V1_PRIMARIES_BT2020);
    wp_image_description_creator_params_v1_set_tf_named(params, WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_EXT_LINEAR);
    // Red code 1.0 = 4,500,000 / 80 = 56,250 in the capture's linear BT.2020
    // attachment. In scRGB its red becomes ~93,400, above finite FP16 (65,504).
    constexpr uint32_t peak = 4500000;
    wp_image_description_creator_params_v1_set_luminances(params, 0, peak, 203);
    auto *description = wp_image_description_creator_params_v1_create(params);
    static const wp_image_description_v1_listener descListener{
        [](void *, wp_image_description_v1 *, uint32_t, const char *) {},
        [](void *p, wp_image_description_v1 *, uint32_t) { *static_cast<bool *>(p) = true; }};
    bool ready = false;
    wp_image_description_v1_add_listener(description, &descListener, &ready);
    if (wl_display_roundtrip(display) < 0 || !ready) return false;
    auto *surface = wl_compositor_create_surface(g.compositor);
    wl_subcompositor_get_subsurface(g.subcompositor, surface, parent);
    auto *colorSurface = wp_color_manager_v1_get_surface(g.color, surface);
    wp_color_management_surface_v1_set_image_description(colorSurface, description, WP_COLOR_MANAGER_V1_RENDER_INTENT_RELATIVE);
    QTemporaryFile storage;
    const uint32_t red = 0xffff0000;
    if (!storage.open() || storage.write(reinterpret_cast<const char *>(&red), sizeof red) != sizeof red || !storage.flush()) return false;
    auto *pool = wl_shm_create_pool(g.shm, storage.handle(), sizeof red);
    auto *buffer = wl_shm_pool_create_buffer(pool, 0, 1, 1, sizeof red, WL_SHM_FORMAT_XRGB8888);
    wl_surface_attach(surface, buffer, 0, 0);
    wl_surface_damage(surface, 0, 0, 1, 1);
    wl_surface_commit(surface);
    wl_surface_commit(parent);
    return wl_display_roundtrip(display) >= 0;
}

int main(int argc, char **argv) {
    const auto home = qEnvironmentVariable("HOME");
    const auto runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (!home.startsWith(QDir::tempPath() + "/hc-installed-app-") || QFileInfo(home).canonicalFilePath() != home ||
        runtime != home + "/runtime" || !QFileInfo::exists(runtime + "/hc-hdr-display-ok") ||
        qEnvironmentVariable("WAYLAND_DISPLAY") != "hc-test" || !qEnvironmentVariableIsEmpty("DISPLAY") ||
        qEnvironmentVariable("DBUS_SYSTEM_BUS_ADDRESS") != "unix:path=" + home + "/no-system-bus") return 2;
    QApplication app(argc, argv);
    QWidget marker;
    marker.setFixedSize(24, 24);
    marker.setStyleSheet("background: cyan");
    marker.winId();
    auto *layer = LayerShellQt::Window::get(marker.windowHandle());
    layer->setAnchors(LayerShellQt::Window::Anchors{LayerShellQt::Window::AnchorBottom} | LayerShellQt::Window::AnchorLeft);
    layer->setLayer(LayerShellQt::Window::LayerTop);
    layer->setExclusiveZone(0);
    marker.show();
    QTimer wait;
    QObject::connect(&wait, &QTimer::timeout, &app, [&] {
        if (!marker.windowHandle()->isExposed()) return;
        wait.stop();
        if (attachLimitPixel(marker.windowHandle())) qInfo("HC_TRANSPORT_LIMIT_READY");
        else app.exit(1);
    });
    wait.start(30);
    return app.exec();
}
