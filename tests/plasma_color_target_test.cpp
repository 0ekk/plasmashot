// A shader control, not a screen capture. Use the acquisition color target
// and an independent 600-nit display target with the same KWin perceptual shader.
#include "plasma/hdr_target_color.hpp"
#include <opengl/eglcontext.h>
#include <opengl/egldisplay.h>
#include <opengl/glframebuffer.h>
#include <opengl/glshader.h>
#include <opengl/glshadermanager.h>
#include <QCoreApplication>
#include <QScopeGuard>
#include <QtCore/qfloat16.h>
#include <cassert>
#include <cstdio>

int main(int argc, char **argv) {
    using namespace KWin;
    QCoreApplication app(argc, argv);
    if (!eglGetPlatformDisplayEXT) return 77;
    auto display = EglDisplay::create(eglGetPlatformDisplayEXT(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr), nullptr);
    if (!display) return 77;
    auto context = EglContext::create(display.get(), EGL_NO_CONFIG_KHR, nullptr);
    if (!context || !context->makeCurrent()) return 77;

    GLuint id = 0;
    glGenTextures(1, &id);
    const auto releaseTexture = qScopeGuard([&] { glDeleteTextures(1, &id); });
    glBindTexture(GL_TEXTURE_2D, id);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    auto texture = GLTexture::createNonOwningWrapper(id, GL_RGBA16F, QSize(1, 1));
    GLFramebuffer fbo(texture.get());
    assert(fbo.valid());
    context->pushFramebuffer(&fbo);
    const auto pop = qScopeGuard([&] { context->popFramebuffer(); });

    ShaderBinder binder(ShaderTrait::UniformColor | ShaderTrait::TransformColorspace);
    auto *shader = binder.shader();
    assert(shader);
    const float triangle[]{-1, -1, 3, -1, -1, 3};
    GLuint vbo = 0;
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(triangle), triangle, GL_STATIC_DRAW);
    const auto pos = shader->attributeLocation("position");
    assert(pos >= 0);
    glEnableVertexAttribArray(pos);
    glVertexAttribPointer(pos, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    const auto releaseVertices = qScopeGuard([&] { glDisableVertexAttribArray(pos); glDeleteBuffers(1, &vbo); });
    assert(shader->setUniform(GLShader::Mat4Uniform::ModelViewProjectionMatrix, QMatrix4x4()));

    const TransferFunction linear(TransferFunction::linear, 0, 80);
    const auto source = std::make_shared<ColorDescription>(Colorimetry::DisplayP3, linear, 203, 0, 1000, 1000);
    const auto capture = hyprcapture::plasma::captureTargetColor(203);
    const auto monitor = std::make_shared<ColorDescription>(Colorimetry::BT2020, linear, 203, 0, 600, 600);
    const auto draw = [&](const std::shared_ptr<ColorDescription> &target, const QVector3D &nits) {
        shader->setColorspaceUniforms(source, target, RenderingIntent::Perceptual);
        assert(shader->setUniform(GLShader::ColorUniform::Color, QVector4D(nits / 80, 1)));
        glDrawArrays(GL_TRIANGLES, 0, 3);
        qfloat16 pixel[4]{};
        context->glReadnPixels(0, 0, 1, 1, GL_RGBA, GL_HALF_FLOAT, sizeof(pixel), pixel);
        assert(glGetError() == GL_NO_ERROR);
        return target->containerColorimetry().relativeColorimetricTo(Colorimetry::BT709)
            .mapVector({float(pixel[0]), float(pixel[1]), float(pixel[2])}) * 80;
    };
    const auto white = draw(capture, {203, 203, 203});
    const auto high = draw(capture, {1000, 1000, 1000});
    const auto compressed = draw(monitor, {1000, 1000, 1000});
    const auto red = draw(capture, {203, 0, 0});
    std::printf("Capture white %.2f, highlight %.2f, display control %.2f cd/m2; P3 red in scRGB nits (%.2f, %.2f, %.2f)\n",
        white.y(), high.y(), compressed.y(), red.x(), red.y(), red.z());
    assert(std::abs(white.y() - 203) < 1 && std::abs(high.y() - 1000) < 2 && std::abs(compressed.y() - 600) < 2);
    assert(red.x() > 245 && red.y() < -7 && red.z() < -2);
}
