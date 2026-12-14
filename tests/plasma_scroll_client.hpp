// Run a user action before the GUI thread accepts a real worker match.
class BeforeScrollMatch final : public QObject {
public:
    std::function<void()> action;
protected:
    bool eventFilter(QObject *receiver, QEvent *event) override {
        if (action && event->type() == QEvent::MetaCall && dynamic_cast<EditorScroll *>(receiver))
            std::exchange(action, {})();
        return false;
    }
};

// Drive the real editor connection against a deterministic private frame source.
static void exerciseScrollClient(QApplication &app, int wire, bool windowHdr) {
    const QRect local(120, 140, 320, 240);
    const QRect roi = local.translated(-800, 0);
    const int step = 32;
    QImage document(local.width(), local.height() + 2 * step, QImage::Format_RGBA8888);
    QRandomGenerator random(36);
    for (int y = 0; y < document.height(); ++y) {
        for (int x = 0; x < document.width(); ++x) {
            const uint value = random.generate();
            document.setPixelColor(x, y, QColor(value & 255, (value >> 8) & 255, (value >> 16) & 255, x < 8 ? 128 : 255));
        }
    }
    const auto source = [&](int offset) {
        auto sdr = document.copy(QRect(QPoint(0, offset), local.size()));
        auto hdr = windowHdr ? ui::sdrToHdr(sdr, 203.f).convertToFormat(QImage::Format_RGBA16FPx4) : QImage{};
        return EditorFrame{"Wide", roi, sdr, hdr, windowHdr, 203.f, {}};
    };
    const auto next = [&](const char *expected) {
        std::optional<ipc::Packet> packet;
        require(QTest::qWaitFor([&] { packet = ipc::receive(wire, true); return packet.has_value(); }, 5000), expected);
        if (packet->message.value("kind") != QLatin1String(expected))
            qFatal("Expected %s, received %s", expected, qPrintable(packet->message.value("kind").toString()));
        return *packet;
    };
    for (auto *screen : app.screens()) {
        QImage display(screen->size(), QImage::Format_RGBA8888);
        display.fill(Qt::black);
        if (screen->name() == "Wide") {
            QPainter paint(&display);
            paint.setCompositionMode(QPainter::CompositionMode_Source);
            paint.drawImage(local.topLeft(), source(0).sdr);
        }
        const auto linear = windowHdr && screen->name() == "Wide" ? ui::sdrToHdr(display, 203.f).convertToFormat(QImage::Format_RGBA16FPx4) : QImage{};
        require(ipc::sendFrame(wire, {screen->name(), screen->geometry(), display, linear, !linear.isNull(), 203.f, {}}), "Send the frozen output");
    }
    require(ipc::send(wire, {{"kind", "ready"}, {"count", int(app.screens().size())}, {"scrolling", true},
                              {"windowPicking", windowHdr}, {"hdrOutputChoices", windowHdr}}), "Negotiate scrolling");
    if (windowHdr) {
        next("list-windows");
        require(ipc::sendWindowTargets(wire, {{1, roi, "Document", false}}), "Offer one window");
    }
    next("opened");
    QWidget *picker = nullptr;
    for (auto *w : app.topLevelWidgets()) if (w->objectName() == "plasmaScreen-Wide") picker = w;
    require(picker && picker->isVisible(), "Show the frozen Wide output");
    if (windowHdr) {
        QTest::mouseClick(picker, Qt::LeftButton, Qt::NoModifier, local.center());
        require(next("capture-window").message.value("id").toInt() == 1, "Select the independent window");
        require(ipc::sendFrame(wire, source(0)), "Return the native linear window");
    } else {
        QTest::mousePress(picker, Qt::LeftButton, Qt::NoModifier, local.topLeft());
        QTest::mouseRelease(picker, Qt::LeftButton, Qt::NoModifier, local.topLeft() + QPoint(local.width(), local.height()));
    }
    require(QTest::qWaitFor([&] { return picker->findChild<AnnotationEditor *>(); }), "Open the annotation editor");
    auto *edit = picker->findChild<AnnotationEditor *>();
    const auto clean = edit->resultImage();
    require(clean.size() == local.size(), "Keep the native crop size");
    auto *canvas = edit->findChild<QWidget *>("annotationCanvas");
    edit->findChild<QAbstractButton *>("annotationTool1")->click();
    const auto origin = edit->canvasGeometry().center();
    QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, origin - QPoint(24, 14));
    QTest::mouseMove(canvas, origin + QPoint(24, 14));
    QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, origin + QPoint(24, 14));
    const auto ink = edit->resultImage();
    require(ink != clean, "Draw an editable reference annotation");
    const auto click = [&](const char *name) {
        for (auto *button : picker->findChildren<QAbstractButton *>(name)) {
            if (!button->isVisible() || !button->isEnabled()) continue;
            require(picker->childAt(button->mapTo(picker, button->rect().center())) == button, name);
            QTest::mouseClick(button, Qt::LeftButton);
            return;
        }
        qFatal("Missing active button %s", name);
    };
    const auto begin = [&] {
        click("annotationMore");
        click("plasmaScrollingScreenshot");
        const auto command = next("scroll-start").message;
        require(ipc::readGeometry(command) == roi && command.value("output") == "Wide", "Use the original global ROI after moving the panel");
        require(command.value("linear").toBool() == windowHdr && command.value("window").toInt() == (windowHdr ? 1 : 0) &&
                command.contains("window") == windowHdr, "Preserve the chosen source and color plane");
        require(ipc::send(wire, {{"kind", "scroll-started"}}), "Acknowledge start");
        next("scroll-pull");
    };
    begin();
    require(ipc::send(wire, {{"kind", "scroll-error"}, {"error", "Window changed"}}), "Simulate a lost target");
    require(QTest::qWaitFor([&] { return edit->isVisible(); }) && edit->resultImage() == ink, "Restore the edit after failure");
    begin();
    click("scrollCaptureCancel");
    require(ipc::sendFrame(wire, source(step)), "Deliver the frame already in flight on Cancel");
    next("scroll-stop");
    require(ipc::send(wire, {{"kind", "scroll-stopped"}}), "Acknowledge Cancel");
    require(QTest::qWaitFor([&] { return edit->isVisible(); }) && edit->resultImage() == ink, "Restore the annotated frozen crop");
    begin();
    BeforeScrollMatch barrier;
    barrier.action = [&] { click("scrollCaptureCancel"); };
    app.installEventFilter(&barrier);
    require(ipc::sendFrame(wire, source(step)), "Start matching an overlapping frame");
    next("scroll-stop");
    require(!barrier.action, "Cancel before the queued match can update the editor");
    app.removeEventFilter(&barrier);
    require(ipc::send(wire, {{"kind", "scroll-stopped"}}), "Acknowledge Cancel during matching");
    require(QTest::qWaitFor([&] { return edit->isVisible(); }) && edit->resultImage() == ink, "Discard the cancelled worker result");
    edit->undo();
    require(edit->resultImage() == clean, "Keep undo history after Cancel");
    edit->redo();
    require(edit->resultImage() == ink, "Keep redo history after Cancel");
    begin();
    require(ipc::sendFrame(wire, source(step)), "Supply an overlapping frame");
    next("scroll-pull");
    click("scrollCaptureFinish");
    require(ipc::sendFrame(wire, source(step)), "Deliver the outstanding frame captured before Finish");
    next("scroll-pull");
    require(ipc::sendFrame(wire, source(2 * step)), "Capture the last scroll that occurred before Finish");
    next("scroll-stop");
    require(ipc::send(wire, {{"kind", "scroll-stopped"}}), "Acknowledge Finish");
    require(QTest::qWaitFor([&] { return edit->isVisible(); }), "Return the stitched image to the editor");
    const auto stitched = edit->resultImage();
    require(stitched.size() == document.size() && stitched.copy(clean.rect()) == ink, "Keep native size and anchored ink after Finish");
    edit->undo();
    require(edit->resultImage().copy(clean.rect()) == clean, "Undo the anchored annotation on the stitched image");
    edit->redo();
    click("plasmaCopy");
    const auto copy = next("copy");
    const auto png = QImage::fromData(ipc::readSealed(copy.fd.fileDescriptor(), ipc::maxPngBytes), "PNG");
    require(png.size() == document.size() && png.convertToFormat(stitched.format()) == stitched, "Copy the entire native stitched result");
    require(png.pixelColor(2, png.height() - 4).alpha() == 128, "Keep alpha in newly appended rows");
    if (windowHdr) require(ipc::isSealedHeic(copy.heic.fileDescriptor()), "Keep the independent linear plane for HEIC Copy");
    else require(png.pixelColor(40, png.height() - 4) == document.pixelColor(40, document.height() - 4), "Copy original appended pixels");
    require(ipc::send(wire, {{"kind", "result"}, {"error", ""}}), "Acknowledge Copy");
    require(QTest::qWaitFor([&] { return !picker->isVisible(); }), "Close after explicit Copy");
}
