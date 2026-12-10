// Exercise the installed editor's publication code with real Qt controls on a private channel.
#define main plasmaApplicationMain
#include "plasma/main.cpp"
#undef main

#include "ui/annotation_editor.hpp"
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QTest>
#include <sys/socket.h>

using namespace hyprcapture;
using namespace hyprcapture::plasma;

namespace {
void require(bool value, const char *description) {
    if (!value) qFatal("%s", description);
}
}

#include "plasma_scroll_client.hpp"
#include "plasma_record_client.hpp"

int main(int argc, char **argv) {
    if (argc == 2 && qstrcmp(argv[1], "--sound-list-devices") == 0) {
        puts(R"({"outputs":[{"name":"speakers","description":"Test speakers"}],"inputs":[{"name":"mic","description":"Test microphone"}]})");
        return 0;
    }
    if (argc != 3) return 2;
    const QByteArray mode(argv[1]);
    const bool hdrChoices = mode.startsWith("hdr-");
    const bool hdrSource = hdrChoices || mode == "legacy-hdr-copy";
    const bool copy = mode == "copy" || mode == "legacy-copy" || mode == "hdr-copy" || mode == "legacy-hdr-copy";
    const bool legacy = mode.startsWith("legacy-");
    const bool displaySet = mode == "display-set" || mode == "hdr-set";
    const bool preview = mode == "preview" || mode == "preview-notify" || mode == "preview-both" || mode == "no-output" || mode == "hdr-preview" || mode == "hdr-sdr-card";
    const bool combined = mode == "save-and-copy" || mode == "hdr-combined";
    const bool pin = mode == "pin";
    const bool preferences = preview || combined || pin;
    const bool thumbnail = hdrChoices ? (combined || preview || displaySet) :
        !legacy && !pin && !combined && mode != "no-output" && mode != "disabled" && mode != "notify-only" && mode != "preview-notify";
    const bool notify = mode == "preview-notify" || mode == "preview-both" || (!hdrChoices && !legacy && !preferences && !copy && mode != "disabled");
    QTemporaryDir home;
    require(home.isValid(), "Create test HOME");
    for (const auto *key : {"HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME", "XDG_RUNTIME_DIR"})
        qputenv(key, QFile::encodeName(home.path()));
    qputenv("QT_QPA_PLATFORM", "offscreen:configfile=" + QByteArray(argv[2]));
    qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=" + QFile::encodeName(home.filePath("no-bus")));
    qputenv("DBUS_SYSTEM_BUS_ADDRESS", qgetenv("DBUS_SESSION_BUS_ADDRESS"));
    if (mode == "disabled" || mode == "notify-only") {
        QFile settings(home.filePath("hyprcapture-plasma.ini"));
        require(settings.open(QIODevice::WriteOnly), "Open test settings");
        settings.write("[Capture]\nshow_thumbnail=false\nscreenshot_notification=");
        settings.write(notify ? "true\n" : "false\n");
    }
    ui::SessionLockApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    QImage stamp(8, 6, QImage::Format_RGBA8888);
    if (hdrSource && !ui::hdrHeicAvailable()) return 77;
    if (preferences || hdrChoices) {
        stamp.fill(QColor(255, 0, 255, 128));
        require(stamp.save(home.filePath("mark.png")), "Create a semitransparent test watermark");
        QSettings settings(home.filePath("hyprcapture-plasma.ini"), QSettings::IniFormat);
        settings.beginGroup("Capture");
        settings.setValue("save", combined);
        settings.setValue("clipboard", combined);
        settings.setValue("show_thumbnail", thumbnail);
        settings.setValue("screenshot_notification", notify);
        settings.setValue("watermark", home.filePath("mark.png"));
        settings.setValue("watermark_width", "8px");
        settings.setValue("watermark_offset", "22 18");
        settings.setValue("watermark_position", "up-left");
        if (hdrChoices) {
            settings.setValue("screenshot_mode", "hdr");
            settings.setValue("hdr_clipboard_format", preview ? "sdr" : "heic");
            settings.setValue("hdr_drag_format", combined || mode == "hdr-sdr-card" ? "sdr" : "heic");
            settings.setValue("hdr_save_sdr", true);
        }
    }
    int wire[2], lease[2];
    for (auto fds : {wire, lease}) require(!socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, fds), "Create private socket pair");
    ui::SessionLockGuard guard(lease[1]);
    if (mode == "scroll-window-hdr") {
        if (!ui::hdrHeicAvailable()) return 77;
        QSettings settings(home.filePath("hyprcapture-plasma.ini"), QSettings::IniFormat);
        settings.setValue("Capture/screenshot_mode", "hdr");
        settings.setValue("Capture/hdr_clipboard_format", "heic");
    }
    if (mode == "record-client") {
        QSettings settings(home.filePath("hyprcapture-plasma.ini"), QSettings::IniFormat);
        settings.beginGroup("Capture");
        settings.setValue("record_audio_mix", "manual");
        settings.setValue("record_audio_system_gain", -8);
        settings.setValue("record_audio_mic_gain", 9);
        settings.setValue("record_audio_echo_cancellation", 0);
    }
    EditorConnection connection(wire[1], guard);
    if (mode == "record-client" || mode == "scroll-region" || mode == "scroll-window-hdr") {
        if (mode == "record-client") exerciseRecordClient(app, wire[0], home);
        else exerciseScrollClient(app, wire[0], mode == "scroll-window-hdr");
        close(wire[0]);
        close(lease[0]);
        return 0;
    }
    QSocketNotifier events(wire[0], QSocketNotifier::Read);
    QWidget *picker = nullptr;
    QImage original;
    QString stagePath;
    bool published = false;
    QObject::connect(&events, &QSocketNotifier::activated, &app, [&] {
        const auto packet = ipc::receive(wire[0], hdrChoices);
        require(bool(packet), "Receive editor packet");
        const auto &m = packet->message;
        if (m.value("kind") == "opened") {
            for (auto *w : app.topLevelWidgets()) if (w->objectName() == "plasmaScreen-Wide" && w->isVisible()) picker = w;
            require(picker, "Open the named output");
            if (displaySet) {
                for (const auto *name : {"plasmaWindowOptions", "plasmaEachDisplay"}) {
                    auto *button = picker->findChild<QAbstractButton *>(name);
                    require(button && button->isVisible() && button->isEnabled(), "Select the display set");
                    button->click();
                }
                if (auto *fallback = picker->findChild<QPushButton *>("plasmaContinueSdr"); fallback && fallback->isVisible()) fallback->click();
            } else {
                QTest::mousePress(picker, Qt::LeftButton, Qt::NoModifier, {30, 25});
                QTest::mouseRelease(picker, Qt::LeftButton, Qt::NoModifier, {775, 570});
            }
            auto *edit = picker->findChild<AnnotationEditor *>();
            auto *action = picker->findChild<QPushButton *>(pin ? "annotationPin" : preferences ? "plasmaFinish" : copy ? "plasmaCopy" : "plasmaSave");
            require(edit && action && action->isEnabled(), "Select a native crop");
            require(!picker->findChild<QAbstractButton *>("plasmaRecord"), "Offer recording only for a negotiated single capture source");
            const auto before = edit->resultImage().convertToFormat(QImage::Format_RGBA8888);
            auto *rectangle = edit->findChild<QAbstractButton *>("annotationTool1");
            auto *canvas = edit->findChild<QWidget *>("annotationCanvas");
            require(rectangle && canvas, "Find the rectangle tool");
            rectangle->click();
            const auto center = edit->canvasGeometry().center();
            QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, center - QPoint(30, 20));
            QTest::mouseMove(canvas, center + QPoint(30, 20));
            QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, center + QPoint(30, 20));
            original = edit->resultImage().convertToFormat(QImage::Format_RGBA8888);
            require(original != before, "Render the vector annotation into the reference image");
            require(hdrSource || displaySet || original.width() > 2048, "Exercise a native crop wider than 2048 pixels");
            require(original.pixelColor(0, 0).alpha() < 255, "Preserve the transparent source");
            if (preferences || hdrChoices) {
                auto composed = edit->resultImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
                QPainter painter(&composed);
                painter.drawImage(22, 18, stamp.convertToFormat(QImage::Format_ARGB32_Premultiplied));
                painter.end();
                original = composed.convertToFormat(QImage::Format_RGBA8888);
                require(original != edit->resultImage().convertToFormat(QImage::Format_RGBA8888), "Keep the editable and OCR source unwatermarked");
            }
            if (preferences) {
                picker->findChild<QAbstractButton *>("annotationMore")->click();
                require(action->isVisible(), "Offer the negotiated action in More");
            } else if (!hdrChoices) require(!picker->findChild<QPushButton *>("plasmaFinish"), "Legacy effects keep explicit actions only");
            action->click();
        } else if (m.value("kind") == (displaySet ? "stage-set" : "stage")) {
            require(!copy && packet->fd.isValid(), "Save requests a destination");
            require(m.value("companion").toBool() == hdrChoices, "Request companions only for negotiated HDR saves");
            const auto destination = QFileInfo(QStringLiteral("/proc/self/fd/%1").arg(packet->fd.fileDescriptor())).canonicalFilePath();
            require(destination.startsWith(home.path() + '/'), "Use the isolated destination");
            stagePath = destination + "/.hyprcapture-test";
            require(QDir().mkdir(stagePath, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner), "Create a private stage");
            if (displaySet) require(QDir(stagePath).mkdir("set"), "Create staged display set");
            QDBusUnixFileDescriptor stage;
            stage.giveFileDescriptor(open(QFile::encodeName(stagePath), O_DIRECTORY | O_CLOEXEC));
            require(ipc::send(wire[0], {{"kind", "stage"}, {"error", ""}, {"directory", ".hyprcapture-test"}}, stage.fileDescriptor()), "Return stage");
        } else {
            const auto kind = pin ? "pin" : preview ? "preview" : copy ? "copy" : "publish";
            require(m.value("kind") == kind && !published, "One publication per user action");
            require(m.value("clipboard").toBool() == combined, "Only combined Finish publishes both outputs");
            if (thumbnail || notify) {
                require(m.value("feedback").toBool() && m.value("output") == "Wide", "Negotiate feedback on the editing output");
                require(m.value("thumbnail") == thumbnail && m.value("notify") == notify, "Honor both feedback preferences");
                if (preferences) require(m.value("mode") == "region" && m.value("windowTitle") == "region" && m.value("windowClass") == "region", "Send region feedback metadata");
            } else if (preferences || hdrChoices) require(!m.contains("feedback"), "Suppress disabled feedback");
            else require(m.size() == 1, "Preserve the legacy publication packet");
            require(packet->fd.isValid() == (copy || thumbnail || combined || pin), "Send pixels only when required");
            if (packet->fd.isValid()) {
                require(ipc::isSealedPng(packet->fd.fileDescriptor()), "Send a sealed PNG");
                const auto data = ipc::readSealed(packet->fd.fileDescriptor(), ipc::maxPngBytes);
                if (mode == "save") require(data.size() > 8 * 1024 * 1024, "Exercise a native PNG larger than 8 MiB");
                require(QImage::fromData(data, "PNG").convertToFormat(QImage::Format_RGBA8888) == original,
                        "Transmit every annotated SDR pixel and alpha value");
            }
            const bool formatOptions = hdrChoices && (copy || thumbnail || combined);
            const bool heicFd = formatOptions && mode != "hdr-sdr-card";
            require(packet->heic.isValid() == heicFd, "Attach an HDR descriptor only when a consumer needs HEIC");
            if (heicFd) require(ipc::isSealedHeic(packet->heic.fileDescriptor()), "Send a sealed HEIC bitstream");
            if (formatOptions) {
                require(m.value("clipboardFormat") == (preview ? "sdr" : "heic"), "Select the configured clipboard format");
                require(m.value("dragFormat") == (combined || mode == "hdr-sdr-card" ? "sdr" : "heic"), "Select independent drag format");
            } else require(!m.contains("clipboardFormat") && !m.contains("dragFormat"), "Keep legacy and file-only messages compatible");
            if (displaySet) {
                const QDir files(stagePath + "/set");
                const auto selected = files.entryList({ui::hdrHeicAvailable() ? "*-Wide.heic" : "*-Wide.png"}, QDir::Files);
                require(selected.size() == 1 && QFileInfo(files.filePath(selected.front())).size() > 0, "Save the selected HDR output in its own format");
                const auto peer = files.entryList({"*-Portrait.png"}, QDir::Files);
                require(peer.size() == 1 && QImage(files.filePath(peer.front())).pixelColor(0, 0) == Qt::blue, "Save the other output's SDR pixels separately");
                if (hdrChoices) {
                    const auto pngs = files.entryList({"*-Wide.png"}, QDir::Files);
                    require(files.entryList(QDir::Files).size() == 3 && pngs.size() == 1, "Save a companion only for the HDR member");
                    require(QImage(files.filePath(pngs.front())).convertToFormat(QImage::Format_RGBA8888) == original, "Keep set companion pixels and alpha");
                }
            } else if (!stagePath.isEmpty()) {
                if (hdrChoices) {
                    QFile file(stagePath + "/image");
                    require(file.open(QIODevice::ReadOnly), "Open the staged primary");
                    const auto bytes = file.readAll();
                    require(bytes.mid(4, 4) == "ftyp", "Save a HEIF primary");
                    if (combined) require(bytes == ipc::readSealed(packet->heic.fileDescriptor(), ipc::maxPngBytes), "Use the same HEIC for Save and Copy");
                }
                require(QImage(stagePath + (hdrChoices ? "/companion" : "/image")).convertToFormat(QImage::Format_RGBA8888) == original,
                        "Write the same edited native pixels as the clipboard, including the watermark");
            }
            published = true;
            require(ipc::send(wire[0], {{"kind", "result"}, {"error", ""}}), "Acknowledge the publication");
        }
    });
    for (auto *screen : app.screens()) {
        const bool wide = screen->name() == "Wide";
        QImage image(screen->size() * (wide && !hdrSource && !displaySet ? 3 : 1), QImage::Format_RGBA8888);
        image.fill(wide ? QColor(32, 180, 90, 128) : QColor(Qt::blue));
        if (mode == "save" && screen->name() == "Wide") {
            QRandomGenerator random(42);
            random.fillRange(reinterpret_cast<quint32 *>(image.bits()), image.sizeInBytes() / sizeof(quint32));
            image.setPixelColor(90, 75, QColor(32, 180, 90, 128));
        }
        const auto linear = (displaySet || hdrSource) && wide ? image.convertToFormat(QImage::Format_RGBA16FPx4) : QImage{};
        require(ipc::sendFrame(wire[0], {screen->name(), screen->geometry(), image, linear, !linear.isNull(), 203.0f, {}}), "Send synthetic display pixels");
    }
    QJsonObject ready{{"kind", "ready"}, {"count", int(app.screens().size())}};
    if (displaySet) {
        ready.insert("displaySet", true);
        ready.insert("recording", true);
    }
    if (preferences || hdrChoices) ready.insert("outputPreferences", true);
    if (hdrChoices) ready.insert("hdrOutputChoices", true);
    if (pin) ready.insert("pin", true);
    if (!legacy) ready.insert("resultFeedback", true);
    require(ipc::send(wire[0], ready), "Negotiate the effect capabilities");
    require(app.exec() == 0 && published && !picker->isVisible(), "Close the editor after the accepted publication");
    close(wire[0]);
    close(lease[0]);
}
