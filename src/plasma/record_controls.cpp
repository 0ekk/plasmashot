#include "record_controls.hpp"
#include "media_encoder.hpp"
#include "ui/capture_output.hpp"
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFormLayout>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QTimer>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>
#include <algorithm>

namespace hyprcapture::plasma {
RecordControls::RecordControls(const CaptureDefaults &defaults, const FilenameMetadata &metadata, bool transparent, QWidget *parent)
    : QWidget(parent) {
    setObjectName(QStringLiteral("plasmaRecordControls"));
    setAutoFillBackground(true);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(5, 3, 5, 3);
    auto *scroll = new QScrollArea(this);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    auto *settings = new QWidget(scroll);
    auto *form = new QFormLayout(settings);
    const auto field = [&](QWidget *widget, const QString &label, const char *name) {
        widget->setObjectName(QString::fromLatin1(name));
        widget->setAccessibleName(label);
        form->addRow(label, widget);
    };
    auto *format = new QComboBox(settings);
    for (const auto &label : transparent ? QStringList{"WebM", "MKV", "APNG", "WebP"} : QStringList{"MP4", "MOV", "WebM", "MKV", "GIF", "APNG", "WebP"})
        format->addItem(label, label.toLower());
    const auto &initialFormat = transparent ? defaults.recordTransparentFormat : defaults.recordFormat;
    format->setCurrentIndex(std::max(0, format->findData(QString::fromStdString(initialFormat))));
    field(format, tr("Format"), "plasmaRecordFormat");
    auto *codec = new QComboBox(settings);
    field(codec, tr("Codec"), "plasmaRecordCodec");
    // Each container offers only the codec families it can hold, keeping the current choice when allowed.
    const auto fillCodecs = [=] {
        const auto wanted = codec->count() ? codec->currentData().toString()
                                           : recordCodecFamily(transparent ? defaults.recordTransparentCodec : defaults.recordCodec);
        const QSignalBlocker block(codec);
        codec->clear();
        static const QHash<QString, QString> labels{{"h264", "H.264"}, {"h265", "H.265"}, {"av1", "AV1"}, {"vp9", "VP9"}, {"ffv1", "FFV1"}};
        for (const auto &family : recordCodecFamilies(format->currentData().toString(), transparent))
            codec->addItem(family == "auto" ? tr("Auto") : labels.value(family), family);
        codec->setCurrentIndex(std::max(0, codec->findData(wanted)));
    };
    fillCodecs();
    auto *audio = new QComboBox(settings);
    audio->addItem(tr("Off"), int(RecordAudio::Off));
    audio->addItem(tr("System"), int(RecordAudio::System));
    audio->addItem(tr("Microphone"), int(RecordAudio::Microphone));
    audio->addItem(tr("Both"), int(RecordAudio::Mix));
    audio->setCurrentIndex(audio->findData(int(defaults.recordAudio)));
    field(audio, tr("Audio"), "plasmaRecordAudio");
    const auto device = [&](const QString &label, const char *name, const std::string &selected, bool playback) {
        auto *box = new QComboBox(settings);
        if (playback) box->addItem(tr("Auto"), QStringLiteral("auto"));
        box->addItem(tr("Default"), QStringLiteral("default"));
        const auto key = QString::fromStdString(selected);
        if (!key.isEmpty() && box->findData(key) < 0) box->addItem(key, key);
        box->setCurrentIndex(std::max(0, box->findData(key)));
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        field(box, label, name);
        return box;
    };
    auto *output = device(tr("Output"), "plasmaRecordOutput", defaults.recordAudioOutput, true);
    auto *input = device(tr("Microphone"), "plasmaRecordInput", defaults.recordAudioInput, false);
    auto *devices = new QProcess(settings);
    connect(devices, &QProcess::finished, this, [=](int code, QProcess::ExitStatus status) {
        if (code || status != QProcess::NormalExit) return;
        const auto list = QJsonDocument::fromJson(devices->readAllStandardOutput()).object();
        const auto populate = [&](QComboBox *box, const char *key) {
            for (const auto &entry : list.value(key).toArray()) {
                const auto obj = entry.toObject();
                const auto name = obj.value("name").toString();
                if (name.isEmpty()) continue;
                const auto description = obj.value("description").toString();
                const auto label = description.isEmpty() ? name : description;
                const int index = box->findData(name);
                if (index < 0) box->addItem(label, name);
                else box->setItemText(index, label);
            }
        };
        populate(output, "outputs");
        populate(input, "inputs");
    });
    auto *mix = new QComboBox(settings);
    mix->addItem(tr("Voice priority"), QStringLiteral("voice-priority"));
    mix->addItem(tr("Auto balance"), QStringLiteral("auto-balance"));
    mix->addItem(tr("Manual"), QStringLiteral("manual"));
    mix->setCurrentIndex(std::max(0, mix->findData(QString::fromStdString(defaults.recordAudioMix))));
    field(mix, tr("Mix"), "plasmaRecordMix");
    const auto number = [&](const QString &label, const char *name, int lo, int hi, qint64 initial) {
        auto *spin = new QSpinBox(settings);
        spin->setRange(lo, hi);
        spin->setValue(int(std::clamp<qint64>(initial, lo, hi)));
        field(spin, label, name);
        return spin;
    };
    auto *playbackGain = number(tr("System (dB)"), "plasmaRecordSystemGain", -61, 24, defaults.recordAudioSystemGain);
    auto *micGain = number(tr("Microphone (dB)"), "plasmaRecordMicGain", -61, 24, defaults.recordAudioMicGain);
    playbackGain->setSpecialValueText(tr("Muted"));
    micGain->setSpecialValueText(tr("Muted"));
    auto *fps = new QComboBox(settings);
    QList<int> rates{int(std::clamp<qint64>(defaults.recordFps, 1, 60))};
    for (const auto &token : QString::fromStdString(defaults.recordFpsOptions).split(QRegularExpression("[\\s,]+"), Qt::SkipEmptyParts)) {
        bool ok;
        const int rate = token.toInt(&ok);
        if (ok && rate >= 1 && rate <= 60 && !rates.contains(rate)) rates << rate;
    }
    std::ranges::sort(rates);
    for (const int rate : rates) fps->addItem(QString::number(rate), rate);
    fps->setCurrentIndex(fps->findData(int(std::clamp<qint64>(defaults.recordFps, 1, 60))));
    field(fps, tr("FPS"), "plasmaRecordFps");
    auto *countdown = number(tr("Countdown (s)"), "plasmaRecordCountdown", 0, 60, defaults.recordCountdownSeconds);
    auto *duration = number(tr("Duration (s)"), "plasmaRecordDuration", 1, 30,
                            initialAnimationSeconds(defaults) > 0 ? initialAnimationSeconds(defaults) : 5);
    const auto updateFields = [=] {
        const bool animation = recordFormatIsImageAnimation(format->currentData().toString().toStdString());
        const auto mode = animation ? RecordAudio::Off : RecordAudio(audio->currentData().toInt());
        const bool manual = mode == RecordAudio::Mix && mix->currentData() == QStringLiteral("manual");
        form->setRowVisible(duration, animation);
        form->setRowVisible(codec, !animation);
        form->setRowVisible(audio, !animation);
        form->setRowVisible(output, mode == RecordAudio::System || mode == RecordAudio::Mix);
        form->setRowVisible(input, mode == RecordAudio::Microphone || mode == RecordAudio::Mix);
        form->setRowVisible(mix, mode == RecordAudio::Mix);
        form->setRowVisible(playbackGain, manual);
        form->setRowVisible(micGain, manual);
        if (mode != RecordAudio::Off && devices->program().isEmpty()) {
            devices->start(QCoreApplication::applicationFilePath(), {QStringLiteral("--sound-list-devices")});
            QTimer::singleShot(4000, devices, [devices] { if (devices->state() != QProcess::NotRunning) devices->kill(); });
        }
    };
    connect(format, &QComboBox::currentIndexChanged, this, fillCodecs);
    for (auto *box : {format, audio, mix}) connect(box, &QComboBox::currentIndexChanged, this, updateFields);
    updateFields();
    scroll->setWidget(settings);
    layout->addWidget(scroll);
    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("plasmaRecordingStatus"));
    m_status->setTextFormat(Qt::PlainText);
    m_status->setWordWrap(true);
    layout->addWidget(m_status);
    m_status->hide();
    auto *buttons = new QHBoxLayout;
    auto *start = new QPushButton(tr("Start"), this);
    start->setObjectName(QStringLiteral("plasmaRecordStart"));
    m_stop = new QPushButton(tr("Stop"), this);
    m_stop->setObjectName(QStringLiteral("plasmaRecordStop"));
    m_cancel = new QPushButton(tr("Cancel"), this);
    m_cancel->setObjectName(QStringLiteral("plasmaRecordCancel"));
    buttons->addWidget(start);
    buttons->addWidget(m_stop);
    buttons->addWidget(m_cancel);
    layout->addLayout(buttons);
    m_stop->hide();
    m_choices = [=] {
        CaptureDefaults record = defaults;
        record.recordFormat = format->currentData().toString().toStdString();
        const bool animation = recordFormatIsImageAnimation(record.recordFormat);
        record.recordFps = fps->currentData().toInt();
        record.recordCodec = animation ? std::string("auto") : codec->currentData().toString().toStdString();
        record.recordMaxSeconds = animation ? duration->value() : std::clamp<qint64>(defaults.recordMaxSeconds, 0, 86400);
        record.recordCountdownSeconds = countdown->value();
        record.recordAudio = animation ? RecordAudio::Off : RecordAudio(audio->currentData().toInt());
        record.recordAudioOutput = output->currentData().toString().toStdString();
        record.recordAudioInput = input->currentData().toString().toStdString();
        record.recordAudioMix = mix->currentData().toString().toStdString();
        record.recordAudioSystemGain = playbackGain->value();
        record.recordAudioMicGain = micGain->value();
        return record;
    };
    connect(start, &QPushButton::clicked, this, [=, this] {
        EditorRecordRequest options;
        options.defaults = m_choices();
        const auto suffix = format->currentData().toString();
        const auto dir = expandUserPath(defaults.recordSaveDir);
        if (!dir.is_absolute()) {
            m_status->setText(tr("Choose an absolute recording directory in the capture settings."));
            m_status->show();
            return;
        }
        const auto name = makeTimestampedFilename(defaults.recordFilenameTemplate, metadata.windowClass, metadata.windowTitle);
        options.path = ui::uniqueCapturePath(QDir(QString::fromStdString(dir.string())), QString::fromStdString(name), '.' + suffix);
        scroll->hide();
        start->hide();
        m_stop->setEnabled(false);
        m_stop->show();
        m_status->show();
        m_cancel->setFocus();
        Q_EMIT startRequested(options);
    });
    connect(m_stop, &QPushButton::clicked, this, [this] { Q_EMIT stopRequested(true); });
    connect(m_cancel, &QPushButton::clicked, this, [this] { Q_EMIT stopRequested(false); });
    format->setFocus();
}

void RecordControls::setStatus(const QString &message, bool canStop, bool canCancel) {
    m_status->setText(message);
    m_stop->setEnabled(canStop);
    m_cancel->setEnabled(canCancel);
}

void RecordControls::keyPressEvent(QKeyEvent *event) {
    if (event->key() == Qt::Key_Escape) m_cancel->click();
    else QWidget::keyPressEvent(event);
}
} // namespace hyprcapture::plasma
