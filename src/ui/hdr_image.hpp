#pragma once
#include <QImage>
#include <QString>
#include <functional>
namespace hyprcapture::ui {
bool isHdrImage(const QImage& image);
QImage hdrToSdr(const QImage& image, float referenceNits = 203.0F);
QImage sdrToHdr(const QImage& image, float referenceNits = 203.0F);
bool hdrHeicAvailable();
// The encoder owns the bytes for the duration of the callback.
bool encodeHdrHeic(const QImage& image, const QImage& sdrBase, QString* error,
                   const std::function<bool(QByteArrayView)>& consume);
bool saveHdrHeic(const QImage& image, const QString& path, QString* error = nullptr, const QImage& sdrBase = {});
} // namespace hyprcapture::ui
