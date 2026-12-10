#include "plasma/effect_text.hpp"

#include <QCoreApplication>
#include <QSettings>
#include <QTemporaryDir>
#include <cassert>

int main(int argc, char **argv) {
    using namespace hyprcapture::plasma;
    QTemporaryDir config;
    assert(config.isValid());
    qputenv("XDG_CONFIG_HOME", config.path().toUtf8());
    qputenv("HYPRCAPTURE_LANGUAGE", "zh-Hant-HK");
    QCoreApplication app(argc, argv);
    QSettings settings(config.filePath("hyprcapture-plasma.ini"), QSettings::IniFormat);
    auto setLanguage = [&](const char *locale) {
        settings.setValue("Capture/language", locale);
        settings.sync();
        assert(settings.status() == QSettings::NoError);
    };
    setLanguage("de_DE.UTF-8");
    assert(effectText("Save") == QStringLiteral("Speichern"));
    assert(QCoreApplication::translate("KWin", "Save") == QStringLiteral("Save"));
    assert(effectText("%1 captures").arg("%2-Save") == QStringLiteral("%2-Save Aufnahmen"));
    setLanguage("auto");
    assert(effectText("Save") == QStringLiteral("Speichern"));
    refreshEffectLanguage();
    assert(effectText("Save") == QStringLiteral("儲存"));
    setLanguage("unsupported");
    refreshEffectLanguage();
    assert(effectText("Save") == QStringLiteral("Save"));
}
