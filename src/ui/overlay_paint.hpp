#pragma once

#include <QPainterPath>
#include <QRect>
#include <QRegion>

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

class QImage;
class QPainter;
class QString;

namespace hyprcapture::ui {

struct ScreenCornerRadii {
    qreal topLeft = 0.0;
    qreal topRight = 0.0;
    qreal bottomRight = 0.0;
    qreal bottomLeft = 0.0;
};

struct WindowSelectionCandidate {
    int   index = -1;
    QRect geometry;
    int   zIndex = 0;
};

enum class WindowWheelDeltaSource { None, Angle, Pixel };

struct WindowWheelStepState {
    double                 remainder = 0.0;
    WindowWheelDeltaSource source = WindowWheelDeltaSource::None;
};

QRect             clippedSelectionGeometry(const QRect& selection, const QRect& clip);
QRect             selectionOutlineGeometry(const QRect& selection, const QRect& clip, const QRect& output);
inline QRect mapLogicalRectToPixels(const QRect& logicalRect, const QRect& logicalBounds, const QRect& pixelBounds) {
    const QRect clipped = logicalRect.intersected(logicalBounds);
    if (!clipped.isValid() || !logicalBounds.isValid() || !pixelBounds.isValid())
        return {};

    const double scaleX = static_cast<double>(pixelBounds.width()) / std::max(1, logicalBounds.width());
    const double scaleY = static_cast<double>(pixelBounds.height()) / std::max(1, logicalBounds.height());
    const int x1 = pixelBounds.x() + static_cast<int>(std::floor((clipped.x() - logicalBounds.x()) * scaleX));
    const int y1 = pixelBounds.y() + static_cast<int>(std::floor((clipped.y() - logicalBounds.y()) * scaleY));
    const int x2 = pixelBounds.x() + static_cast<int>(std::ceil((clipped.x() + clipped.width() - logicalBounds.x()) * scaleX));
    const int y2 = pixelBounds.y() + static_cast<int>(std::ceil((clipped.y() + clipped.height() - logicalBounds.y()) * scaleY));
    return QRect(QPoint(x1, y1), QSize(std::max(1, x2 - x1), std::max(1, y2 - y1))).intersected(pixelBounds);
}
ScreenCornerRadii detectScreenCornerRadii(const QImage& image, const QSize& logicalSize, int maxLogicalRadius = 96);
QPainterPath      screenPreviewPath(const QRectF& rect, const ScreenCornerRadii& radii);
std::vector<int>  orderedWindowSelectionCandidates(const std::vector<WindowSelectionCandidate>& windows,
                                                   const QRect& output,
                                                   std::optional<QPoint> cursor = std::nullopt);
int               windowSelectionStartPosition(const std::vector<int>& orderedCandidates, int focusedWindowIndex);
int               stepWindowSelectionPosition(int currentPosition, int steps, int candidateCount);
int               consumeWindowWheelSteps(const QPoint& angleDelta, const QPoint& pixelDelta, bool inverted, WindowWheelStepState& state);

QRegion selectionGuideDamage(QRect screen, QPoint point);
void paintSelectionGuides(QPainter& painter, QRect screen, QPoint point);
// Box for a label of text size below-right of the pointer, flipped to stay inside screen.
QRect pointerReadoutRect(QRect screen, QPoint point, QSize text);
void paintPointerReadout(QPainter& painter, QRect box, const QString& text);

// Paint using one stable image-to-destination mapping, then reveal only clip.
// Re-cropping and re-scaling the image for every changing clip makes the
// sampling grid move when the scale is fractional.
void paintClippedImage(QPainter& painter, const QRect& clip, const QRect& destination, const QImage& image);
void paintImageLayer(QPainter& painter, const QRect& destination, const QImage& image, const QRect& source);

} // namespace hyprcapture::ui
