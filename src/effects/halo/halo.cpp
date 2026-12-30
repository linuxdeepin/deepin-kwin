// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "halo.h"

#include "effects.h"
#include "scene/item.h"
#include "scene/windowitem.h"
#include "kwineffectsex.h"
#include "window.h"

#include <QMatrix4x4>

#include <algorithm>
#include <cmath>

Q_LOGGING_CATEGORY(KWIN_HALO, "kwin_effect_halo", QtWarningMsg)

static void ensureResources()
{
    // Must initialize resources manually because the effect is a static lib.
    Q_INIT_RESOURCE(halo);
}

namespace KWin
{

static QRect haloScaleRect(const QRectF &rect, qreal scaleX, qreal scaleY)
{
    return QRectF(rect.x() * scaleX, rect.y() * scaleY,
                  rect.width() * scaleX, rect.height() * scaleY)
        .toAlignedRect();
}

static GLVertex2D *writeHaloQuad(GLVertex2D *map, const QRectF &rect, const QSizeF &textureSize)
{
    const float x0 = rect.left();
    const float y0 = rect.top();
    const float x1 = rect.right();
    const float y1 = rect.bottom();
    const float width = textureSize.width();
    const float height = textureSize.height();
    const float u0 = x0 / width;
    const float v0 = 1.0f - y0 / height;
    const float u1 = x1 / width;
    const float v1 = 1.0f - y1 / height;
    *(map++) = GLVertex2D{.position = QVector2D(x0, y0), .texcoord = QVector2D(u0, v0)};
    *(map++) = GLVertex2D{.position = QVector2D(x1, y1), .texcoord = QVector2D(u1, v1)};
    *(map++) = GLVertex2D{.position = QVector2D(x0, y1), .texcoord = QVector2D(u0, v1)};
    *(map++) = GLVertex2D{.position = QVector2D(x0, y0), .texcoord = QVector2D(u0, v0)};
    *(map++) = GLVertex2D{.position = QVector2D(x1, y0), .texcoord = QVector2D(u1, v0)};
    *(map++) = GLVertex2D{.position = QVector2D(x1, y1), .texcoord = QVector2D(u1, v1)};
    return map;
}

static GLVertex2D *mapHaloVbo(GLVertexBuffer *vbo, int vertexCount)
{
    vbo->reset();
    vbo->setAttribLayout(GLVertexBuffer::GLVertex2DLayout, 2, sizeof(GLVertex2D));
    return static_cast<GLVertex2D *>(vbo->map(vertexCount * sizeof(GLVertex2D)));
}

static qreal haloRadius(EffectWindow *w)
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

static bool isHaloWindow(const EffectWindow *w)
{
    return w->isPopupMenu() || w->isDropdownMenu() || w->isComboBox() || w->isMenu();
}

HaloEffect::HaloEffect()
{
    ensureResources();

    m_compositePass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                              QStringLiteral(":/effects/halo/shaders/halo.vert"),
                                                                              QStringLiteral(":/effects/halo/shaders/halo.frag"));
    if (!m_compositePass.shader) {
        qCWarning(KWIN_HALO) << "Failed to load halo composite pass shader";
    } else {
        m_compositePass.mvpLocation = m_compositePass.shader->uniformLocation("modelViewProjectionMatrix");
        m_compositePass.boxLocation = m_compositePass.shader->uniformLocation("box");
        m_compositePass.radiusLocation = m_compositePass.shader->uniformLocation("cornerRadius");
        m_compositePass.maxDistanceLocation = m_compositePass.shader->uniformLocation("maxDistance");
        m_compositePass.opacityLocation = m_compositePass.shader->uniformLocation("opacity");
    }

    m_gaussPass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                          QStringLiteral(":/effects/halo/shaders/halo.vert"),
                                                                          QStringLiteral(":/effects/halo/shaders/halo_gauss.frag"));
    if (!m_gaussPass.shader) {
        qCWarning(KWIN_HALO) << "Failed to load halo gaussian pass shader";
    } else {
        m_gaussPass.mvpLocation = m_gaussPass.shader->uniformLocation("modelViewProjectionMatrix");
        m_gaussPass.kernelStepLocation = m_gaussPass.shader->uniformLocation("kernelStep");
    }

    connect(effects, &EffectsHandler::windowDeleted, this, &HaloEffect::slotWindowDeleted);
    connect(effects, &EffectsHandler::screenRemoved, this, &HaloEffect::slotScreenRemoved);

    m_valid = m_compositePass.shader && m_gaussPass.shader;
}

HaloEffect::~HaloEffect()
{
    effects->makeOpenGLContextCurrent();
    m_halos.clear();
}

