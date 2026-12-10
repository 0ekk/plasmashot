#include "plasma_hdr_roundtrip.hpp"
#include "hdr_reference_frame.hpp"
#include <QApplication>
#include <QTemporaryDir>
#include <cstdio>

int main(int argc, char **argv) {
    QTemporaryDir config;
    if (!config.isValid()) return 1;
    qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    if (app.arguments().size() == 2 && app.arguments().at(1) == "--verify-private-frame") {
        QImage frame(384,128,QImage::Format_RGBA16FPx4);
        const size_t bytes = frame.sizeInBytes();
        if (fread(frame.bits(), 1, bytes, stdin) != bytes || fgetc(stdin) != EOF || ferror(stdin)) return 1;
        frame.setColorSpace(QColorSpace::SRgbLinear);
        QByteArray png;
        if (!checkAnnotatedHdrFrame(frame, 203, &png)) return 1;
        return fwrite(png.constData(), 1, size_t(png.size()), stdout) == size_t(png.size()) && fflush(stdout) == 0 ? 0 : 1;
    }
    if (argc != 1 || !checkAnnotatedHdrFrame(hdrtest::referenceFrame(), 203)) return 1;
    // A single unexpected pixel in either protected ROI must not be averaged away.
    for (int x : {64, 192}) {
        auto contaminated = hdrtest::referenceFrame();
        contaminated.setPixelColor(x, 64, Qt::green);
        if (checkAnnotatedHdrFrame(contaminated, 203)) return 1;
    }
    puts("Synthetic editor/PNG/HEIC controls passed (not a compositor test)");
}
