#include "effect_text.hpp"
#include "hdr_capture.hpp"
#include "editor.hpp"
#include "hdr_target_color.hpp"
#include "kwin-6.8.3/anidata_p.h"
#include "ui/overlay_paint.hpp"

#include <config-kwin.h>
#include <compositor.h>
#include <core/renderdevice.h>
#include <core/renderviewport.h>
#include <cursor.h>
#include <cursorsource.h>
#include <effect/effecthandler.h>
#include <main.h>
#include <opengl/eglcontext.h>
#include <opengl/glframebuffer.h>
#include <scene/backgroundeffectitem.h>
#include <scene/decorationitem.h>
#include <scene/itemrenderer.h>
#include <scene/shadowitem.h>
#include <scene/surfaceitem.h>
#include <scene/windowitem.h>
#include <scene/workspacescene.h>
#include <wayland/clientconnection.h>
#include <wayland/display.h>
#include <wayland/layershell_v1.h>
#include <wayland/surface.h>
#include <wayland_server.h>
#include <window.h>
#include <workspace.h>

#include <QColorSpace>
#include <QPainter>
#include <QScopeGuard>
#include <QThread>
#include <dlfcn.h>
#include <string_view>
#include <typeinfo>

namespace hyprcapture::plasma {
namespace {
using namespace KWin;

// Never compile private scene access against headers from a different SDK than CMake reviewed.
static_assert(std::string_view(KWIN_PLUGIN_VERSION_STRING) == HYPRCAPTURE_KWIN_SDK);

HdrCaptureResult fail(const QString &message) { return {{}, 0, message}; }

GLint glInteger(GLenum name) {
    GLint value = 0;
    glGetIntegerv(name, &value);
    return value;
}

bool captureContextIntact(auto *context) {
    if (EglContext::currentContext() != context || context->isFailed()) return false;
    if constexpr (requires { context->checkGraphicsResetStatus(); })
        return context->checkGraphicsResetStatus() == GL_NO_ERROR;
    else
        return context->makeCurrent(); // 6.8.4 checks for a reset even on an already-current context.
}

bool excludeWindow(Window *window, qint64 editorPid = 0) {
    const auto excluded = [editorPid](Window *w) {
        auto *surface = w->surface();
        return w->excludeFromCapture() || (editorPid > 0 && surface && surface->client()->processId() == editorPid);
    };
    // Honor the parent's exclusion even when a transient has its own rule or client connection.
    return excluded(window) || std::ranges::any_of(window->allMainWindows(), excluded);
}

enum class Rendition { LinearHdr, SRgb };

struct WindowCapture {
    Window *window;
    RectF geometry;
    QString background;
    bool border;
    bool shadow;
    // Composite over the white or black background only inside the window; keep the shadow's alpha.
    bool solidAlpha = false;
};

struct ScrollCrop {
    QRect region; // Desktop coordinates on an output; local coordinates on a selected window.
    qint64 editorPid;
};

bool validWindowBackground(const QString &background) {
    return background == QStringLiteral("real") || background == QStringLiteral("black") ||
           background == QStringLiteral("white") || background == QStringLiteral("transparent");
}

RectF captureWindowGeometry(Window *window, bool border, bool shadow) {
    auto *item = window->windowItem();
    auto geometry = shadow ? window->visibleGeometry() : window->frameGeometry();
    if (!border && item->decorationItem()) {
        geometry = window->clientGeometry();
        if (shadow && item->shadowItem())
            geometry = geometry.united(item->shadowItem()->mapToScene(item->shadowItem()->boundingRect()));
    }
    return geometry;
}

bool visibleInWorkspace(Window *window) {
    return !window->isDeleted() && window->isShown() && window->isOnCurrentDesktop() && window->isOnCurrentActivity() &&
           !window->isLockScreen() && window->windowItem() && window->windowItem()->isVisible();
}

bool sameProvider(const std::type_info &actual, const std::type_info &expected) {
    Dl_info provider{}, kwin{};
    return dladdr(&actual, &provider) && dladdr(&expected, &kwin) && provider.dli_fbase == kwin.dli_fbase;
}

// AnimationEffect exports state() as protected in 6.8.3. Use its actual
// member on the live base object, without downcasting to an invented subtype.
struct AnimationStateAccess : AnimationEffect {
    using AnimationEffect::state;
};

bool paintsOnlyOpacity(const Effect &effect) {
    const auto *script = dynamic_cast<const AnimationEffect *>(&effect);
    if (!script || QByteArrayView(script->metaObject()->className()) != "KWin::ScriptedEffect" ||
        !sameProvider(typeid(effect), typeid(AnimationEffect))) return false;

    // The opacity branch only multiplies WindowPaintData. A shader can also
    // be attached to an opacity animation and would redirect the window.
    const auto readState = &AnimationStateAccess::state;
    const auto &windows = (script->*readState)();
    for (const auto &[window, entry] : windows) {
        for (const auto &animation : entry.first) {
            if (animation.attribute != AnimationEffect::Opacity || animation.shader) return false;
        }
    }
    return true;
}

QString paintStackError(WorkspaceScene *scene, const SceneView &view, Rendition rendition) {
    if (const auto error = captureEffectError(); !error.isEmpty()) return error;
    if (rendition == Rendition::SRgb || !effects->activeEffects().contains(QStringLiteral("blur"))) return {};
    // 6.8.3's stock blur caches by RenderView*, populates a new view's cleared
    // textures from the supplied renderTarget, and erases them on viewRemoved.
    // The new filtered view therefore never samples the display's blur cache.
    // GLTexture::allocate uses unsigned-byte storage even for a float format
    // request. Where this blur actually paints, its intermediate cannot carry
    // the full linear HDR signal. Windows entirely outside this output do not
    // participate in paintSimpleScreen's device-region intersection.
    for (Item *child : scene->containerItem()->childItems()) {
        auto *item = qobject_cast<WindowItem *>(child);
        if (!item) return effectText("Unexpected item in the KWin window stack");
        if (!item->isVisible() || view.shouldHideWindow(item->window()) || item->window()->isDesktop() ||
            !item->mapToScene(item->boundingRect()).intersects(view.viewport())) continue;
        if (std::ranges::any_of(item->childItems(), [](Item *i) { return qobject_cast<BackgroundEffectItem *>(i) != nullptr; }))
            return effectText("KWin's blur on this screen uses an 8-bit intermediate; only SDR capture is available");
    }
    return {};
}

QString paintFilteredScene(LogicalOutput *output, WorkspaceScene *scene, RenderDevice *device, RenderTarget &target,
                           const RectF &geometry, qreal scale, const bool &revoked, Rendition rendition, const WindowCapture *selection, qint64 editorPid) {
    // A fresh view has no cached display pixels and no presentation or incremental damage.
    SceneView view(scene, output, nullptr, nullptr, device);
    view.addWindowFilter([editorPid](Window *window) { return excludeWindow(window, editorPid); });
    ItemTreeView overlays(&view, scene->overlayItem(), output, nullptr, nullptr);
    overlays.setExclusive(true); // Exclude the cursor and drag icon, which have no Window.
    std::optional<ItemTreeView> decoration, shadow;
    if (selection) {
        // Match WorkspaceScene::createStackingOrder, including actual item elevation.
        QSet<Window *> allowed;
        for (Item *child : scene->containerItem()->sortedChildItems()) {
            auto *item = qobject_cast<WindowItem *>(child);
            if (!item) return effectText("Unexpected item in the KWin window stack");
            allowed.insert(item->window());
            if (item->window() == selection->window) break;
        }
        if (!allowed.contains(selection->window)) return effectText("Selected window left the scene");
        view.addWindowFilter([allowed = std::move(allowed)](Window *window) {
            return !allowed.contains(window) || !visibleInWorkspace(window);
        });
        auto *item = selection->window->windowItem();
        if (!selection->border && item->decorationItem())
            decoration.emplace(&view, item->decorationItem(), output, nullptr, nullptr).setExclusive(true);
        if (!selection->shadow && item->shadowItem())
            shadow.emplace(&view, item->shadowItem(), output, nullptr, nullptr).setExclusive(true);
    }
    view.setViewport(geometry);
    view.setScale(scale);
    if (const auto error = paintStackError(scene, view, rendition); !error.isEmpty()) return error;
    bool painted = false;
    QObject::connect(scene, &WorkspaceScene::frameRendered, &view, [&] { painted = true; }, Qt::DirectConnection);
    view.prePaint();
    const auto finish = qScopeGuard([&] { view.postPaint(); });
    if (revoked) return effectText("Capture cancelled by the screen lock");
    if (const auto error = paintStackError(scene, view, rendition); !error.isEmpty()) return error;
    view.paint(target, QPoint(), view.deviceRect());
    if (!painted) {
        // WorkspaceScene::paint returns early without ending the renderer frame on failure.
        auto context = device->eglContext();
        if (context->currentFramebuffer() == target.framebuffer() && context->makeCurrent()) scene->renderer(device)->endFrame();
        return effectText("KWin did not complete the filtered scene render");
    }
    return {};
}

QString paintIsolatedWindow(auto *renderer, RenderTarget &target, const WindowCapture &selection, qreal scale) {
    RenderViewport viewport(selection.geometry, scale, target, QPoint());
    if constexpr (std::is_void_v<decltype(renderer->beginFrame(target, viewport))>) {
        renderer->beginFrame(target, viewport); // 6.8.3 already has the validated current context.
    } else if (!renderer->beginFrame(target, viewport)) {
        return effectText("KWin could not start the selected window render");
    }
    auto *context = EglContext::currentContext();
    const auto finish = qScopeGuard([&] {
        // Importing a surface from another GPU can lose the current context on reset.
        if (context->currentFramebuffer() == target.framebuffer() && context->makeCurrent()) renderer->endFrame();
    });
    auto *item = selection.window->windowItem();
    if (!renderer->renderItem(target, viewport, item, Scene::PAINT_WINDOW_TRANSFORMED, Region::infinite(), WindowPaintData{},
                              [&](Item *child) {
                                  return (!selection.border && child == item->decorationItem()) ||
                                         (!selection.shadow && child == item->shadowItem());
                              }, {})) return effectText("KWin did not complete the selected window render");
    return {};
}

HdrCaptureResult compositeCursor(QImage pixels, double white, const FrozenCursor &cursor, const QRectF &target) {
    if (cursor.image.isNull() || !target.intersects(QRectF(pixels.rect()))) return {std::move(pixels), white, {}};
    QImage sprite = cursor.image;
    if (pixels.format() == QImage::Format_RGBA16FPx4) {
        sprite = sprite.convertedToColorSpace(QColorSpace::SRgbLinear, QImage::Format_RGBA16FPx4_Premultiplied);
        if (sprite.isNull() || white / color::scRgbNits > 65504) return fail(effectText("Cannot convert the cursor to scRGB"));
        for (int y = 0; y < sprite.height(); ++y) {
            auto *p = reinterpret_cast<qfloat16 *>(sprite.scanLine(y));
            for (int x = 0; x < sprite.width(); ++x, p += 4)
                for (int c = 0; c < 3; ++c) p[c] = qfloat16(float(p[c]) * float(white / color::scRgbNits));
        }
    }
    QPainter painter(&pixels);
    if (!painter.isActive()) return fail(effectText("Cannot composite the cursor"));
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(target, sprite, QRectF(sprite.rect()));
    painter.end();
    return {std::move(pixels), white, {}};
}

HdrCaptureResult renderCapture(LogicalOutput *output, WorkspaceScene *scene, const bool &revoked, Rendition rendition,
                               const WindowCapture *selection, const FrozenCursor &cursor, const ScrollCrop *scroll) {
    const bool hdr = rendition == Rendition::LinearHdr;
    const GLenum storage = hdr ? GL_RGBA16F : GL_RGBA8;
    const GLenum component = hdr ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE;
    const auto &blend = output->blendingColor();
    if (!blend || !std::isfinite(blend->referenceLuminance()) || blend->referenceLuminance() <= 0)
        return fail(effectText("Selected output has no valid reference white"));
    const double white = blend->referenceLuminance();
    const auto bounds = selection ? selection->geometry : output->geometryF();
    const auto scale = selection ? selection->window->targetScale() : output->scale();
    // Stock blur samples outside the chosen window and anchors its grain in framebuffer coordinates.
    // Give it the output viewport, extended to retain any offscreen part of the selection. Only the
    // selected pixels leave the framebuffer. HDR rejects participating 8-bit blur before painting.
    const bool renderBackdrop = selection && !hdr && selection->background == QStringLiteral("real") &&
                                effects->activeEffects().contains(QStringLiteral("blur"));
    const auto geometry = renderBackdrop ? bounds.united(output->geometryF()) : bounds;
    const QSizeF native = geometry.size() * scale;
    if (!std::isfinite(scale) || scale <= 0 || !(native.width() > 0 && native.width() < 32768.5 &&
                                                  native.height() > 0 && native.height() < 32768.5))
        return fail(effectText("Unsupported native capture grid"));
    const QSize targetSize = native.toSize();
    const QSize sourceSize = (bounds.size() * scale).toSize();
    if (sourceSize.isEmpty() || qint64(targetSize.width()) * targetSize.height() > 32 * 1024 * 1024 ||
        (!selection && sourceSize != output->pixelSize())) // Already oriented, unlike modeSize().
        return fail(effectText("Unsupported native capture grid"));
    QRect nativeCrop(QPoint{}, sourceSize);
    if (scroll) {
        const QRect logical = selection ? QRect(QPoint{}, static_cast<QRect>(bounds.toAlignedRect()).size())
                                        : static_cast<QRect>(output->geometry());
        if (!scroll->region.isValid() || !logical.contains(scroll->region)) return fail(effectText("Scroll region left the capture source"));
        nativeCrop = ui::mapLogicalRectToPixels(scroll->region, logical, nativeCrop);
        if (nativeCrop.isEmpty()) return fail(effectText("Scroll region has no native pixels"));
    }
    const QSize size = nativeCrop.size();
    // Preserve the original framebuffer grid and blur context; read only the requested native rows and columns.
    const QPoint offset = ((bounds.topLeft() - geometry.topLeft()) * scale).toPoint();
    const QPoint readOffset = nativeCrop.topLeft() + QPoint(std::min(offset.x(), targetSize.width() - sourceSize.width()),
                                                           std::min(offset.y(), targetSize.height() - sourceSize.height()));

    // In 6.8.3 e.g. Zoom can sample cached textures from another, unfiltered view.
    // Accept only passes known not to render anything from another target.
    if (const auto error = captureEffectError(); !error.isEmpty()) return fail(error);
    auto *device = Compositor::self()->primaryDevice();
    if (!device || device->isInReset() || !effects->isOpenGLCompositing() || !scene->renderer(device))
        return fail(effectText("The KWin OpenGL renderer is unavailable"));
    const auto context = device->eglContext();
    if (!context || context.get() != effects->openglContext() || !context->makeCurrent() || context->isFailed() ||
        !context->hasVersion(Version(3, 0)) || context->currentFramebuffer())
        return fail(effectText("No idle OpenGL 3 context for capture"));
    if (glInteger(GL_PIXEL_UNPACK_BUFFER_BINDING) != 0 || glGetError() != GL_NO_ERROR)
        return fail(effectText("Unexpected OpenGL texture unpack state"));

    // KWin 6.8.3 GLTexture::allocate can label unsigned-byte storage as RGBA16F.
    // Allocate a sized attachment ourselves; only wrap the exact texture we own.
    GLuint id = 0;
    glGenTextures(1, &id);
    const auto deleteTexture = qScopeGuard([&] { if (EglContext::currentContext() == context.get()) glDeleteTextures(1, &id); });
    const GLint previous = glInteger(GL_TEXTURE_BINDING_2D);
    glBindTexture(GL_TEXTURE_2D, id);
    glTexImage2D(GL_TEXTURE_2D, 0, storage, targetSize.width(), targetSize.height(), 0, GL_RGBA, component, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, previous);
    if (!id || glGetError() != GL_NO_ERROR) return fail(effectText("Cannot allocate the capture attachment"));
    auto texture = GLTexture::createNonOwningWrapper(id, storage, targetSize);
    texture->setContentTransform(OutputTransform::FlipY); // Top row first at readback, as in KWin's screenshot view.
    GLFramebuffer fbo(texture.get());
    if (!fbo.valid()) return fail(effectText("The capture framebuffer is incomplete"));
    {
        context->pushFramebuffer(&fbo);
        const auto pop = qScopeGuard([&] { context->popFramebuffer(); });
        GLint type = 0, redBits = 0;
        glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &type);
        glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_FRAMEBUFFER_ATTACHMENT_RED_SIZE, &redBits);
        if (type != (hdr ? GL_FLOAT : GL_UNSIGNED_NORMALIZED) || redBits != (hdr ? 16 : 8) || glGetError() != GL_NO_ERROR)
            return fail(effectText("The capture attachment has an unexpected pixel format"));
        // WorkspaceScene culls opaque regions. Never read uninitialized storage if an item lacks a buffer.
        GLboolean mask[4]{};
        glGetBooleanv(GL_COLOR_WRITEMASK, mask);
        if (glIsEnabled(GL_SCISSOR_TEST) || !std::ranges::all_of(mask, [](auto b) { return b == GL_TRUE; }))
            return fail(effectText("Unexpected OpenGL clear state"));
        const GLfloat whiteLevel = hdr ? GLfloat(white / color::scRgbNits) : 1.0f;
        const GLfloat fill = selection && selection->background == QStringLiteral("white") && !selection->solidAlpha ? whiteLevel : 0.0f;
        const GLfloat clear[4]{fill, fill, fill, fill > 0.0f ? 1.0f : 0.0f};
        glClearBufferfv(GL_COLOR, 0, clear);
    }