bool HaloEffect::supported()
{
    return effects->isOpenGLCompositing() && GLFramebuffer::supported() && GLFramebuffer::blitSupported();
}

bool HaloEffect::isActive() const
{
    return m_valid && !effects->isScreenLocked();
}

bool HaloEffect::blocksDirectScanout() const
{
    return false;
}

int HaloEffect::requestedEffectChainPosition() const
{
    // Runs just before blur (20) so the halo ring stays out of blur's damage tracking.
    return 19;
}

void HaloEffect::prePaintScreen(ScreenPrePaintData &data, std::chrono::milliseconds presentTime)
{
    m_currentOutput = data.screen;
    m_frameDamage = QRegion();
    effects->prePaintScreen(data, presentTime);
}

void HaloEffect::prePaintWindow(EffectWindow *w, WindowPrePaintData &data, std::chrono::milliseconds presentTime)
{
    effects->prePaintWindow(w, data, presentTime);

    const QRegion belowDamage = data.paint;
    prePaintHalo(w, data);
    m_frameDamage |= belowDamage;
}

void HaloEffect::drawWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const QRegion &region, WindowPaintData &data)
{
    drawHalo(viewport, w, mask, region, data);
    effects->drawWindow(renderTarget, viewport, w, mask, region, data);
}

void HaloEffect::slotWindowDeleted(EffectWindow *w)
{
    if (auto it = m_halos.find(w); it != m_halos.end()) {
        effects->makeOpenGLContextCurrent();
        m_halos.erase(it);
    }
}

void HaloEffect::slotScreenRemoved(EffectScreen *screen)
{
    for (auto &[window, halo] : m_halos) {
        if (halo.output == screen) {
            halo.cacheValid = false;
        }
    }
}

void HaloEffect::prePaintHalo(EffectWindow *w, WindowPrePaintData &data)
{
    auto it = m_halos.find(w);
    if (!isHaloWindow(w)) {
        if (it != m_halos.end()) {
            // Window rules can turn a halo window into another kind: clear the
            // old halo pixels and release its item and GL objects.
            data.paint |= it->second.geometry.ring;
            effects->makeOpenGLContextCurrent();
            m_halos.erase(it);
        }
        return;
    }

    // While transformed (unless forced) or blocked nothing is drawn, so only
    // drop the capture and repaint the halo once the window renders normally.
    const bool forced = w->data(WindowForceBlurRole).toBool();
    const bool transformed = (data.mask & PAINT_WINDOW_TRANSFORMED) && !forced;
    const bool blocked = effects->activeFullScreenEffect() && !forced;
    if (transformed || blocked) {
        if (it != m_halos.end()) {
            it->second.cacheValid = false;
        }
        return;
    }

    HaloWindow &halo = m_halos[w];
    if (!halo.geometryItem) {
        auto *windowItem = static_cast<EffectWindowImpl *>(w)->windowItem();
        if (!windowItem) {
            return;
        }
        halo.geometryItem = std::make_unique<Item>(windowItem);
        // Invisible geometry-only item: widens the window item's bounding rect
        // so damage clipping does not drop the halo paint outside the frame.
        halo.geometryItem->setVisible(false);
    }
    const QRectF visibleFrame = haloVisibleFrame(w->frameGeometry(), w->isManaged(), w->clientFrameExtents());
    const QRectF localFrame = visibleFrame.translated(-w->pos());
    const QRectF localHalo = localFrame.adjusted(-haloExtent, -haloExtent, haloExtent, haloExtent);
    halo.geometryItem->setPosition(localHalo.topLeft());
    halo.geometryItem->setSize(localHalo.size());

    const QRect screenRect = effects->virtualScreenGeometry();
    const QRect frameRect = visibleFrame.toAlignedRect();
    const HaloGeometry geo = haloGeometry(frameRect, screenRect, haloRadius(w));
    if (halo.geometry.haloRect != geo.haloRect || halo.geometry.ring != geo.ring) {
        data.paint |= halo.geometry.ring;
        halo.geometry = geo;
        halo.cacheValid = false;
    }

    if (!halo.cacheValid) {
        // Repaint the ring until a valid capture exists.
        data.paint |= halo.geometry.ring;
    } else if (!((m_frameDamage & halo.geometry.ring) | (data.paint & geo.outerRing)).isEmpty()) {
        // Backdrop damage anywhere in the ring (corners included) or window
        // repaint touching the outer ring invalidates the cached capture.
        data.paint |= halo.geometry.ring;
        halo.cacheValid = false;
    }
}

