// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "rubbery.h"
#include "rubberygeometry.h"

#include "effects.h"
#include "scene/item.h"
#include "scene/windowitem.h"
#include "kwineffectsex.h"
#include "window.h"

#include <QEasingCurve>
#include <QLoggingCategory>
#include <QMatrix4x4>

#include <algorithm>
#include <cmath>

Q_LOGGING_CATEGORY(KWIN_RUBBERY, "kwin_effect_rubbery", QtWarningMsg)

static void ensureResources()
{
    Q_INIT_RESOURCE(rubbery);
}

namespace KWin
{

namespace
{
// Binds a framebuffer for the lifetime of the scope and restores the stack.
class ScopedFramebuffer
{
public:
    explicit ScopedFramebuffer(GLFramebuffer *framebuffer)
    {
        GLFramebuffer::pushFramebuffer(framebuffer);
    }
    ~ScopedFramebuffer()
    {
        GLFramebuffer::popFramebuffer();
    }
    Q_DISABLE_COPY_MOVE(ScopedFramebuffer)
};

// Binds the vertex arrays of a buffer for the lifetime of the scope.
class ScopedVertexArrays
{
public:
    explicit ScopedVertexArrays(GLVertexBuffer *buffer)
        : m_buffer(buffer)
    {
        m_buffer->bindArrays();
    }
    ~ScopedVertexArrays()
    {
        m_buffer->unbindArrays();
    }
    Q_DISABLE_COPY_MOVE(ScopedVertexArrays)

private:
    GLVertexBuffer *m_buffer;
};

// Sets the GL_BLEND enable state for the lifetime of the scope and restores
// the previous enable state and blend factors afterwards. All four factors are
// saved: glBlendFunc(s, d) is equivalent to glBlendFuncSeparate(s, d, s, d),
// which forces the alpha pair to match the RGB pair, so restoring with it
// would overwrite a separately set alpha pair; glBlendFuncSeparate puts back
// exactly what was found.
class ScopedBlend
{
public:
    explicit ScopedBlend(bool enabled)
        : m_wasEnabled(glIsEnabled(GL_BLEND) == GL_TRUE)
    {
        glGetIntegerv(GL_BLEND_SRC_RGB, &m_srcRgb);
        glGetIntegerv(GL_BLEND_DST_RGB, &m_dstRgb);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &m_srcAlpha);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &m_dstAlpha);
        apply(enabled);
    }
    ~ScopedBlend()
    {
        apply(m_wasEnabled);
        glBlendFuncSeparate(m_srcRgb, m_dstRgb, m_srcAlpha, m_dstAlpha);
    }
    Q_DISABLE_COPY_MOVE(ScopedBlend)

private:
    static void apply(bool enabled)
    {
        if (enabled) {
            glEnable(GL_BLEND);
        } else {
            glDisable(GL_BLEND);
        }
    }

    bool m_wasEnabled;
    GLint m_srcRgb;
    GLint m_dstRgb;
    GLint m_srcAlpha;
    GLint m_dstAlpha;
};
} // namespace

bool RubberyBlur::matches(const QSize &capacity, qreal scale, GLenum format) const
{
    return m_textures[0] && m_capacity == capacity && m_scale == scale && m_format == format;
}

bool RubberyBlur::allocate(const QSize &capacity, qreal scale, GLenum format)
{
    if (capacity.isEmpty()) {
        return false;
    }
    std::array<std::unique_ptr<GLTexture>, levelCount> textures;
    std::array<std::unique_ptr<GLFramebuffer>, levelCount> framebuffers;
    for (int level = 0; level < levelCount; ++level) {
        auto texture = std::make_unique<GLTexture>(format, rubberyBlurTextureSize(capacity, 1 << level));
        texture->setFilter(GL_LINEAR);
        texture->setWrapMode(GL_CLAMP_TO_EDGE);
        auto framebuffer = std::make_unique<GLFramebuffer>(texture.get());
        if (!framebuffer->valid()) {
            qCWarning(KWIN_RUBBERY) << "Failed to create the rubbery framebuffer";
            return false;
        }
        textures[level] = std::move(texture);
        framebuffers[level] = std::move(framebuffer);
    }
    // Drop the old framebuffers before the old textures they reference.
    m_framebuffers = std::move(framebuffers);
    m_textures = std::move(textures);
    m_capacity = capacity;
    m_scale = scale;
    m_format = format;
    qCDebug(KWIN_RUBBERY) << "Allocated rubbery blur pyramid" << capacity << "at scale" << scale;
    return true;
}