    // KWin converts each item from its actual ColorDescription and rendering intent.
    // A display-sized peak invokes its perceptual tone mapper. Use the full positive
    // range of our float transport instead. Its shader also clamps negative RGB, so
    // composite in BT.2020 and convert to signed scRGB *after* leaving that shader.
    const auto captureColor = hdr ? captureTargetColor(white) : std::make_shared<ColorDescription>(Colorimetry::BT709,
        TransferFunction(TransferFunction::sRGB, 0, white), white, 0, white, white);
    RenderTarget target(&fbo, captureColor);
    const auto paintError = selection && selection->background != QStringLiteral("real")
        ? paintIsolatedWindow(scene->renderer(device), target, *selection, scale)
        : paintFilteredScene(output, scene, device, target, geometry, scale, revoked, rendition, selection, scroll ? scroll->editorPid : 0);
    if (!paintError.isEmpty()) return fail(paintError);
    if (revoked) return fail(effectText("Capture cancelled by the screen lock"));
    if (!captureContextIntact(context.get()))
        return fail(effectText("Lost the capture rendering context"));

    const bool transparent = selection && (selection->background == QStringLiteral("transparent") || selection->solidAlpha);
    // Solid alpha fills the window rectangle (in readback pixels) with its background; outside, the shadow stays translucent.
    QRect solidRect;
    const bool whiteFill = selection && selection->background == QStringLiteral("white");
    if (selection && selection->solidAlpha) {
        const auto content = captureWindowGeometry(selection->window, selection->border, false);
        const QPointF origin = QPointF(content.x() - geometry.x(), content.y() - geometry.y()) * scale - QPointF(readOffset);
        solidRect = QRectF(origin, QSizeF(content.width(), content.height()) * scale).toRect() & QRect(QPoint{}, size);
    }
    QImage pixels(size, hdr ? QImage::Format_RGBA16FPx4 :
                  (transparent ? QImage::Format_RGBA8888_Premultiplied : QImage::Format_RGBA8888));
    if (pixels.isNull()) return fail(effectText("Cannot allocate native capture pixels"));
    {
        context->pushFramebuffer(&fbo);
        const auto pop = qScopeGuard([&] { context->popFramebuffer(); });
        // glReadnPixels can fall back to unbounded glReadPixels in this KWin version.
        if (GLuint(glInteger(GL_READ_FRAMEBUFFER_BINDING)) != fbo.handle() || glInteger(GL_READ_BUFFER) != GL_COLOR_ATTACHMENT0 ||
            glInteger(GL_PIXEL_PACK_BUFFER_BINDING) || glInteger(GL_PACK_ROW_LENGTH) || glInteger(GL_PACK_SKIP_ROWS) || glInteger(GL_PACK_SKIP_PIXELS) ||
            (context->supportsPackInvert() && glInteger(GL_PACK_INVERT_MESA)) ||
            (epoxy_is_desktop_gl() && (glInteger(GL_PACK_SWAP_BYTES) || glInteger(GL_CLAMP_READ_COLOR) == GL_TRUE)) || glGetError() != GL_NO_ERROR)
            return fail(effectText("Unexpected OpenGL readback state"));
        // RGBA8 rows can have an odd number of four-byte pixels.
        const GLint alignment = glInteger(GL_PACK_ALIGNMENT);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        const auto restoreAlignment = qScopeGuard([&] { glPixelStorei(GL_PACK_ALIGNMENT, alignment); });
        context->glReadnPixels(readOffset.x(), readOffset.y(), size.width(), size.height(), GL_RGBA, component,
                               GLsizei(pixels.sizeInBytes()), pixels.bits());
        if (glGetError() != GL_NO_ERROR || !captureContextIntact(context.get()))
            return fail(effectText("Native pixel readback failed"));
    }
    // The readback is upright on rotated outputs. Use the same viewport origin and native crop as the scene.
    const QRectF cursorTarget((cursor.geometry.topLeft() - geometry.topLeft()) * scale - readOffset, cursor.geometry.size() * scale);
    // ItemRenderer blends premultiplied RGB. The editor wire format uses straight alpha.
    if (!hdr) {
        if (transparent) {
            const int fill = whiteFill ? 255 : 0;
            for (int y = solidRect.top(); y <= solidRect.bottom(); ++y) {
                auto *p = pixels.scanLine(y) + 4 * solidRect.left();
                for (int x = solidRect.left(); x <= solidRect.right(); ++x, p += 4) {
                    for (int c = 0; c < 3; ++c) p[c] = uchar(p[c] + (fill * (255 - p[3]) + 127) / 255);
                    p[3] = 255;
                }
            }
            pixels.convertTo(QImage::Format_RGBA8888);
            if (pixels.isNull()) return fail(effectText("Cannot convert the window pixels to straight alpha"));
        } else {
            for (int y = 0; y < size.height(); ++y) {
                auto *row = pixels.scanLine(y);
                for (int x = 0; x < size.width(); ++x) row[4 * x + 3] = 255;
            }
        }
        pixels.setColorSpace(QColorSpace::SRgb);
        return compositeCursor(std::move(pixels), white, cursor, cursorTarget);
    }
    const auto toScRgb = captureColor->containerColorimetry().relativeColorimetricTo(Colorimetry::BT709);
    for (int y = 0; y < size.height(); ++y) {
        auto *p = reinterpret_cast<qfloat16 *>(pixels.scanLine(y));
        for (int x = 0; x < size.width(); ++x, p += 4) {
            float alpha = transparent ? float(p[3]) : 1.0f;
            if (!(alpha >= 0.0f && alpha <= 1.0f)) return fail(effectText("Invalid window opacity"));
            QVector3D premultiplied{float(p[0]), float(p[1]), float(p[2])};
            if (solidRect.contains(x, y)) {
                premultiplied += QVector3D(1, 1, 1) * float(whiteFill ? white / color::scRgbNits : 0.0) * (1.0f - alpha);
                alpha = 1.0f;
            }
            const QVector3D rgb = alpha > 0.0f ? toScRgb.mapVector(premultiplied) / alpha : QVector3D{};
            for (int c = 0; c < 3; ++c) {
                if (!std::isfinite(rgb[c]) || std::abs(rgb[c]) > 65504) return fail(effectText("HDR pixel exceeds the scRGB transport range"));
                p[c] = qfloat16(rgb[c]);
            }
            p[3] = qfloat16(alpha);
        }
    }
    pixels.setColorSpace(QColorSpace::SRgbLinear);
    return compositeCursor(std::move(pixels), white, cursor, cursorTarget);
}

