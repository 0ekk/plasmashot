#pragma once

#include "output_preferences.hpp"

#include <QImage>
#include <QList>
#include <QObject>
#include <QRect>
#include <QString>
#include <memory>

namespace plasmashot::ui { struct ScrollLayout; }

namespace plasmashot::plasma {

// Pixels are already oriented for presentation. An HDR image is linear scRGB
// (1.0 = 80 nits). An SDR-only fallback on an HDR output carries its reason.
struct EditorFrame {
    QString name;
    QRect logicalGeometry;
    QImage sdr;
    QImage hdr;
    bool hdrOutput = false;
    float referenceWhiteNits = 203;
    QString hdrError;
};

struct WindowTarget {
    int id = 0;
    QRect geometry;
    QString title;
    bool fullscreen = false;
    QString windowClass;
    bool focused = false;
};

struct EditorRecordRequest {
    CaptureDefaults defaults;
    QString output, path;
    QRect logicalGeometry;
    QSize nativeSize;
    int windowId = 0;
    bool linear = false;
    // Keep straight alpha: a transparent window background, or record_solid_alpha around a solid one.
    bool alpha = false;
};

// The [OCR] group of plasmashot.ini. Plasma defaults to local, on-demand Tesseract with a selectable text layer.
// Invalid settings disable OCR and report the reason in error.
OcrConfig readPlasmaOcrConfig(QString *error = nullptr);

enum class EditorAction { Copy, Save, SaveAs, Pin, Preview };
struct DisplayExport {
    QString name;
    QImage sdr;
    QImage hdr;
    float referenceWhiteNits = 203;
};
struct EditorExport {
    EditorAction action;
    QString path;
    bool replaceConfirmed = false;
    QImage sdr;
    QImage hdr;
    QList<DisplayExport> displays;
    QRect pinGeometry;
    QString output;
    CaptureDefaults defaults;
    FilenameMetadata metadata;
    float referenceWhiteNits = 203;
    bool copyOnSave = false;
};

class EditorSession final : public QObject {
    Q_OBJECT
public:
    explicit EditorSession(QObject *parent = nullptr);
    ~EditorSession() override;
    [[nodiscard]] bool open(QList<EditorFrame> frames, QString *error = nullptr);
    void setWindowTargets(QList<WindowTarget> targets);
    void setConfiguredAction(const QString &mode, bool quick);
    void setScriptShot(CaptureMode mode, bool edit);
    void setDisplaySetSupported(bool supported);
    void setPinSupported(bool supported);
    void setOutputPreferencesSupported(bool supported);
    void setHdrOutputSupported(bool supported);
    void setScrollingSupported(bool supported);
    void setRecordingSupported(bool supported);
    void recordingStatus(const QString &status, bool canStop, bool canCancel = true);
    void completeRecording(const QString &error, bool published);
    void scrollProgress(const QString &status, bool canFinish, const QImage &preview = {});
    void completeScroll(const QImage &sdr, const QImage &hdr, const ui::ScrollLayout &layout, const QString &error);
    void completeWindow(EditorFrame source, const QString &error);
    void complete(const QString &error, bool saved = false);
    void cancel();

Q_SIGNALS:
    void exportRequested(const EditorExport &request);
    void shotPngRequested(const QImage &sdr);
    void textCopyRequested(const QString &text);
    void recordingRequested(const EditorRecordRequest &request);
    void recordingStopRequested(bool save);
    void scrollStartRequested(const EditorFrame &initial, int windowId);
    void scrollStopRequested(bool keepResult);
    void windowCaptureRequested(int id, const QString &background, bool border, bool shadow);
    void finished();

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace plasmashot::plasma