static qreal rubberyRadius(EffectWindow *w)
{
    qreal radius = 0.0;
    const QVariant valueRadius = w->data(WindowRadiusRole);
    if (valueRadius.isValid()) {
        radius = valueRadius.toPointF().x();
    } else if (w->isScissorForce()) {
        radius = effectsEx->getOsRadius() * effectsEx->getOsScale();
    }
    return std::max<qreal>(0.0, radius);
}

static GLVertex2D *mapVbo(GLVertexBuffer *vbo, int vertexCount)
{
    vbo->reset();
    vbo->setAttribLayout(GLVertexBuffer::GLVertex2DLayout, 2, sizeof(GLVertex2D));
    return static_cast<GLVertex2D *>(vbo->map(vertexCount * sizeof(GLVertex2D)));
}

static GLVertex2D *writeUnitQuad(GLVertex2D *map)
{
    *(map++) = GLVertex2D{.position = QVector2D(0.0f, 0.0f), .texcoord = QVector2D(0.0f, 1.0f)};
    *(map++) = GLVertex2D{.position = QVector2D(1.0f, 1.0f), .texcoord = QVector2D(1.0f, 0.0f)};
    *(map++) = GLVertex2D{.position = QVector2D(0.0f, 1.0f), .texcoord = QVector2D(0.0f, 0.0f)};
    *(map++) = GLVertex2D{.position = QVector2D(0.0f, 0.0f), .texcoord = QVector2D(0.0f, 1.0f)};
    *(map++) = GLVertex2D{.position = QVector2D(1.0f, 0.0f), .texcoord = QVector2D(1.0f, 1.0f)};
    *(map++) = GLVertex2D{.position = QVector2D(1.0f, 1.0f), .texcoord = QVector2D(1.0f, 0.0f)};
    return map;
}

struct SkirtUv
{
    float offsetU = 0.0f;
    float offsetV = 1.0f;
    float scaleU = 1.0f;
    float scaleV = 1.0f;
};

// Vertex coordinates are local to the skirt's outer rect; the texture also holds
// a margin around it, so the uv mapping carries a constant offset.
static GLVertex2D *writeSkirtQuad(GLVertex2D *map, const QRectF &rect, const SkirtUv &uv)
{
    const float x0 = rect.left();
    const float y0 = rect.top();
    const float x1 = rect.right();
    const float y1 = rect.bottom();
    auto u = [&uv](float x) {
        return uv.offsetU + x * uv.scaleU;
    };
    auto v = [&uv](float y) {
        return uv.offsetV - y * uv.scaleV;
    };
    *(map++) = GLVertex2D{.position = QVector2D(x0, y0), .texcoord = QVector2D(u(x0), v(y0))};
    *(map++) = GLVertex2D{.position = QVector2D(x1, y1), .texcoord = QVector2D(u(x1), v(y1))};
    *(map++) = GLVertex2D{.position = QVector2D(x0, y1), .texcoord = QVector2D(u(x0), v(y1))};
    *(map++) = GLVertex2D{.position = QVector2D(x0, y0), .texcoord = QVector2D(u(x0), v(y0))};
    *(map++) = GLVertex2D{.position = QVector2D(x1, y0), .texcoord = QVector2D(u(x1), v(y0))};
    *(map++) = GLVertex2D{.position = QVector2D(x1, y1), .texcoord = QVector2D(u(x1), v(y1))};
    return map;
}

