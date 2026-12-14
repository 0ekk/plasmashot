#include "plasma/editor.hpp"
#include "plasma/output_preferences.hpp"
#include "plasma/shortcut_settings.hpp"
#include "ui/annotation_editor.hpp"
#include "ui/hdr_image.hpp"
#include "ui/hdr_backdrop.hpp"
#include "ui/live_text_layer.hpp"
#include "ui/result_thumbnail.hpp"
#include <QDialogButtonBox>
#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QColorSpace>
#include <QWindow>
#include <QComboBox>
#include <QFileDialog>
#include <QFile>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QSlider>
#include <QThreadPool>
#include <QWheelEvent>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <algorithm>

using namespace plasmashot::plasma;

namespace {
QList<EditorFrame> frames(bool haveHdr = true) {
    QList<EditorFrame> result;
    for (auto *screen : QApplication::screens()) {
        const bool hdr = screen->name() == "Portrait";
        const auto size = screen->size() * (hdr ? 1.5 : 1.0);
        QImage sdr(size, QImage::Format_RGB32);
        for (int y = 0; y < size.height(); ++y) {
            auto *row = reinterpret_cast<QRgb *>(sdr.scanLine(y));
            for (int x = 0; x < size.width(); ++x) row[x] = qRgb(x % 251, y % 251, hdr ? 201 : 19);
        }
        QImage linear;
        if (hdr && haveHdr) {
            linear = QImage(size, QImage::Format_RGBA16FPx4);
            linear.setColorSpace(QColorSpace::SRgbLinear);
            linear.fill(QColor::fromRgbF(1, 1, 1));
        }
        result.append({screen->name(), screen->geometry(), sdr, linear, hdr, hdr ? 220.0f : 180.0f,
                       hdr && !haveHdr ? QStringLiteral("No native frame") : QString{}});
    }
    return result;
}
QWidget *overlay(const char *name) {
    for (auto *w : QApplication::topLevelWidgets())
        if (w->isVisible() && w->objectName() == QStringLiteral("plasmaScreen-") + QLatin1String(name)) return w;
    return nullptr;
}
void clickDisplayOption(QWidget *picker, const QString &label) {
    auto *options = picker->findChild<QAbstractButton *>("plasmaWindowOptions");
    QVERIFY(options && options->isVisible());
    QTest::mouseClick(options, Qt::LeftButton);
    for (auto *button : picker->findChildren<QAbstractButton *>()) {
        if (button->accessibleName() != label || !button->isVisible()) continue;
        QVERIFY(button->isEnabled());
        QCOMPARE(picker->childAt(button->mapTo(picker, button->rect().center())), button);
        QTest::mouseClick(button, Qt::LeftButton);
        return;
    }
    QFAIL(qPrintable(label));
}
void drag(QWidget *w, QPoint start, QPoint end) {
    QTest::mousePress(w, Qt::LeftButton, Qt::NoModifier, start);
    QMouseEvent up(QEvent::MouseButtonRelease, QPointF(end), QPointF(w->mapToGlobal(end)), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(w, &up);
}
}

class PlasmaEditorTest : public QObject {
    Q_OBJECT
private slots:
    void init() { QTest::failOnWarning(QRegularExpression("^Missing icon ")); }

