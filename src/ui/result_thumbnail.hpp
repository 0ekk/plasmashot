#pragma once

#include "ui/hdr_backdrop.hpp"
#include "shared/thumbnail_config.hpp"
#include "ui/capture_output.hpp"
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>
#include <QPixmap>
#include <QPoint>
#include <QPointF>
#include <QPointer>
#include <QTimer>
#include <QWidget>

class QPushButton;
class QLabel;
class QPixmap;
class QScreen;
class QWidget;
class SwipeBackdrop;
class TranscodeProgressOverlay;

class ResultThumbnail final : public QWidget {
    Q_OBJECT

  public:
    ResultThumbnail(const QPixmap &pixmap, QString path, QString restoreClipboardPath, QString deleteRoot, int timeoutMs, bool copyFile = false,
                    QScreen *targetScreen = nullptr, QWidget *parent = nullptr, const hyprcapture::CaptureDefaults &defaults = {});
    ~ResultThumbnail() override;
    void setSaveCapture(std::shared_ptr<hyprcapture::ui::CaptureSave> capture);
    void refreshSaveActions();
    enum class PublishedAction { Copy, Delete };
    Q_ENUM(PublishedAction)
    void setPublishedActions(bool canDelete, bool canRestore);
    void completePublishedAction(const QString& error);
    void setHdrImage(const QImage& image);
    void setOutputPath(const QString& path);
    void setDragPath(const QString& path) { m_dragPath = path; }
    void setDragPathProvider(std::function<QString()> provider) { m_dragPathProvider = std::move(provider); }
    void setImagePixmap(const QPixmap& pixmap);
    void setTranscodeProgress(double progress);
    void finishTranscodeProgress(bool success, int timeoutMs);
    void applySynchronizedSwipeOffset(const QPointF& offset);
    void resetSynchronizedSwipe();
    void animateSynchronizedSwipeOut(bool deleteRequested);

  signals:
    void captureSaved();
    void fileDropped();
    void publishedActionRequested(PublishedAction action);
    void swipeOffsetChanged(const QPointF& offset);
    void swipeResetStarted();
    void swipeActionStarted(bool deleteRequested);

  protected:
    bool eventFilter(QObject*, QEvent*) override;
    void closeEvent(QCloseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

  private:
    enum class SwipeAction { Close, Delete };

    bool openPath(const QString& path);
    bool openWithPortal(const QString& path);
    bool openWithApp(const QString& appId, const QString& path);
    void toggleMenu();
    std::shared_ptr<hyprcapture::ui::CaptureSave> m_saveCapture;
    QPushButton* m_saveButton = nullptr;
    QPushButton* m_quickSaveButton = nullptr;
    QWidget* m_actionRow = nullptr;
    QPushButton* m_deleteButton = nullptr;
    std::vector<QPushButton*> m_fileButtons;
    void setMenuVisible(bool visible);
    void applyLayerSize();
    void startFileDrag();
    void updateSwipeVisual();
    void resetSwipe();
    void animateSwipeOut(SwipeAction action, bool finalizeAction);
    bool canDeleteResult() const;
    void requestPublishedAction(PublishedAction action);
    void deleteAndClose();
    void restoreClipboard() const;
    void startCloseTimer(int timeoutMs);

    void updateHdrGeometry();
    std::unique_ptr<hyprcapture::ui::HdrBackdrop> m_hdrBackdrop;
    hyprcapture::CaptureDefaults m_defaults;
    QPixmap m_copyPixmap;
    QPixmap m_dragPreview;
    QString m_path;
    QString m_dragPath;
    std::function<QString()> m_dragPathProvider;
    QString m_restoreClipboardPath;
    QString m_deleteRoot;
    bool    m_copyFile = false;
    bool    m_publishedActions = false;
    bool    m_canDeleteOrRestore = false;
    std::optional<PublishedAction> m_pendingAction;
    QLabel* m_actionError = nullptr;
    QPointer<QScreen> m_targetScreen;
    QWidget* m_card = nullptr;
    SwipeBackdrop* m_swipeBackdrop = nullptr;
    TranscodeProgressOverlay* m_transcodeOverlay = nullptr;
    QLabel* m_imageLabel = nullptr;
    QWidget* m_menuShell = nullptr;
    QWidget* m_menuPanel = nullptr;
    QWidget* m_openWithPanel = nullptr;
    QPoint  m_pressGlobal;
    QPoint  m_imageOrigin;
    QPointF m_swipeOffset;
    bool    m_dragMoved = false;
    bool    m_draggingFile = false;
    bool    m_swipeCompleting = false;
    bool    m_transcodeProgressActive = false;
    QTimer  m_closeTimer;
    QTimer  m_swipeResetTimer;
};

// Thumbnail screens for thumbnail_monitor: `all`, `primary`, an output name, or `active`. The caller supplies the
// active screen (Hyprland: under the pointer; Plasma: the captured output); without one, `active` uses the primary.
std::vector<QScreen*> thumbnailScreens(QString selector, QScreen* active);

// One result thumbnail per selected screen with synchronized swipes.
class ResultThumbnailCollection {
  public:
    ResultThumbnailCollection(const QPixmap &pixmap, const QString &path, const QString &restoreClipboardPath, const QString &deleteRoot, int timeoutMs,
                              bool copyFile, const std::vector<QScreen *> &screens, const hyprcapture::CaptureDefaults &defaults) {
        for (QScreen* screen : screens) {
            m_thumbnails.push_back(
                std::make_unique<ResultThumbnail>(pixmap, path, restoreClipboardPath, deleteRoot, timeoutMs, copyFile, screen, nullptr, defaults));
        }
        if (m_thumbnails.empty())
            m_thumbnails.push_back(
                std::make_unique<ResultThumbnail>(pixmap, path, restoreClipboardPath, deleteRoot, timeoutMs, copyFile, nullptr, nullptr, defaults));
        connectSwipeSynchronization();
    }