RubberyEffect::RubberyEffect()
{
    ensureResources();

    m_compositePass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                              QStringLiteral(":/effects/rubbery/shaders/rubbery.vert"),
                                                                              QStringLiteral(":/effects/rubbery/shaders/rubbery.frag"));
    if (!m_compositePass.shader) {
        qCWarning(KWIN_RUBBERY) << "Failed to load rubbery composite pass shader";
    } else {
        m_compositePass.mvpLocation = m_compositePass.shader->uniformLocation("modelViewProjectionMatrix");
        m_compositePass.boxLocation = m_compositePass.shader->uniformLocation("box");
        m_compositePass.innerBoxLocation = m_compositePass.shader->uniformLocation("innerBox");
        m_compositePass.radiusLocation = m_compositePass.shader->uniformLocation("cornerRadius");
        m_compositePass.innerRadiusLocation = m_compositePass.shader->uniformLocation("innerRadius");
        m_compositePass.opacityLocation = m_compositePass.shader->uniformLocation("opacity");
        m_compositePass.halfpixelLocation = m_compositePass.shader->uniformLocation("halfpixel");
        m_compositePass.offsetLocation = m_compositePass.shader->uniformLocation("offset");
    }

    m_downsamplePass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                               QStringLiteral(":/effects/rubbery/shaders/rubbery.vert"),
                                                                               QStringLiteral(":/effects/rubbery/shaders/rubbery_downsample.frag"));
    if (!m_downsamplePass.shader) {
        qCWarning(KWIN_RUBBERY) << "Failed to load rubbery downsample pass shader";
    } else {
        m_downsamplePass.mvpLocation = m_downsamplePass.shader->uniformLocation("modelViewProjectionMatrix");
        m_downsamplePass.halfpixelLocation = m_downsamplePass.shader->uniformLocation("halfpixel");
        m_downsamplePass.offsetLocation = m_downsamplePass.shader->uniformLocation("offset");
    }

    m_upsamplePass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                             QStringLiteral(":/effects/rubbery/shaders/rubbery.vert"),
                                                                             QStringLiteral(":/effects/rubbery/shaders/rubbery_upsample.frag"));
    if (!m_upsamplePass.shader) {
        qCWarning(KWIN_RUBBERY) << "Failed to load rubbery upsample pass shader";
    } else {
        m_upsamplePass.mvpLocation = m_upsamplePass.shader->uniformLocation("modelViewProjectionMatrix");
        m_upsamplePass.halfpixelLocation = m_upsamplePass.shader->uniformLocation("halfpixel");
        m_upsamplePass.offsetLocation = m_upsamplePass.shader->uniformLocation("offset");
    }

    connect(effects, &EffectsHandler::windowStartUserMovedResized, this, &RubberyEffect::slotStartMove);
    connect(effects, &EffectsHandler::windowFinishUserMovedResized, this, &RubberyEffect::slotFinishMove);
    connect(effects, &EffectsHandler::windowDeleted, this, &RubberyEffect::slotWindowDeleted);

    m_valid = m_compositePass.shader && m_downsamplePass.shader && m_upsamplePass.shader;
}

RubberyEffect::~RubberyEffect()
{
    for (const auto &[window, entry] : m_windows) {
        if (!window->isDeleted()) {
            window->setData(WindowForceBlurRole, QVariant());
        }
    }
    if (!m_windows.empty()) {
        effects->makeOpenGLContextCurrent();
        m_windows.clear();
    }
}

void RubberyEffect::reconfigure([[maybe_unused]] ReconfigureFlags flags)
{
    // The GL context may have been recreated since the textures and
    // framebuffers were allocated; drop them and release the blur role.
    for (const auto &[window, entry] : m_windows) {
        if (!window->isDeleted()) {
            window->setData(WindowForceBlurRole, QVariant());
        }
    }
    m_windows.clear();
    effects->addRepaintFull();
}

bool RubberyEffect::supported()
{
    return effects->isOpenGLCompositing() && GLFramebuffer::supported() && GLFramebuffer::blitSupported();
}

bool RubberyEffect::isActive() const
{
    return m_valid && !m_windows.empty() && !effects->isScreenLocked();
}

