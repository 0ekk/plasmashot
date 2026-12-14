#pragma once

#include <QImage>

// Validates a filtered, upright 384x128 known-content test frame. Writes only
// an owner-private, temporary HEIC; all other images stay in this process.
[[nodiscard]] bool checkAnnotatedHdrFrame(const QImage &frame, double referenceWhiteNits, QByteArray *verifiedPng = nullptr);
