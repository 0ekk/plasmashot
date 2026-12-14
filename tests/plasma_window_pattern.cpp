// Regular xdg-toplevels for the private installed-window capture test.
#include <KWindowEffects>
#include <QApplication>
#include <QPainter>
#include <QWidget>
#include <QWindow>

class Pattern final : public QWidget {
public:
    explicit Pattern(const QString &role) : role(role) {
        setWindowTitle(QStringLiteral("PS pattern ") + role);
        if (role != "decor") setWindowFlag(Qt::FramelessWindowHint);
        setAttribute(Qt::WA_TranslucentBackground);
        resize(256, 192);
        if (role == "top") {
            winId();
            KWindowEffects::enableBlurBehind(windowHandle(), true, QRegion(32, 32, 64, 96));
        }
    }
private:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        const bool middle = role == "middle", bottom = role == "bottom";
        const int dx = middle ? 4 : 11, dy = middle ? 4 : 7;
        const QColor even = middle ? Qt::green : bottom ? Qt::cyan : Qt::red;
        const QColor odd = middle ? Qt::yellow : bottom ? Qt::magenta : Qt::blue;
        for (int y = 0; y < height(); y += dy)
            for (int x = 0; x < width(); x += dx)
                p.fillRect(x, y, dx, dy, (x / dx + y / dy) % 2 ? odd : even);
        if (!middle && !bottom) p.fillRect(32, 32, 64, 96, Qt::transparent);
    }
    QString role;
};

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    if (argc != 2) return 2;
    const QString role = QString::fromLocal8Bit(argv[1]);
    Pattern window(role);
    if (role == "fullscreen") window.showFullScreen();
    else window.show();
    return app.exec();
}
