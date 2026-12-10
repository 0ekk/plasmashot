#include "shared/hdr_color.hpp"
#include "ui/hdr_backdrop.hpp"
#include "hdr_reference_frame.hpp"
#include <LayerShellQt/Window>
#include <QApplication>
#include <QColorSpace>
#include <QPainter>
#include <QPointer>
#include <QWindow>
#include <QTimer>
#include <QWidget>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>

using namespace hyprcapture;
static float pqNits(unsigned code) {
  constexpr double m1 = 2610.0 / 16384, m2 = 2523.0 / 32, c1 = 3424.0 / 4096,
                   c2 = 2413.0 / 128, c3 = 2392.0 / 128;
  double p = std::pow(code / 1023.0, 1 / m2);
  return 10000 * std::pow(std::max(p - c1, 0.0) / (c2 - c3 * p), 1 / m1);
}
static QImage fixture() {
  QImage image(512, 256, QImage::Format_RGBA16FPx4);
  image.setColorSpace(QColorSpace::SRgbLinear);
  constexpr float nits[] = {0, 69, 97, 173, 205, 359, 500, 630};
  for (int y = 0; y < image.height(); ++y) {
    auto *row = reinterpret_cast<uint16_t *>(image.scanLine(y));
    for (int x = 0; x < image.width(); ++x) {
      const std::array<std::array<float, 3>, 8> colors{
          {{173, 0, 0},
           {0, 173, 0},
           {0, 0, 173},
           {400, 0, 0},
           {0, 400, 0},
           {0, 0, 400},
           {-38.91F, 180.28F, -13.61F},
           {400, 0, 400}}}; // Display-P3 green in linear sRGB, including
                            // negative channels.
      for (int c = 0; c < 3; ++c)
        row[x * 4 + c] = color::floatToHalf(
            (y < 128 ? nits[x / 64] : colors[x / 64][c]) / 80);
      row[x * 4 + 3] = color::floatToHalf(1);
    }
  }
  return image;
}
class LiveFixture : public QWidget {
public:
  std::unique_ptr<ui::HdrBackdrop> backdrop;
  bool attempted = false;
  const bool referencePatches;
  bool submitted = false;
  QImage ocrProbe;
  explicit LiveFixture(bool patches) : referencePatches(patches) {
    setAttribute(Qt::WA_TranslucentBackground);
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus |
                   Qt::WindowTransparentForInput);
    resize(referencePatches ? QSize(384, 128) : QSize(512, 256));
    winId();
    auto *layer = LayerShellQt::Window::get(windowHandle());
    layer->setScope("hyprcapture-hdr-live-test");
    // The screened-out test toplevel and its transient must be visible on top
    // of the reference patches before the fixture enables capture exclusion.
    layer->setLayer(referencePatches ? LayerShellQt::Window::LayerBackground : LayerShellQt::Window::LayerOverlay);
    layer->setAnchors(
        LayerShellQt::Window::Anchors{LayerShellQt::Window::AnchorTop} |
        LayerShellQt::Window::AnchorLeft);
    layer->setMargins(referencePatches ? QMargins{} : QMargins(600, 200, 0, 0));
    layer->setKeyboardInteractivity(
        LayerShellQt::Window::KeyboardInteractivityNone);
    layer->setExclusiveZone(-1);
  }
  void paintEvent(QPaintEvent *) override {
    if (!attempted) {
      attempted = true;
      backdrop = std::make_unique<ui::HdrBackdrop>(windowHandle());
      const auto report = [this](bool ok) {
        submitted = ok;
        printf("HDR_READY=%d\n", ok);
        fflush(stdout);
      };
      backdrop->setReadyCallback(report);
      const bool accepted = referencePatches ? backdrop->setImage(hdrtest::referenceFrame(), rect(), 203)
                                             : backdrop->setImage(fixture(), rect(), 173);
      if (!accepted || backdrop->ready()) report(accepted && backdrop->ready());
    }
    QPainter p(this);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(rect(), Qt::transparent);
    if (!ocrProbe.isNull()) {
      // The (40,32)-(344,96) crop contains only the second printed line.
      // Leave the red band visible for the installed gate's preview check.
      p.fillRect(0, 0, 256, height(), Qt::white);
      p.drawImage(68, -14, ocrProbe);
      p.drawImage(68, 36, ocrProbe);
    }
  }
};
// Ordinary xdg toplevels in a separate client; no layer-shell role and no
// client-controlled destination or capture command. Each has two colored halves.
class ExclusionMarker final : public QWidget {
  bool childMarker;
public:
  explicit ExclusionMarker(bool child) : childMarker(child) {
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
    setWindowTitle(child ? "HC exclusion transient" : "HC exclusion parent");
    setFixedSize(32, 32);
  }
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.fillRect(0, 0, 16, 32, childMarker ? Qt::blue : Qt::green);
    p.fillRect(16, 0, 16, 32, childMarker ? Qt::magenta : Qt::cyan);
  }
};
int main(int argc, char **argv) {
  QApplication app(argc, argv);
  if (app.arguments().contains("--live-exclusion-markers")) {
    ExclusionMarker parent(false), transient(true);
    parent.winId(); transient.winId();
    transient.windowHandle()->setTransientParent(parent.windowHandle());
    parent.show(); transient.show();
    QTimer::singleShot(60000, &app, &QApplication::quit);
    return app.exec();
  }
  // A thumbnail's window also contains menus/actions. Its HDR child must be
  // clipped to the card during downward deletion and rightward dismissal.
  const QRect window(0, 0, 500, 500), card(0, 0, 204, 144);
  assert(ui::hdrBackdropVisibleRect(QRect(0, 100, 180, 120), window, card) == QRect(0, 100, 180, 44));
  assert(ui::hdrBackdropVisibleRect(QRect(150, 0, 180, 120), window, card) == QRect(150, 0, 54, 120));
  assert(ui::hdrBackdropVisibleRect(QRect(0, 145, 180, 120), window, card).isEmpty());
  assert(ui::hdrBackdropVisibleRect(QRect(205, 0, 180, 120), window, card).isEmpty());
  const QRect shiftedCard(30, 40, 204, 144);
  assert(ui::hdrBackdropVisibleRect(QRect(180, 140, 180, 120), window, shiftedCard) == QRect(180, 140, 54, 44));
  for (const QRect destination : {QRect(0, 0, 180, 120), QRect(-40, -30, 180, 120), QRect(450, 450, 180, 120)})
    assert(ui::hdrBackdropVisibleRect(destination, window) == destination.intersected(window));

  // EXT_LINEAR is a normalised linear TF, not the Windows-scRGB protocol
  // shortcut. Its encoding span must describe the actual uploaded units.
  // Mastering peak must remain independent (PQ ignores encoding max).
  for (float reference : {80.F, 173.F, 203.F, 252.F}) {
    for (float peak : {0.F, 69.F, 173.F, 630.F, 1000.F, 10000.F}) {
      const auto fp = ui::hdrPresentationLuminances(true, peak, reference);
      const auto pq = ui::hdrPresentationLuminances(false, peak, reference);
      assert(fp.encodingMaximum == 80 && pq.encodingMaximum == 10000);
      assert(fp.reference == reference && pq.reference == reference);
      assert(fp.masteringMaximum == std::max(peak, reference));
      assert(pq.masteringMaximum == fp.masteringMaximum);
      // Reference-white anchoring back onto the captured output has ratio 1.
      // Neither headless 80-nit output nor HDR 173-nit output gets a gain.
      for (float nits : {.2F, 69.F, 173.F, 630.F})
        assert(std::abs(nits / 80 * fp.encodingMaximum * reference / fp.reference - nits) < .001F);
    }
  }
  const auto invalid = ui::hdrPresentationLuminances(true,
      std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN());
  assert(invalid.encodingMaximum == 80 && invalid.reference == 203 && invalid.masteringMaximum == 203);
  assert(ui::hdrPresentationLuminances(false, 630.01F, 173).masteringMaximum == 631);
  // Rounded PQ keeps source resolution while measuring the radius in logical px.
  QImage solid(64, 48, QImage::Format_RGB30);
  solid.fill(0xc0000000U | (900U << 20) | (600U << 10) | 300U);
  const auto square = ui::hdrRoundedPq10(solid, QSize(32, 24), 0);
  assert(square.format() == QImage::Format_RGB30 && square == solid);
  const auto rounded = ui::hdrRoundedPq10(solid, QSize(32, 24), 8);
  assert(rounded.format() == QImage::Format_A2RGB30_Premultiplied);
  const auto pixelAt = [](const QImage &im, int x, int y) {
    return reinterpret_cast<const uint32_t *>(im.constScanLine(y))[x];
  };
  assert(pixelAt(rounded, 0, 0) == 0);
  assert(pixelAt(rounded, 63, 0) == 0);
  assert(pixelAt(rounded, 0, 47) == 0);
  assert(pixelAt(rounded, 63, 47) == 0);
  assert(pixelAt(rounded, 32, 24) == pixelAt(solid, 32, 24));
  bool partial = false;
  for (int y = 0; y < rounded.height(); ++y)
    for (int x = 0; x < rounded.width(); ++x) {
      const auto p = pixelAt(rounded, x, y);
      const unsigned a = p >> 30;
      partial |= a == 1 || a == 2;
      assert(((p >> 20) & 1023) == 300 * a);
      assert(((p >> 10) & 1023) == 200 * a);
      assert((p & 1023) == 100 * a);
      assert(p == pixelAt(rounded, 63 - x, 47 - y));
    }
  assert(partial);
  // The label includes an OUTSIDE border b, but HDR covers the full inner
  // image with radius R. Changing b must not change its mask or source size.
  for (int border : {0, 4, 16}) {
    const QRect label(10, 20, 32 + 2 * border, 24 + 2 * border);
    const QRect inner = label.adjusted(border, border, -border, -border);
    assert(inner.size() == QSize(32, 24));
    const auto masked = ui::hdrRoundedPq10(solid, inner.size(), 8);
    assert(masked.size() == solid.size() && masked == rounded);
  }
  assert(ui::hdrRoundedPq10(solid, QSize(32, 24), 12) != rounded);
  // Doubling logical dimensions and radius leaves the mask unchanged.
  assert(ui::hdrRoundedPq10(solid, QSize(64, 48), 16) == rounded);
  assert(ui::hdrRoundedPq10(solid, QSize(), 8).isNull());
  for (const QSize size : {QSize(160, 40), QSize(40, 160)})
    assert(ui::hdrRoundedPq10(solid, size, 128) == ui::hdrRoundedPq10(solid, size, 20));
  auto image = fixture();
  float peak = 0;
  auto pq = ui::hdrToPq10(image, &peak);
  assert(pq.format() == QImage::Format_RGB30 && peak > 629 && peak < 631);
  const auto *row = reinterpret_cast<const uint32_t *>(pq.constScanLine(100));
  const float nits[] = {0, 69, 97, 173, 205, 359, 500, 630};
  for (int i = 0; i < 8; ++i) {
    auto pixel = row[i * 64 + 32];
    unsigned r = (pixel >> 20) & 1023, g = (pixel >> 10) & 1023,
             b = pixel & 1023;
    assert(r == g && g == b);
    assert(std::abs(pqNits(r) - nits[i]) <= std::max(0.01F, nits[i] * 0.006F));
  }
  const bool referencePatches = argc > 1 && std::string_view(argv[1]) == "--live-reference-patches";
  if (referencePatches || (argc > 1 && std::string_view(argv[1]) == "--live")) {
    LiveFixture window(referencePatches);
    if (referencePatches && argc == 3 && !window.ocrProbe.load(QString::fromLocal8Bit(argv[2]))) {
      fputs("Could not load OCR reference image\n", stderr);
      return 1;
    }
    window.show();
    QTimer::singleShot(referencePatches ? 60000 : 15000, &app, &QApplication::quit);
    const int status = app.exec();
    return referencePatches && !window.submitted ? 77 : status;
  }
  auto transparent = image.copy();
  auto *pixel = reinterpret_cast<uint16_t *>(transparent.scanLine(100));
  pixel[32 * 4 + 3] = 0;
  const auto checker = ui::hdrToPq10(transparent);
  const unsigned checkerCode =
      (reinterpret_cast<const uint32_t *>(checker.constScanLine(100))[32] >>
       20) &
      1023;
  assert(pqNits(checkerCode) > 10 && pqNits(checkerCode) < 30);
  QWindow parent;
  // Unsupported HDR must leave no repeating timer, even if the consumer keeps
  // its failed backdrop alive alongside the SDR fallback.
  if (auto unavailable = ui::HdrBackdrop::unavailableForTest(&parent)) {
    const auto timers = app.findChildren<QTimer *>("hyprcaptureHdrDrain");
    assert(timers.size() == 1);
    QPointer<QTimer> timer = timers.front();
    assert(timer->isActive());
    assert(!unavailable->setPqImage(pq, QRect(0, 0, 512, 256), peak, 203));
    assert(!timer->isActive());
    unavailable.reset();
    assert(!timer || !timer->isActive());
  }
  if (auto abandoned = ui::HdrBackdrop::unavailableForTest(&parent)) {
    const auto timers = app.findChildren<QTimer *>("hyprcaptureHdrDrain");
    QPointer<QTimer> timer = timers.back();
    assert(timer->isActive());
    abandoned.reset();
    assert(!timer || !timer->isActive());
  }
  auto stalled=ui::HdrUpload::pendingForTest(image);
  assert(stalled->state()==ui::HdrUpload::State::Pending);
  assert(!stalled->waitUntil(std::chrono::steady_clock::now()));
  stalled->failForTest();
  assert(stalled->waitUntil(std::chrono::steady_clock::now()+std::chrono::milliseconds(1)));
  assert(!stalled->result());
  ui::HdrBackdrop fallback(nullptr);
  assert(!fallback.ready());
  assert(!fallback.setImage(image, QRect(0, 0, 512, 256), 173));
  assert(ui::hdrToPq10(QImage(2, 2, QImage::Format_ARGB32)).isNull());
}