QString captureEnvironmentError() {
    auto *app = qobject_cast<Application *>(QCoreApplication::instance());
    if (!app || QThread::currentThread() != app->thread()) return effectText("Capture requires the KWin compositor thread");
    auto *server = waylandServer();
    // With locking disabled WaylandServer::isScreenLocked() always reports false.
    if (!KWIN_BUILD_SCREENLOCKER || !app->supportsLockScreen() || app->isTerminating() || !server || !server->display() || !server->display()->isRunning() || !effects)
        return effectText("KWin screen locker is unavailable");
    if (QCoreApplication::applicationVersion() != KWIN_VERSION_STRING) return effectText("Unsupported KWin capture ABI");
    if (server->isScreenLocked()) return effectText("Capture cancelled by the screen lock");
    if (!Compositor::self() || !Compositor::self()->isActive() || !app->scene()) return effectText("KWin scene is unavailable");
    return {};
}

HdrCaptureResult capture(LogicalOutput *output, Rendition rendition, const FrozenCursor &cursor, const WindowCapture *selection = nullptr,
                         const ScrollCrop *scroll = nullptr) {
    if (const auto error = captureEnvironmentError(); !error.isEmpty()) return fail(error);
    auto *server = waylandServer();
    bool revoked = false;
    QObject guard;
    if (!QObject::connect(effects, &EffectsHandler::screenAboutToLock, &guard, [&] { revoked = true; }, Qt::DirectConnection))
        return fail(effectText("KWin screen locker is unavailable"));
    if (server->isScreenLocked()) return fail(effectText("Capture cancelled by the screen lock"));
    if (!workspace() || !workspace()->outputs().contains(output) || !output || output->isPlaceholder() || !output->backendOutput())
        return fail(effectText("Selected output is unavailable"));
    if (rendition == Rendition::LinearHdr && !output->backendOutput()->highDynamicRange()) return fail(effectText("Selected output is not in HDR mode"));
    if (selection && !isCaptureWindowEligible(selection->window)) return fail(effectText("Selected window is unavailable"));
    if (scroll && (scroll->editorPid <= 0 || (selection && excludeWindow(selection->window, scroll->editorPid))))
        return fail(effectText("Scroll capture source or editor is unavailable"));
    auto result = renderCapture(output, kwinApp()->scene(), revoked, rendition, selection, cursor, scroll);
    if (revoked || server->isScreenLocked()) return fail(effectText("Capture cancelled by the screen lock"));
    if (selection && !isCaptureWindowEligible(selection->window)) return fail(effectText("Selected window is unavailable"));
    return result;
}
} // namespace

