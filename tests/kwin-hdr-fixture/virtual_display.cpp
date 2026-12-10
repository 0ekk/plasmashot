// A virtual display with a real half-float scanout surface. KWin's ordinary
// WorkspaceScene, client color management and perceptual mapper paint it.
#include <core/backendoutput.h>
#include <core/outputbackend.h>
#include <core/outputlayer.h>
#include <core/renderdevice.h>
#include <core/renderloop.h>
#include <opengl/eglbackend.h>
#include <opengl/glframebuffer.h>
#include <QFile>
#include <QTimer>
#include <QtCore/qfloat16.h>
#include <array>
#include <cmath>

namespace {
using namespace KWin;
const QSize resolution{384, 128};

class VirtualHdrOutput final : public BackendOutput {
public:
    VirtualHdrOutput() {
        setInformation({.name = QStringLiteral("HC-HDR-0"), .physicalSize = {192, 64},
            .capabilities = Capability::HighDynamicRange | Capability::WideColorGamut,
            .maxPeakBrightness = 600, .maxAverageBrightness = 600});
        const auto mode = std::make_shared<OutputMode>(OutputModeline(resolution, 60000, OutputModeline::Flag::Preferred));
        const auto color = std::make_shared<ColorDescription>(Colorimetry::BT2020,
            TransferFunction(TransferFunction::linear, 0, 80), 203, 0, 600, 600);
        setState({.modes = {mode}, .currentMode = mode, .enabled = true, .wideColorGamut = true,
            .highDynamicRange = true, .referenceLuminance = 203, .originalColorDescription = color,
            .colorDescription = color, .blendingColor = color, .layerBlendingColor = color});
        m_renderLoop->setRefreshRate(mode->refreshRate());
    }
    std::expected<void, OutputError> testPresentation(const std::shared_ptr<OutputFrame> &) override { return {}; }
    std::expected<void, OutputError> present(const QList<OutputLayer *> &, const std::shared_ptr<OutputFrame> &frame) override {
        if (frame) QTimer::singleShot(std::chrono::milliseconds(16), Qt::PreciseTimer, this, [frame] {
            frame->presented(std::chrono::steady_clock::now().time_since_epoch(), PresentationMode::VSync);
        });
        return {};
    }
};

class DisplayLayer final : public OutputLayer {
public:
    DisplayLayer(BackendOutput *output, EglContext *context) : OutputLayer(output, OutputLayerType::Primary), context(context) {}
    ~DisplayLayer() override { releaseBuffers(); }
    std::optional<OutputLayerBeginFrameInfo> beginFrame(OutputFrame *) override {
        if (!context->makeCurrent()) return std::nullopt;
        if (!framebuffer) {
            glGenTextures(1, &id);
            glBindTexture(GL_TEXTURE_2D, id);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, resolution.width(), resolution.height(), 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glBindTexture(GL_TEXTURE_2D, 0);
            texture = GLTexture::createNonOwningWrapper(id, GL_RGBA16F, resolution);
            texture->setContentTransform(OutputTransform::FlipY);
            framebuffer = std::make_unique<GLFramebuffer>(texture.get());
            if (!framebuffer->valid()) qFatal("HDR display framebuffer is incomplete");
            context->pushFramebuffer(framebuffer.get());
            GLint type = 0, bits = 0;
            glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &type);
            glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE, &bits);
            context->popFramebuffer();
            if (type != GL_FLOAT || bits != 16 || glGetError() != GL_NO_ERROR) qFatal("HDR display requires native half-float storage");
            qInfo("HC_HDR_TARGET=RGBA16F BT.2020 linear, 80 nits/unit, reference 203 nits, peak 600 nits");
        }
        return OutputLayerBeginFrameInfo{RenderTarget(framebuffer.get(), m_output->colorDescription()), Region::infinite()};
    }
    bool endFrame(const Region &, const Region &, OutputFrame *) override {
        if (!displayMeasured) measureBands();
        glFlush();
        return true;
    }
    FormatModifierMap supportedDrmFormats() const override { return {}; }
    void releaseBuffers() override {
        if (!framebuffer) return;
        if (!context->makeCurrent()) qFatal("Lost test display context");
        framebuffer.reset();
        texture.reset();
        glDeleteTextures(1, &id);
        id = 0;
    }
