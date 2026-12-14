#pragma once

#include <QHash>
#include <QImage>
#include <QKeySequence>
#include <QList>
#include <QRect>
#include <QRegion>
#include <QWidget>
#include <array>
#include <memory>
#include <span>
#include <functional>
#include <string_view>
#include "ui/scroll_stitcher.hpp"
#include "ui/clipboard_utils.hpp"
#include "shared/config.hpp"

class QPushButton;
class QSettings;
struct AnnotationSnapshot;
struct HdrAnnotationPreview {
    QImage pixels;
    QRegion damage;
    float peakNits = 0;
};

// An image editor embedded in the capture overlay. Annotation coordinates are
// native image pixels, independent of display scale, zoom and the export path.
class AnnotationEditor final : public QWidget {
    Q_OBJECT

  public:
    enum class OutputActions { BuiltIn, ProvidedByHost };
    // An editor action, its default keys ("Z, Ctrl+Z") and its label: one or two catalog texts joined with " · ".
    struct ShortcutAction {
        const char* id;
        const char* keys;
        std::array<const char*, 2> label;
    };
    // The actions in settings order. [Shortcuts] in settingsPath() overrides their keys.
    static std::span<const ShortcutAction> shortcutActions();
    // The keys each action gets: configured actions claim keys before the defaults, and the first claim wins.
    static QHash<QString, QList<QKeySequence>> loadShortcuts(const QSettings& settings);
    // Esc, Enter and Return keep their fixed meaning and cannot be assigned.
    static bool reservedShortcut(QKeyCombination key);
    static QString settingsPath();
    explicit AnnotationEditor(QWidget* parent = nullptr);
    AnnotationEditor(OutputActions actions, QWidget* parent);
    ~AnnotationEditor() override;

    // Existing edits and history survive background changes of the same size.
    void setImage(const QImage& image, bool preserveAnnotations = false);
    QImage resultImage() const;
    QImage resultImageOn(const QImage& hdrBase) const;
    QImage resultImageOn(const QImage& hdrBase, float referenceWhiteNits) const;
    QImage previewImageOn(const QImage& hdrBase) const;
    std::function<QImage()> previewRendererOn(const QImage& hdrBase) const;
    // Native-resolution PQ preview: cache unchanged pixels, compose only damaged
    // annotation bounds on a worker. Export uses resultImageOn independently.
    std::function<QImage(float*)> pqPreviewRendererOn(const QImage& hdrBase, float referenceNits) const;
    std::function<HdrAnnotationPreview()> pqPreviewFrameRendererOn(const QImage& hdrBase, float referenceNits, bool baseOnly = false,
                                                                  float inkWhiteNits = 203.0F) const;
    bool needsHdrAnnotationComposition() const;
    void setHdrEnabled(bool enabled);
    void setOcrConfig(const plasmashot::OcrConfig& config, plasmashot::NotificationBackend backend, bool allowed = true);
    // Compact host only. Opt in after setOcrConfig; a different config requires fresh consent.
    void setOcrPreviewSelectionEnabled(bool enabled);
    void setTextPublisher(plasmashot::ui::TextPublisher publisher);
    // Save is redundant when confirming already writes the capture.
    void setSaveActionVisible(bool visible);
    void setPinActionAvailable(bool available);
    // Primary is the highlighted toolbar action.
    enum class Placement { Toolbar, Primary, MoreMenu };
    // The button shows only the named Material Symbol; its text becomes the hover label.
    // Add the host button before connecting its export handler so pending ink is finalized first.
    // shortcut names a [Shortcuts] action ("save" or "copy") whose keys press the button.
    void addOutputButton(QPushButton* button, Placement placement, std::string_view icon, std::string_view shortcut = {});
    // The first key of a [Shortcuts] action, for host tooltips; empty when unbound.
    QString shortcutText(std::string_view action) const;
    bool hdrEnabled() const;
    void setRegionResizeBounds(const QRect& bounds);
    void replaceCaptureImage(const QImage& image, const QRect& displayRect);
    // The host covers the frozen output with this widget. Release requests a new logical
    // region; Escape and invalid drags request the original. The editor stays intact.
    QWidget* createCropAdjustment(const QImage& frozen, const QRect& region, const QRect& nativeRegion, QWidget* parent,
                                  std::function<bool()> nativeReady = {});
    // Snapshot the current ink for the full-output crop adjustment, in the captured color space.
    std::function<QImage()> cropAdjustmentRenderer(const QImage& frozen, const QImage& crop, QPoint origin, float referenceNits) const;
    void replaceFrozenCrop(const QImage& image, QPoint previousOriginMinusNewOrigin, QSize logicalSize);

    std::shared_ptr<const AnnotationSnapshot> snapshot() const;
    void restore(const std::shared_ptr<const AnnotationSnapshot>& snapshot);
    // Original object coordinates and history remain immutable as the canvas grows.
    void setScrollImage(const QImage& image, const plasmashot::ui::ScrollLayout& layout, bool live);
    void setScrollEnabled(bool enabled);
    void setLiveScrollPresentation(bool live);
    void setExternalImagePresentation(bool enabled, bool includesAnnotations = false);
    bool externalImagePresentation() const;
    bool externalAnnotationPresentation() const;
    void setAnnotationPresentation(bool ready, qreal opacity = 1, qreal offset = 0);
    QImage annotatedPreview(const QImage& preview, const plasmashot::ui::ScrollLayout& layout) const;
    QRect canvasGeometry() const;
    QWidget* toolbarWidget() const;
    QRect toolbarGeometry() const;
    // The capture controls remain parented by the overlay; reserve and return
    // their position as part of the same floating toolbar cluster.
    void setCaptureToolbarSize(const QSize& size);
    QRect captureToolbarGeometry() const;
    void undo();
    void redo();
    void clearAnnotations();
    void fitImage();
    // Cap the initial auto-fit preview in logical pixels, not the export or explicit zoom.
    void setInitialPreviewSize(const QSize& size);
    // Empty rect restores automatic fit. Coordinates are relative to this widget.
    void setImageDisplayRect(const QRect& rect);

  signals:
    void imageDisplayGeometryChanged();
    void scrollRequested(const QPointF& globalPosition, double delta, int discrete, bool finger, bool inverted);
    void confirmRequested();
    void saveRequested();
    void cancelRequested();
    void pinRequested();
    void reselectRequested();
    void annotationsChanged();
    void previewChanged();
    void captureRectChangeRequested(const QRect& rect);
    void toolbarGeometryChanged(const QRect& geometry);

  protected:
    bool eventFilter(QObject* object, QEvent* event) override;
    void changeEvent(QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void hideEvent(QHideEvent* event) override;

  private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
