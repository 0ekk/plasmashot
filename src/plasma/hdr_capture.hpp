#pragma once

#include <QImage>
#include <QString>

namespace KWin { class LogicalOutput; class Window; }

namespace hyprcapture::plasma {

struct HdrCaptureResult {
    QImage image; // Owned native pixels. HDR uses linear scRGB, 1.0 = 80 cd/m². SDR uses sRGB.
    double referenceWhiteNits = 0;
    QString error; // Nonempty on failure; no pixels are returned.
};

// Empty when the current effect stack can paint into a fresh filtered view.
// Call on the compositor thread with an initialized effects handler.
[[nodiscard]] QString captureEffectError();

// Invoke synchronously on the KWin event thread, outside paint and lock callbacks.
// The lock check ends at return: it does not authorize later use of these pixels.
struct FrozenCursor {
    QImage image; // Owned sRGB sprite. Empty for a hidden cursor or when inclusion is disabled.
    QPointF hotspot; // Logical offset into the sprite.
    QRectF geometry; // Desktop logical rectangle, with the hotspot already subtracted.
};
[[nodiscard]] QString freezeCaptureCursor(FrozenCursor &cursor);
[[nodiscard]] HdrCaptureResult captureHdrOutput(KWin::LogicalOutput *output, const FrozenCursor &cursor = {});
[[nodiscard]] HdrCaptureResult captureSdrOutput(KWin::LogicalOutput *output, const FrozenCursor &cursor = {});

// Capture one fresh, upright, cursor-free plane on the compositor thread. The caller supplies
// its active editor's Wayland process ID and retains the output/window identity for the session.
// A failed HDR request carries an error so the session can preserve the user's format choice.
[[nodiscard]] HdrCaptureResult captureScrollRegion(KWin::LogicalOutput *output, const QRect &desktopRegion, bool hdr, qint64 editorPid);
[[nodiscard]] HdrCaptureResult captureScrollWindow(KWin::Window *window, const QRect &sourceLocalRegion, const QString &background,
                                                  bool border, bool shadow, bool hdr, qint64 editorPid, bool solidAlpha = false);

struct EditorFrame;
[[nodiscard]] bool isCaptureWindowEligible(KWin::Window *window);
[[nodiscard]] bool captureWindowFrame(KWin::Window *window, const QString &background, bool border, bool shadow,
                                      EditorFrame &frame, QString &error, const FrozenCursor &cursor = {});

} // namespace hyprcapture::plasma