void HaloEffect::drawHalo(const RenderViewport &viewport, EffectWindow *w, int mask, const QRegion &region, WindowPaintData &data)
{
    auto it = m_halos.find(w);
    if (it == m_halos.end() || it->second.geometry.haloRect.isNull()) {
        return;
    }
    const bool forced = w->data(WindowForceBlurRole).toBool();
    if (effects->activeFullScreenEffect() && !forced) {
        return;
    }
    const bool scaled = !qFuzzyCompare(data.xScale(), 1.0) && !qFuzzyCompare(data.yScale(), 1.0);
    const bool translated = data.xTranslation() || data.yTranslation();
    if ((scaled || translated || (mask & PAINT_WINDOW_TRANSFORMED)) && !forced) {
        return;
    }

    HaloWindow &halo = it->second;

    const bool blendWasEnabled = glIsEnabled(GL_BLEND);
    // The shader SDF masks the rounded interior (f <= 0); corner blocks stay covered.
    const QRegion effectiveShape = QRegion(halo.geometry.haloRect) & region;
    if (effectiveShape.isEmpty()) {
        return;
    }

    const qreal scale = viewport.scale();
    const QRect deviceHaloRect = scaledRect(QRectF(halo.geometry.haloRect), scale).toRect();
    const QSize textureSize = deviceHaloRect.size();
    if (textureSize.isEmpty()) {
        return;
    }

    GLenum textureFormat = GL_RGBA8;
    if (GLFramebuffer::currentFramebuffer() && GLFramebuffer::currentFramebuffer()->colorAttachment()) {
        textureFormat = GLFramebuffer::currentFramebuffer()->colorAttachment()->internalFormat();
    }

    // 1. Render targets: rebuild when missing or when size/format changed.
    if (!halo.texture || halo.textureSize != textureSize || halo.textureFormat != textureFormat) {
        halo.cacheValid = false;
        halo.framebuffer.reset();
        halo.texture.reset();
        halo.intermediateFramebuffer.reset();
        halo.intermediateTexture.reset();
        auto texture = std::make_unique<GLTexture>(textureFormat, textureSize);
        texture->setFilter(GL_LINEAR);
        texture->setWrapMode(GL_CLAMP_TO_EDGE);
        auto framebuffer = std::make_unique<GLFramebuffer>(texture.get());
        if (!framebuffer->valid()) {
            qCWarning(KWIN_HALO) << "Failed to create the halo framebuffer";
            return;
        }
        auto intermediateTexture = std::make_unique<GLTexture>(textureFormat, textureSize);
        intermediateTexture->setFilter(GL_LINEAR);
        intermediateTexture->setWrapMode(GL_CLAMP_TO_EDGE);
        auto intermediateFramebuffer = std::make_unique<GLFramebuffer>(intermediateTexture.get());
        if (!intermediateFramebuffer->valid()) {
            qCWarning(KWIN_HALO) << "Failed to create the halo intermediate framebuffer";
            return;
        }
        halo.texture = std::move(texture);
        halo.framebuffer = std::move(framebuffer);
        halo.intermediateTexture = std::move(intermediateTexture);
        halo.intermediateFramebuffer = std::move(intermediateFramebuffer);
        halo.textureSize = textureSize;
        halo.textureFormat = textureFormat;
    }

    // 2. Cache check and capture of the whole halo backdrop in one blit.
    const bool reusable = halo.cacheValid && halo.scale == scale && halo.output == m_currentOutput;
    if (!reusable) {
        const qreal textureScaleX = qreal(textureSize.width()) / halo.geometry.haloRect.width();
        const qreal textureScaleY = qreal(textureSize.height()) / halo.geometry.haloRect.height();
        const QRegion captureRegion = QRegion(halo.geometry.haloRect) & m_currentOutput->geometry();
        for (const QRect &rect : captureRegion) {
            const QRect local = rect.translated(-halo.geometry.haloRect.topLeft());
            const QRect destination = haloScaleRect(QRectF(local), textureScaleX, textureScaleY) & QRect(QPoint(0, 0), textureSize);
            if (destination.isEmpty()) {
                continue;
            }
            const QRect source = haloScaleRect(QRectF(destination), 1.0 / textureScaleX, 1.0 / textureScaleY).translated(halo.geometry.haloRect.topLeft()) & halo.geometry.haloRect;
            halo.framebuffer->blitFromFramebuffer(viewport.mapToRenderTarget(QRectF(source)).toRect(), destination);
        }

        // 3. Separable Gaussian: horizontal texture -> intermediate, vertical
        // intermediate -> final texture.
        GLVertexBuffer *gaussVbo = GLVertexBuffer::streamingBuffer();
        if (auto map = mapHaloVbo(gaussVbo, 6)) {
            map = writeHaloQuad(map, QRectF(QPointF(0.0, 0.0), QPointF(textureSize.width(), textureSize.height())), QSizeF(textureSize));
            gaussVbo->unmap();
        } else {
            qCWarning(KWIN_HALO) << "Failed to map the halo gaussian vertex buffer";
            return;
        }

        gaussVbo->bindArrays();
        ShaderManager::instance()->pushShader(m_gaussPass.shader.get());

        QMatrix4x4 gaussProjection;
        gaussProjection.ortho(QRectF(0.0, 0.0, textureSize.width(), textureSize.height()));
        m_gaussPass.shader->setUniform(m_gaussPass.mvpLocation, gaussProjection);

        glDisable(GL_BLEND);

        // sigma = 2 logical px; one tap step is scale device pixels.
        m_gaussPass.shader->setUniform(m_gaussPass.kernelStepLocation, QVector2D(scale / textureSize.width(), 0.0f));
        halo.texture->bind();
        GLFramebuffer::pushFramebuffer(halo.intermediateFramebuffer.get());
        gaussVbo->draw(GL_TRIANGLES, 0, 6);
        GLFramebuffer::popFramebuffer();

        m_gaussPass.shader->setUniform(m_gaussPass.kernelStepLocation, QVector2D(0.0f, scale / textureSize.height()));
        halo.intermediateTexture->bind();
        GLFramebuffer::pushFramebuffer(halo.framebuffer.get());
        gaussVbo->draw(GL_TRIANGLES, 0, 6);
        GLFramebuffer::popFramebuffer();

        ShaderManager::instance()->popShader();
        gaussVbo->unbindArrays();
    }

    // 4. Composite the blurred halo texture over the ring shape.
    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    const int vertexCount = effectiveShape.rectCount() * 6;
    if (auto map = mapHaloVbo(vbo, vertexCount)) {
        for (const QRect &rect : effectiveShape) {
            const QRectF localRect = scaledRect(rect, scale).translated(-deviceHaloRect.topLeft());

            const float x0 = std::round(localRect.left());
            const float y0 = std::round(localRect.top());
            const float x1 = std::round(localRect.right());
            const float y1 = std::round(localRect.bottom());

            map = writeHaloQuad(map, QRectF(QPointF(x0, y0), QPointF(x1, y1)), QSizeF(deviceHaloRect.size()));
        }
        vbo->unmap();
    } else {
        qCWarning(KWIN_HALO) << "Failed to map the halo vertex buffer";
        if (blendWasEnabled) {
            glEnable(GL_BLEND);
        }
        return;
    }

    vbo->bindArrays();
    ShaderManager::instance()->pushShader(m_compositePass.shader.get());

    QMatrix4x4 projectionMatrix = viewport.projectionMatrix();
    projectionMatrix.translate(deviceHaloRect.x(), deviceHaloRect.y());

    const QRectF visibleFrame = haloVisibleFrame(w->frameGeometry(), w->isManaged(), w->clientFrameExtents());
    const QRectF deviceFrame = scaledRect(QRectF(visibleFrame.toAlignedRect()), scale).translated(-deviceHaloRect.topLeft());
    // Same radius convention as the existing onscreen_rounded pass: the role
    // and getOsRadius()*getOsScale() values are used as-is against the scaled box.
    qreal radius = haloRadius(w);
    radius = std::min(radius, std::min(deviceFrame.width(), deviceFrame.height()) * 0.5);

    m_compositePass.shader->setUniform(m_compositePass.mvpLocation, projectionMatrix);
    m_compositePass.shader->setUniform(m_compositePass.boxLocation, QVector4D(deviceFrame.x() + deviceFrame.width() * 0.5, deviceFrame.y() + deviceFrame.height() * 0.5, deviceFrame.width() * 0.5, deviceFrame.height() * 0.5));
    m_compositePass.shader->setUniform(m_compositePass.radiusLocation, float(radius));
    m_compositePass.shader->setUniform(m_compositePass.maxDistanceLocation, float(haloExtent * scale));
    m_compositePass.shader->setUniform(m_compositePass.opacityLocation, float(w->opacity() * data.opacity()));

    halo.texture->bind();

    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    vbo->draw(GL_TRIANGLES, 0, vertexCount);
    glDisable(GL_BLEND);
    if (blendWasEnabled) {
        glEnable(GL_BLEND);
    }

    ShaderManager::instance()->popShader();
    vbo->unbindArrays();

    halo.cacheValid = true;
    halo.scale = scale;
    halo.output = m_currentOutput;
}

} // namespace KWin
