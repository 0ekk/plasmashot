#include "output_preferences.hpp"
#include "ui/capture_output.hpp"
#include "ui/hdr_image.hpp"
#include "ui/watermark.hpp"

#include <QDateTime>
#include <QDir>
#include <QPainter>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>
#include <algorithm>

namespace hyprcapture::plasma {
CaptureDefaults plasmaOutputDefaults() {
    const QDir config(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation));
    QSettings settings(config.filePath(QStringLiteral("hyprcapture-plasma.ini")), QSettings::IniFormat);
    settings.beginGroup(QStringLiteral("Capture"));
    const auto text = [&settings](const char *key, const std::string &fallback) {
        return settings.value(key, QString::fromStdString(fallback)).toString().toStdString();
    };
    CaptureDefaults result;
    result.mode = parseCaptureMode(text("default_mode", {}), result.mode);
    // Plasma keeps its per-display default; `all` and `per-monitor` match the Hyprland scopes.
    result.fullscreenScope = parseFullscreenScope(text("fullscreen_scope", "current"), FullscreenScope::Current);
    result.windowBackground = parseWindowBackground(text("window_background", {}));
    result.rememberSettings = settings.value("remember_settings", result.rememberSettings).toBool();
    result.confirmBeforeCapture = settings.value("confirm_before_capture", result.confirmBeforeCapture).toBool();
    result.language = text("language", result.language);
    result.save = settings.value("save", result.save).toBool();
    result.clipboard = settings.value("clipboard", result.clipboard).toBool();
    result.showThumbnail = settings.value("show_thumbnail", result.showThumbnail).toBool();
    result.screenshotNotification = settings.value("screenshot_notification", result.screenshotNotification).toBool();
    bool ok;
    const int timeout = settings.value("thumbnail_timeout_ms", static_cast<int>(result.thumbnailTimeoutMs)).toInt(&ok);
    if (ok) result.thumbnailTimeoutMs = std::clamp(timeout, 0, 60 * 60 * 1000);
    result.dynamicWindowMetadata = settings.value("dynamic_window_metadata", result.dynamicWindowMetadata).toBool();
    const auto mode = text("screenshot_mode", {});
    const auto format = text("screenshot_format", "heic");
    result.screenshotFormat = mode == "sdr" || (mode != "hdr" && format == "png") ? "png" : "heic";
    result.showHdrControl = settings.value("show_hdr_control", result.showHdrControl).toBool();
    result.hdrSaveSdr = settings.value("hdr_save_sdr", result.hdrSaveSdr).toBool();
    result.hdrDragFormat = text("hdr_drag_format", "heic") == "sdr" ? "sdr" : "heic";
    result.hdrClipboardFormat = text("hdr_clipboard_format", "heic") == "sdr" ? "sdr" : "heic";
    result.saveDir = text("save_dir", result.saveDir);
    result.filenameTemplate = text("filename_template", {});
    result.recordSaveDir = text("record_save_dir", result.recordSaveDir);
    result.recordFilenameTemplate = text("record_filename_template", result.recordFilenameTemplate);
    result.recordFormat = normalizeRecordFormat(text("record_format", result.recordFormat));
    // The encoder folds and validates codec and preset; the panel offers only these frame rates.
    result.recordCodec = text("record_codec", result.recordCodec);
    result.recordPreset = text("record_preset", result.recordPreset);
    result.recordFpsOptions = text("record_fps_options", result.recordFpsOptions);
    result.recordTransparentFormat = normalizeRecordFormat(text("record_transparent_format", result.recordTransparentFormat));
    result.recordTransparentCodec = text("record_transparent_codec", result.recordTransparentCodec);
    result.recordSolidAlpha = settings.value("record_solid_alpha", result.recordSolidAlpha).toBool();
    result.recordAudio = parseRecordAudio(text("record_audio", "off"));
    result.recordAudioOutput = text("record_audio_output", result.recordAudioOutput);
    result.recordAudioInput = text("record_audio_input", result.recordAudioInput);
    const auto number = [&settings](const char *key, std::int64_t fallback) {
        bool valid;
        const auto value = settings.value(key).toLongLong(&valid);
        return valid ? value : fallback;
    };
    const auto mix = text("record_audio_mix", result.recordAudioMix);
    if (mix == "manual" || mix == "auto-balance" || mix == "voice-priority") result.recordAudioMix = mix;
    result.recordAudioSystemGain = std::clamp<std::int64_t>(number("record_audio_system_gain", result.recordAudioSystemGain), -61, 24);
    result.recordAudioMicGain = std::clamp<std::int64_t>(number("record_audio_mic_gain", result.recordAudioMicGain), -61, 24);
    result.recordAudioEchoCancellation = std::clamp<std::int64_t>(number("record_audio_echo_cancellation", result.recordAudioEchoCancellation), -1, 1);
    result.recordAudioEchoBackend = text("record_audio_echo_backend", result.recordAudioEchoBackend) == "npu" ? "npu" : "cpu";
    result.recordFps = number("record_fps", result.recordFps);
    result.recordMaxSeconds = number("record_max_seconds", result.recordMaxSeconds);
    result.recordCountdownSeconds = number("record_countdown_seconds", result.recordCountdownSeconds);
    // The shared result thumbnail clamps these values like the Hyprland helper does.
    result.thumbnailMonitor = text("thumbnail_monitor", result.thumbnailMonitor);
    result.thumbnailPosition = text("thumbnail_position", result.thumbnailPosition);
    result.thumbnailMaxWidth = number("thumbnail_max_width", result.thumbnailMaxWidth);
    result.thumbnailMaxHeight = number("thumbnail_max_height", result.thumbnailMaxHeight);
    result.thumbnailMargin = number("thumbnail_margin", result.thumbnailMargin);
    result.thumbnailRounding = number("thumbnail_rounding", result.thumbnailRounding);
    result.thumbnailOpacity = number("thumbnail_opacity", result.thumbnailOpacity);
    result.thumbnailBorderSize = number("thumbnail_border_size", result.thumbnailBorderSize);
    result.thumbnailBorderColor = text("thumbnail_border_color", result.thumbnailBorderColor);
    result.thumbnailAnimation = settings.value("thumbnail_animation", result.thumbnailAnimation).toBool();
    result.notificationTitleTemplate = text("notification_title_template", {});
    result.notificationBodyTemplate = text("notification_body_template", {});
    result.watermark = text("watermark", result.watermark);
    result.watermarkWidth = text("watermark_width", result.watermarkWidth);
    result.watermarkOffset = text("watermark_offset", result.watermarkOffset);
    result.watermarkPosition = parseWatermarkPosition(text("watermark_position", {}), result.watermarkPosition);
    return result;
}

