#include "plasma/hdr_capture.hpp"
#include <core/backendoutput.h>
#include <core/output.h>
#include <effect/effect.h>
#include <effect/effecthandler.h>
#include <QCoreApplication>

namespace KWin {
// Test-only module, never installed. Exercise early rejection, not capture of
// a real display. Do not invoke the acquisition function on any HDR output.
class NegativeCaptureProbe final : public Effect {
public:
    NegativeCaptureProbe() {
        const auto outputs = effects->screens();
        if (outputs.size() != 1 || !outputs.front()->backendOutput() ||
            outputs.front()->name() != QStringLiteral("Virtual-0") || outputs.front()->backendOutput()->highDynamicRange())
            return;
        const auto frame = hyprcapture::plasma::captureHdrOutput(outputs.front());
        if (!frame.image.isNull() || frame.error.isEmpty()) {
            qCritical("Unexpected frame or missing rejection in the SDR-only test compositor");
            return;
        }
        qInfo().noquote() << "HC_NEGATIVE_RESULT:" << frame.error;
    }
    bool isActive() const override { return false; }
};
KWIN_EFFECT_FACTORY_SUPPORTED_ENABLED(NegativeCaptureProbe, "plasma_negative_effect.json",
    return QCoreApplication::arguments().contains(QStringLiteral("--virtual"));, return false;)
} // namespace KWin
#include "plasma_negative_effect.moc"