QString freezeCaptureCursor(FrozenCursor &cursor) {
    using namespace KWin;
    cursor = {};
    if (const auto error = captureEnvironmentError(); !error.isEmpty()) return error;
    auto *cursors = Cursors::self();
    auto *pointer = cursors ? cursors->currentCursor() : nullptr;
    if (!pointer || cursors->isCursorHidden() || pointer->geometry().isEmpty()) return {};
    auto *output = workspace() ? workspace()->outputAt(pointer->pos()) : nullptr;
    if (!output || output->isPlaceholder()) return effectText("Cursor output is unavailable");
    const QRectF geometry = pointer->geometry();
    const auto bounded = [](QSizeF size) {
        return size.width() > 0 && size.height() > 0 && size.width() <= 4096 && size.height() <= 4096 &&
               size.width() * size.height() <= 4 * 1024 * 1024;
    };
    if (!bounded(geometry.size() * output->scale())) return effectText("Cursor exceeds the capture size limit");
    // A client cursor uses KWin's GL readback. Its Qt image has tightly packed RGBA rows.
    const bool readback = !qobject_cast<ShapeCursorSource *>(pointer->source());
    auto *device = Compositor::self()->primaryDevice();
    auto context = device ? device->eglContext() : nullptr;
    GLint alignment = 4;
    if (readback) {
        if (!context || device->isInReset() || !context->makeCurrent() || context->currentFramebuffer() ||
            glInteger(GL_PIXEL_PACK_BUFFER_BINDING) || glInteger(GL_PIXEL_UNPACK_BUFFER_BINDING) || glInteger(GL_PACK_ROW_LENGTH) ||
            glInteger(GL_PACK_SKIP_ROWS) || glInteger(GL_PACK_SKIP_PIXELS) || (context->supportsPackInvert() && glInteger(GL_PACK_INVERT_MESA)) ||
            glGetError() != GL_NO_ERROR) return effectText("No idle OpenGL readback for the cursor");
        alignment = glInteger(GL_PACK_ALIGNMENT);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
    }
    const auto restore = qScopeGuard([&] { if (readback && EglContext::currentContext() == context.get()) glPixelStorei(GL_PACK_ALIGNMENT, alignment); });
    const auto snapshot = kwinApp()->cursorImage();
    if (snapshot.isNull() || !bounded(snapshot.image().size()) ||
        (readback && (!captureContextIntact(context.get()) || glGetError() != GL_NO_ERROR))) return effectText("Could not read the cursor image");
    if (waylandServer()->isScreenLocked()) return effectText("Capture cancelled by the screen lock");
    QImage image = snapshot.image().copy();
    if (image.isNull()) return effectText("Cannot allocate the frozen cursor image");
    image.setDevicePixelRatio(1);
    image.setColorSpace(QColorSpace::SRgb);
    cursor = {std::move(image), snapshot.hotSpot(), geometry};
    return {};
}

