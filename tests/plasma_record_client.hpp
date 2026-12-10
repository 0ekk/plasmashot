#include <QSpinBox>
#include <QComboBox>
#include <QLabel>
#include "plasma/record_controls.hpp"
#include "shared/audio_timeline.hpp"

// Drive the negotiated GUI entry and observe the same private channel as KWin.
static void exerciseRecordClient(QApplication &app, int wire, const QTemporaryDir &home) {
    const QRect crop(-680, 140, 320, 240);
    const auto next = [&](const char *kind) {
        std::optional<ipc::Packet> packet;
        require(QTest::qWaitFor([&] { packet = ipc::receive(wire); return packet.has_value(); }, 10000), kind);
        if (packet->message.value("kind") != QLatin1String(kind))
            qFatal("Expected %s, received %s", kind, qPrintable(packet->message.value("kind").toString()));
        return *packet;
    };
    for (auto *s : app.screens()) {
        QImage image(s->size(), QImage::Format_RGBA8888);
        image.fill(Qt::blue);
        require(ipc::sendFrame(wire, {s->name(), s->geometry(), image}), "Send frozen recording controls");
    }
    require(ipc::send(wire, {{"kind", "ready"}, {"count", int(app.screens().size())}, {"recording", true}}), "Negotiate recording");
    next("opened");
    QWidget *picker = nullptr;
    for (auto *w : app.topLevelWidgets()) if (w->objectName() == "plasmaScreen-Wide") picker = w;
    require(picker, "Find Wide recording picker");
    QTest::mousePress(picker, Qt::LeftButton, Qt::NoModifier, {120, 140});
    QTest::mouseRelease(picker, Qt::LeftButton, Qt::NoModifier, {440, 380});
    auto *edit = picker->findChild<AnnotationEditor *>();
    require(edit && edit->isVisible(), "Select the recording region");
    const auto original = edit->resultImage();
    const auto click = [&](const char *name) {
        for (auto *b : picker->findChildren<QAbstractButton *>(name)) {
            if (!b->isVisible() || !b->isEnabled()) continue;
            require(picker->childAt(b->mapTo(picker, b->rect().center())) == b, name);
            QTest::mouseClick(b, Qt::LeftButton);
            return;
        }
        qFatal("Expected active button %s", name);
    };
    const auto options = [&] {
        click("annotationMore");
        click("plasmaRecord");
        for (auto *w : picker->findChildren<QWidget *>("plasmaRecordControls")) if (w->isVisible()) return w;
        qFatal("No visible recording controls");
    };
    const auto restored = [&] {
        require(QTest::qWaitFor([&] { return edit->isVisible(); }) && edit->resultImage() == original,
                "Restore the editable crop");
    };
    auto *form = options();
    auto *format = form->findChild<QComboBox *>("plasmaRecordFormat");
    auto *audio = form->findChild<QComboBox *>("plasmaRecordAudio");
    auto *duration = form->findChild<QSpinBox *>("plasmaRecordDuration");
    for (const auto animation : {"gif", "apng", "webp"}) {
        format->setCurrentIndex(format->findData(QString::fromLatin1(animation)));
        require(format->currentIndex() >= 0 && duration->isVisible() && !audio->isVisible(), "Offer a fixed animation duration without audio");
    }
    for (const auto video : {"mp4", "mkv", "webm", "mov"}) {
        format->setCurrentIndex(format->findData(QString::fromLatin1(video)));
        require(format->currentIndex() >= 0 && audio->isVisible() && !duration->isVisible(), "Offer video audio choices for each container");
    }
    auto *output = form->findChild<QComboBox *>("plasmaRecordOutput");
    auto *input = form->findChild<QComboBox *>("plasmaRecordInput");
    auto *mix = form->findChild<QComboBox *>("plasmaRecordMix");
    audio->setCurrentIndex(audio->findData(int(RecordAudio::System)));
    require(output->isVisible() && !input->isVisible() && !mix->isVisible(), "Choose a playback device for system audio");
    audio->setCurrentIndex(audio->findData(int(RecordAudio::Microphone)));
    require(!output->isVisible() && input->isVisible() && !mix->isVisible(), "Choose an input device for microphone audio");
    audio->setCurrentIndex(audio->findData(int(RecordAudio::Mix)));
    require(output->isVisible() && input->isVisible() && mix->isVisible(), "Choose both devices and a mix preset");
    require(QTest::qWaitFor([&] { return output->findText("Test speakers") >= 0 && input->findText("Test microphone") >= 0; }), "Discover named playback and microphone devices");
    output->setCurrentIndex(output->findText("Test speakers"));
    input->setCurrentIndex(input->findText("Test microphone"));
    auto *systemGain = form->findChild<QSpinBox *>("plasmaRecordSystemGain");
    auto *micGain = form->findChild<QSpinBox *>("plasmaRecordMicGain");
    require(systemGain->isVisible() && micGain->isVisible() && systemGain->value() == -8 && micGain->value() == 9, "Load configured manual mixing gains");
    systemGain->setValue(-4);
    QObject::connect(qobject_cast<RecordControls *>(form), &RecordControls::startRequested, [](const EditorRecordRequest &r) {
        const auto &d = r.defaults;
        require(d.recordAudio == RecordAudio::Mix && d.recordFormat == "mov" && d.recordAudioOutput == "speakers" && d.recordAudioInput == "mic" &&
                d.recordAudioMix == "manual" && d.recordAudioSystemGain == -4 && d.recordAudioMicGain == 9 && !d.recordAudioEchoCancellation,
                "Pass selected devices, mix, gains and echo policy to the recording worker");
    });
    form->findChild<QSpinBox *>("plasmaRecordCountdown")->setValue(3);
    click("plasmaRecordStart");
    auto *label = form->findChild<QLabel *>("plasmaRecordingStatus");
    require(label->isVisible() && label->text().contains("3"), "Show the countdown before acquisition");
    click("plasmaRecordCancel");
    restored();
    require(!ipc::receive(wire), "Countdown cancellation opens no capture or stage");
    const auto begin = [&] {
        auto *controls = options();
        click("plasmaRecordStart");
        const auto packet = next("record-start");
        require(packet.fd.isValid() && ipc::readGeometry(packet.message) == crop && packet.message.value("output") == "Wide" &&
                !packet.message.contains("window") && packet.message.value("name").toString().endsWith(".mp4"), "Request a file for the original global region");
        return controls;
    };
    begin();
    require(ipc::send(wire, {{"kind", "record-error"}, {"error", "Destination occupied"}}), "Refuse staging");
    restored();
    QFile file;
    const auto stage = [&](const QString &name) {
        file.setFileName(home.filePath(name));
        require(file.open(QIODevice::ReadWrite | QIODevice::NewOnly, QFileDevice::ReadOwner | QFileDevice::WriteOwner), "Create an owner-only staging descriptor");
    };
    stage("cancelled-movie");
    const auto started = [&] {
        auto *controls = begin();
        require(ipc::send(wire, {{"kind", "record-started"}}, file.handle()), "Return the movie descriptor");
        next("record-pull");
        return controls;
    };
    QImage image(crop.size(), QImage::Format_RGBA8888);
    image.fill(Qt::green);
    const auto frame = [&] {
        require(ipc::sendFrame(wire, {QStringLiteral("Wide"), crop, image}, hyprcapture::audio::monotonicUs()), "Send a timestamped native frame");
    };
    started();
    click("plasmaRecordCancel");
    frame();
    next("record-cancel");
    require(ipc::send(wire, {{"kind", "record-cancelled"}}), "Discard a pending recording");
    restored();
    require(file.size() == 0, "Cancelling never finalizes the movie");
    const auto finish = [&](const QString &name) {
        file.close();
        stage(name);
        auto *controls = started();
        frame();
        next("record-pull");
        image.fill(Qt::red);
        frame();
        next("record-pull");
        click("plasmaRecordStop");
        frame();
        next("record-stop");
        const auto end = qint64(hyprcapture::audio::monotonicUs());
        require(ipc::send(wire, {{"kind", "record-stopped"}, {"timestampUs", end}}), "Acknowledge capture stop");
        next("record-publish");
        int stageHandles = 0;
        const QDir descriptors(QStringLiteral("/proc/self/fd"));
        for (const auto &entry : descriptors.entryList(QDir::System | QDir::Files | QDir::NoDotAndDotDot))
            if (QFileInfo(descriptors.filePath(entry)).symLinkTarget() == file.fileName()) ++stageHandles;
        require(stageHandles == 1, "Only the test compositor retains a movie descriptor at publication");
        require(!controls->findChild<QPushButton *>("plasmaRecordCancel")->isEnabled(), "Disable Cancel once the compositor owns publication");
        require(file.seek(0) && file.read(12).mid(4, 4) == "ftyp", "The private movie is finalized before publication");
    };
    finish("refused-movie");
    require(ipc::send(wire, {{"kind", "result"}, {"error", "Destination occupied"}, {"saved", false}}), "Refuse the completed recording");
    restored();
    finish("published-movie");
    require(ipc::send(wire, {{"kind", "result"}, {"error", ""}, {"saved", true}}), "Acknowledge guarded recording publication");
    require(QTest::qWaitFor([&] { return !picker->isVisible(); }), "Close only after publication");
}
