// Ordinary Wayland toplevel with a fixed header and a document that changes only on wheel input.
#include <QApplication>
#include <QImage>
#include <QPainter>
#include <QScreen>
#include <QWheelEvent>
#include <QWidget>

#include <algorithm>

namespace {
constexpr QRect viewport(80, 80, 320, 240);
constexpr int header = 24, firstOffset = 192, step = 32, documentHeight = 768;

QColor tile(int x, int y, bool title, bool portrait) {
    // Four-logical-pixel tiles have integral boundaries at both 1x and 1.5x.
    quint32 key = quint32(x / 4 + 1) * 0x9e3779b1u ^ quint32(y / 4 + 1) * 0x85ebca6bu;
    key ^= key >> 16;
    key *= 0x27d4eb2du;
    key ^= key >> 15;
    if (title) return QColor(255, key & 1 ? 255 : 0, 255);
    return QColor(key & 4 ? 255 : 0, key & 8 ? 255 : 0, bool(key & 16) != portrait ? 255 : 0);
}

class Page final : public QWidget {
public:
    explicit Page(QScreen *screen) : portrait(screen->name() == "Virtual-1"),
            body(viewport.width(), documentHeight, QImage::Format_RGB32),
            banner(viewport.width(), header, QImage::Format_RGB32) {
        setWindowTitle(QStringLiteral("Private scroll document"));
        setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
        setScreen(screen);
        for (QImage *plane : {&body, &banner}) {
            QPainter p(plane);
            for (int y = 0; y < plane->height(); y += 4)
                for (int x = 0; x < plane->width(); x += 4)
                    p.fillRect(x, y, 4, 4, tile(x, y, plane == &banner, portrait));
        }
    }
protected:
    void wheelEvent(QWheelEvent *event) override {
        const int dy = event->angleDelta().y() ? event->angleDelta().y() : event->pixelDelta().y();
        if (dy == 0) return;
        offset = std::clamp(offset + (dy < 0 ? step : -step), 0, documentHeight - viewport.height() + header);
        ++events;
        event->accept();
        update(viewport);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), Qt::darkGray);
        p.drawImage(viewport.topLeft(), banner);
        const QRect content = viewport.adjusted(0, header, 0, 0);
        p.drawImage(content, body, QRect(QPoint(0, offset), content.size()));
        qInfo("PS_SCROLL_PAGE events=%d offset=%d", events, offset);
    }
private:
    bool portrait;
    QImage body, banner;
    int offset = firstOffset, events = 0;
};

bool verify(const QString &path, bool portrait, int minimum, int maximum) {
    const QImage image(path);
    const qreal scale = portrait ? 1.5 : 1.;
    const QSize expected(qRound(viewport.width() * scale), qRound((viewport.height() + maximum - minimum) * scale));
    if (image.size() != expected) {
        qCritical() << "Unexpected stitched PNG size" << image.size() << "expected" << expected;
        return false;
    }
    for (int y = 0; y < image.height(); ++y) {
        const int ly = int(y / scale);
        const bool title = ly < header;
        for (int x = 0; x < image.width(); ++x) {
            const auto color = tile(int(x / scale), title ? ly : ly - header + minimum, title, portrait);
            const auto actual = image.pixelColor(x, y);
            if (actual.alpha() != 255 || qAbs(actual.red() - color.red()) > 2 || qAbs(actual.green() - color.green()) > 2 ||
                qAbs(actual.blue() - color.blue()) > 2) {
                qCritical() << "Incorrect native document pixel" << QPoint(x, y) << "expected" << color << "actual" << actual;
                return false;
            }
        }
    }
    qInfo() << "Verified every native PNG pixel and one fixed header" << expected << "document offsets" << minimum << maximum;
    return true;
}
}

int main(int argc, char **argv) {
    if (argc == 6 && QByteArrayView(argv[1]) == "--verify") {
        QCoreApplication app(argc, argv);
        const auto args = app.arguments();
        bool lowOk, highOk;
        const int low = args[3].toInt(&lowOk), high = args[4].toInt(&highOk);
        return (args[2] == "wide" || args[2] == "portrait") && lowOk && highOk && low >= 0 && high >= low &&
            high <= documentHeight - viewport.height() + header && verify(args[5], args[2] == "portrait", low, high) ? 0 : 1;
    }
    QApplication app(argc, argv);
    if (argc != 2 || app.screens().size() != 2) return 1;
    const QString name = QString::fromLocal8Bit(argv[1]);
    if (name != "wide" && name != "portrait") return 1;
    for (auto *screen : app.screens()) {
        if (screen->name() == (name == "portrait" ? "Virtual-1" : "Virtual-0")) {
            Page page(screen);
            page.showFullScreen();
            return app.exec();
        }
    }
    return 1;
}
