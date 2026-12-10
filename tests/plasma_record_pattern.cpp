// Ordinary Wayland toplevels for installed recording tests.
#include <QApplication>
#include <QElapsedTimer>
#include <QImageReader>
#include <QTextStream>
#include <QPainter>
#include <QTimer>
#include <QWidget>

class Pattern final : public QWidget {
public:
    explicit Pattern(const QString &role) : cover(role == "cover"), glass(role.startsWith("glass")) {
        setWindowTitle(QStringLiteral("HC pattern ") + role);
        // glass-decor keeps the server-side decoration and its shadow.
        if (role != "glass-decor") setWindowFlag(Qt::FramelessWindowHint);
        if (glass) setAttribute(Qt::WA_TranslucentBackground);
        resize(256, 192);
        clock.start();
        connect(&timer, &QTimer::timeout, this, [this] { update(); });
        if (!cover) timer.start(65);
    }

private:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        if (cover) {
            p.fillRect(rect(), QColor(225, 30, 160));
            return;
        }
        p.setCompositionMode(QPainter::CompositionMode_Source);
        // Glass: moving opaque bars at x < 128, straight 50 % red at 128..191 and a clear hole from 192.
        if (glass) {
            p.fillRect(128, 0, 64, height(), QColor(200, 40, 40, 128));
            p.fillRect(192, 0, width() - 192, height(), Qt::transparent);
            p.setClipRect(0, 0, 128, height());
        }
        p.fillRect(rect(), QColor(24, 48, 128));
        // The bar repeats every 128 native pixels, including inside the occluded area.
        const int shift = (clock.elapsed() / 130 % 8) * 16;
        for (int x = shift - 128; x < width(); x += 128)
            p.fillRect(x, 0, 24, height(), QColor(32, 216, 80));
        p.fillRect(0, 0, 24, 24, QColor(240, 180, 32));
    }
    bool cover, glass;
    QElapsedTimer clock;
    QTimer timer;
};

int main(int argc, char **argv) {
    if (argc == 3 && QByteArrayView(argv[1]) == "--inspect-webp") {
        QCoreApplication app(argc, argv);
        QImageReader reader(QString::fromLocal8Bit(argv[2]), "webp");
        if (!reader.supportsAnimation() || reader.imageCount() < 2) return 1;
        QTextStream out(stdout);
        for (int i = 0; i < reader.imageCount(); ++i) {
            const auto frame = reader.read().convertToFormat(QImage::Format_RGB888);
            if (frame.width() < 192 || frame.height() < 100 || reader.nextImageDelay() <= 0) return 1;
            const auto *rgb = reinterpret_cast<const char *>(frame.constScanLine(96)) + 64 * 3;
            out << frame.width() << ' ' << frame.height() << ' ' << reader.nextImageDelay() << ' '
                << QByteArray(rgb, 128 * 3).toHex() << '\n';
        }
        return 0;
    }
    QApplication app(argc, argv);
    if (argc != 2) return 2;
    const QString role = QString::fromLocal8Bit(argv[1]);
    if (role != "fullscreen" && role != "middle" && role != "cover" && role != "glass" && role != "glass-decor") return 2;
    Pattern window(role);
    if (role == "fullscreen") window.showFullScreen();
    else window.show();
    return app.exec();
}