    void initTestCase() {
        QCOMPARE(QApplication::screens().size(), 2);
        QVERIFY(std::ranges::any_of(QApplication::screens(), [](const auto *s) { return s->geometry().x() < 0; }));
    }
    void scriptShot_data() {
        QTest::addColumn<QString>("target");
        QTest::addColumn<bool>("edit");
        for (auto target : {"region", "window", "fullscreen"}) {
            QTest::newRow(target) << QString(target) << false;
            QTest::newRow(qPrintable(QString(target) + "-edit")) << QString(target) << true;
        }
    }
    void scriptShot() {
        QFETCH(QString, target);
        QFETCH(bool, edit);
        EditorSession session;
        session.setScriptShot(plasmashot::parseCaptureMode(target.toStdString()), edit);
        auto input = frames();
        const auto &display = *std::ranges::find(input, QStringLiteral("Portrait"), &EditorFrame::name);
        session.setWindowTargets({{1, display.logicalGeometry, "Test window", true}});
        session.setPinSupported(true);
        session.setOutputPreferencesSupported(true);
        QSignalSpy shots(&session, &EditorSession::shotPngRequested), exports(&session, &EditorSession::exportRequested);
        QSignalSpy windows(&session, &EditorSession::windowCaptureRequested);
        QVERIFY(session.open(input));
        auto *picker = overlay("Portrait");
        QVERIFY(picker);
        const auto *notice = picker->findChild<QLabel *>("plasmaShotNotice");
        QVERIFY(notice && notice->isVisible() && notice->text().contains("requesting script"));
        QVERIFY(!picker->findChild<AnnotationEditor *>() && shots.isEmpty() && windows.isEmpty());
        const auto choose = [&] {
            if (target != "fullscreen") QTest::keyClick(picker, Qt::Key_F);
            if (target == "fullscreen") {
                QKeyEvent repeat(QEvent::KeyPress, Qt::Key_F, Qt::NoModifier, "f", true);
                QApplication::sendEvent(picker, &repeat);
                drag(picker, {40, 80}, {160, 160});
                QVERIFY(shots.isEmpty() && !picker->findChild<AnnotationEditor *>());
                QTest::keyClick(picker, Qt::Key_F);
            } else if (target == "window") {
                drag(picker, {40, 80}, {160, 160});
                QVERIFY(windows.isEmpty() && shots.isEmpty());
                QTest::mouseClick(picker, Qt::LeftButton, Qt::NoModifier, {60, 80});
                QCOMPARE(windows.count(), 1);
                QCOMPARE(windows.takeFirst().front().toInt(), 1);
                QVERIFY(shots.isEmpty());
                session.completeWindow(display, {});
            } else drag(picker, {40, 80}, {160, 160});
        };
        choose();
        auto expected = target == "region" ? display.sdr.copy(60, 120, 180, 120) : display.sdr;
        if (edit) {
            QVERIFY(shots.isEmpty());
            QTest::keyClick(picker, Qt::Key_Return);
            QVERIFY(shots.isEmpty() && !picker->findChild<QPushButton *>("plasmaFinish"));
            auto *editor = picker->findChild<AnnotationEditor *>();
            QVERIFY(editor && !picker->findChild<QPushButton *>("plasmaCopy") && !picker->findChild<QPushButton *>("plasmaSave"));
            editor->reselectRequested();
            QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QVERIFY(notice->isVisible() && shots.isEmpty());
            choose();
            editor = picker->findChild<AnnotationEditor *>();
            QVERIFY(editor);
            auto *canvas = editor->findChild<QWidget *>("annotationCanvas");
            auto *rectangle = editor->findChild<QAbstractButton *>("annotationTool1");
            QVERIFY(canvas && rectangle);
            const auto unmarked = editor->resultImage();
            QCOMPARE(unmarked, expected.convertToFormat(unmarked.format()));
            rectangle->click();
            const auto center = editor->canvasGeometry().center();
            QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, center - QPoint(10, 8));
            QTest::mouseMove(canvas, center + QPoint(10, 8));
            QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, center + QPoint(10, 8));
            const auto marked = editor->resultImage();
            QVERIFY(marked != unmarked);
            QCOMPARE(marked.size(), expected.size());
            expected = marked;
            auto *send = picker->findChild<QPushButton *>("plasmaSendPng");
            QVERIFY(send && send->isVisible() && send->text().isEmpty() && !send->icon().isNull());
            QCOMPARE(send->toolTip(), QStringLiteral("Send"));
            QCOMPARE(send->accessibleName(), QStringLiteral("Send"));
            send->click();
            send->click();
        }
        QCOMPARE(shots.count(), 1);
        QCOMPARE(qvariant_cast<QImage>(shots.first().first()), expected);
        QVERIFY(exports.isEmpty());
        session.cancel();
        QTest::keyClick(picker, Qt::Key_F);
        QCOMPARE(shots.count(), 1);
    }
    void outputMetadata_data() {
        QTest::addColumn<bool>("dynamic");
        QTest::addColumn<QString>("scope");
        QTest::addColumn<QString>("expected");
        QTest::newRow("one-window-on-current-display") << true << QString("current") << QString("Writer_Notes.png");
        QTest::newRow("two-windows-across-displays") << true << QString("all") << QString("fullscreen_fullscreen.png");
        QTest::newRow("focused-window-on-other-display") << false << QString("region") << QString("Viewer_Chart.png");
    }
    void outputMetadata() {
        QFETCH(bool, dynamic);
        QFETCH(QString, scope);
        QFETCH(QString, expected);
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const auto config = qgetenv("XDG_CONFIG_HOME");
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(home.path()));
        {
            QSettings settings(home.filePath("plasmashot.ini"), QSettings::IniFormat);
            settings.setValue("Capture/dynamic_window_metadata", dynamic);
            settings.setValue("Capture/save_dir", home.path());
            settings.setValue("Capture/filename_template", "{window_class}_{window_title}.png");
        }
        EditorSession session;
        qputenv("XDG_CONFIG_HOME", config);
        const auto input = frames(false);
        QList<WindowTarget> targets;
        for (const auto &display : input) {
            const bool wide = display.name == "Wide";
            targets.append({int(targets.size()) + 1, display.logicalGeometry, wide ? "Notes" : "Chart", false, wide ? "Writer" : "Viewer", !wide});
        }
        session.setWindowTargets(targets);
        session.setOutputPreferencesSupported(true);
        QSignalSpy exports(&session, &EditorSession::exportRequested);
        QVERIFY(session.open(input));
        auto *picker = overlay("Wide");
        QVERIFY(picker);
        if (scope == "region") drag(picker, {30, 70}, {210, 170});
        else if (scope == "current") QTest::keyClick(picker, Qt::Key_F);
        else clickDisplayOption(picker, "All displays");
        if (auto *consent = picker->findChild<QPushButton *>("plasmaContinueSdr"); consent && consent->isVisible()) consent->click();
        auto *save = picker->findChild<QPushButton *>("plasmaSave");
        QVERIFY(save && save->isEnabled());
        save->click();
        QCOMPARE(exports.count(), 1);
        QCOMPARE(qvariant_cast<EditorExport>(exports.front().front()).path, home.filePath(expected));
    }
    void hdrOutputChoice_data() {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<bool>("visible");
        QTest::addColumn<bool>("negotiated");
        QTest::addColumn<QString>("clipboardFormat");
        QTest::newRow("hidden-sdr") << QString("sdr") << false << true << QString("heic");
        QTest::newRow("hidden-hdr") << QString("hdr") << false << true << QString("heic");
        QTest::newRow("explicit-format") << QString("hdr") << true << true << QString("heic");
        QTest::newRow("configured-sdr-copy") << QString("hdr") << true << true << QString("sdr");
        QTest::newRow("legacy-effect") << QString("hdr") << true << false << QString("heic");
    }
    void hdrOutputChoice() {
        const bool encoder = plasmashot::ui::hdrHeicAvailable();
        QFETCH(QString, mode);
        QFETCH(bool, visible);
        QFETCH(bool, negotiated);
        QFETCH(QString, clipboardFormat);
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const auto config = qgetenv("XDG_CONFIG_HOME");
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(home.path()));
        {
            QSettings settings(home.filePath("plasmashot.ini"), QSettings::IniFormat);
            settings.beginGroup("Capture");
            settings.setValue("screenshot_mode", mode);
            settings.setValue("show_hdr_control", visible);
            settings.setValue("hdr_clipboard_format", clipboardFormat);
            settings.setValue("show_thumbnail", false);
        }
        EditorSession session;
        qputenv("XDG_CONFIG_HOME", config);
        session.setHdrOutputSupported(negotiated);
        QSignalSpy exports(&session, &EditorSession::exportRequested);
        QVERIFY(session.open(frames()));
        auto *picker = overlay("Portrait");
        QVERIFY(picker);
        drag(picker, {50, 60}, {270, 200});
        auto *format = picker->findChild<QComboBox *>("plasmaFormat");
        auto *copy = picker->findChild<QPushButton *>("plasmaCopy");
        QVERIFY(copy);
        QCOMPARE(bool(format), encoder && visible);
        if (format) QVERIFY(format->isVisible());
        const bool needsConsent = !encoder && mode == "hdr" && negotiated && clipboardFormat == "heic";
        QCOMPARE(copy->isEnabled(), !needsConsent);
        if (needsConsent) {
            copy->click();
            QCOMPARE(exports.count(), 0);
            auto *consent = picker->findChild<QPushButton *>("plasmaContinueSdr");
            QVERIFY(consent && consent->isVisible());
            consent->click();
        }
        const bool initialHdr = encoder && mode == "hdr";
        if (format) QCOMPARE(format->currentData().toBool(), initialHdr);
        const auto checkCopy = [&](bool hdr) {
            const bool expected = hdr && negotiated && clipboardFormat == "heic";
            QCOMPARE(copy->toolTip(), QString(expected ? "Copy as HDR HEIC" : "Copy as SDR PNG") + " (Ctrl+C)");
            copy->click();
            QCOMPARE(exports.count(), 1);
            const auto request = qvariant_cast<EditorExport>(exports.takeFirst().front());
            QVERIFY(!request.sdr.isNull());
            QCOMPARE(!request.hdr.isNull(), expected);
            session.complete("Retry");
        };
        checkCopy(initialHdr);
        if (encoder && visible) {
            format->setCurrentIndex(format->findData(!initialHdr));
            checkCopy(!initialHdr);
            format->setCurrentIndex(format->findData(initialHdr));
            checkCopy(initialHdr);
        }
    }
    void linearHdrWatermark() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QImage stamp(2, 1, QImage::Format_RGBA8888);
        stamp.setPixelColor(0, 0, QColor(255, 255, 255));
        stamp.setPixelColor(1, 0, QColor(255, 0, 0, 128));
        plasmashot::CaptureDefaults defaults;
        defaults.watermark = directory.filePath("stamp.png").toStdString();
        QVERIFY(stamp.save(QString::fromStdString(defaults.watermark)));
        defaults.watermarkWidth = "2px";
        defaults.watermarkPosition = plasmashot::WatermarkPosition::UpLeft;
        defaults.watermarkOffset = "1 0";
        QImage hdr(4, 1, QImage::Format_RGBA16FPx4);
        hdr.setColorSpace(QColorSpace::SRgbLinear);
        auto *channels = reinterpret_cast<qfloat16 *>(hdr.bits());
        for (int x = 0; x < hdr.width(); ++x) {
            for (int c = 0; c < 3; ++c) channels[4*x+c] = qfloat16(4.f);
            channels[4*x+3] = qfloat16(1.f);
        }
        QImage sdr(4, 1, QImage::Format_RGB32);
        sdr.fill(Qt::black);
        applyPlasmaWatermark(sdr, hdr, 160.f, defaults);
        QCOMPARE(hdr.format(), QImage::Format_RGBA16FPx4);
        QCOMPARE(hdr.colorSpace(), QColorSpace(QColorSpace::SRgbLinear));
        const auto *pixels = reinterpret_cast<const qfloat16 *>(hdr.constBits());
        for (int c = 0; c < 3; ++c) {
            QCOMPARE(float(pixels[c]), 4.f);
            QCOMPARE(float(pixels[4+c]), 2.f); // 160-nit white in 80-nit scRGB units.
            const float expected = 4.f * (127.f/255.f) + (c == 0 ? 2.f * (128.f/255.f) : 0.f);
            QVERIFY(std::abs(float(pixels[8+c]) - expected) < .004f);
            QCOMPARE(float(pixels[12+c]), 4.f);
        }
        QCOMPARE(sdr.pixelColor(2, 0), QColor(128, 0, 0));
    }
    void publishedThumbnailActions() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QFile saved(directory.filePath("out.png"));
        QVERIFY(saved.open(QIODevice::WriteOnly));
        QCOMPARE(saved.write("published"), 9);
        saved.close();
        QPixmap pixels(160, 80);
        pixels.fill(Qt::green);
        ResultThumbnail result(pixels, saved.fileName(), {}, {}, 100);
        QSignalSpy requests(&result, &ResultThumbnail::publishedActionRequested);
        QSignalSpy clipboard(QApplication::clipboard(), &QClipboard::dataChanged);
        result.setPublishedActions(true, false);
        result.show();
        QApplication::processEvents();
        const auto button = [&](const QString &name) -> QPushButton * {
            for (auto *b : result.findChildren<QPushButton *>()) if (b->text() == name) return b;
            return nullptr;
        };
        auto *copy = button("Copy image");
        auto *remove = button("Delete");
        QVERIFY(copy && remove);
        copy->click();
        copy->click();
        QCOMPARE(requests.size(), 1);
        QCOMPARE(requests.last().front().value<ResultThumbnail::PublishedAction>(), ResultThumbnail::PublishedAction::Copy);
        QVERIFY(!result.isEnabled());
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(&result, &leave);
        QTest::qWait(200);
        QVERIFY(result.isVisible());
        result.setPublishedActions(false, true);
        result.completePublishedAction({});
        QVERIFY(result.isEnabled() && result.isVisible());
        QCOMPARE(remove->text(), QStringLiteral("Restore clipboard"));
        remove->click();
        QCOMPARE(requests.size(), 2);
        QCOMPARE(requests.last().front().value<ResultThumbnail::PublishedAction>(), ResultThumbnail::PublishedAction::Delete);
        const auto error = QStringLiteral("<b>Clipboard busy</b>");
        result.completePublishedAction(error);
        auto *status = result.findChild<QLabel *>("thumbnailActionError");
        QVERIFY(status && status->isVisible() && result.isEnabled());
        QCOMPARE(status->textFormat(), Qt::PlainText);
        QCOMPARE(status->text(), error);
        result.setPublishedActions(true, false);
        QCOMPARE(remove->text(), QStringLiteral("Delete"));
        remove->click();
        QCOMPARE(requests.size(), 3);
        result.completePublishedAction({});
        QVERIFY(!result.isVisible());
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), QByteArray("published"));
        QCOMPARE(clipboard.size(), 0);
    }
    void finishPreferences_data() {
        QTest::addColumn<bool>("save");
        QTest::addColumn<bool>("copy");
        QTest::newRow("save-and-copy") << true << true;
        QTest::newRow("save-only") << true << false;
        QTest::newRow("copy-only") << false << true;
        QTest::newRow("preview-only") << false << false;
    }
    void finishPreferences() {
        QFETCH(bool, save);
        QFETCH(bool, copy);
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const auto config = qgetenv("XDG_CONFIG_HOME");
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(home.path()));
        {
            QSettings settings(home.filePath("plasmashot.ini"), QSettings::IniFormat);
            settings.setValue("Capture/save", save);
            settings.setValue("Capture/clipboard", copy);
            settings.setValue("Capture/save_dir", home.filePath("Output folder"));
            settings.setValue("Capture/filename_template", "{window_class}_{window_title}.png");
        }
        EditorSession session;
        qputenv("XDG_CONFIG_HOME", config);
        auto input = frames();
        const auto wide = std::ranges::find_if(input, [](const auto &f) { return f.name == "Wide"; });
        session.setWindowTargets({{1, wide->logicalGeometry, "Notes", false, "Editor"}});
        session.setOutputPreferencesSupported(true);
        QSignalSpy exports(&session, &EditorSession::exportRequested);
        QVERIFY(session.open(input));
        auto *picker = overlay("Wide");
        QTest::mouseClick(picker, Qt::LeftButton, Qt::NoModifier, {210, 170});
        session.completeWindow(*wide, {});
        auto *editor = picker->findChild<AnnotationEditor *>();
        QVERIFY(editor);
        auto *finish = editor->findChild<QPushButton *>("plasmaFinish");
        auto *more = editor->findChild<QAbstractButton *>("annotationMore");
        QVERIFY(finish && more && !finish->isVisible());
        more->click();
        auto *saveAs = editor->findChild<QPushButton *>("plasmaSaveAs");
        QVERIFY(saveAs && saveAs->isVisible());
        saveAs->click();
        auto *dialog = picker->findChild<QFileDialog *>();
        QVERIFY(dialog && dialog->isVisible());
        QCOMPARE(dialog->selectedFiles(), QStringList{home.filePath("Output folder/Editor_Notes.png")});
        dialog->reject();
        editor->findChild<QPushButton *>("plasmaSave")->click();
        QCOMPARE(exports.count(), 1);
        auto request = qvariant_cast<EditorExport>(exports.back().front());
        QCOMPARE(request.action, EditorAction::Save);
        QVERIFY(!request.copyOnSave);
        QCOMPARE(request.path, home.filePath("Output folder/Editor_Notes.png"));
        session.complete("Retry");
        if (save) QTest::keyClick(editor, copy ? Qt::Key_Return : Qt::Key_Enter);
        else { more->click(); QVERIFY(finish->isVisible()); QTest::mouseClick(finish, Qt::LeftButton); }
        QCOMPARE(exports.count(), 2);
        request = qvariant_cast<EditorExport>(exports.back().front());
        QCOMPARE(request.action, save ? EditorAction::Save : copy ? EditorAction::Copy : EditorAction::Preview);
        QCOMPARE(request.copyOnSave, save && copy);
        QVERIFY(request.defaults.mode == plasmashot::CaptureMode::Window);
        QCOMPARE(request.metadata.windowTitle, std::string("Notes"));
        QCOMPARE(request.metadata.windowClass, std::string("Editor"));
        QTest::keyClick(picker, Qt::Key_Return);
        QCOMPARE(exports.count(), 2);
        if (save && copy) {
            session.complete("Clipboard unavailable", true);
            QVERIFY(!finish->isEnabled());
            auto *status = picker->findChild<QLabel *>("plasmaStatus");
            QVERIFY(status->isVisible() && status->text().contains("saved") && status->text().contains("Clipboard unavailable"));
        }
    }
    void outputActions() {
        EditorSession ui;
        QList<EditorExport> requests;
        connect(&ui, &EditorSession::exportRequested, this, [&](const auto &r) { requests.append(r); });
        QSignalSpy finished(&ui, &EditorSession::finished);
        QString error;
        const auto input = frames();
        QVERIFY2(ui.open(input, &error), qPrintable(error));
        auto *w = overlay("Portrait");
        QVERIFY(w);
        QCOMPARE(w->windowHandle()->screen()->name(), QStringLiteral("Portrait"));
        drag(w, {40, 44}, {-30, -100});
        auto *copy = w->findChild<QPushButton *>("plasmaCopy");
        auto *save = w->findChild<QPushButton *>("plasmaSave");
        auto *saveAs = w->findChild<QPushButton *>("plasmaSaveAs");
        auto *pin = w->findChild<QAbstractButton *>("annotationPin");
        QVERIFY(copy && save && saveAs && pin);
        QVERIFY(pin->isHidden() && !pin->isEnabled());
        auto *editor = w->findChild<AnnotationEditor *>();
        QSignalSpy pinned(editor, &AnnotationEditor::pinRequested);
        QTest::keyClick(editor, Qt::Key_P);
        QTest::keyClick(editor, Qt::Key_P, Qt::ControlModifier);
        QCOMPARE(pinned.count(), 0);
        QSignalSpy clipboard(QApplication::clipboard(), &QClipboard::dataChanged);
        QVERIFY(copy->toolTip().endsWith(" (Ctrl+C)") && save->toolTip().endsWith(" (Ctrl+S)"));
        w->activateWindow();
        QTRY_VERIFY(w->isActiveWindow());
        QTest::keyClick(editor, Qt::Key_C, Qt::ControlModifier); // The default copy key presses Copy.
        QCOMPARE(requests.size(), 1);
        QCOMPARE(requests.back().action, EditorAction::Copy);
        ui.complete("Clipboard busy");
        requests.clear();
        copy->click();
        QCOMPARE(requests.size(), 1);
        QCOMPARE(requests.back().action, EditorAction::Copy);
        QCOMPARE(requests.back().output, QStringLiteral("Portrait"));
        QCOMPARE(requests.back().sdr.size(), QSize(60, 66));
        QCOMPARE(requests.back().sdr.pixel(59, 65), qRgb(59, 65, 201));
        QVERIFY(requests.back().path.isEmpty() && requests.back().hdr.isNull());
        ui.complete("Clipboard busy");
        QCOMPARE(w->findChild<QLabel *>("plasmaStatus")->text(), QStringLiteral("Clipboard busy"));
        // Attach a real vector annotation and retain it through a cancelled chooser and a failed save.
        auto *canvas = editor->findChild<QWidget *>("annotationCanvas");
        auto *rectangle = editor->findChild<QAbstractButton *>("annotationTool1");
        QVERIFY(canvas && rectangle);
        rectangle->click();
        const QRect shown = editor->canvasGeometry();
        QVERIFY(shown.isValid());
        const QPoint p = shown.center();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, p - QPoint(9, 8));
        QTest::mouseMove(canvas, p + QPoint(10, 8));
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, p + QPoint(10, 8));
        auto marked = editor->resultImage();
        QVERIFY(marked != requests.back().sdr);
        const bool haveHeic = plasmashot::ui::hdrHeicAvailable();
        if (!haveHeic) {
            QVERIFY(!save->isEnabled() && !saveAs->isEnabled());
            w->findChild<QPushButton *>("plasmaContinueSdr")->click();
        }
        w->findChild<QAbstractButton *>("annotationMore")->click();
        QVERIFY(saveAs->isVisible());
        saveAs->click();
        auto *dialog = w->findChild<QFileDialog *>();
        QVERIFY(dialog && dialog->isVisible());
        dialog->reject();
        QCOMPARE(finished.count(), 0);
        QCOMPARE(requests.size(), 1);
        QCOMPARE(editor->resultImage(), marked);
        save->click();
        QCOMPARE(requests.size(), 2);
        const auto &r = requests.back();
        QCOMPARE(r.action, EditorAction::Save);
        QVERIFY(!r.replaceConfirmed);
        QCOMPARE(!r.hdr.isNull(), haveHeic);
        QVERIFY(r.path.startsWith(QStandardPaths::writableLocation(QStandardPaths::PicturesLocation) + "/Screenshots/"));
        QVERIFY(r.path.endsWith(haveHeic ? ".heic" : ".png") && !QFile::exists(r.path));
        QCOMPARE(r.sdr, marked);
        if (haveHeic) {
            QCOMPARE(r.hdr.size(), marked.size());
            const auto source = std::ranges::find_if(input, [](const auto &f) { return f.name == "Portrait"; });
            const auto base = source->hdr.copy(0, 0, 60, 66);
            QCOMPARE(r.hdr, editor->resultImageOn(base, 220));
            QVERIFY(r.hdr != editor->resultImageOn(base, 203));
            // A changed ink white invalidates cached PQ strokes even for the same display and frame.
            for (const float white : {203.0F, 220.0F}) {
                const auto preview = editor->pqPreviewFrameRendererOn(base, 220, false, white)();
                QCOMPARE(preview.pixels, plasmashot::ui::hdrToPq10(editor->resultImageOn(base, white), nullptr, 220));
            }
            const auto adjustment = editor->cropAdjustmentRenderer(source->hdr, base, {10, 14}, 220);
            QVERIFY(adjustment);
            const auto full = adjustment();
            QCOMPARE(full.copy(QRect(QPoint(10, 14), base.size())), r.hdr.convertToFormat(full.format()));
            QCOMPARE(full.pixelColor(0, 0), source->hdr.pixelColor(0, 0));
            QVERIFY(!editor->externalImagePresentation()); // Offscreen QPA retains the SDR canvas.
        }
        ui.complete("Destination full");
        QCOMPARE(editor->resultImage(), marked);
        auto *format = w->findChild<QComboBox *>("plasmaFormat");
        QCOMPARE(bool(format), haveHeic);
        if (format) format->setCurrentIndex(format->findData(false));
        save->click();
        QVERIFY(requests.back().path.endsWith(".png") && requests.back().hdr.isNull());
        QCOMPARE(clipboard.count(), 0);
        ui.complete({});
        QCOMPARE(finished.count(), 1);
        QVERIFY(!w->isVisible());
    }
    void shortcutSettings() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const auto config = qgetenv("XDG_CONFIG_HOME");
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(home.path()));
        const auto path = home.filePath("plasmashot/editor.ini");
        QCOMPARE(AnnotationEditor::settingsPath(), path);
        {
            QSettings settings(path, QSettings::IniFormat);
            settings.setValue("Shortcuts/rectangle", "S");
            settings.setValue("color", "#00ff00");
        }
        std::unique_ptr<QDialog> dialog(plasmashot::plasma::createShortcutSettings());
        const auto edit = [&](const char *id) { return dialog->findChild<QKeySequenceEdit *>(QStringLiteral("shortcut_") + id); };
        auto *status = dialog->findChild<QLabel *>("shortcutStatus");
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        QVERIFY(edit("rectangle") && edit("copy") && status && buttons && dialog->findChild<QPushButton *>("shortcutGlobal"));
        QCOMPARE(edit("rectangle")->keySequence(), QKeySequence("S"));
        QCOMPARE(edit("redo")->keySequence(), QKeySequence::fromString("X, Ctrl+Shift+Z, Ctrl+Y", QKeySequence::PortableText));
        // A recorded key leaves the action that had it.
        dialog->show();
        QVERIFY(QTest::qWaitForWindowExposed(dialog.get()));
        edit("pen")->setFocus();
        QTest::keyClick(edit("pen"), Qt::Key_S);
        QTRY_COMPARE(edit("rectangle")->keySequence(), QKeySequence());
        QCOMPARE(edit("pen")->keySequence(), QKeySequence("S"));
        QCOMPARE(status->text(), "S was removed from Rectangle.");
        // Esc stays with the editor, and each key is one alternative.
        edit("copy")->setKeySequence(QKeySequence::fromString("Esc, Ctrl+Insert", QKeySequence::PortableText));
        Q_EMIT edit("copy")->editingFinished();
        QCOMPARE(edit("copy")->keySequence(), QKeySequence(Qt::CTRL | Qt::Key_Insert));
        QCOMPARE(status->text(), "Esc, Enter and Return cannot be changed.");
        edit("undo")->clear();
        buttons->button(QDialogButtonBox::Save)->click();
        QCOMPARE(dialog->result(), int(QDialog::Accepted));
        {
            QSettings settings(path, QSettings::IniFormat);
            settings.beginGroup("Shortcuts");
            QCOMPARE(settings.childKeys().size(), 4);
            settings.endGroup();
            const auto keys = AnnotationEditor::loadShortcuts(settings);
            QCOMPARE(keys["pen"], QList<QKeySequence>{QKeySequence("S")});
            QVERIFY(keys["rectangle"].isEmpty() && keys["undo"].isEmpty());
            QCOMPARE(keys["copy"], QList<QKeySequence>{QKeySequence(Qt::CTRL | Qt::Key_Insert)});
            QCOMPARE(keys["redo"].size(), 3);
            QCOMPARE(settings.value("color").toString(), "#00ff00");
        }
        // Restoring the defaults removes the group and keeps the other settings.
        dialog.reset(plasmashot::plasma::createShortcutSettings());
        dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::RestoreDefaults)->click();
        QCOMPARE(dialog->findChild<QKeySequenceEdit *>("shortcut_rectangle")->keySequence(), QKeySequence("R"));
        dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click();
        qputenv("XDG_CONFIG_HOME", config);
        QSettings settings(path, QSettings::IniFormat);
        QVERIFY(!settings.childGroups().contains("Shortcuts"));
        QCOMPARE(settings.value("color").toString(), "#00ff00");
    }

    void shortcutSettingsKeepCapture() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const auto config = qgetenv("XDG_CONFIG_HOME");
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(home.path()));
        EditorSession session;
        QSignalSpy finished(&session, &EditorSession::finished);
        QVERIFY(session.open(frames(false)));
        auto *window = overlay("Wide");
        drag(window, {110, 120}, {310, 220});
        auto *editor = window->findChild<AnnotationEditor *>();
        QVERIFY(editor);
        const QRect panel = window->geometry();
        // More → Shortcuts opens the settings inside the editor surface; the capture stays open behind them.
        editor->findChild<QAbstractButton *>("plasmaShortcuts")->click();
        auto *edit = window->findChild<QKeySequenceEdit *>("shortcut_copy");
        auto *dialog = window->findChild<QDialog *>();
        QVERIFY(edit && dialog && edit->isVisible() && edit->window() == window && !editor->isVisible());
        dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Cancel)->click();
        QTRY_VERIFY(!window->findChild<QKeySequenceEdit *>());
        qputenv("XDG_CONFIG_HOME", config);
        QVERIFY(editor->isVisible());
        QCOMPARE(window->geometry(), panel);
        QCOMPARE(finished.count(), 0);
    }

    void iconToolbar() {
        EditorSession session;
        session.setPinSupported(true);
        session.setOutputPreferencesSupported(true);
        QVERIFY(session.open(frames(false)));
        auto *window = overlay("Wide");
        drag(window, {110, 120}, {310, 220});
        auto *editor = window->findChild<AnnotationEditor *>();
        QVERIFY(editor);
        const auto find = [&](const char *name) { return editor->findChild<QAbstractButton *>(QString::fromLatin1(name)); };
        auto *pin = find("annotationPin"), *save = find("plasmaSave"), *copy = find("plasmaCopy");
        auto *more = find("annotationMore"), *width = find("annotationWidthTrigger");
        QVERIFY(pin && save && copy && more && width);
        // Every toolbar action is an icon. Pin, Save and Copy end the toolbar, Copy last.
        for (auto *button : {pin, save, copy, more, width}) {
            QVERIFY2(button->isVisible() && button->parentWidget() == editor->toolbarWidget(), qPrintable(button->objectName()));
            QVERIFY2(!button->icon().isNull() && button->width() == 28, qPrintable(button->objectName()));
        }
        QVERIFY(save->text().isEmpty() && copy->text().isEmpty());
        QVERIFY(more->x() < pin->x() && pin->x() < save->x() && save->x() < copy->x());
        QCOMPARE(pin->toolTip(), QStringLiteral("Pin (P)"));
        QCOMPARE(width->toolTip(), QStringLiteral("Width"));
        QCOMPARE(save->toolTip(), QStringLiteral("Save (Ctrl+S)"));
        QVERIFY(copy->toolTip().startsWith("Copy as "));
        QCOMPARE(save->accessibleName(), QStringLiteral("Save"));
        QCOMPARE(copy->accessibleName(), QStringLiteral("Copy"));
        // Hovering shows the label inside the editor surface.
        const QPoint center = save->rect().center();
        QHelpEvent hover(QEvent::ToolTip, center, save->mapToGlobal(center));
        QApplication::sendEvent(save, &hover);
        const auto labels = editor->findChildren<QLabel *>();
        QVERIFY(std::ranges::any_of(labels, [](QLabel *l) { return l->isVisible() && l->text() == "Save (Ctrl+S)"; }));
        // More lists the host actions by frequency, before Clear, Fit and Reselect.
        QTest::mouseClick(more, Qt::LeftButton);
        std::vector<QAbstractButton *> menu;
        for (const char *name : {"plasmaSaveAs", "plasmaAdjustCrop", "plasmaFinish", "plasmaShortcuts", "annotationClear", "annotationFit", "annotationReselect"}) {
            auto *button = find(name);
            QVERIFY2(button && button->isVisible() && !button->icon().isNull(), name);
            QVERIFY2(button->parentWidget()->objectName() == "annotationMorePanel", name);
            menu.push_back(button);
        }
        QVERIFY(std::ranges::is_sorted(menu, {}, [](QAbstractButton *b) { return b->x(); }));
        for (auto *button : {menu[0], menu[1], menu[2], menu[3]}) QVERIFY(button->text().isEmpty() && !button->toolTip().isEmpty());
        QCOMPARE(menu[0]->toolTip(), QStringLiteral("Save As"));    }
    void pinAnnotatedPreview_data() {
        QTest::addColumn<bool>("lostHdr");
        QTest::newRow("negative-origin") << false;
        QTest::newRow("fractional-with-consent") << true;
    }
    void pinAnnotatedPreview() {
        QFETCH(bool, lostHdr);
        EditorSession session;
        session.setPinSupported(true);
        QSignalSpy exports(&session, &EditorSession::exportRequested);
        QSignalSpy finished(&session, &EditorSession::finished);
        QVERIFY(session.open(frames(false)));
        auto *window = overlay(lostHdr ? "Portrait" : "Wide");
        drag(window, {110, 120}, {310, 220});
        auto *editor = window->findChild<AnnotationEditor *>();
        window->activateWindow();
        QTRY_VERIFY(window->isActiveWindow());
        auto *pin = editor->findChild<QAbstractButton *>("annotationPin");
        QVERIFY(pin);
        if (lostHdr) {
            QVERIFY(!pin->isEnabled());
            QTest::keyClick(editor, Qt::Key_P);
            QVERIFY(exports.isEmpty());
            window->findChild<QPushButton *>("plasmaContinueSdr")->click();
        }
        QVERIFY2(pin->isEnabled() && pin->isVisible(), "The advertised Pin action must be on the toolbar");
        QCOMPARE(pin->parentWidget(), editor->toolbarWidget());
        QCOMPARE(window->childAt(pin->mapTo(window, pin->rect().center())), pin);
        const auto original = editor->resultImage();
        const auto preview = editor->canvasGeometry();
        auto *canvas = editor->findChild<QWidget *>("annotationCanvas");
        editor->findChild<QAbstractButton *>("annotationTool1")->click();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, preview.center() - QPoint(25, 10));
        QTest::mouseMove(canvas, preview.center() + QPoint(18, 12));
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, preview.center() + QPoint(18, 12));
        const auto marked = editor->resultImage();
        QVERIFY(marked != original);
        QTest::keyClick(editor, Qt::Key_P);
        QCOMPARE(exports.size(), 1);
        auto request = qvariant_cast<EditorExport>(exports.front().front());
        QCOMPARE(request.action, EditorAction::Pin);
        QCOMPARE(request.sdr, marked);
        QCOMPARE(request.pinGeometry, QRect(editor->mapToGlobal(preview.topLeft()), preview.size()));
        QVERIFY(request.hdr.isNull() && request.displays.isEmpty() && request.path.isEmpty());
        if (lostHdr) QVERIFY(request.sdr.size() != request.pinGeometry.size());
        QVERIFY(finished.isEmpty() && !editor->isEnabled());
        session.complete("Could not open pin");
        QVERIFY(editor->isEnabled() && window->isVisible());
        QCOMPARE(window->findChild<QLabel *>("plasmaStatus")->text(), QStringLiteral("Could not open pin"));
        QTest::mouseClick(pin, Qt::LeftButton);
        QCOMPARE(exports.size(), 2);
        QCOMPARE(qvariant_cast<EditorExport>(exports.back().front()).sdr, marked);
        session.complete({});
        QCOMPARE(finished.size(), 1);
        QVERIFY(!window->isVisible());
    }
    void fusionPicking() {
        auto input = frames();
        auto wide = std::ranges::find_if(input, [](const auto &f) { return f.name == "Wide"; });
        wide->logicalGeometry.moveTopLeft({1250, -90}); // Qt and KWin can use different global origins.
        const QPoint origin = wide->logicalGeometry.topLeft();
        EditorSession session;
        session.setWindowTargets({{8, QRect(origin + QPoint(-25, 55), QSize(150, 140)), "Front", true},
                                  {6, QRect(origin + QPoint(25, 65), QSize(210, 180)), "Behind", false},
                                  {9, QRect(10, 10, 20, 20), "Other screen", false}});
        QSignalSpy requests(&session, &EditorSession::windowCaptureRequested);
        QVERIFY(session.open(input));
        auto *picker = overlay("Wide");
        const QPoint overlap(80, 100);
        const auto click = [&] { QTest::mouseClick(picker, Qt::LeftButton, Qt::NoModifier, overlap); };
        const auto wheel = [&](int angle) {
            QWheelEvent e(overlap, picker->mapToGlobal(overlap), {}, {0, angle}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(picker, &e);
        };
        click();
        QCOMPARE(requests.count(), 1);
        QCOMPARE(requests.back().at(0).toInt(), 8);
        QVERIFY(QStringList({"white", "black"}).contains(requests.back().at(1).toString()));
        QCOMPARE(requests.back().at(2).toBool(), true);
        QCOMPARE(requests.back().at(3).toBool(), true);
        click();
        QTest::keyClick(overlay("Portrait"), Qt::Key_F);
        QCOMPARE(requests.count(), 1);
        QVERIFY(!picker->findChild<AnnotationEditor *>() && !overlay("Portrait")->findChild<AnnotationEditor *>());
        session.completeWindow({}, "Window closed");
        const auto labels = picker->findChildren<QLabel *>();
        QVERIFY(std::ranges::any_of(labels, [](auto *l) { return l->isVisible() && l->text().contains("Window closed"); }));
        wheel(-120);
        click();
        QCOMPARE(requests.count(), 2);
        QCOMPARE(requests.back().at(0).toInt(), 6);
        session.completeWindow({}, "Try again");
        wheel(120);
        click();
        QCOMPARE(requests.count(), 3);
        QCOMPARE(requests.back().at(0).toInt(), 8);
        session.completeWindow({}, "Try again");
        drag(picker, overlap, overlap + QPoint(33, 47));
        auto *editor = picker->findChild<AnnotationEditor *>();
        QVERIFY(editor);
        QCOMPARE(editor->resultImage().convertToFormat(wide->sdr.format()), wide->sdr.copy(QRect(overlap, QSize(33, 47))));
        editor->reselectRequested();
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTest::mouseClick(picker, Qt::LeftButton, Qt::NoModifier, {480, 440});
        editor = picker->findChild<AnnotationEditor *>();
        QVERIFY(editor);
        QCOMPARE(editor->resultImage().convertToFormat(wide->sdr.format()), wide->sdr);
        QCOMPARE(requests.count(), 3);
    }
    void keyboardWindowConfirmation() {
        const auto input = frames();
        const auto wide = std::ranges::find_if(input, [](const auto &f) { return f.name == "Wide"; });
        const QRect bounds(wide->logicalGeometry.topLeft() + QPoint(180, 100), QSize(100, 90));
        EditorSession session;
        session.setWindowTargets({{10, bounds, "Front", false}, {20, bounds, "Back", false}});
        QSignalSpy requests(&session, &EditorSession::windowCaptureRequested);
        QVERIFY(session.open(input));
        auto *picker = overlay("Wide");
        auto *peer = overlay("Portrait");
        const QPoint pos(215, 140);
        QTest::mouseMove(picker, pos);
        QTest::keyClick(picker, Qt::Key_Return);
        QCOMPARE(requests.count(), 1);
        QCOMPARE(requests.back().front().toInt(), 10);
        QTest::keyClick(picker, Qt::Key_Return);
        QCOMPARE(requests.count(), 1);
        session.completeWindow({}, "Try again");
        QWheelEvent wheel(pos, picker->mapToGlobal(pos), {}, {0, -120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(picker, &wheel);
        // KWin can give an exclusive layer on another output the keyboard focus.
        QTest::keyClick(peer, Qt::Key_Enter, Qt::KeypadModifier);
        QCOMPARE(requests.count(), 2);
        QCOMPARE(requests.back().front().toInt(), 20);
        session.completeWindow({}, "Try again");
        QTest::mouseMove(picker, {100, 300});
        QTest::keyClick(picker, Qt::Key_Return);
        QVERIFY(!picker->findChild<AnnotationEditor *>() && requests.count() == 2);
    }
    void standaloneWindowSettings_data() {
        QTest::addColumn<QString>("background");
        QTest::addColumn<bool>("border");
        QTest::addColumn<bool>("shadow");
        QTest::newRow("transparent-without-shadow") << QStringLiteral("transparent") << true << false;
        QTest::newRow("real-without-border") << QStringLiteral("real") << false << true;
        QTest::newRow("white-without-decorations") << QStringLiteral("white") << false << false;
        QTest::newRow("black-with-decorations") << QStringLiteral("black") << true << true;
    }
    void standaloneWindowSettings() {
        QFETCH(QString, background);
        QFETCH(bool, border);
        QFETCH(bool, shadow);
        const QString path = QDir(qEnvironmentVariable("XDG_CONFIG_HOME")).filePath("plasmashot.ini");
        {
            QSettings settings(path, QSettings::IniFormat);
            settings.beginGroup("Capture");
            settings.setValue("fusion_mode", false);
            settings.setValue("window_background", background);
            settings.setValue("window_border", border ? "keep" : "remove");
            settings.setValue("window_shadow", shadow ? "keep" : "remove");
            settings.setValue("capture_fullscreen_clients_as_monitor", true);
        }
        EditorSession session;
        QVERIFY(QFile::remove(path));
        const auto input = frames();
        const auto wide = std::ranges::find_if(input, [](const auto &f) { return f.name == "Wide"; });
        const QPoint origin = wide->logicalGeometry.topLeft();
        session.setWindowTargets({{1, QRect(origin + QPoint(100, 200), QSize(170, 100)), "Window", false},
                                  {2, wide->logicalGeometry, "Fullscreen", true}});
        QSignalSpy requests(&session, &EditorSession::windowCaptureRequested);
        QVERIFY(session.open(input));
        auto *picker = overlay("Wide");
        const QPoint at(140, 245);
        QTest::mouseClick(picker, Qt::LeftButton, Qt::NoModifier, at);
        QVERIFY(requests.isEmpty() && !picker->findChild<AnnotationEditor *>());
        auto *toggle = picker->findChild<QAbstractButton *>("plasmaWindowMode");
        QVERIFY(toggle && toggle->isVisible());
        QTest::mouseClick(toggle, Qt::LeftButton);
        QVERIFY(toggle->isChecked());
        QTest::mouseClick(picker, Qt::LeftButton, Qt::NoModifier, at);
        QCOMPARE(requests.count(), 1);
        QCOMPARE(requests.front(), QVariantList({1, background, border, shadow}));
        session.completeWindow({}, "Closed");
        QTest::mouseMove(picker, {500, 340});
        QTest::keyClick(picker, Qt::Key_Return);
        auto *editor = picker->findChild<AnnotationEditor *>();
        QVERIFY(editor);
        QCOMPARE(editor->resultImage().convertToFormat(wide->sdr.format()), wide->sdr);
        editor->reselectRequested();
        QTest::keyClick(picker, Qt::Key_W);
        QVERIFY(!toggle->isChecked());
        QCOMPARE(requests.count(), 1);
    }
    void windowOptionsAndCapability() {
        const auto input = frames();
        for (bool supported : {false, true}) {
            EditorSession session;
            if (supported) session.setWindowTargets({});
            QVERIFY(session.open(input));
            auto *picker = overlay("Portrait");
            auto *options = picker->findChild<QAbstractButton *>("plasmaWindowOptions");
            QVERIFY(options);
            QTest::mouseClick(options, Qt::LeftButton);
            QVERIFY(picker->findChild<QPushButton *>("plasmaAllDisplays")->isEnabled());
            QVERIFY(!picker->findChild<QPushButton *>("plasmaEachDisplay")->isEnabled());
            QCOMPARE(bool(picker->findChild<QComboBox *>()), supported);
            QTest::mouseClick(options, Qt::LeftButton);
            QTest::mouseClick(picker, Qt::LeftButton, Qt::NoModifier, {90, 100});
            QCOMPARE(bool(picker->findChild<AnnotationEditor *>()), supported);
        }
        EditorSession session;
        const auto wide = std::ranges::find_if(input, [](const auto &f) { return f.name == "Wide"; });
        session.setWindowTargets({{5, wide->logicalGeometry, "Target", false}});
        QSignalSpy requests(&session, &EditorSession::windowCaptureRequested);
        QVERIFY(session.open(input));
        auto *picker = overlay("Wide");
        auto *options = picker->findChild<QAbstractButton *>("plasmaWindowOptions");
        QVERIFY(options && options->isVisible());
        QCOMPARE(picker->childAt(options->mapTo(picker, options->rect().center())), options);
        QTest::mouseClick(options, Qt::LeftButton);
        auto *background = picker->findChild<QComboBox *>();
        QVERIFY(background && background->isVisible());
        background->setCurrentText("Transparent background");
        for (auto *check : picker->findChildren<QCheckBox *>()) {
            if (check->text().contains("border") || check->text().contains("shadow")) {
                QCOMPARE(picker->childAt(check->mapTo(picker, check->rect().center())), check);
                check->click();
            }
        }
        QTest::mouseClick(options, Qt::LeftButton);
        QTest::mouseClick(picker, Qt::LeftButton, Qt::NoModifier, {60, 230});
        QCOMPARE(requests.count(), 1);
        QCOMPARE(requests.front(), QVariantList({5, QStringLiteral("transparent"), false, false}));
        session.cancel();
        session.completeWindow(*wide, {});
        QVERIFY(!picker->isVisible() && !picker->findChild<AnnotationEditor *>());
    }
    void independentWindowSource_data() {
        QTest::addColumn<bool>("haveHdr");
        QTest::newRow("native-hdr") << true;
        QTest::newRow("lost-hdr") << false;
    }
    void independentWindowSource() {
        QFETCH(bool, haveHdr);
        const auto displays = frames();
        const auto wide = std::ranges::find_if(displays, [](const auto &f) { return f.name == "Wide"; });
        const QRect geometry(wide->logicalGeometry.topLeft() + QPoint(-90, 55), QSize(160, 120));
        QImage sdr(240, 180, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < sdr.height(); ++y)
            for (int x = 0; x < sdr.width(); ++x)
                sdr.setPixelColor(x, y, QColor(15, x, y, x < 50 ? 0 : 255));
        QImage hdr;
        if (haveHdr) {
            hdr = sdr.convertToFormat(QImage::Format_RGBA16FPx4_Premultiplied);
            hdr.setColorSpace(QColorSpace::SRgbLinear);
        }
        EditorSession session;
        session.setWindowTargets({{42, geometry, "Off-screen", false}});
        QSignalSpy requests(&session, &EditorSession::windowCaptureRequested);
        QSignalSpy exports(&session, &EditorSession::exportRequested);
        QVERIFY(session.open(displays));
        auto *picker = overlay("Wide");
        QTest::mouseClick(picker, Qt::LeftButton, Qt::NoModifier, {24, 86});
        QCOMPARE(requests.count(), 1);
        session.completeWindow({"Wide", geometry, sdr, hdr, true, 245, haveHdr ? QString{} : QStringLiteral("No window HDR")}, {});
        auto *editor = picker->findChild<AnnotationEditor *>();
        QVERIFY(editor);
        QCOMPARE(editor->resultImage(), sdr);
        auto *save = editor->findChild<QPushButton *>("plasmaSave");
        auto *live = editor->findChild<QAbstractButton *>("annotationLiveText");
        QCOMPARE(live->isHidden(), !haveHdr);
        if (!haveHdr || !plasmashot::ui::hdrHeicAvailable()) {
            auto *allow = picker->findChild<QPushButton *>("plasmaContinueSdr");
            QVERIFY(allow && !save->isEnabled());
            QTest::mouseClick(allow, Qt::LeftButton);
        }
        QVERIFY(live->isVisible());
        const QRect preview = editor->canvasGeometry();
        auto *canvas = editor->findChild<QWidget *>("annotationCanvas");
        editor->findChild<QAbstractButton *>("annotationTool1")->click();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, preview.center());
        QTest::mouseMove(canvas, preview.center() + QPoint(15, 11));
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, preview.center() + QPoint(15, 11));
        const QImage marked = editor->resultImage();
        QVERIFY(marked != sdr);
        const QImage hdrMark = haveHdr ? editor->resultImageOn(hdr, 245) : QImage{};
        auto adjustEdge = [&](int x, int to) {
            editor->findChild<QAbstractButton *>("annotationMore")->click();
            editor->findChild<QPushButton *>("plasmaAdjustCrop")->click();
            auto *scroll = picker->findChild<QScrollArea *>("plasmaWindowCrop");
            QVERIFY(scroll && scroll->isVisible());
            auto *surface = scroll->widget();
            QCOMPARE(surface->size(), geometry.size());
            drag(surface, {x, 60}, {to, 60});
            QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        };
        adjustEdge(0, 19);
        // 1.5x from the independent source, including pixels left of the output.
        const QRect cropped(28, 0, 212, 180);
        QCOMPARE(editor->resultImage(), marked.copy(cropped));
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("window-ocr.png");
        plasmashot::OcrConfig config;
        config.mode = "text_layer"; config.output = "json"; config.engine = "command";
        config.command = QStringLiteral(R"(sh -c 'cp "$1" "$2" && printf "%s" "$3"' ocr {image} '%1' '{"text":"window","poly":[[2,2],[24,2],[24,12],[2,12]]}')").arg(path).toStdString();
        editor->setOcrConfig(config, plasmashot::NotificationBackend::System);
        auto *layer = editor->findChild<plasmashot::ui::LiveTextLayer *>();
        QSignalSpy recognized(layer, &plasmashot::ui::LiveTextLayer::recognized);
        live->click();
        QTRY_COMPARE(recognized.count(), 1);
        QCOMPARE(QImage(path).convertToFormat(sdr.format()), sdr.copy(cropped));
        layer->turnOff(true);
        save->click();
        QCOMPARE(exports.count(), 1);
        const auto saved = qvariant_cast<EditorExport>(exports.front().front());
        QCOMPARE(saved.sdr, marked.copy(cropped));
        if (haveHdr && plasmashot::ui::hdrHeicAvailable()) QCOMPARE(saved.hdr, hdrMark.copy(cropped));
        else QVERIFY(saved.hdr.isNull());
        session.complete("Retry");
        adjustEdge(19, -40);
        QCOMPARE(editor->resultImage(), marked);
        editor->reselectRequested();
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTest::keyClick(picker, Qt::Key_F);
        editor = picker->findChild<AnnotationEditor *>();
        QVERIFY(editor);
        QCOMPARE(editor->resultImage().convertToFormat(wide->sdr.format()), wide->sdr);
    }
    void captureThisDisplay_data() {
        QTest::addColumn<QString>("display");
        QTest::addColumn<bool>("key");
        QTest::newRow("landscape-button") << QStringLiteral("Wide") << false;
        QTest::newRow("fractional-portrait-key") << QStringLiteral("Portrait") << true;
    }
    void captureThisDisplay() {
        QFETCH(QString, display);
        QFETCH(bool, key);
        const auto input = frames(false);
        const auto source = std::ranges::find_if(input, [&](const auto &f) { return f.name == display; });
        EditorSession session;
        QVERIFY(session.open(input));
        auto *picker = overlay(qPrintable(display));
        auto *button = picker->findChild<QPushButton *>("plasmaCaptureDisplay");
        QVERIFY(button && button->isVisible());
        if (key) QTest::keyClick(picker, Qt::Key_F);
        else QTest::mouseClick(button, Qt::LeftButton);
        auto *editor = picker->findChild<AnnotationEditor *>();
        QVERIFY(editor && !button->isVisible());
        QCOMPARE(editor->resultImage().convertToFormat(source->sdr.format()), source->sdr);
        auto *copy = picker->findChild<QPushButton *>("plasmaCopy");
        QCOMPARE(copy->isEnabled(), !source->hdrOutput);
        if (source->hdrOutput) picker->findChild<QPushButton *>("plasmaContinueSdr")->click();
        QVERIFY(copy->isEnabled());
        editor->reselectRequested();
        QVERIFY(button->isVisible());
        QCOMPARE(picker->size(), source->logicalGeometry.size());
        QVERIFY(overlay("Wide") && overlay("Portrait"));
    }
    void combinedDisplays() {
        auto input = frames();
        auto &wide = *std::ranges::find_if(input, [](const auto &f) { return f.name == "Wide"; });
        auto &portrait = *std::ranges::find_if(input, [](const auto &f) { return f.name == "Portrait"; });
        wide.logicalGeometry.moveTopLeft({-801, -31});
        portrait.logicalGeometry.moveTopLeft({0, 0});
        portrait.hdr.setPixelColor(0, 0, QColor::fromRgbF(2.75, 0.5, 0.25));
        EditorSession session;
        QSignalSpy exports(&session, &EditorSession::exportRequested);
        QVERIFY(session.open(input));
        auto *picker = overlay("Wide");
        clickDisplayOption(picker, "All displays");
        auto *editor = picker->findChild<AnnotationEditor *>();
        QVERIFY(editor);
        auto image = editor->resultImage();
        QCOMPARE(image.size(), QSize(2102, 1397));
        QCOMPARE(image.pixel(0, 0), wide.sdr.pixel(0, 0));
        QCOMPARE(image.pixel(1199, 899), wide.sdr.pixel(799, 599));
        QCOMPARE(image.pixel(1200, 899), QRgb(0));
        QCOMPARE(image.pixel(1201, 47), QRgb(0));
        QCOMPARE(image.pixel(1202, 46), QRgb(0));
        QCOMPARE(image.pixel(1202, 47), portrait.sdr.pixel(0, 0));
        QCOMPARE(image.pixel(2101, 1396), portrait.sdr.pixel(899, 1349));
        QCOMPARE(image.pixel(500, 1100), QRgb(0));
        if (plasmashot::ui::hdrHeicAvailable()) {
            picker->findChild<QPushButton *>("plasmaSave")->click();
            QCOMPARE(exports.count(), 1);
            const auto request = qvariant_cast<EditorExport>(exports.back().front());
            QVERIFY(request.displays.isEmpty());
            QCOMPARE(request.hdr.colorSpace(), QColorSpace(QColorSpace::SRgbLinear));
            QCOMPARE(request.hdr.pixelColor(1202, 47), portrait.hdr.pixelColor(0, 0));
            QCOMPARE(request.hdr.pixelColor(1201, 47).alpha(), 0);
            const auto expected = plasmashot::ui::sdrToHdr(wide.sdr.copy(799, 599, 1, 1), wide.referenceWhiteNits);
            QCOMPARE(request.hdr.pixelColor(1199, 899), expected.pixelColor(0, 0));
            session.complete("Retry");
        }
        editor->findChild<QAbstractButton *>("annotationMore")->click();
        editor->findChild<QPushButton *>("plasmaAdjustCrop")->click();
        auto *crop = picker->findChild<QScrollArea *>("plasmaWindowCrop");
        QVERIFY(crop && crop->isVisible());
        QCOMPARE(crop->widget()->size(), QSize(1401, 931));
        drag(crop->widget(), {0, 450}, {17, 450});
        QCOMPARE(editor->resultImage(), image.copy(25, 0, 2077, 1397));
        editor->reselectRequested();
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTest::keyClick(picker, Qt::Key_F);
        editor = picker->findChild<AnnotationEditor *>();
        QVERIFY(editor);
        QCOMPARE(editor->resultImage().convertToFormat(wide.sdr.format()), wide.sdr);
    }
    void eachDisplay_data() {
        QTest::addColumn<QString>("active");
        QTest::newRow("edit-sdr") << QStringLiteral("Wide");
        QTest::newRow("edit-hdr") << QStringLiteral("Portrait");
    }
    void eachDisplay() {
        QFETCH(QString, active);
        const auto input = frames();
        const auto &source = *std::ranges::find_if(input, [&](const auto &f) { return f.name == active; });
        EditorSession session;
        session.setDisplaySetSupported(true);
        QSignalSpy exports(&session, &EditorSession::exportRequested);
        QVERIFY(session.open(input));
        auto *picker = overlay(qPrintable(active));
        clickDisplayOption(picker, "Each display");
        auto *editor = picker->findChild<AnnotationEditor *>();
        QVERIFY(editor);
        QCOMPARE(editor->resultImage().convertToFormat(source.sdr.format()), source.sdr);
        auto *canvas = editor->findChild<QWidget *>("annotationCanvas");
        editor->findChild<QAbstractButton *>("annotationTool1")->click();
        const QPoint start = editor->canvasGeometry().center();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(canvas, start + QPoint(40, 30));
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, start + QPoint(40, 30));
        const auto marked = editor->resultImage();
        QVERIFY(marked.convertToFormat(source.sdr.format()) != source.sdr);
        QTest::mouseClick(picker->findChild<QPushButton *>("plasmaCopy"), Qt::LeftButton);
        QCOMPARE(exports.count(), 1);
        auto request = qvariant_cast<EditorExport>(exports.back().front());
        QCOMPARE(request.action, EditorAction::Copy);
        QCOMPARE(request.sdr, marked);
        QVERIFY(request.displays.isEmpty() && request.hdr.isNull());
        session.complete("Clipboard busy");
        const bool heic = plasmashot::ui::hdrHeicAvailable();
        if (!heic) picker->findChild<QPushButton *>("plasmaContinueSdr")->click();
        auto *save = picker->findChild<QPushButton *>("plasmaSave");
        QTest::mouseClick(save, Qt::LeftButton);
        QCOMPARE(exports.count(), 2);
        request = qvariant_cast<EditorExport>(exports.back().front());
        QCOMPARE(request.action, EditorAction::Save);
        QVERIFY(!request.replaceConfirmed);
        QCOMPARE(QFileInfo(request.path).absolutePath(), QStandardPaths::writableLocation(QStandardPaths::PicturesLocation) + "/Screenshots");
        QVERIFY(QFileInfo(request.path).suffix().isEmpty());
        QCOMPARE(request.displays.size(), input.size());
        for (auto i = 0; i < input.size(); ++i) {
            const auto &display = request.displays.at(i);
            const auto &original = input.at(i);
            QCOMPARE(display.name, original.name);
            QCOMPARE(display.sdr, display.name == active ? marked : original.sdr);
            if (!heic || !original.hdrOutput) QVERIFY(display.hdr.isNull());
            else if (display.name == active) QCOMPARE(display.hdr, editor->resultImageOn(original.hdr, original.referenceWhiteNits));
            else QCOMPARE(display.hdr, original.hdr);
        }
        session.complete("Retry");
        auto *format = picker->findChild<QComboBox *>("plasmaFormat");
        QCOMPARE(bool(format), heic);
        if (format) format->setCurrentIndex(format->findData(false));
        QTest::mouseClick(save, Qt::LeftButton);
        const auto pngs = qvariant_cast<EditorExport>(exports.back().front());
        QVERIFY(pngs.path != request.path);
        for (const auto &display : pngs.displays) QVERIFY(display.hdr.isNull());
    }
    void lostDisplayConsent_data() {
        QTest::addColumn<bool>("set");
        QTest::addColumn<bool>("activeHdr");
        QTest::newRow("combined") << false << true;
        QTest::newRow("separate") << true << false;
        QTest::newRow("keep-intact-hdr") << true << true;
    }
    void lostDisplayConsent() {
        QFETCH(bool, set);
        QFETCH(bool, activeHdr);
        QTemporaryDir ocr;
        const auto marker = ocr.filePath("started");
        const auto config = QDir(qEnvironmentVariable("XDG_CONFIG_HOME")).filePath("plasmashot.ini");
        {
            QSettings settings(config, QSettings::IniFormat);
            settings.beginGroup("OCR");
            settings.setValue("ocr_engine", "command");
            settings.setValue("ocr_output", "json");
            settings.setValue("ocr_command", QStringLiteral("unshare --user --map-current-user --net -- sh -c 'touch \"$1\"' probe '%1' {image}").arg(marker));
        }
        EditorSession session;
        QVERIFY(QFile::remove(config));
        session.setDisplaySetSupported(true);
        QSignalSpy exports(&session, &EditorSession::exportRequested);
        auto input = frames(false);
        auto &wide = *std::ranges::find_if(input, [](const auto &f) { return f.name == "Wide"; });
        if (activeHdr) {
            wide.hdrOutput = true;
            wide.hdr = plasmashot::ui::sdrToHdr(wide.sdr, wide.referenceWhiteNits);
        }
        QVERIFY(session.open(input));
        auto *picker = overlay("Wide");
        clickDisplayOption(picker, set ? "Each display" : "All displays");
        auto *copy = picker->findChild<QPushButton *>("plasmaCopy");
        auto *save = picker->findChild<QPushButton *>("plasmaSave");
        auto *ocrButton = picker->findChild<QAbstractButton *>("annotationLiveText");
        QVERIFY(copy && save && ocrButton);
        QCOMPARE(copy->isEnabled(), set);
        QVERIFY(!save->isEnabled() && !ocrButton->isVisible());
        const auto message = picker->findChild<QLabel *>("plasmaStatus")->text();
        QVERIFY(message.contains("Portrait") && message.contains("No native frame"));
        QTest::qWait(250);
        QVERIFY(!QFile::exists(marker));
        QTest::mouseClick(picker->findChild<QPushButton *>("plasmaContinueSdr"), Qt::LeftButton);
        QVERIFY(save->isEnabled() && copy->isEnabled() && ocrButton->isVisible());
        QTRY_VERIFY(QFile::exists(marker));
        QTest::mouseClick(save, Qt::LeftButton);
        QCOMPARE(exports.size(), 1);
        const auto request = qvariant_cast<EditorExport>(exports.back().front());
        QCOMPARE(request.displays.size(), set ? 2 : 0);
        const bool keepHdr = set && activeHdr && plasmashot::ui::hdrHeicAvailable();
        QCOMPARE(!request.hdr.isNull(), keepHdr);
        for (const auto &display : request.displays) {
            if (display.name == "Wide" && keepHdr) QCOMPARE(display.hdr, wide.hdr.convertToFormat(display.hdr.format()));
            else QVERIFY(display.hdr.isNull());
        }
    }
    void setFolderChooser() {
        QTemporaryDir parent;
        QVERIFY(parent.isValid() && QDir(parent.path()).mkdir("existing"));
        EditorSession session;
        session.setDisplaySetSupported(true);
        QSignalSpy exports(&session, &EditorSession::exportRequested);
        QVERIFY(session.open(frames()));
        auto *picker = overlay("Wide");
        clickDisplayOption(picker, "Each display");
        if (auto *allow = picker->findChild<QPushButton *>("plasmaContinueSdr")) allow->click();
        const auto choose = [&](const QString &name) {
            picker->findChild<QAbstractButton *>("annotationMore")->click();
            auto *saveAs = picker->findChild<QPushButton *>("plasmaSaveAs");
            QVERIFY(saveAs && saveAs->isVisible());
            QTest::mouseClick(saveAs, Qt::LeftButton);
            auto *dialog = picker->findChild<QFileDialog *>();
            QVERIFY(dialog && dialog->isVisible());
            dialog->setDirectory(parent.path());
            dialog->selectFile(name);
            QCOMPARE(dialog->selectedFiles(), QStringList{parent.filePath(name)});
            auto *save = dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save);
            QVERIFY(save && save->isEnabled());
            QTest::mouseClick(save, Qt::LeftButton);
            QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        };
        choose("existing");
        QVERIFY(exports.isEmpty());
        auto *status = picker->findChild<QLabel *>("plasmaStatus");
        QVERIFY(status && status->isVisible() && status->text().contains("new folder name"));
        choose("my captures");
        QCOMPARE(exports.size(), 1);
        const auto request = qvariant_cast<EditorExport>(exports.back().front());
        QCOMPARE(request.action, EditorAction::SaveAs);
        QCOMPARE(request.path, parent.filePath("my captures"));
        QCOMPARE(request.displays.size(), 2);
        QVERIFY(!request.replaceConfirmed);
    }
    void oversizedDesktop() {
        auto input = frames();
        input[1].logicalGeometry.translate(100000, 100000);
        EditorSession session;
        QVERIFY(session.open(input));
        auto *picker = overlay("Wide");
        clickDisplayOption(picker, "All displays");
        QVERIFY(!picker->findChild<AnnotationEditor *>());
        const auto labels = picker->findChildren<QLabel *>();
        QVERIFY(std::ranges::any_of(labels, [](auto *label) { return label->isVisible() && label->text().contains("size limit"); }));
        QTest::keyClick(picker, Qt::Key_F);
        QVERIFY(picker->findChild<AnnotationEditor *>());
    }
    void adjustCrop_data() {
        QTest::addColumn<QString>("display");
        QTest::newRow("landscape") << QStringLiteral("Wide");
        QTest::newRow("fractional-portrait") << QStringLiteral("Portrait");
    }
    void adjustCrop() {
        QFETCH(QString, display);
        auto input = frames();
        auto source = std::ranges::find_if(input, [&](const auto &f) { return f.name == display; });
        if (!source->hdr.isNull()) {
            source->hdr = source->sdr.convertToFormat(QImage::Format_RGBA16FPx4);
            source->hdr.setColorSpace(QColorSpace::SRgbLinear);
        }
        const QRect initial(101, 151, 120, 61);
        const QRect contracted = initial.adjusted(17, 7, 0, 0);
        const QRect expanded = initial.adjusted(-6, 0, 0, 0);
        // Outward rounding for half-open edges, including odd coordinates at 1.5x.
        const auto pixels = [&](QRect r) {
            if (!source->hdrOutput) return r;
            const QPoint first(r.x() * 3 / 2, r.y() * 3 / 2);
            const QPoint end(((r.x() + r.width()) * 3 + 1) / 2, ((r.y() + r.height()) * 3 + 1) / 2);
            return QRect(first, QSize(end.x() - first.x(), end.y() - first.y()));
        };
        EditorSession session;
        QSignalSpy exports(&session, &EditorSession::exportRequested);
        QSignalSpy finished(&session, &EditorSession::finished);
        QVERIFY(session.open(input));
        auto *window = overlay(qPrintable(display));
        drag(window, initial.topLeft(), initial.bottomRight() + QPoint(1, 1));
        auto *editor = window->findChild<AnnotationEditor *>();
        auto *canvas = editor->findChild<QWidget *>("annotationCanvas");
        auto *more = editor->findChild<QAbstractButton *>("annotationMore");
        auto *adjust = editor->findChild<QPushButton *>("plasmaAdjustCrop");
        QVERIFY2(adjust, "The selected capture needs a visible Adjust action in More");
        auto begin = [&] {
            QTest::mouseClick(more, Qt::LeftButton);
            QVERIFY(adjust->isVisible());
            QCOMPARE(window->childAt(adjust->mapTo(window, adjust->rect().center())), adjust);
            QTest::mouseClick(adjust, Qt::LeftButton);
            QCOMPARE(window->geometry(), window->screen()->geometry());
        };
        auto resize = [&](QPoint from, QPoint to, bool cancel = false) {
            begin();
            auto *surface = window->childAt(from);
            QVERIFY(surface);
            QTest::mousePress(surface, Qt::LeftButton, Qt::NoModifier, surface->mapFrom(window, from));
            QTest::mouseMove(surface, surface->mapFrom(window, to));
            if (cancel) QTest::keyClick(surface, Qt::Key_Escape);
            else QTest::mouseRelease(surface, Qt::LeftButton, Qt::NoModifier, surface->mapFrom(window, to));
            QVERIFY(editor->isVisible() && finished.isEmpty());
        };
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString ocrPng = dir.filePath("ocr.png");
        plasmashot::OcrConfig config;
        config.mode = "text_layer"; config.output = "json"; config.engine = "command";
        config.command = QStringLiteral(R"(sh -c 'cp "$1" "$2" && printf "%s" "$3"' crop {image} '%1' '{"text":"crop","poly":[[1,1],[12,1],[12,9],[1,9]]}')").arg(ocrPng).toStdString();
        editor->setOcrConfig(config, plasmashot::NotificationBackend::System);
        auto *ocr = editor->findChild<QAbstractButton *>("annotationLiveText");
        auto *layer = editor->findChild<plasmashot::ui::LiveTextLayer *>();
        QSignalSpy recognized(layer, &plasmashot::ui::LiveTextLayer::recognized);
        auto checkOcr = [&](QRect crop) {
            const auto previous = recognized.count();
            QTest::mouseClick(ocr, Qt::LeftButton);
            QTRY_COMPARE(recognized.count(), previous + 1);
            QCOMPARE(QImage(ocrPng).convertToFormat(source->sdr.format()), source->sdr.copy(pixels(crop)));
            layer->turnOff(true);
        };
        checkOcr(initial);
        const QRect preview = editor->canvasGeometry();
        QTest::mouseClick(editor->findChild<QAbstractButton *>("annotationTool1"), Qt::LeftButton);
        const QPoint a = preview.topLeft() + QPoint(3, 3), b = preview.center();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, a);
        QTest::mouseMove(canvas, b);
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, b);
        const QImage marked = editor->resultImage();
        const auto originalPixels = pixels(initial);
        QVERIFY(marked != source->sdr.copy(originalPixels).convertToFormat(marked.format()));
        const QImage hdrMark = source->hdr.isNull() ? QImage{} : editor->resultImageOn(source->hdr.copy(originalPixels), source->referenceWhiteNits);
        const QRect panel = window->geometry();
        resize(initial.topLeft(), contracted.topLeft(), true);
        QCOMPARE(window->geometry(), panel);
        QCOMPARE(editor->resultImage(), marked);
        resize(initial.topLeft(), initial.bottomRight() + QPoint(10, 10));
        QCOMPARE(window->geometry(), panel);
        QCOMPARE(editor->resultImage(), marked);
        resize(initial.topLeft(), contracted.topLeft());
        const auto relative = pixels(contracted).translated(-originalPixels.topLeft());
        const QImage smaller = marked.copy(relative);
        QCOMPARE(editor->resultImage(), smaller);
        checkOcr(contracted);
        if (source->hdrOutput && !plasmashot::ui::hdrHeicAvailable()) window->findChild<QPushButton *>("plasmaContinueSdr")->click();
        window->findChild<QPushButton *>("plasmaSave")->click();
        QCOMPARE(exports.count(), 1);
        const auto saved = qvariant_cast<EditorExport>(exports.back().front());
        QCOMPARE(saved.sdr, smaller);
        if (!hdrMark.isNull() && plasmashot::ui::hdrHeicAvailable()) QCOMPARE(saved.hdr, hdrMark.copy(relative));
        session.complete("Retry");
        QTest::mouseClick(editor->findChild<QAbstractButton *>("annotationUndo"), Qt::LeftButton);
        QCOMPARE(editor->resultImage().convertToFormat(source->sdr.format()), source->sdr.copy(pixels(contracted)));
        QTest::mouseClick(editor->findChild<QAbstractButton *>("annotationRedo"), Qt::LeftButton);
        QCOMPARE(editor->resultImage(), smaller);
        resize(contracted.topLeft(), initial.topLeft());
        QCOMPARE(editor->resultImage(), marked);
        const QPoint edge(initial.left(), initial.center().y());
        resize(edge, {expanded.left(), edge.y()});
        const QPoint offset = originalPixels.topLeft() - pixels(expanded).topLeft();
        QCOMPARE(editor->resultImage().copy(QRect(offset, marked.size())), marked);
        QTest::mouseClick(editor->findChild<QAbstractButton *>("annotationUndo"), Qt::LeftButton);
        QCOMPARE(editor->resultImage().convertToFormat(source->sdr.format()), source->sdr.copy(pixels(expanded)));
    }
    void selectionGuides_data() {
        QTest::addColumn<bool>("enabled");
        QTest::newRow("default") << true;
        QTest::newRow("disabled") << false;
    }
    void selectionGuides() {
        QFETCH(bool, enabled);
        const QString config = QDir(qEnvironmentVariable("XDG_CONFIG_HOME")).filePath("plasmashot.ini");
        if (!enabled) {
            QVERIFY(QDir().mkpath(QFileInfo(config).absolutePath()));
            QFile file(config);
            QVERIFY(file.open(QIODevice::NewOnly | QIODevice::WriteOnly));
            QVERIFY(file.write("[Capture]\nselection_guides=false\n") > 0);
        }
        const auto input = frames();
        EditorSession session;
        if (!enabled) QVERIFY(QFile::remove(config));
        QVERIFY(session.open(input));
        auto *picker = overlay("Wide");
        QVERIFY(picker);
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(picker, &leave);
        const QImage baseline = picker->grab().toImage();
        const QPoint first(60, 80), second(130, 140);
        QTest::mouseMove(picker, first);
        const QImage guides = picker->grab().toImage();
        const QPoint readout = first + QPoint(20, 20);
        QCOMPARE(guides.pixel(readout) != baseline.pixel(readout), enabled);
        for (const QPoint point : {QPoint(1, first.y()), QPoint(picker->width()-2, first.y()),
                                   QPoint(first.x(), 2), QPoint(first.x(), picker->height()-2)})
            QCOMPARE(guides.pixel(point) != baseline.pixel(point), enabled);
        QTest::mouseMove(picker, second);
        const QImage moved = picker->grab().toImage();
        QCOMPARE(moved.pixel(1, first.y()), baseline.pixel(1, first.y()));
        QCOMPARE(moved.pixel(readout), baseline.pixel(readout));
        QApplication::sendEvent(picker, &leave);
        QCOMPARE(picker->grab().toImage(), baseline);
        drag(picker, first, second);
        auto *editor = picker->findChild<AnnotationEditor *>();
        QVERIFY(editor);
        const auto wide = std::ranges::find_if(input, [](const auto &f) { return f.name == "Wide"; });
        QCOMPARE(editor->resultImage().convertToFormat(wide->sdr.format()), wide->sdr.copy(QRect(first, QSize(70, 60))));
    }
    void ocrAvailability() {
        const auto settingsPath = QDir(qEnvironmentVariable("XDG_CONFIG_HOME")).filePath("plasmashot.ini");
        QVERIFY(QDir().mkpath(QFileInfo(settingsPath).absolutePath()));
        const auto check = [&](const QByteArray &options, bool available, bool invalid) {
            if (!options.isEmpty()) {
                QFile file(settingsPath);
                QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
                QVERIFY(file.write("[OCR]\n" + options) > 0);
            }
            EditorSession session;
            QVERIFY(session.open(frames()));
            auto *surface = overlay("Wide");
            QVERIFY(surface);
            drag(surface, {30, 20}, {330, 120});
            auto *ocr = surface->findChild<QAbstractButton *>("annotationLiveText");
            QVERIFY(ocr);
            QCOMPARE(ocr->isVisible(), available);
            if (available) QCOMPARE(surface->childAt(ocr->mapTo(surface, ocr->rect().center())), ocr);
            auto *status = surface->findChild<QLabel *>("plasmaStatus");
            QCOMPARE(status->isVisible() && status->text().contains("ocr_timeout"), invalid);
            if (!options.isEmpty()) QVERIFY(QFile::remove(settingsPath));
        };
        check({}, true, false);
        check("ocr_mode=off\n", false, false);
        check("ocr_mode=capture\nocr_timeout=0\n", false, true);
    }
    void guardedTextCopy_data() {
        QTest::addColumn<bool>("automatic");
        QTest::newRow("capture") << true;
        QTest::newRow("selection") << false;
    }
    void guardedTextCopy() {
        QFETCH(bool, automatic);
        EditorSession session;
        QVERIFY(session.open(frames()));
        auto *window = overlay("Wide");
        QVERIFY(window);
        drag(window, {30, 20}, {330, 120});
        auto *editor = window->findChild<AnnotationEditor *>();
        auto *layer = window->findChild<plasmashot::ui::LiveTextLayer *>();
        auto *ocr = window->findChild<QAbstractButton *>("annotationLiveText");
        QVERIFY(editor && layer && ocr);
        plasmashot::OcrConfig config;
        config.mode = automatic ? "capture" : "text_layer";
        config.engine = "command";
        config.output = "json";
        config.command = R"(printf '%s%.0s' '{"text":"Guarded text","poly":[[1,1],[90,1],[90,20],[1,20]]}' {image})";
        editor->setOcrConfig(config, plasmashot::NotificationBackend::System);
        QSignalSpy recognized(layer, &plasmashot::ui::LiveTextLayer::recognized);
        QSignalSpy feedback(layer, &plasmashot::ui::LiveTextLayer::feedback);
        QSignalSpy copies(&session, &EditorSession::textCopyRequested);
        QSignalSpy exports(&session, &EditorSession::exportRequested);
        QSignalSpy finished(&session, &EditorSession::finished);
        QSignalSpy clipboard(QApplication::clipboard(), &QClipboard::dataChanged);
        ocr->click();
        QTRY_COMPARE(recognized.count(), 1);
        if (!automatic) {
            QTest::keyClick(layer, Qt::Key_A, Qt::ControlModifier);
            QTest::keyClick(layer, Qt::Key_C, Qt::ControlModifier);
        }
        QTRY_COMPARE(copies.count(), 1);
        QCOMPARE(copies.front().front().toString(), QStringLiteral("Guarded text"));
        QVERIFY(!editor->isEnabled() && feedback.isEmpty());
        session.complete({});
        QTRY_COMPARE(feedback.count(), 1);
        QVERIFY(!feedback.front().at(1).toBool() && editor->isEnabled() && window->isVisible());
        if (automatic) ocr->click();
        else layer->copySelection(true); // Context-menu Copy all text.
        QTRY_COMPARE(copies.count(), 2);
        QCOMPARE(copies.back(), copies.front());
        QCOMPARE(feedback.count(), 1);
        session.complete({});
        QTRY_COMPARE(feedback.count(), 2);
        QVERIFY(finished.isEmpty() && exports.isEmpty() && clipboard.isEmpty());
        window->findChild<QPushButton *>("plasmaCopy")->click();
        QCOMPARE(exports.count(), 1);
        session.complete({});
        QCOMPARE(finished.count(), 1);
    }
    void previewOcrMouseRouting() {
        EditorSession session;
        QVERIFY(session.open(frames()));
        auto *window = overlay("Wide");
        drag(window, {30, 20}, {330, 120});
        auto *editor = window->findChild<AnnotationEditor *>();
        auto *layer = editor->findChild<plasmashot::ui::LiveTextLayer *>();
        auto *canvas = editor->findChild<QWidget *>("annotationCanvas");
        auto *ocr = editor->findChild<QAbstractButton *>("annotationLiveText");
        auto *save = editor->findChild<QPushButton *>("plasmaSave");
        QVERIFY(layer && canvas && ocr && save);
        plasmashot::OcrConfig config;
        config.mode = "text_layer"; config.engine = "command"; config.output = "json";
        config.command = R"(unshare --user --map-current-user --net -- printf '%s%.0s' '{"text":"COPY NEXT","poly":[[10,10],[250,10],[250,38],[10,38]],"words":[{"text":"COPY","box":[10,10,110,38]},{"text":"NEXT","box":[180,10,250,38]}]}' {image})";
        editor->setOcrConfig(config, plasmashot::NotificationBackend::System);
        QImage blank(300, 100, QImage::Format_RGB32); blank.fill(Qt::white);
        editor->setImage(blank);
        const auto image = editor->resultImage();
        const auto panel = window->geometry();
        save->setFocus();
        const auto preview = editor->canvasGeometry();
        const auto idle = canvas->grab(preview).toImage();
        QSignalSpy recognized(layer, &plasmashot::ui::LiveTextLayer::recognized);
        QSignalSpy feedback(layer, &plasmashot::ui::LiveTextLayer::feedback);
        QSignalSpy copies(&session, &EditorSession::textCopyRequested);
        QSignalSpy clipboard(QApplication::clipboard(), &QClipboard::dataChanged);
        // A window-level right-click, so Qt itself turns the press into the context menu event.
        const auto textMenu = [&](QWidget *target, QPoint point) -> QMenu * {
            QTest::mouseClick(target->window()->windowHandle(), Qt::RightButton, Qt::NoModifier, target->mapTo(target->window(), point));
            for (auto *menu : layer->findChildren<QMenu *>("liveTextMenu"))
                if (menu->isVisible()) return menu;
            return nullptr;
        };
        const auto copyFromMenu = [&](QWidget *target, QPoint point) {
            auto *menu = textMenu(target, point);
            QVERIFY(menu);
            QCOMPARE(menu->actions().size(), 3);
            QCOMPARE(menu->actions()[0]->text(), QStringLiteral("Copy"));
            QVERIFY(menu->actions()[0]->isEnabled());
            menu->actions()[0]->trigger();
            menu->close();
        };
        editor->setOcrPreviewSelectionEnabled(true);
        QTRY_COMPARE(recognized.size(), 1);
        QVERIFY(!layer->isOn() && !ocr->isChecked() && layer->isHidden());
        QCOMPARE(QApplication::focusWidget(), save);
        QCOMPARE(canvas->grab(preview).toImage(), idle);
        const QPoint start = preview.topLeft() + QPoint(12, 24), end = start + QPoint(96, 0);
        QTest::mouseMove(canvas, start);
        QCOMPARE(canvas->cursor().shape(), Qt::IBeamCursor);
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, start);
        // A long vertical drag at the same caret still selects nothing.
        drag(canvas, start, start + QPoint(0, 20));
        QVERIFY(copies.isEmpty() && feedback.isEmpty());
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(canvas, end);
        QCOMPARE(layer->selectedText(), QStringLiteral("COPY"));
        QVERIFY(layer->isVisible() && layer->testAttribute(Qt::WA_TransparentForMouseEvents));
        QVERIFY(canvas->grab(preview).toImage() != idle && copies.isEmpty());
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, end);
        // Ending a selection never copies; the right-click menu does, and keeps the selection.
        QVERIFY(copies.isEmpty() && layer->isVisible());
        QCOMPARE(layer->selectedText(), QStringLiteral("COPY"));
        copyFromMenu(canvas, end);
        QCOMPARE(layer->selectedText(), QStringLiteral("COPY"));
        QCOMPARE(copies.size(), 1);
        QCOMPARE(copies.back().front().toString(), QStringLiteral("COPY"));
        QVERIFY(!editor->isEnabled() && feedback.isEmpty());
        session.complete({});
        QCOMPARE(feedback.size(), 1);
        QCOMPARE(window->geometry(), panel);
        QCOMPARE(editor->resultImage(), image);
        QTest::keyClick(canvas, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(copies.size(), 2);
        session.complete({});
        // Ink drawn over text is moved by Select; neither gesture publishes text.
        editor->findChild<QAbstractButton *>("annotationTool1")->click();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(canvas, end + QPoint(0, 10));
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, end + QPoint(0, 10));
        const auto marked = editor->resultImage();
        QVERIFY(marked != image);
        editor->findChild<QAbstractButton *>("annotationTool0")->click();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(canvas, start + QPoint(16, 0));
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, start + QPoint(16, 0));
        QVERIFY(editor->resultImage() != marked);
        QCOMPARE(copies.size(), 2);
        QCOMPARE(window->geometry(), panel);
        // The space between two recognized words in the same OCR polygon moves the panel.
        const QPoint gap = preview.topLeft() + QPoint(146, 24), delta(20, 8);
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, gap);
        QTest::mouseMove(canvas, gap + delta);
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, gap);
        QTRY_COMPARE(window->geometry(), panel.translated(delta));
        QCOMPARE(copies.size(), 2);
        ocr->click();
        QVERIFY(layer->isOn() && !layer->busy()); // Explicit O reuses the same layout.
        drag(layer, start, end);
        QCOMPARE(copies.size(), 2);
        copyFromMenu(layer, end);
        QCOMPARE(copies.size(), 3);
        QCOMPARE(copies.back().front().toString(), QStringLiteral("COPY"));
        session.complete({});
        QVERIFY(clipboard.isEmpty()); // The editor only requested guarded publication.
    }
    void compactEditorAndReselect() {
        EditorSession session;
        session.setPinSupported(true);
        session.setOutputPreferencesSupported(true);
        QVERIFY(session.open(frames()));
        auto *wide = overlay("Wide");
        auto *portrait = overlay("Portrait");
        QVERIFY(wide && portrait);
        const auto original = wide->geometry();
        drag(wide, {100, 150}, {220, 210});
        QVERIFY(!portrait->isVisible());
        QVERIFY(wide->width() < original.width() && wide->height() < original.height());
        QVERIFY(original.contains(wide->geometry()));
        auto *editor = wide->findChild<AnnotationEditor *>();
        QVERIFY(editor);
        const QRect preview = editor->canvasGeometry();
        QVERIFY(preview.isValid());
        QCOMPARE(wide->size(), QSize(560, 160));
        QVERIFY(preview.width() >= 120 && preview.width() <= 121 && preview.height() >= 60 && preview.height() <= 61);
        QCOMPARE(editor->resultImage().size(), QSize(120, 60));
        QVERIFY(!wide->findChild<QLabel *>("plasmaStatus")->isVisible());
        const auto bar = editor->toolbarGeometry();
        QVERIFY(bar.top() > preview.bottom());
        QVERIFY(bar.height() <= 40);
        for (const auto name : {"annotationTool5", "plasmaSave", "plasmaCopy"}) {
            auto *button = editor->findChild<QAbstractButton *>(name);
            QVERIFY(button && button->isVisible() && button->focusPolicy() != Qt::NoFocus);
            QVERIFY(bar.contains(QRect(button->mapTo(editor, QPoint{}), button->size())));
            QCOMPARE(wide->childAt(button->mapTo(wide, button->rect().center())), button);
        }
        QVERIFY(!editor->findChild<QPushButton *>("plasmaSaveAs")->isVisible());
        auto *canvas = editor->findChild<QWidget *>("annotationCanvas");
        QVERIFY(canvas);
        const QPoint delta(48, -24);
        const auto initialPanel = wide->geometry();
        const auto originalPixels = editor->resultImage();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, preview.center());
        QTest::mouseMove(canvas, preview.center() + delta);
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, preview.center());
        QTRY_COMPARE(wide->geometry(), initialPanel.translated(delta));
        QCOMPARE(editor->canvasGeometry(), preview);
        QCOMPARE(editor->toolbarGeometry(), bar);
        QCOMPARE(editor->resultImage(), originalPixels);
        const auto clickVisible = [&](const char *name) {
            auto *b = editor->findChild<QAbstractButton *>(name);
            QVERIFY(b && b->isVisible());
            QCOMPARE(wide->childAt(b->mapTo(wide, b->rect().center())), b);
            QTest::mouseClick(b, Qt::LeftButton);
        };
        clickVisible("annotationColorTrigger");
        auto *colors = editor->findChild<QWidget *>("annotationColorPanel");
        QVERIFY(colors->isVisible() && editor->rect().contains(colors->geometry()));
        clickVisible("annotationColorff4b55");
        clickVisible("annotationTool5");
        QVERIFY(editor->findChild<QWidget *>("annotationVariantPanel")->isVisible());
        clickVisible("annotationMore");
        clickVisible("annotationReselect");
        QVERIFY(portrait->isVisible());
        QCOMPARE(wide->geometry(), original);
        drag(portrait, {2, 2}, {592, 892});
        QVERIFY(!wide->isVisible());
        QVERIFY(portrait->width() < portrait->screen()->size().width());
        QVERIFY(portrait->height() < portrait->screen()->size().height());
        auto *portraitEditor = portrait->findChild<AnnotationEditor *>();
        QCOMPARE(portraitEditor->resultImage().size(), QSize(885, 1335));
        // Match the short virtual HDR output used by the installed-application test.
        if (auto *consent = portrait->findChild<QPushButton *>("plasmaContinueSdr")) consent->click();
        portrait->resize(336, 112);
        QApplication::processEvents();
        const auto shortPreview = portraitEditor->canvasGeometry();
        QVERIFY(shortPreview.height() >= 30);
        QVERIFY(shortPreview.bottom() < portraitEditor->toolbarGeometry().top());
        auto *widthButton = portraitEditor->findChild<QPushButton *>("annotationWidthTrigger");
        auto *spin = portraitEditor->findChild<QSpinBox *>("annotationWidth");
        auto *plus = portraitEditor->findChild<QAbstractButton *>("annotationWidthIncrease");
        QVERIFY(widthButton && spin && plus);
        QCOMPARE(portrait->childAt(widthButton->mapTo(portrait, widthButton->rect().center())), widthButton);
        QTest::mouseClick(widthButton, Qt::LeftButton);
        QVERIFY(spin->isVisible());
        QCOMPARE(portrait->childAt(plus->mapTo(portrait, plus->rect().center())), plus);
        spin->setValue(1);
        QTest::mouseClick(plus, Qt::LeftButton);
        QCOMPARE(spin->value(), 2);
        QTest::mouseClick(widthButton, Qt::LeftButton);
        QVERIFY(!spin->isVisible());
        QTest::mouseClick(portraitEditor->findChild<QAbstractButton *>("annotationColorTrigger"), Qt::LeftButton);
        QVERIFY(spin->isVisible());
        QCOMPARE(spin->value(), 2);
        QTest::mouseClick(portraitEditor->findChild<QAbstractButton *>("annotationColorff4b55"), Qt::LeftButton);
        auto *ellipse = portraitEditor->findChild<QAbstractButton *>("annotationTool2");
        QVERIFY(ellipse && !ellipse->isVisible());
        // Pin and Live text stay on the short toolbar while drawing tools overflow into More.
        auto *pin = portraitEditor->findChild<QAbstractButton *>("annotationPin");
        auto *ocr = portraitEditor->findChild<QAbstractButton *>("annotationLiveText");
        for (auto *button : {pin, ocr}) {
            QVERIFY(button && button->isVisible() && button->parentWidget() == portraitEditor->toolbarWidget());
            QCOMPARE(portrait->childAt(button->mapTo(portrait, button->rect().center())), button);
        }
        QTest::mouseClick(portraitEditor->findChild<QAbstractButton *>("annotationMore"), Qt::LeftButton);
        QVERIFY(ellipse->isVisible());
        auto *finish = portraitEditor->findChild<QPushButton *>("plasmaFinish");
        QVERIFY(finish && finish->isVisible());
        QCOMPARE(portrait->childAt(finish->mapTo(portrait, finish->rect().center())), finish);
        auto *adjust = portraitEditor->findChild<QPushButton *>("plasmaAdjustCrop");
        QVERIFY(adjust && adjust->isVisible());
        QCOMPARE(portrait->childAt(adjust->mapTo(portrait, adjust->rect().center())), adjust);
        QCOMPARE(portrait->childAt(ellipse->mapTo(portrait, ellipse->rect().center())), ellipse);
        QTest::mouseClick(ellipse, Qt::LeftButton);
        QVERIFY(portraitEditor->findChild<QWidget *>("annotationVariantPanel")->isVisible());
    }
    void strokeWidth() {
        EditorSession session;
        QVERIFY(session.open(frames()));
        auto *window = overlay("Wide");
        QVERIFY(window);
        drag(window, {100, 150}, {220, 211});
        auto *editor = window->findChild<AnnotationEditor *>();
        auto *canvas = editor->findChild<QWidget *>("annotationCanvas");
        auto *trigger = editor->findChild<QPushButton *>("annotationWidthTrigger");
        auto *spin = editor->findChild<QSpinBox *>("annotationWidth");
        QVERIFY(canvas && trigger && spin);
        const auto source = editor->resultImage();
        const auto origin = editor->canvasGeometry().topLeft();
        const auto drawLine = [&](int y, int width) {
            QTest::mouseClick(trigger, Qt::LeftButton);
            QVERIFY(spin->isVisible());
            spin->selectAll();
            QTest::keyClicks(spin, QString::number(width));
            QTest::keyClick(spin, Qt::Key_Return);
            QCOMPARE(spin->value(), width);
            editor->findChild<QAbstractButton *>("annotationTool3")->click();
            editor->findChild<QAbstractButton *>("annotationTool4")->click();
            QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, origin + QPoint(12, y));
            QTest::mouseMove(canvas, origin + QPoint(105, y));
            QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, origin + QPoint(105, y));
        };
        drawLine(15, 2);
        drawLine(42, 16);
        const auto originalInk = editor->resultImage();
        const auto preview = canvas->grab().toImage().copy(editor->canvasGeometry());
        QCOMPARE(preview.convertToFormat(originalInk.format()), originalInk);
        QImage hdr(source.size(), QImage::Format_RGBA16FPx4_Premultiplied);
        hdr.setColorSpace(QColorSpace::SRgbLinear);
        hdr.fill(Qt::black);
        const auto hdrInk = editor->resultImageOn(hdr);
        QVERIFY(!hdrInk.isNull());
        for (const int y : {15, 19, 42, 48, 53}) {
            const bool expectedInk = y == 15 || y == 42 || y == 48;
            QCOMPARE(originalInk.pixel(60, y) != source.pixel(60, y), expectedInk);
            QCOMPARE(hdrInk.pixelColor(60, y) != hdr.pixelColor(60, y), expectedInk);
        }
        editor->findChild<QAbstractButton *>("annotationTool0")->click();
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, origin + QPoint(60, 15));
        QTest::mouseClick(trigger, Qt::LeftButton);
        QCOMPARE(spin->value(), 2);
        spin->selectAll();
        QTest::keyClicks(spin, "12");
        QTest::keyClick(spin, Qt::Key_Return);
        const auto revised = editor->resultImage();
        QVERIFY(revised.pixel(60, 19) != source.pixel(60, 19));
        QCOMPARE(revised.copy(0, 30, 120, 30), originalInk.copy(0, 30, 120, 30));
        const auto revisedHdr = editor->resultImageOn(hdr);
        QVERIFY(revisedHdr.pixelColor(60, 19) != hdrInk.pixelColor(60, 19));
        QCOMPARE(revisedHdr.copy(0, 30, 120, 30), hdrInk.copy(0, 30, 120, 30));
        editor->undo();
        QCOMPARE(editor->resultImage(), originalInk);
        editor->redo();
        QCOMPARE(editor->resultImage(), revised);
        QTest::mouseClick(trigger, Qt::LeftButton);
        QCOMPARE(spin->value(), 16); // Editing a selection preserves the next stroke's width.
        QTest::keyClicks(spin, "24");
        QTest::keyClick(spin, Qt::Key_Escape);
        QVERIFY(!spin->isVisible() && window->isVisible());
        QTest::mouseClick(trigger, Qt::LeftButton);
        QCOMPARE(spin->value(), 16);
        QTest::mouseClick(trigger, Qt::LeftButton);
        QSignalSpy requests(&session, &EditorSession::exportRequested);
        window->findChild<QPushButton *>("plasmaCopy")->click();
        QCOMPARE(requests.count(), 1);
        QCOMPARE(qvariant_cast<EditorExport>(requests.front().front()).sdr, revised);
    }
    void wheelResizesMarkGeometry() {
        for (const auto mode : {AnnotationEditor::OutputActions::BuiltIn, AnnotationEditor::OutputActions::ProvidedByHost}) {
            AnnotationEditor editor(mode, nullptr);
            editor.resize(600, 300);
            editor.show();
            QImage base(400, 240, QImage::Format_ARGB32_Premultiplied);
            base.fill(Qt::white);
            editor.setImage(base);
            const QRect preview(40, 30, 200, 120); // Two native pixels per logical pixel.
            editor.setImageDisplayRect(preview);
            QCOMPARE(editor.canvasGeometry(), preview);
            auto *canvas = editor.findChild<QWidget *>("annotationCanvas");
            QVERIFY(canvas);
            const auto choose = [&](const char *name) { editor.findChild<QAbstractButton *>(name)->click(); };
            const QPoint center = preview.topLeft() + QPoint(100, 60);
            const auto draw = [&](const char *variant, QPoint half) {
                choose(variant);
                QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, center - half);
                QTest::mouseMove(canvas, center + half);
                QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, center + half);
            };
            const auto wheel = [&](QPoint at, QPoint delta, Qt::KeyboardModifiers mods = Qt::NoModifier) {
                QWheelEvent event(at, canvas->mapToGlobal(at), {}, delta, Qt::NoButton, mods, Qt::NoScrollPhase, false);
                QApplication::sendEvent(canvas, &event);
            };
            draw("annotationVariantRectRoundedFilled", {25, 15});
            const auto original = editor.resultImage();
            QVERIFY(original != base);
            wheel(center, {0, 120}); // Drawing tool: zoom the view, never the mark.
            QCOMPARE(editor.resultImage(), original);
            if (mode == AnnotationEditor::OutputActions::ProvidedByHost) {
                QVERIFY(editor.canvasGeometry().width() > preview.width());
                wheel(center, {0, -120});
                QCOMPARE(editor.canvasGeometry(), preview);
            }
            choose("annotationTool0");
            wheel(center, {120, 0});
            const auto blank = preview.topLeft() + QPoint(12, 12);
            wheel(blank, {0, 120});
            if (mode == AnnotationEditor::OutputActions::ProvidedByHost) {
                QVERIFY(editor.canvasGeometry().width() > preview.width());
                wheel(blank, {0, -120});
                QCOMPARE(editor.canvasGeometry().size(), preview.size());
            }
            QCOMPARE(editor.resultImage(), original);
            const QPoint offCenter = center + QPoint(10, -5);
            wheel(offCenter, {0, 120});
            if (mode == AnnotationEditor::OutputActions::BuiltIn) {
                QCOMPARE(editor.resultImage(), original);
                continue;
            }
            const auto enlarged = editor.resultImage();
            QVERIFY(enlarged != original);
            QCOMPARE(editor.canvasGeometry(), preview);
            editor.undo();
            QCOMPARE(editor.resultImage(), original);
            editor.redo();
            QCOMPARE(editor.resultImage(), enlarged);
            editor.clearAnnotations();
            draw("annotationVariantRectRoundedFilled", {30, 18});
            QCOMPARE(editor.resultImage(), enlarged); // Same native geometry, style and stroke as a hand-drawn mark.

            draw("annotationVariantArrowCurved", {-48, 24}); // Leftward arrow across the filled rectangle.
            const auto both = editor.resultImage();
            const QPoint onCurve = center + QPoint(-6, -12);
            choose("annotationTool0");
            wheel(onCurve, {0, -120});
            const auto shortened = editor.resultImage();
            QVERIFY(shortened != both);
            editor.undo();
            QCOMPARE(editor.resultImage(), both);
            editor.undo();
            QCOMPARE(editor.resultImage(), enlarged);
            draw("annotationVariantArrowCurved", {-40, 20});
            QCOMPARE(editor.resultImage(), shortened); // Direction, curve, head and rectangle behind it are unchanged.
            draw("annotationTool4", {36, 0}); // Ineligible topmost line prevents reaching the rectangle underneath.
            choose("annotationTool0");
            const auto covered = editor.resultImage();
            wheel(center, {0, 120});
            QCOMPARE(editor.resultImage(), covered);
            wheel(center, {0, 120}, Qt::ControlModifier);
            QVERIFY(editor.canvasGeometry().width() > preview.width());
            QCOMPARE(editor.resultImage(), covered);
        }
    }
    void annotationAndPanDrags() {
        EditorSession session;
        QVERIFY(session.open(frames()));
        auto *window = overlay("Wide");
        QVERIFY(window);
        drag(window, {100, 150}, {220, 211});
        auto *editor = window->findChild<AnnotationEditor *>();
        auto *canvas = editor->findChild<QWidget *>("annotationCanvas");
        const QRect panel = window->geometry();
        const QRect preview = editor->canvasGeometry();
        const QPoint start = preview.center() - QPoint(16, 12);
        const QPoint end = start + QPoint(24, 18);
        const auto original = editor->resultImage();
        editor->findChild<QAbstractButton *>("annotationTool1")->click();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(canvas, end);
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, end);
        const auto marked = editor->resultImage();
        QVERIFY(marked != original);
        editor->findChild<QAbstractButton *>("annotationTool0")->click();
        const QPoint shift(10, 6);
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(canvas, start + shift);
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, start + shift);
        const auto moved = editor->resultImage();
        QVERIFY(moved != marked && moved != original);
        editor->undo();
        QCOMPARE(editor->resultImage(), marked);
        editor->fitImage();
        for (const auto button : {Qt::MiddleButton, Qt::LeftButton}) {
            const auto beforePan = editor->canvasGeometry();
            if (button == Qt::LeftButton) QTest::keyPress(canvas, Qt::Key_Space);
            QTest::mousePress(canvas, button, Qt::NoModifier, start);
            QTest::mouseMove(canvas, start + shift);
            QTest::mouseRelease(canvas, button, Qt::NoModifier, start + shift);
            if (button == Qt::LeftButton) QTest::keyRelease(canvas, Qt::Key_Space);
            QCOMPARE(editor->canvasGeometry(), beforePan.translated(shift));
            QCOMPARE(window->geometry(), panel);
            QCOMPARE(editor->resultImage(), marked);
        }
    }
    void outlinedPreview() {
        EditorSession session;
        const auto input = frames();
        QVERIFY(session.open(input));
        auto *window = overlay("Wide");
        QVERIFY(window);
        const QRect selection(100, 150, 120, 61);
        drag(window, selection.topLeft(), selection.bottomRight() + QPoint(1, 1));
        auto *editor = window->findChild<AnnotationEditor *>();
        QVERIFY(editor);
        const auto frame = std::ranges::find_if(input, [](const auto &f) { return f.name == "Wide"; });
        QCOMPARE(editor->resultImage().convertToFormat(frame->sdr.format()), frame->sdr.copy(selection));
        for (const auto theme : {"annotationThemeLight", "annotationThemeDark"}) {
            auto *palette = editor->findChild<QAbstractButton *>("annotationColorTrigger");
            palette->click();
            editor->findChild<QAbstractButton *>(theme)->click();
            palette->click();
            QApplication::processEvents();
            const QPoint origin = editor->mapTo(window, QPoint{});
            const QRect image = editor->canvasGeometry().translated(origin);
            const QRect toolbar = editor->toolbarGeometry().translated(origin);
            const QImage surface = window->grab().toImage();
            QCOMPARE(surface.size(), window->size()); // Wide has DPR 1.
            QCOMPARE(surface.copy(image).convertToFormat(frame->sdr.format()), frame->sdr.copy(selection));
            QCOMPARE(surface.pixelColor(toolbar.center()).alpha(), 255);
            const QRect outlined = image.adjusted(-1, -1, 1, 1);
            const QColor line = surface.pixelColor(outlined.topLeft());
            QCOMPARE(line.alpha(), 255);
            for (const auto &edge : QRegion(outlined).subtracted(image)) {
                for (int y = edge.top(); y <= edge.bottom(); ++y)
                    for (int x = edge.left(); x <= edge.right(); ++x)
                        QCOMPARE(surface.pixelColor(x, y), line);
            }
            const QRegion margins = QRegion(window->rect()).subtracted(outlined).subtracted(toolbar);
            QVERIFY(!margins.isEmpty());
            for (const auto &rect : margins) {
                for (int y = rect.top(); y <= rect.bottom(); ++y)
                    for (int x = rect.left(); x <= rect.right(); ++x)
                        QCOMPARE(surface.pixelColor(x, y).alpha(), 0);
            }
        }
    }
    void saveAsReplacement() {
        QTemporaryDir destination;
        QVERIFY(destination.isValid());
        const auto existing = destination.filePath("chosen.png");
        QFile previous(existing);
        QVERIFY(previous.open(QIODevice::NewOnly | QIODevice::WriteOnly));
        QCOMPARE(previous.write("previous"), 8);
        previous.close();
        EditorSession ui;
        QSignalSpy exports(&ui, &EditorSession::exportRequested);
        QVERIFY(ui.open(frames()));
        auto *w = overlay("Wide");
        QVERIFY(w);
        drag(w, {120, 120}, {180, 180});
        auto *saveAs = w->findChild<QPushButton *>("plasmaSaveAs");
        QVERIFY(saveAs);
        const auto previewSize = w->size();
        const auto choose = [&](const QString &path) {
            auto *more = w->findChild<QAbstractButton *>("annotationMore");
            QTest::mouseClick(more, Qt::LeftButton);
            QVERIFY(saveAs->isVisible());
            QCOMPARE(w->childAt(saveAs->mapTo(w, saveAs->rect().center())), saveAs);
            QTest::mouseClick(saveAs, Qt::LeftButton);
            auto dialogs = w->findChildren<QFileDialog *>();
            auto visible = std::ranges::find_if(dialogs, [](auto *dialog) { return dialog->isVisible(); });
            QVERIFY(visible != dialogs.end());
            (*visible)->setDirectory(QFileInfo(path).absolutePath());
            (*visible)->selectFile(QFileInfo(path).fileName());
            QCOMPARE((*visible)->selectedFiles(), QStringList{path});
            auto *buttons = (*visible)->findChild<QDialogButtonBox *>();
            QVERIFY(buttons);
            auto *accept = buttons->button(QDialogButtonBox::Save);
            QVERIFY(accept && accept->isEnabled());
            QVERIFY(w->rect().contains(accept->mapTo(w, accept->rect().center())));
            accept->click();
            QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        };
        choose(existing);
        QCOMPARE(w->size(), previewSize);
        QCOMPARE(exports.count(), 0);
        auto *keep = w->findChild<QPushButton *>("plasmaKeepFile");
        QVERIFY(keep && keep->isVisible());
        keep->click();
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        choose(existing);
        auto *replace = w->findChild<QPushButton *>("plasmaReplace");
        QVERIFY(replace && replace->isVisible());
        replace->click();
        QCOMPARE(exports.count(), 1);
        const auto request = qvariant_cast<EditorExport>(exports.front().front());
        QCOMPARE(request.path, existing);
        QCOMPARE(request.action, EditorAction::SaveAs);
        QVERIFY(request.replaceConfirmed);
        QVERIFY(previous.open(QIODevice::ReadOnly));
        QCOMPARE(previous.readAll(), QByteArray("previous"));
        ui.complete("Cannot write");
        choose(destination.filePath("new.png"));
        QCOMPARE(exports.count(), 2);
        QVERIFY(!qvariant_cast<EditorExport>(exports.back().front()).replaceConfirmed);
        QVERIFY(!QFile::exists(destination.filePath("new.png")));
    }
    void downgradeAndClamp() {
        QString error;
        EditorSession ui;
        QList<EditorExport> requests;
        connect(&ui, &EditorSession::exportRequested, this, [&](const auto &r) { requests.append(r); });
        QVERIFY2(ui.open(frames(false), &error), qPrintable(error));
        auto *w = overlay("Portrait");
        QVERIFY(w);
        drag(w, {550, 850}, {850, 1100});
        auto *copy = w->findChild<QPushButton *>("plasmaCopy");
        auto *allow = w->findChild<QPushButton *>("plasmaContinueSdr");
        QVERIFY(copy && !copy->isEnabled() && allow);
        copy->click();
        QCOMPARE(requests.size(), 0);
        auto *ocr = w->findChild<QAbstractButton *>("annotationLiveText");
        QVERIFY(ocr && ocr->isHidden());
        allow->click();
        QVERIFY(ocr->isVisible());
        copy->click();
        QCOMPARE(requests.size(), 1);
        QCOMPARE(requests.back().sdr.size(), QSize(75, 75));
        QCOMPARE(requests.back().sdr.pixel(0, 0), qRgb(825 % 251, 1275 % 251, 201));
        ui.cancel(); ui.complete("Late error");
        QVERIFY(!w->isVisible());
    }
    void incorrectOutputAndEsc() {
        auto data = frames();
        EditorSession ui;
        QSignalSpy exports(&ui, &EditorSession::exportRequested);
        const auto good = data;
        data[0].name = data[1].name;
        QVERIFY(!ui.open(data));
        QVERIFY(!overlay("Portrait"));
        QVERIFY(ui.open(good));
        auto *w = overlay("Wide");
        QVERIFY(w);
        drag(w, {780, 550}, {850, 610});
        auto *save = w->findChild<QPushButton *>("plasmaSave");
        QVERIFY(save && save->isEnabled());
        save->click();
        QCOMPARE(exports.count(), 1);
        auto r = qvariant_cast<EditorExport>(exports.at(0).at(0));
        QVERIFY(r.hdr.isNull() && r.path.endsWith(".png"));
        QCOMPARE(r.sdr.size(), QSize(20, 50));
        QCOMPARE(r.sdr.pixel(0, 0), qRgb(780 % 251, 550 % 251, 19));
        ui.complete("Retry");
        QTest::keyClick(w, Qt::Key_Escape);
        QCOMPARE(exports.count(), 1);
        QVERIFY(!w->isVisible());
    }
};