bool RubberyEffect::blocksDirectScanout() const
{
    return false;
}

int RubberyEffect::requestedEffectChainPosition() const
{
    // Before blur (20), so the skirt is drawn before the window's blur-behind
    // pass. The drawWindow mask carries the transformed bit set by later effects
    // such as glide (50) or wobblywindows (70), which is how their transforms
    // are skipped.
    return 5;
}

void RubberyEffect::slotStartMove(EffectWindow *w)
{
    if (!w->isUserMove()) {
        return;
    }
    RubberyWindow &entry = m_windows[w];
    entry.timeLine.setEasingCurve(QEasingCurve::OutCubic);
    entry.timeLine.setTargetRedirectMode(TimeLine::RedirectMode::Relaxed);
    entry.timeLine.setDirection(TimeLine::Forward);
    // Blur skips scaled or translated windows unless this role asks for it.
    w->setData(WindowForceBlurRole, QVariant(true));
    effects->addRepaintFull();
}

void RubberyEffect::slotFinishMove(EffectWindow *w)
{
    auto it = m_windows.find(w);
    if (it == m_windows.end()) {
        return;
    }
    it->second.timeLine.setEasingCurve(QEasingCurve::InOutCubic);
    it->second.timeLine.setDirection(TimeLine::Backward);
    effects->addRepaintFull();
}

void RubberyEffect::slotWindowDeleted(EffectWindow *w)
{
    if (auto it = m_windows.find(w); it != m_windows.end()) {
        effects->makeOpenGLContextCurrent();
        m_windows.erase(it);
    }
}

void RubberyEffect::prePaintScreen(ScreenPrePaintData &data, std::chrono::milliseconds presentTime)
{
    m_currentOutput = data.screen;
    for (auto &[window, entry] : m_windows) {
        entry.timeLine.advance(presentTime);
    }
    effects->prePaintScreen(data, presentTime);
}

void RubberyEffect::prePaintWindow(EffectWindow *w, WindowPrePaintData &data, std::chrono::milliseconds presentTime)
{
    effects->prePaintWindow(w, data, presentTime);

    auto it = m_windows.find(w);
    if (it == m_windows.end()) {
        return;
    }
    RubberyWindow &entry = it->second;

    if (entry.timeLine.direction() == TimeLine::Backward && entry.timeLine.done()) {
        data.paint |= entry.lastOuter;
        w->setData(WindowForceBlurRole, QVariant());
        effects->makeOpenGLContextCurrent();
        m_windows.erase(it);
        return;
    }

    const qreal progress = entry.timeLine.value();
    const qreal radius = rubberyRadius(w);
    entry.geometry = rubberyGeometry(w->frameGeometry(), progress, radius);
    entry.fullOuter = rubberyGeometry(w->frameGeometry(), 1.0, radius).outer.toAlignedRect();
    const QRect screen = m_currentOutput ? m_currentOutput->geometry() : QRect();
    entry.captureRect = rubberySkirtCaptureRect(entry.fullOuter, screen);

    if (!entry.geometryItem) {
        auto *windowItem = static_cast<EffectWindowImpl *>(w)->windowItem();
        if (windowItem) {
            entry.geometryItem = std::make_unique<Item>(windowItem->scene(), windowItem);
            // Invisible geometry-only item: widens the window item's bounding
            // rect to the skirt so the scene does not clip it. It replaces
            // marking the window transformed, which would hide other effects'
            // transforms from the mask drawWindow receives.
            entry.geometryItem->setVisible(false);
        }
    }
    if (entry.geometryItem) {
        const QRectF localOuter = QRectF(entry.fullOuter).translated(-w->pos());
        entry.geometryItem->setPosition(localOuter.topLeft());
        entry.geometryItem->setSize(localOuter.size());
    }
    // Treat the moving window as translucent so the backdrop behind it is
    // repainted before capture; otherwise the blur pulls stale window pixels.
    data.setTranslucent();
    // The blur samples a margin of backdrop around the skirt, so the whole
    // capture rect has to be repainted or the capture reads stale pixels.
    // A texture format change reallocates the pyramid and the capture is
    // refreshed from this frame's backdrop; the render target format only
    // changes when the whole output is repainted anyway.
    const QRect paint = entry.captureRect;
    if (!paint.isEmpty()) {
        data.paint |= paint;
    }
    if (!entry.lastOuter.isNull() && entry.lastOuter != paint) {
        data.paint |= entry.lastOuter;
    }
    entry.lastOuter = paint;
}