    void setSaveCapture(const std::shared_ptr<hyprcapture::ui::CaptureSave>& capture) {
        for (const auto& thumbnail : m_thumbnails) {
            thumbnail->setSaveCapture(capture);
            QObject::connect(thumbnail.get(), &ResultThumbnail::captureSaved, thumbnail.get(), [this] {
                for (const auto& other : m_thumbnails) other->refreshSaveActions();
            });
        }
    }

    void setHdrImage(const QImage& image) {
        for (const auto& thumbnail : m_thumbnails) thumbnail->setHdrImage(image);
    }

    void setDragPath(const QString& path) {
        for (const auto& thumbnail : m_thumbnails) thumbnail->setDragPath(path);
    }

    void setDragPathProvider(const std::function<QString()>& provider) {
        for (const auto& thumbnail : m_thumbnails) thumbnail->setDragPathProvider(provider);
    }

    void setPublishedActions(bool canDelete, bool canRestore) {
        for (const auto& thumbnail : m_thumbnails) thumbnail->setPublishedActions(canDelete, canRestore);
    }

    void completePublishedAction(const QString& error) {
        for (const auto& thumbnail : m_thumbnails) thumbnail->completePublishedAction(error);
    }

    // Connect per-thumbnail signals; swipes are already synchronized across the collection.
    const std::vector<std::unique_ptr<ResultThumbnail>>& thumbnails() const { return m_thumbnails; }

    void show() {
        for (const auto& thumbnail : m_thumbnails)
            thumbnail->show();
    }

    void setOutputPath(const QString& path) {
        for (const auto& thumbnail : m_thumbnails)
            thumbnail->setOutputPath(path);
    }

    void setImagePixmap(const QPixmap& pixmap) {
        for (const auto& thumbnail : m_thumbnails)
            thumbnail->setImagePixmap(pixmap);
    }

    void setTranscodeProgress(double progress) {
        for (const auto& thumbnail : m_thumbnails)
            thumbnail->setTranscodeProgress(progress);
    }

    void finishTranscodeProgress(bool success, int timeoutMs) {
        for (const auto& thumbnail : m_thumbnails)
            thumbnail->finishTranscodeProgress(success, timeoutMs);
    }

  private:
    void connectSwipeSynchronization() {
        if (m_thumbnails.size() < 2)
            return;

        for (const auto& sourceOwner : m_thumbnails) {
            ResultThumbnail* source = sourceOwner.get();
            QObject::connect(source, &ResultThumbnail::swipeOffsetChanged, source, [this, source](const QPointF& offset) {
                for (const auto& thumbnail : m_thumbnails) {
                    if (thumbnail.get() != source)
                        thumbnail->applySynchronizedSwipeOffset(offset);
                }
            });
            QObject::connect(source, &ResultThumbnail::swipeResetStarted, source, [this, source] {
                for (const auto& thumbnail : m_thumbnails) {
                    if (thumbnail.get() != source)
                        thumbnail->resetSynchronizedSwipe();
                }
            });
            QObject::connect(source, &ResultThumbnail::swipeActionStarted, source, [this, source](bool deleteRequested) {
                for (const auto& thumbnail : m_thumbnails) {
                    if (thumbnail.get() != source)
                        thumbnail->animateSynchronizedSwipeOut(deleteRequested);
                }
            });
        }
    }

    std::vector<std::unique_ptr<ResultThumbnail>> m_thumbnails;
};
