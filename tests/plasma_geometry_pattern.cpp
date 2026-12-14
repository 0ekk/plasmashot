// Asymmetric tiles identify the output, upright axes and exact native crop edges.
#include "plasma_geometry_pattern.hpp"
#include <LayerShellQt/Shell>
#include <LayerShellQt/Window>
#include <QApplication>
#include <QPainter>
#include <QScreen>
#include <QWidget>
#include <QWindow>
#include <memory>
#include <vector>

namespace {
class Pattern final : public QWidget {
public:
    explicit Pattern(QScreen *screen) : portrait(screen->name() == "Virtual-1") {
        setWindowFlags(Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput);
        setGeometry(screen->geometry());
        winId();
        windowHandle()->setScreen(screen);
        auto *layer = LayerShellQt::Window::get(windowHandle());
        layer->setScreen(screen);
        layer->setScope(QStringLiteral("geometry-pattern"));
        layer->setLayer(LayerShellQt::Window::LayerBackground);
        layer->setAnchors(LayerShellQt::Window::Anchors{LayerShellQt::Window::AnchorLeft} | LayerShellQt::Window::AnchorRight |
                          LayerShellQt::Window::AnchorTop | LayerShellQt::Window::AnchorBottom);
        layer->setExclusiveZone(-1);
        layer->setDesiredSize({0, 0});
    }
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        for (int y = 0; y < height(); y += 12)
            for (int x = 0; x < width(); x += 16)
                painter.fillRect(x, y, 16, 12, geometryTile(x / 16, y / 12, portrait));
    }
private:
    const bool portrait;
};

bool matches(QColor actual, QColor expected) {
    return actual.alpha() == expected.alpha() && (!expected.alpha() ||
        (qAbs(actual.red() - expected.red()) <= 2 && qAbs(actual.green() - expected.green()) <= 2 &&
         qAbs(actual.blue() - expected.blue()) <= 2));
}

bool verifyComposite(const QString &path) {
    const QImage image(path);
    // The portrait output starts 480 logical pixels left and 96 above the landscape output.
    const QRect portrait(0, 0, 720, 960), wide(720, 144, 1440, 1080);
    if (image.size() != portrait.united(wide).size()) {
        qCritical() << "Unexpected combined display PNG size" << image.size();
        return false;
    }
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            QColor expected = Qt::transparent;
            if (portrait.contains(x, y)) expected = geometryTile(x / 24, y / 18, true);
            else if (wide.contains(x, y)) expected = geometryTile((x - wide.x()) / 24, (y - wide.y()) / 18, false);
            if (!matches(image.pixelColor(x, y), expected)) {
                qCritical() << "Incorrect combined PNG pixel at" << QPoint(x, y) << "expected" << expected << "got" << image.pixelColor(x, y);
                return false;
            }
        }
    }
    qInfo() << "Verified combined display pixels and transparent gaps" << image.size();
    return true;
}

bool verify(const QString &path, bool portrait, bool fullscreen) {
    const QImage image(path);
    // Portrait starts at (385,553) * 1.5 and reaches the bottom-right edge.
    // The reverse drag on the wide monitor reaches its top-left edge.
    const QRect native = fullscreen ? QRect(QPoint(), portrait ? QSize(720, 960) : QSize(960, 720))
                                    : portrait ? QRect(577, 829, 143, 131) : QRect(0, 0, 131, 141);
    if (image.size() != native.size()) {
        qCritical() << "Unexpected native PNG size" << image.size() << "expected" << native.size();
        return false;
    }
    const QSize block = portrait ? QSize(24, 18) : QSize(16, 12);
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const auto expected = geometryTile((native.x() + x) / block.width(), (native.y() + y) / block.height(), portrait);
            const auto actual = image.pixelColor(x, y);
            if (!matches(actual, expected)) {
                qCritical() << "Incorrect PNG pixel at" << QPoint(x, y) << "expected" << expected << "got" << actual;
                return false;
            }
        }
    }
    qInfo() << "Verified all PNG pixels in native output rectangle" << native;
    return true;
}
}

int main(int argc, char **argv) {
    if (argc == 3 && QByteArrayView(argv[1]) == "--verify-composite") {
        QCoreApplication app(argc, argv);
        return verifyComposite(QString::fromLocal8Bit(argv[2])) ? 0 : 1;
    }
    if (argc == 4 && (QByteArrayView(argv[1]) == "--verify" || QByteArrayView(argv[1]) == "--verify-fullscreen")) {
        QCoreApplication app(argc, argv);
        const QByteArrayView which(argv[2]);
        return (which == "portrait" || which == "wide") && verify(QString::fromLocal8Bit(argv[3]), which == "portrait", QByteArrayView(argv[1]) == "--verify-fullscreen") ? 0 : 1;
    }
    LayerShellQt::Shell::useLayerShell();
    QApplication app(argc, argv);
    if (argc != 1 || app.screens().size() != 2) return 1;
    std::vector<std::unique_ptr<Pattern>> windows;
    for (auto *screen : app.screens()) {
        windows.push_back(std::make_unique<Pattern>(screen));
        windows.back()->show();
    }
    return app.exec();
}