void RubberyEffect::postPaintScreen()
{
    effects->postPaintScreen();
    QRegion repaint;
    for (const auto &[window, entry] : m_windows) {
        if (!entry.timeLine.done()) {
            repaint |= entry.lastOuter;
        }
    }
    if (!repaint.isEmpty()) {
        effects->addRepaint(repaint);
    }
}
void RubberyEffect::drawWindow(EffectWindow *w, int mask, const QRegion &region, WindowPaintData &data)
{
    auto it = m_windows.find(w);
    if (it == m_windows.end() || !m_currentOutput || effects->activeFullScreenEffect()) {
        effects->drawWindow(w, mask, region, data);
        return;
    }

    // Another effect transforms this window (glide, wobblywindows, ...); its
    // transform is not part of our geometry, so leave the skirt out.
    const bool scaled = !qFuzzyCompare(data.xScale(), 1.0) || !qFuzzyCompare(data.yScale(), 1.0);
    const bool translated = data.xTranslation() || data.yTranslation();
    if (scaled || translated || (mask & PAINT_WINDOW_TRANSFORMED)) {
        effects->drawWindow(w, mask, region, data);
        return;
    }
    const RubberyGeometry &geo = it->second.geometry;
    if (geo.progress <= 0.0) {
        effects->drawWindow(w, mask, region, data);
        return;
    }

    const QMatrix4x4 projection = data.projectionMatrix();
    const qreal opacity = w->opacity() * data.opacity();
    // Only the band between the outer shape and the window material has a
    // non-zero composite weight; the material core is skipped.
    QRegion shape(geo.outer.toAlignedRect());
    const QRect coreRect = rubberySkirtCoreRect(geo, effects->renderTargetScale());
    if (coreRect.isValid()) {
        shape -= coreRect;
    }
    shape &= region;

    // Capture the backdrop before the window (and its decoration shadow) is
    // painted, then paint the skirt on top of the window so the shadow does
    // not darken the band. Nothing has to be captured when no skirt pixel is
    // repainted.
    const bool hasSkirt = !shape.isEmpty() && captureSkirt(it->second);

    data.translate(geo.offset.x(), geo.offset.y());
    data *= geo.scaleFactor;
    effects->drawWindow(w, mask, region, data);

    // hasSkirt guarantees a non-empty shape and a captured, allocated pyramid.
    if (hasSkirt) {
        drawSkirt(geo, it->second, shape, projection, opacity);
    }
}

