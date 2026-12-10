// Synthetic xdg and layer-shell clients for stock blur tests in the private compositor.
#include <KWindowEffects>
#include <LayerShellQt/Shell>
#include <LayerShellQt/Window>
#include <QApplication>
#include <QPainter>
#include <QTimer>
#include <QWindow>
#include <QWidget>

class Panel final : public QWidget {
public:
    explicit Panel(QColor fill) : fill(fill) {
        setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
        setAttribute(Qt::WA_TranslucentBackground);
    }
private:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(rect(), fill);
    }
    QColor fill;
};

int main(int argc, char **argv) {
    const bool panel = argc == 2 && qstrcmp(argv[1], "--panel") == 0;
    const bool stack = argc == 2 && qstrcmp(argv[1], "--window-stack") == 0;
    if (!panel && !stack && !(argc == 2 && qstrcmp(argv[1], "--marker") == 0)) return 2;
    if (panel) LayerShellQt::Shell::useLayerShell();
    QApplication app(argc, argv);
    if (stack) {
        Panel blur(QColor(0, 255, 0, 32)), selected(QColor(0, 0, 255, 32));
        blur.setWindowTitle(QStringLiteral("HC lower blur"));
        blur.resize(300, 180);
        blur.show();
        KWindowEffects::enableBlurBehind(blur.windowHandle(), true, QRegion(blur.rect()));
        selected.setWindowTitle(QStringLiteral("HC selected window"));
        selected.resize(100, 80);
        selected.show();
        return app.exec();
    }
    if (!panel) {
        QWidget window;
        window.setWindowTitle(QStringLiteral("HC private blur marker"));
        window.setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
        window.setStyleSheet(QStringLiteral("background: rgb(255,0,0)"));
        window.showMaximized();
        return app.exec();
    }
    Panel window(QColor(0, 200, 0, 110));
    window.resize(320, 100);
    window.winId();
    auto *surface = window.windowHandle();
    auto *layer = LayerShellQt::Window::get(surface);
    layer->setScope(QStringLiteral("panel"));
    layer->setLayer(LayerShellQt::Window::LayerTop);
    layer->setAnchors(LayerShellQt::Window::AnchorBottom);
    layer->setExclusiveZone(0);
    KWindowEffects::enableBlurBehind(surface, true, QRegion(0, 0, 320, 100));
    window.show();
    QTimer::singleShot(300, &window, [surface] { KWindowEffects::enableBlurBehind(surface, true, QRegion(0, 0, 320, 100)); });
    return app.exec();
}
