#pragma once

#include "shared/config.hpp"

#include <QString>

namespace plasmashot::ui {

// A zero delivery timeout launches asynchronously (normal screenshot feedback).
// A positive timeout bounds each command's wait for delivery acknowledgement.
bool showNotification(NotificationBackend backend,
                      const QString& title,
                      const QString& body,
                      const QString& imagePath = {},
                      int deliveryTimeoutMs = 0);

bool showScreenshotNotification(const CaptureDefaults& defaults,
                                CaptureMode mode,
                                const FilenameMetadata& metadata,
                                const QString& savedPath);

} // namespace plasmashot::ui