private:
    void measureBands() {
        // Only the three fixed samples of the synthetic fixture are observed.
        // Luminance and chromaticity use the independent BT.2020/D65 matrix.
        context->pushFramebuffer(framebuffer.get());
        std::array<std::array<qfloat16, 4>, 3> samples{};
        for (int i = 0; i < 3; ++i) {
            context->glReadnPixels(64 + 128 * i, 64, 1, 1, GL_RGBA, GL_HALF_FLOAT, sizeof(samples[i]), samples[i].data());
        }
        context->popFramebuffer();
        if (glGetError() != GL_NO_ERROR) qFatal("HDR display readback failed");
        const auto xyz = [](const auto &s) {
            const double r = s[0] * 80., g = s[1] * 80., b = s[2] * 80.;
            return std::array{0.636958*r + 0.144617*g + 0.168881*b,
                              0.262700*r + 0.677998*g + 0.059302*b,
                              0.028073*g + 1.060985*b};
        };
        const double white = xyz(samples[0])[1];
        const double high = xyz(samples[1])[1];
        const auto red = xyz(samples[2]);
        const double sum = red[0] + red[1] + red[2];
        if (!std::isfinite(sum) || sum <= 0) return;
        const double x = red[0] / sum, y = red[1] / sum;
        // KWin's perceptual mapping also reduces diffuse white and red. The
        // source/HEIC checks use 203 nits; this is the *display* observation.
        if (!(white >= 150 && white <= 160 && std::abs(high - 600) <= 1 &&
              red[1] >= 41 && red[1] <= 45 && std::abs(x - 0.68) <= 0.005 && std::abs(y - 0.32) <= 0.005)) return;
        displayMeasured = true;
        const auto result = QString::asprintf("white=%.2f highlight=%.2f red=%.2f xy=(%.5f,%.5f)\n", white, high, red[1], x, y).toLatin1();
        QFile marker(qEnvironmentVariable("XDG_RUNTIME_DIR") + "/hc-hdr-display-ok");
        if (!marker.open(QIODevice::WriteOnly | QIODevice::NewOnly) || marker.write(result) != result.size() || !marker.flush()) qFatal("Could not save display measurement");
        marker.close();
        qInfo().noquote() << result.trimmed();
        qInfo("HC_HDR_DISPLAY_OK");
    }
    EglContext *const context;
    GLuint id = 0;
    std::unique_ptr<GLTexture> texture;
    std::unique_ptr<GLFramebuffer> framebuffer;
    bool displayMeasured = false;
};

class DisplayEglBackend final : public EglBackend {
public:
    DisplayEglBackend(RenderDevice *device, BackendOutput *output) : EglBackend(device), output(output) {}
    ~DisplayEglBackend() override { layer.reset(); cleanup(); }
    bool init() override {
        if (!renderDevice()->isSoftwareDevice() || !initClientExtensions() || !createContext()) return false;
        qInfo("HC_HDR_RENDERER=%s", reinterpret_cast<const char *>(glGetString(GL_RENDERER)));
        initWayland();
        layer = std::make_unique<DisplayLayer>(output, openglContext());
        return true;
    }
    QList<OutputLayer *> compatibleOutputLayers(BackendOutput *candidate) override {
        return candidate == output ? QList<OutputLayer *>{layer.get()} : QList<OutputLayer *>{};
    }
private:
    BackendOutput *const output;
    std::unique_ptr<DisplayLayer> layer;
};

class DisplayBackend final : public OutputBackend {
public:
    ~DisplayBackend() override { output->unref(); }
    bool initialize() override { return true; }
    QList<BackendOutput *> outputs() const override { return {output}; }
    QList<CompositingType> supportedCompositors() const override { return {OpenGLCompositing}; }
    std::unique_ptr<EglBackend> createOpenGLBackend(RenderDevice *device) override {
        return std::make_unique<DisplayEglBackend>(device, output);
    }
private:
    BackendOutput *const output = new VirtualHdrOutput;
};
}

std::unique_ptr<KWin::OutputBackend> makeVirtualHdrDisplay() { return std::make_unique<DisplayBackend>(); }