class NativeEditorTest : public QObject {
    Q_OBJECT
private slots:
    void nativePreviewLifecycle() {
        auto *screen = QApplication::primaryScreen();
        QCOMPARE(screen->name(), "PS-HDR-0");
        QCOMPARE(screen->size(), QSize(384, 128));
        QImage sdr(screen->size(), QImage::Format_RGB32);
        sdr.fill(Qt::white);
        QImage hdr(screen->size(), QImage::Format_RGBA16FPx4);
        hdr.setColorSpace(QColorSpace::SRgbLinear);
        hdr.fill(QColor::fromRgbF(4, 4, 4));
        EditorSession session;
        QVERIFY(session.open({{screen->name(), screen->geometry(), sdr, hdr, true, 220, {}}}));
        auto *window = overlay("PS-HDR-0");
        QVERIFY(window);
        auto *hint = window->findChild<QLabel *>();
        QVERIFY(hint);
        QTRY_VERIFY(hint->text().startsWith("HDR preview"));

        const QRect region(48, 30, 240, 84);
        drag(window, region.topLeft(), region.bottomRight() + QPoint(1, 1));
        auto *editor = window->findChild<AnnotationEditor *>();
        QVERIFY(editor);
        QTRY_VERIFY(editor->externalImagePresentation());
        auto *canvas = editor->findChild<QWidget *>("annotationCanvas");
        auto *gain = editor->findChild<QSlider *>("annotationHdrGain");
        auto *pen = editor->findChild<QAbstractButton *>("annotationTool5");
        auto *format = window->findChild<QComboBox *>();
        QVERIFY(canvas && gain && pen && format);
        const QRect fitted = editor->canvasGeometry();
        QWheelEvent wheel(fitted.center(), canvas->mapToGlobal(fitted.center()), {}, {0, 1200}, Qt::NoButton,
                          Qt::ControlModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(canvas, &wheel);
        QVERIFY(editor->canvasGeometry().width() > fitted.width());
        QVERIFY(!editor->rect().contains(editor->canvasGeometry()));
        QTRY_VERIFY(editor->externalImagePresentation());
        editor->fitImage();
        pen->click();
        gain->setValue(400);
        const QPoint center = editor->canvasGeometry().center();
        QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, center - QPoint(8, 4));
        QTest::mouseMove(canvas, center + QPoint(12, 5));
        QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, center + QPoint(12, 5));
        QTRY_VERIFY(editor->externalAnnotationPresentation());
        editor->undo();
        QTRY_VERIFY(editor->externalImagePresentation() && !editor->externalAnnotationPresentation());
        editor->redo();
        QTRY_VERIFY(editor->externalAnnotationPresentation());

