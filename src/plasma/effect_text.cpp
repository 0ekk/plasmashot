#include "effect_text.hpp"
#include "ui/i18n.hpp"

#include <QDir>
#include <QMutex>
#include <QSettings>
#include <QStandardPaths>

namespace hyprcapture::plasma {
namespace {
QString effectLanguage(bool refresh) {
    static QMutex mutex;
    const QMutexLocker lock(&mutex);
    static QString language;
    if (refresh || language.isNull()) {
        const QDir config(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation));
        const QSettings settings(config.filePath(QStringLiteral("hyprcapture-plasma.ini")), QSettings::IniFormat);
        language = ui::resolveUiLanguage(settings.value(QStringLiteral("Capture/language")).toString());
    }
    return language;
}
}

void refreshEffectLanguage() { effectLanguage(true); }

QString effectText(const char *source) { return ui::scopedUiText(effectLanguage(false), source); }
} // namespace hyprcapture::plasma