QString captureEffectError() {
    using namespace KWin;
    const auto active = effects->activeEffects();
    for (const auto &name : active) {
        const auto *effect = effects->findEffect(name);
        if (effect && effect->isActive()) {
            if (name == QStringLiteral("translucency") && paintsOnlyOpacity(*effect)) continue;
            // Arch links stock BlurEffect into the compositor executable.
            const auto *app = kwinApp();
            if (name == QStringLiteral("blur") && QByteArrayView(effect->metaObject()->className()) == "KWin::BlurEffect" &&
                QByteArrayView(app->metaObject()->className()) == "KWin::ApplicationWayland" &&
                sameProvider(typeid(*effect), typeid(*app))) continue;
        }
        return effectText("Active desktop effect '%1' has no verified filtered capture path").arg(name);
    }
    return {};
}

bool isCaptureWindowEligible(KWin::Window *window) {
    using namespace KWin;
    auto *app = QCoreApplication::instance();
    if (!app || QThread::currentThread() != app->thread() || !window || !workspace() ||
        !workspace()->windows().contains(window) || !waylandServer() || waylandServer()->isScreenLocked()) return false;
    return window->isClient() && !window->isInternal() && !window->isPopupWindow() &&
           (window->isNormalWindow() || window->isDialog() || window->isUtility()) &&
           (!window->surface() || window->surface()->role() != LayerSurfaceV1Interface::role()) &&
           visibleInWorkspace(window) && !excludeWindow(window) && window->windowItem()->surfaceItem() &&
           window->readyForPainting() && !window->frameGeometry().isEmpty();
}

