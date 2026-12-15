#pragma once

#include "shared/config.hpp"
#include "ui/clipboard_utils.hpp"

#include <QString>
#include <QRect>

class QImage;
class QIODevice;
class QScreen;
class QWidget;

// Creates and shows an independent desktop pin. The caller owns the returned
// widget and must keep it alive while running QApplication::exec(). Closing any
// of its output surfaces closes the whole pin and quits its helper process.
//
// A valid initialGeometry preserves the editor image rectangle in desktop
// logical coordinates. Without it, the image is fitted and centered.
//
// Source files are preserved by default. With consumePrivateRuntimeSource,
// only a regular, user-owned image in PlasmaShot's private runtime directory
// may be removed, and only after it has been successfully read into memory.
// Invalid images and arbitrary user-supplied paths are never removed.
QWidget* createPinnedImage(const QString& path,
                           bool consumePrivateRuntimeSource = false,
                           QString* error = nullptr,
                           QScreen* targetScreen = nullptr,
                           const QRect& initialGeometry = {});
QImage readPinPng(QIODevice& source, QString* error = nullptr);
// Selectable text on a pin. Recognition starts in the background only with a publisher and a configuration
// that may run without an explicit request (ocrSupportsPreviewSelection). A drag that starts on recognized
// text selects it; a drag anywhere else moves the pin. Only the context menu or Ctrl+C publish text.
struct PinnedText {
    plasmashot::OcrConfig ocr;
    plasmashot::ui::TextPublisher publish;
};
QWidget* createPinnedImage(QImage image, QString* error = nullptr, QScreen* targetScreen = nullptr, const QRect& initialGeometry = {},
                           PinnedText text = {});
