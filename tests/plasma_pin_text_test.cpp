// Recognized text on a desktop pin: drag on text selects it, drag elsewhere moves the pin, and only Ctrl+C
// or the context menu publish text. Uses the local Tesseract adapter on resources/ocr-probe.png ("OCR 123").
#include "ui/pinned_image.hpp"

#include <QApplication>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QProcess>
#include <QStandardPaths>
#include <QTest>
#include <QWidget>
#include <QWindow>

#include <cstdio>
#include <cstdlib>
#include <memory>

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "pin text test: %s\n", message);
        std::exit(1);
    }
}
void mouse(QWidget* target, QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons buttons) {
    QMouseEvent event(type, at, at, button, buttons, Qt::NoModifier);
    QApplication::sendEvent(target, &event);
}
void hover(QWidget* target, QPointF at) { mouse(target, QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton); }
void drag(QWidget* target, QPointF from, QPointF to) {
    mouse(target, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    mouse(target, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
    mouse(target, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
}
void key(QWidget* target, int code) {
    QKeyEvent press(QEvent::KeyPress, code, Qt::ControlModifier);
    QApplication::sendEvent(target, &press);
}
bool textCursor(QWidget* pin, QPointF at) {
    hover(pin, at);
    return pin->cursor().shape() == Qt::IBeamCursor;
}
QMenu* openMenu(QWidget* pin, QPointF at) {
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); // A closed menu deletes itself later.
    mouse(pin, QEvent::MouseButtonPress, at, Qt::RightButton, Qt::RightButton);
    mouse(pin, QEvent::MouseButtonRelease, at, Qt::RightButton, Qt::NoButton);
    auto* menu = pin->findChild<QMenu*>(QStringLiteral("pinTextMenu"));
    require(menu && menu->actions().size() == 3, "right-click on text opens Copy, Copy text and Select all");
    return menu;
}
} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    require(argc == 2, "usage: plasmashot-plasma-pin-text-test ocr-probe.png");
    QProcess languages;
    languages.start(QStringLiteral("tesseract"), {QStringLiteral("--list-langs")});
    if (QStandardPaths::findExecutable(QStringLiteral("tesseract")).isEmpty() || !languages.waitForFinished(5000) ||
        !QString::fromUtf8(languages.readAllStandardOutput()).split('\n').contains(QStringLiteral("eng"))) {
        std::puts("SKIP: pin text test requires Tesseract with eng language data");
        return 77;
    }
    const QImage source(QString::fromLocal8Bit(argv[1]));
    require(!source.isNull(), "read OCR probe");

    plasmashot::OcrConfig config;
    config.mode = "text_layer";
    config.languages = "eng";
    QStringList published;
    QString reply;
    PinnedText text{config, [&](const QString& value, plasmashot::ui::TextCopyResult done) {
        published << value;
        done(reply);
    }};
    // Twice the image's pixel size, so text positions pass through the pin's zoom.
    const QRect geometry(60, 40, source.width() * 2, source.height() * 2);
    QString error;
    std::unique_ptr<QWidget> pin(createPinnedImage(source, &error, nullptr, geometry, std::move(text)));
    require(pin && error.isEmpty(), "create pin with selectable text");

    // The background recognition replaces the move cursor with a text cursor on glyphs only.
    QPointF first;
    require(QTest::qWaitFor([&] {
        for (int y = geometry.top() + 2; y < geometry.bottom(); y += 3)
            for (int x = geometry.left() + 2; x < geometry.right(); x += 3)
                if (textCursor(pin.get(), QPointF(x, y))) {
                    first = QPointF(x, y);
                    return true;
                }
        return false;
    }, 30000), "recognized text under the pointer");
    while (textCursor(pin.get(), first - QPointF(1, 0))) first -= QPointF(1, 0);
    const QPointF blank(geometry.left() + 3, geometry.top() + 3);
    require(!textCursor(pin.get(), blank), "the image margin keeps the move cursor");

    const QRect before = pin->windowHandle()->mask().boundingRect();
    drag(pin.get(), first, QPointF(geometry.right() - 3, first.y()));
    require(pin->windowHandle()->mask().boundingRect() == before, "a drag that starts on text does not move the pin");
    require(published.isEmpty(), "selecting alone publishes nothing");
    key(pin.get(), Qt::Key_C);
    require(published == QStringList{QStringLiteral("OCR 123")}, "Ctrl+C publishes the dragged line");

    QMouseEvent doubleClick(QEvent::MouseButtonDblClick, first + QPointF(4, 0), first + QPointF(4, 0), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(pin.get(), &doubleClick);
    mouse(pin.get(), QEvent::MouseButtonRelease, first + QPointF(4, 0), Qt::LeftButton, Qt::NoButton);
    auto* menu = openMenu(pin.get(), first + QPointF(4, 0));
    require(menu->actions()[0]->isEnabled(), "Copy is enabled for a selection");
    menu->actions()[0]->trigger();
    menu->close();
    require(published.size() == 2 && published.last() == QStringLiteral("OCR"), "double-click selects a word and Copy publishes it");

    reply = QStringLiteral("denied");
    key(pin.get(), Qt::Key_A);
    key(pin.get(), Qt::Key_C);
    require(published.size() == 3 && published.last() == QStringLiteral("OCR 123"), "Ctrl+A selects all recognized text");
    reply.clear();
    menu = openMenu(pin.get(), first + QPointF(4, 0));
    require(menu->actions()[1]->isEnabled(), "a rejected copy can be retried");
    menu->actions()[1]->trigger();
    menu->close();
    require(published.size() == 4 && published.last() == QStringLiteral("OCR 123"), "Copy text publishes all recognized text");

    drag(pin.get(), blank, blank + QPointF(30, 20));
    require(pin->windowHandle()->mask().boundingRect().topLeft() == before.topLeft() + QPoint(30, 20), "a drag on blank space moves the pin");
    key(pin.get(), Qt::Key_C);
    require(published.size() == 4, "moving the pin clears the selection");
    require(textCursor(pin.get(), first + QPointF(30, 20)), "recognized text moves with the pin");

    std::puts("pin text tests passed");
    return 0;
}