bool RubberyEffect::captureSkirt(RubberyWindow &entry)
{
    const QRect captureRect = entry.captureRect;
    if (captureRect.isEmpty()) {
        return false;
    }
    const qreal scale = effects->renderTargetScale();
    const QRect sourceRect = effects->mapToRenderTarget(QRectF(captureRect)).toRect();
    const QSize captureSize = sourceRect.size();
    const QSize capacity = rubberySkirtCapacity(entry.fullOuter, scale);
    if (capacity.isEmpty() || captureSize.isEmpty()
        || captureSize.width() > capacity.width() || captureSize.height() > capacity.height()) {
        return false;
    }

    GLenum textureFormat = GL_RGBA8;
    if (GLFramebuffer::currentFramebuffer() && GLFramebuffer::currentFramebuffer()->colorAttachment()) {
        textureFormat = GLFramebuffer::currentFramebuffer()->colorAttachment()->internalFormat();
    }
    RubberyBlur &blur = entry.blur;
    const bool ready = blur.matches(capacity, scale, textureFormat)
        || blur.allocate(capacity, scale, textureFormat);
    if (!ready) {
        return false;
    }

    // 1. Capture the backdrop into the texture's top-left corner. Blur taps
    // past the captured rect must read defined texels, so the rest of the
    // capacity repeats the capture's edge pixels: a 1 px source row/column is
    // stretched across the slack by blitFromFramebuffer's GL_LINEAR filter,
    // and the corner is filled last. The left and top edges need no fill: the
    // content starts at texture (0, 0) and GL_CLAMP_TO_EDGE repeats it. When
    // the screen clips the capture rect, the stretched pixels stand in for
    // backdrop outside the screen: defined rather than stale, but different
    // from the real background.
    GLFramebuffer *captureFramebuffer = blur.framebuffer(0);
    captureFramebuffer->blitFromFramebuffer(sourceRect, QRect(QPoint(0, 0), captureSize));
    const int slackX = std::max(0, capacity.width() - captureSize.width());
    const int slackY = std::max(0, capacity.height() - captureSize.height());
    if (slackX > 0) {
        captureFramebuffer->blitFromFramebuffer(QRect(sourceRect.right(), sourceRect.y(), 1, sourceRect.height()),
                                                QRect(captureSize.width(), 0, slackX, captureSize.height()));
    }
    if (slackY > 0) {
        captureFramebuffer->blitFromFramebuffer(QRect(sourceRect.x(), sourceRect.bottom(), captureSize.width(), 1),
                                                QRect(0, captureSize.height(), captureSize.width(), slackY));
    }
    if (slackX > 0 && slackY > 0) {
        captureFramebuffer->blitFromFramebuffer(QRect(sourceRect.right(), sourceRect.bottom(), 1, 1),
                                                QRect(captureSize.width(), captureSize.height(), slackX, slackY));
    }

    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    if (auto map = mapVbo(vbo, 6)) {
        map = writeUnitQuad(map);
        vbo->unmap();
    } else {
        qCWarning(KWIN_RUBBERY) << "Failed to map the rubbery vertex buffer";
        return false;
    }

    const float offset = float(rubberyBlurOffset(scale));
    QMatrix4x4 projection;
    projection.ortho(QRectF(0.0, 0.0, 1.0, 1.0));

    const ScopedVertexArrays vertexArrays(vbo);
    const ScopedBlend blend(false);

    // 2. Dual Kawase downsample, halving the texture once per level.
    {
        ShaderBinder binder(m_downsamplePass.shader.get());
        binder.shader()->setUniform(m_downsamplePass.mvpLocation, projection);
        binder.shader()->setUniform(m_downsamplePass.offsetLocation, offset);
        for (int level = 1; level <= rubberyBlurLevels; ++level) {
            const QSize readSize = blur.texture(level - 1)->size();
            binder.shader()->setUniform(m_downsamplePass.halfpixelLocation,
                                        QVector2D(0.5f / readSize.width(), 0.5f / readSize.height()));
            blur.texture(level - 1)->bind();
            const ScopedFramebuffer framebuffer(blur.framebuffer(level));
            vbo->draw(GL_TRIANGLES, 0, 6);
        }
    }

    // 3. Dual Kawase upsample back down to the half resolution level. A level is
    // overwritten by the step above it, which is fine because the next step
    // reads it first and the capture is refreshed every frame.
    {
        ShaderBinder binder(m_upsamplePass.shader.get());
        binder.shader()->setUniform(m_upsamplePass.mvpLocation, projection);
        binder.shader()->setUniform(m_upsamplePass.offsetLocation, offset);
        for (int level = rubberyBlurLevels; level >= 2; --level) {
            const QSize readSize = blur.texture(level)->size();
            binder.shader()->setUniform(m_upsamplePass.halfpixelLocation,
                                        QVector2D(0.5f / readSize.width(), 0.5f / readSize.height()));
            blur.texture(level)->bind();
            const ScopedFramebuffer framebuffer(blur.framebuffer(level - 1));
            vbo->draw(GL_TRIANGLES, 0, 6);
        }
    }
    return true;
}