bool captureWindowFrame(KWin::Window *window, const QString &background, bool border, bool shadow,
                        EditorFrame &frame, QString &error, const FrozenCursor &cursor) {
    frame = {};
    error.clear();
    if (!validWindowBackground(background)) {
        error = effectText("Unsupported window background");
        return false;
    }
    if (!isCaptureWindowEligible(window)) {
        error = effectText("Selected window is unavailable");
        return false;
    }
    auto *output = window->output();
    if (!output || !KWin::workspace()->outputs().contains(output) || output->isPlaceholder() || !output->backendOutput()) {
        error = effectText("Selected window's output is unavailable");
        return false;
    }
    const auto geometry = captureWindowGeometry(window, border, shadow);
    const WindowCapture selection{window, geometry, background, border, shadow};
    EditorFrame captured;
    captured.name = output->name();
    captured.logicalGeometry = static_cast<QRect>(geometry.toAlignedRect());
    captured.hdrOutput = output->backendOutput()->highDynamicRange();
    if (captured.hdrOutput) {
        auto result = capture(output, Rendition::LinearHdr, cursor, &selection);
        captured.hdr = std::move(result.image);
        captured.referenceWhiteNits = result.referenceWhiteNits;
        captured.hdrError = result.error;
    }
    if (captured.hdr.isNull()) {
        auto result = capture(output, Rendition::SRgb, cursor, &selection);
        if (result.image.isNull()) {
            error = result.error;
            return false;
        }
        captured.sdr = std::move(result.image);
        captured.referenceWhiteNits = result.referenceWhiteNits;
    }
    frame = std::move(captured);
    return true;
}