QString plasmaOutputPath(const CaptureDefaults &defaults, const FilenameMetadata &metadata, bool heic, bool displaySet) {
    const auto expanded = expandUserPath(defaults.saveDir);
    const auto path = QString::fromStdString(expanded.string());
    if (!expanded.is_absolute() || path.contains(QChar::Null)) return {};
    const QString name = defaults.filenameTemplate.empty()
        ? QStringLiteral("Screenshot_%1_%2.png").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss-zzz")),
                                                    QUuid::createUuid().toString(QUuid::Id128).left(8))
        : QString::fromStdString(makeTimestampedFilename(defaults.filenameTemplate, metadata.windowClass, metadata.windowTitle));
    return ui::uniqueCapturePath(QDir(path), name, displaySet ? QString{} : heic ? QStringLiteral(".heic") : QStringLiteral(".png"));
}

void applyPlasmaWatermark(QImage &sdr, QImage &hdr, float referenceWhiteNits, const CaptureDefaults &defaults) {
    const auto mark = ui::prepareWatermark(sdr.size(), defaults);
    if (mark.image.isNull()) return;
    ui::paintWatermark(sdr, mark);
    if (!hdr.isNull()) {
        QPainter painter(&hdr);
        painter.drawImage(mark.position, ui::sdrToHdr(mark.image, referenceWhiteNits));
    }
}
}
