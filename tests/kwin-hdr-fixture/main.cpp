// A headless instance of the installed KWin compositor. Only the output device
// is a test double. Its socket and D-Bus service belong to the private fixture.
#include <compositor.h>
#include <core/outputbackend.h>
#include <core/session.h>
#include <effect/effecthandler.h>
#include <main.h>
#include <wayland/display.h>
#include <wayland_server.h>
#include <QDir>
#include <QFileInfo>
#include <QtPlugin>

Q_IMPORT_PLUGIN(KWinIntegrationPlugin)

std::unique_ptr<KWin::OutputBackend> makeVirtualHdrDisplay();

class FixtureApplication final : public KWin::Application {
public:
    FixtureApplication(int &argc, char **argv) : Application(argc, argv) {}
    void performStartup() override {
        createOptions();
        createGpuManager();
        if (!outputBackend()->initialize()) qFatal("Could not initialize the virtual output");
        createInput();
        createInputMethod();
        createTabletModeManager();
        createA11yManager();
        auto *compositor = KWin::Compositor::create();
        compositor->createRenderer();
        createWorkspace();
        createScene();
        createPlugins();
        compositor->start();
        if (!KWin::waylandServer()->start()) qFatal("Could not start isolated Wayland display");
    }
    ~FixtureApplication() override {
        setTerminating();
        if (!KWin::Compositor::self()) {
            delete KWin::waylandServer();
            return;
        }
        destroyPlugins();
        if (KWin::effects) KWin::effects->unloadAllEffects();
        KWin::Compositor::self()->stop();
        destroyWorkspace();
        destroyInputMethod();
        destroyCompositor();
        destroyScene();
        destroyInput();
        delete KWin::waylandServer();
    }
};

int main(int argc, char **argv) {
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    const QString home = qEnvironmentVariable("HOME");
    // The launcher supplies a fresh temporary home, a directory inside it for
    // Wayland sockets and its own session bus. No login seat or parent display.
    if (argc != 1 || home.isEmpty() || !QDir::isAbsolutePath(home) ||
        QFileInfo(runtime).canonicalFilePath() != QFileInfo(home).canonicalFilePath() + "/runtime" ||
        !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") || !qEnvironmentVariableIsEmpty("DISPLAY") ||
        qEnvironmentVariableIsEmpty("DBUS_SESSION_BUS_ADDRESS") ||
        qEnvironmentVariable("DBUS_SYSTEM_BUS_ADDRESS") != "unix:path=" + home + "/no-system-bus") {
        qCritical("The HDR fixture requires a private runtime directory and private bus");
        return 1;
    }
    // KWin's software render device uses Mesa and udmabuf. An explicit empty
    // render-node list prevents enumeration of hardware display devices.
    qputenv("KWIN_RENDER_NODES", "");
    qputenv("KWIN_COMPOSE", "O2");
    qputenv("KWIN_FORCE_OWN_QPA", "1");
    qputenv("QT_QPA_PLATFORM", "wayland-org.kde.kwin.qpa");
    KWin::Application::setupLocalizedString();
    FixtureApplication app(argc, argv);
    KWin::Application::createAboutData();
    app.setProperty("hcIsolatedHdrFixture", true);
    app.setConfig(KSharedConfig::openConfig(QStringLiteral("kwinrc"), KConfig::SimpleConfig));
    app.setSupportsGlobalShortcuts(false);
#if KWIN_BUILD_ACTIVITIES
    app.setUseKActivities(false);
#endif
    app.setSession(KWin::Session::create(KWin::Session::Type::Noop));
    app.setOutputBackend(makeVirtualHdrDisplay());
    auto *server = KWin::WaylandServer::create();
    if (!server->display()->addSocketName(QStringLiteral("hc-test")) || !server->init()) return 1;
    QObject::connect(&app, &KWin::Application::workspaceCreated, server, &KWin::WaylandServer::initWorkspace);
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.remove("QT_QPA_PLATFORM");
    environment.insert("WAYLAND_DISPLAY", "hc-test");
    app.setProcessStartupEnvironment(environment);
    app.start();
    return app.exec();
}