        auto *adjust = window->findChild<QPushButton *>("plasmaAdjustCrop");
        QVERIFY(adjust);
        for (const bool accept : {false, true}) {
            adjust->click();
            QTRY_COMPARE(window->size(), screen->size());
            auto *surface = window->childAt(region.center());
            QVERIFY(surface && surface != canvas);
            // The source is opaque. A transparent parent pixel inside the proposed crop proves the child took over.
            QTRY_COMPARE(window->grab().toImage().pixelColor(region.center()).alpha(), 0);
            if (accept) drag(surface, region.topLeft(), region.topLeft() + QPoint(5, 4));
            else QTest::keyClick(surface, Qt::Key_Escape);
            QTRY_VERIFY(editor->externalAnnotationPresentation());
            QCOMPARE(editor->resultImage().size(), accept ? region.size() - QSize(5, 4) : region.size());
        }

        format->setCurrentIndex(format->findData(false));
        QTRY_VERIFY(!editor->externalImagePresentation());
        format->setCurrentIndex(format->findData(true));
        window->repaint(); // Queue an annotated frame, then supersede it before the event loop returns.
        editor->reselectRequested();
        QTRY_VERIFY(hint->isVisible() && hint->text().startsWith("HDR preview"));
        QTRY_COMPARE(window->size(), screen->size());
        session.cancel();
        QVERIFY(QThreadPool::globalInstance()->waitForDone(3000));
        QApplication::processEvents();
        QVERIFY(!window->isVisible());
    }
};

int main(int argc, char **argv) {
    QTemporaryDir home;
    if (!home.isValid()) return 1;
    qputenv("HOME", QFile::encodeName(home.path()));
    qputenv("XDG_CONFIG_HOME", QFile::encodeName(home.filePath("config")));
    QApplication app(argc, argv);
    if (argc == 2 && QByteArrayView(argv[1]) == "nativePreviewLifecycle") {
        NativeEditorTest test;
        return QTest::qExec(&test, argc, argv);
    }
    PlasmaEditorTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "plasma_editor_test.moc"