void RubberyEffect::drawSkirt(const RubberyGeometry &geo, const RubberyWindow &entry, const QRegion &shape, const QMatrix4x4 &projection, qreal opacity)
{
    const RubberyBlur &blur = entry.blur;

    const qreal scale = effects->renderTargetScale();
    const QSize capacity = blur.capacity();
    const QRect outerRect = geo.outer.toAlignedRect();
    const QRect deviceOuterRect = scaledRect(QRectF(outerRect), scale).toRect();
    const QRect deviceCaptureRect = scaledRect(QRectF(entry.captureRect), scale).toRect();

    // 4. Composite the blurred band between the outer shape and the window material.
    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    const int vertexCount = shape.rectCount() * 6;
    SkirtUv uv;
    uv.scaleU = 1.0f / capacity.width();
    uv.scaleV = 1.0f / capacity.height();
    uv.offsetU = float(deviceOuterRect.x() - deviceCaptureRect.x()) * uv.scaleU;
    uv.offsetV = 1.0f - float(deviceOuterRect.y() - deviceCaptureRect.y()) * uv.scaleV;

    if (auto map = mapVbo(vbo, vertexCount)) {
        for (const QRect &rect : shape) {
            const QRectF localRect = scaledRect(QRectF(rect), scale).translated(-QPointF(deviceOuterRect.topLeft()));
            const float x0 = std::round(localRect.left());
            const float y0 = std::round(localRect.top());
            const float x1 = std::round(localRect.right());
            const float y1 = std::round(localRect.bottom());
            map = writeSkirtQuad(map, QRectF(QPointF(x0, y0), QPointF(x1, y1)), uv);
        }
        vbo->unmap();
    } else {
        qCWarning(KWIN_RUBBERY) << "Failed to map the rubbery vertex buffer";
        return;
    }

    const ScopedVertexArrays vertexArrays(vbo);
    ShaderBinder binder(m_compositePass.shader.get());

    QMatrix4x4 projectionMatrix = projection;
    projectionMatrix.translate(deviceOuterRect.x(), deviceOuterRect.y());

    const QRectF outerLocal(0.0, 0.0, deviceOuterRect.width(), deviceOuterRect.height());
    const QRectF innerLocal = scaledRect(geo.scaledFrame, scale).translated(-QPointF(deviceOuterRect.topLeft()));
    const float outerRadius = std::min(float(geo.cornerRadius * scale),
                                       float(std::min(outerLocal.width(), outerLocal.height()) * 0.5));
    const float innerRadius = std::min(float(geo.materialRadius * scale),
                                       float(std::min(innerLocal.width(), innerLocal.height()) * 0.5));

    const QSize readSize = blur.texture(1)->size();
    binder.shader()->setUniform(m_compositePass.halfpixelLocation,
                                QVector2D(0.5f / readSize.width(), 0.5f / readSize.height()));
    binder.shader()->setUniform(m_compositePass.offsetLocation, float(rubberyBlurOffset(scale)));
    binder.shader()->setUniform(m_compositePass.mvpLocation, projectionMatrix);
    binder.shader()->setUniform(m_compositePass.boxLocation,
                                QVector4D(outerLocal.center().x(), outerLocal.center().y(),
                                          outerLocal.width() * 0.5f, outerLocal.height() * 0.5f));
    binder.shader()->setUniform(m_compositePass.radiusLocation, outerRadius);
    binder.shader()->setUniform(m_compositePass.innerBoxLocation,
                                QVector4D(innerLocal.center().x(), innerLocal.center().y(),
                                          innerLocal.width() * 0.5f, innerLocal.height() * 0.5f));
    binder.shader()->setUniform(m_compositePass.innerRadiusLocation, innerRadius);
    binder.shader()->setUniform(m_compositePass.opacityLocation, float(opacity));

    blur.texture(1)->bind();

    const ScopedBlend blend(true);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    vbo->draw(GL_TRIANGLES, 0, vertexCount);
}

} // namespace KWin