HdrCaptureResult captureScrollRegion(KWin::LogicalOutput *output, const QRect &desktopRegion, bool hdr, qint64 editorPid) {
    const ScrollCrop scroll{desktopRegion, editorPid};
    return capture(output, hdr ? Rendition::LinearHdr : Rendition::SRgb, {}, nullptr, &scroll);
}

HdrCaptureResult captureScrollWindow(KWin::Window *window, const QRect &sourceLocalRegion, const QString &background,
                                     bool border, bool shadow, bool hdr, qint64 editorPid, bool solidAlpha) {
    if (!validWindowBackground(background)) return fail(effectText("Unsupported window background"));
    if (!isCaptureWindowEligible(window)) return fail(effectText("Selected scroll window is unavailable"));
    const WindowCapture selection{window, captureWindowGeometry(window, border, shadow), background, border, shadow,
                                  solidAlpha && (background == QStringLiteral("white") || background == QStringLiteral("black"))};
    const ScrollCrop scroll{sourceLocalRegion, editorPid};
    return capture(window->output(), hdr ? Rendition::LinearHdr : Rendition::SRgb, {}, &selection, &scroll);
}

HdrCaptureResult captureHdrOutput(KWin::LogicalOutput *output, const FrozenCursor &cursor) {
    return capture(output, Rendition::LinearHdr, cursor);
}

HdrCaptureResult captureSdrOutput(KWin::LogicalOutput *output, const FrozenCursor &cursor) {
    return capture(output, Rendition::SRgb, cursor);
}
} // namespace hyprcapture::plasma
