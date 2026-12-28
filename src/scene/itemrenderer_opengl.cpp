/*
    SPDX-FileCopyrightText: 2022 Vlad Zahorodnii <vlad.zahorodnii@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "scene/itemrenderer_opengl.h"
#include "core/pixelgrid.h"
#include "core/rendertarget.h"
#include "core/renderviewport.h"
#include "kwineffects.h"
#include "platformsupport/scenes/opengl/openglsurfacetexture.h"
#include "scene/decorationitem.h"
#include "scene/imageitem.h"
#include "scene/shadowitem.h"
#include "scene/surfaceitem.h"
#include "scene/windowitem.h"
#include "window.h"
#include "scene/workspacescene_opengl.h"
#include "utils/common.h"

#include <QPainter>

namespace KWin
{

ItemRendererOpenGL::ItemRendererOpenGL()
{
    const QString visualizeOptionsString = qEnvironmentVariable("KWIN_SCENE_VISUALIZE");
    if (!visualizeOptionsString.isEmpty()) {
        const QStringList visualtizeOptions = visualizeOptionsString.split(';');
        m_debug.fractionalEnabled = visualtizeOptions.contains(QLatin1StringView("fractional"));
    }
}

std::unique_ptr<ImageItem> ItemRendererOpenGL::createImageItem(Item *parent)
{
    return std::make_unique<ImageItemOpenGL>(parent);
}

void ItemRendererOpenGL::beginFrame(const RenderTarget &renderTarget, const RenderViewport &viewport)
{
    GLFramebuffer *fbo = renderTarget.framebuffer();
    GLFramebuffer::pushFramebuffer(fbo);

    GLVertexBuffer::streamingBuffer()->beginFrame();
}

void ItemRendererOpenGL::endFrame()
{
    GLVertexBuffer::streamingBuffer()->endOfFrame();
    GLFramebuffer::popFramebuffer();
}

QVector4D ItemRendererOpenGL::modulate(float opacity, float brightness) const
{
    const float a = opacity;
    const float rgb = opacity * brightness;

    return QVector4D(rgb, rgb, rgb, a);
}

void ItemRendererOpenGL::setBlendEnabled(bool enabled)
{
    if (enabled && !m_blendingEnabled) {
        glEnable(GL_BLEND);
    } else if (!enabled && m_blendingEnabled) {
        glDisable(GL_BLEND);
    }

    m_blendingEnabled = enabled;
}

std::shared_ptr<GLTexture> ItemRendererOpenGL::prohibitLockTexture(const QSize &size)
{
    const quint64 cacheKey = (quint64(size.width()) << 32) | quint32(size.height());
    if (const auto texture = m_prohibitTextures.object(cacheKey)) {
        return *texture;
    }

    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) {
        return nullptr;
    }
    image.fill(QColor(0xD4, 0xD4, 0xD4));

    const QImage lock(QStringLiteral(":/resources/themes/icon-lock.svg"));
    if (!lock.isNull()) {
        QPainter painter(&image);
        QSize iconSize = lock.size();
        iconSize *= qBound(0.1, qMin(size.width() / qreal(iconSize.width()),
                                     size.height() / qreal(iconSize.height())) * 0.5, 1.0);
        const QPoint iconPos((size.width() - iconSize.width()) / 2,
                             (size.height() - iconSize.height()) / 2);
        painter.drawImage(QRect(iconPos, iconSize), lock, lock.rect());
    }

    auto texture = std::make_shared<GLTexture>(image);
    const int cost = qMax(1, int(image.sizeInBytes() / 1024));
    m_prohibitTextures.insert(cacheKey, new std::shared_ptr<GLTexture>(texture), cost);
    return texture;
}

void ItemRendererOpenGL::renderProhibitMask(const QSize &size, const QMatrix4x4 &projection)
{
    if (const auto texture = prohibitLockTexture(size)) {
        ShaderBinder shaderBinder(ShaderTrait::MapTexture);
        shaderBinder.shader()->setUniform(GLShader::MatrixUniform::ModelViewProjectionMatrix, projection);
        texture->bind();
        texture->render(QRect(QPoint(), size), 1);
        texture->unbind();
    }
}

static RenderGeometry clipQuads(const Item *item, const ItemRendererOpenGL::RenderContext *context)
{
    const WindowQuadList quads = item->quads();

    // Item to world translation.
    const QPointF worldTranslation = context->transformStack.top().map(QPointF(0., 0.));
    const qreal scale = context->renderTargetScale;

    RenderGeometry geometry;
    geometry.reserve(quads.count() * 6);

    // split all quads in bounding rect with the actual rects in the region
    for (const WindowQuad &quad : std::as_const(quads)) {
        if (context->clip != infiniteRegion() && !context->hardwareClipping) {
            // Scale to device coordinates, rounding as needed.
            QRectF deviceBounds = snapToPixelGridF(scaledRect(quad.bounds(), scale));

            for (const QRect &clipRect : std::as_const(context->clip)) {
                QRectF deviceClipRect = snapToPixelGridF(scaledRect(clipRect, scale)).translated(-worldTranslation);

                const QRectF &intersected = deviceClipRect.intersected(deviceBounds);
                if (intersected.isValid()) {
                    if (deviceBounds == intersected) {
                        // case 1: completely contains, include and do not check other rects
                        geometry.appendWindowQuad(quad, scale);
                        break;
                    }
                    // case 2: intersection
                    geometry.appendSubQuad(quad, intersected, scale);
                }
            }
        } else {
            geometry.appendWindowQuad(quad, scale);
        }
    }

    return geometry;
}

void ItemRendererOpenGL::createRenderNode(Item *item, RenderContext *context)
{
    const QList<Item *> sortedChildItems = item->sortedChildItems();

    const auto logicalPosition = QVector2D(item->position().x(), item->position().y());
    const auto scale = context->renderTargetScale;

    QMatrix4x4 matrix;
    matrix.translate(roundVector(logicalPosition * scale).toVector3D());
    if (context->transformStack.size() == 1) {
        matrix *= context->rootTransform;
    }
    if (!item->transform().isIdentity()) {
        matrix.scale(scale, scale);
        matrix *= item->transform();
        matrix.scale(1 / scale, 1 / scale);
    }
    context->transformStack.push(context->transformStack.top() * matrix);

    context->opacityStack.push(context->opacityStack.top() * item->opacity());

    for (Item *childItem : sortedChildItems) {
        if (childItem->z() >= 0) {
            break;
        }
        if (childItem->explicitVisible()) {
            createRenderNode(childItem, context);
        }
    }

    item->preprocess();

    RenderGeometry geometry = clipQuads(item, context);

    if (auto shadowItem = qobject_cast<ShadowItem *>(item)) {
        if (!geometry.isEmpty()) {
            OpenGLShadowTextureProvider *textureProvider = static_cast<OpenGLShadowTextureProvider *>(shadowItem->textureProvider());
            context->renderNodes.append(RenderNode{
                .texture = textureProvider->shadowTexture(),
                .geometry = geometry,
                .transformMatrix = context->transformStack.top(),
                .opacity = context->opacityStack.top(),
                .hasAlpha = true,
                .coordinateType = UnnormalizedCoordinates,
                .colorDescription = item->colorDescription(),
            });
        }
    } else if (auto decorationItem = qobject_cast<DecorationItem *>(item)) {
        if (!geometry.isEmpty()) {
            auto renderer = static_cast<const SceneOpenGLDecorationRenderer *>(decorationItem->renderer());
            context->renderNodes.append(RenderNode{
                .texture = renderer->texture(),
                .geometry = geometry,
                .transformMatrix = context->transformStack.top(),
                .opacity = context->opacityStack.top(),
                .hasAlpha = true,
                .coordinateType = UnnormalizedCoordinates,
                .colorDescription = item->colorDescription(),
            });
        }
    } else if (auto surfaceItem = qobject_cast<SurfaceItem *>(item)) {
        if (!geometry.isEmpty()) {
            SurfacePixmap *pixmap = surfaceItem->pixmap();
            std::shared_ptr<GLTexture> captureTexture;
            if (context->captureSubstitute) {
                const auto *windowItem = qobject_cast<WindowItem *>(surfaceItem->parentItem());
                const auto *window = windowItem ? windowItem->window() : nullptr;
                const QRectF clientRect = window
                    ? window->clientGeometry().translated(-window->bufferGeometry().topLeft()) : surfaceItem->rect();
                captureTexture = prohibitLockTexture(clientRect.size().toSize());
                if (window && captureTexture) {
                    for (auto &vertex : geometry) {
                        vertex.texcoord = QVector2D((vertex.position.x() / scale - clientRect.x()) / clientRect.width(),
                                                   (vertex.position.y() / scale - clientRect.y()) / clientRect.height());
                    }
                }
            }
            GLTexture *texture = nullptr;
            bool hasAlpha = false;
            if (context->captureSubstitute) {
                texture = captureTexture.get();
                hasAlpha = surfaceItem->getScissorAlpha() || captureTexture != nullptr;
            } else if (pixmap && pixmap->texture()) {
                OpenGLSurfaceTexture *surfaceTexture = static_cast<OpenGLSurfaceTexture *>(pixmap->texture());
                texture = surfaceTexture->texture();
                hasAlpha = surfaceItem->getScissorAlpha() || pixmap->hasAlphaChannel();
            }
            if (texture) {
                context->renderNodes.append(RenderNode{
                    .texture = texture,
                    .geometry = geometry,
                    .transformMatrix = context->transformStack.top(),
                    .opacity = context->opacityStack.top(),
                    .hasAlpha = hasAlpha,
                    .coordinateType = NormalizedCoordinates,
                    .colorDescription = item->colorDescription(),
                    .captureTexture = std::move(captureTexture),
                    .scale = scale,
                });
            }
        }
    } else if (auto imageItem = qobject_cast<ImageItemOpenGL *>(item)) {
        if (!geometry.isEmpty()) {
            context->renderNodes.append(RenderNode{
                .texture = imageItem->texture(),
                .geometry = geometry,
                .transformMatrix = context->transformStack.top(),
                .opacity = context->opacityStack.top(),
                .hasAlpha = imageItem->image().hasAlphaChannel(),
                .coordinateType = NormalizedCoordinates,
                .colorDescription = item->colorDescription(),
            });
        }
    }

    for (Item *childItem : sortedChildItems) {
        if (childItem->z() < 0) {
            continue;
        }
        if (childItem->explicitVisible()) {
            createRenderNode(childItem, context);
        }
    }

    context->transformStack.pop();
    context->opacityStack.pop();
}

void ItemRendererOpenGL::renderBackground(const RenderTarget &renderTarget, const RenderViewport &viewport, const QRegion &region)
{
    if (region == infiniteRegion() || (region.rectCount() == 1 && (*region.begin()) == viewport.renderRect())) {
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
    } else if (!region.isEmpty()) {
        glClearColor(0, 0, 0, 0);
        glEnable(GL_SCISSOR_TEST);

        const auto targetSize = renderTarget.size();
        for (const QRect &r : region) {
            const auto deviceRect = viewport.mapToRenderTarget(r);
            glScissor(deviceRect.x(), targetSize.height() - (deviceRect.y() + deviceRect.height()), deviceRect.width(), deviceRect.height());
            glClear(GL_COLOR_BUFFER_BIT);
        }

        glDisable(GL_SCISSOR_TEST);
    }
}

void ItemRendererOpenGL::renderItem(const RenderTarget &renderTarget, const RenderViewport &viewport, Item *item, int mask, const QRegion &region, const WindowPaintData &data)
{
    if (region.isEmpty()) {
        return;
    }

    const auto *windowItem = effects->captureFrameGeneration() ? qobject_cast<WindowItem *>(item) : nullptr;
    RenderContext renderContext{
        .projectionMatrix = viewport.projectionMatrix(),
        .rootTransform = data.toMatrix(viewport.scale()), // TODO: unify transforms
        .clip = region,
        .hardwareClipping = region != infiniteRegion() && ((mask & Scene::PAINT_WINDOW_TRANSFORMED) || (mask & Scene::PAINT_SCREEN_TRANSFORMED)),
        .renderTargetScale = data.renderTargetScale().value_or(viewport.scale()),
        .captureSubstitute = windowItem && windowItem->window() && windowItem->window()->isProhibitScreenshotWindow(),
    };

    renderContext.transformStack.push(QMatrix4x4());
    renderContext.opacityStack.push(data.opacity());

    createRenderNode(item, &renderContext);

    int totalVertexCount = 0;
    for (const RenderNode &node : std::as_const(renderContext.renderNodes)) {
        totalVertexCount += node.geometry.count();
    }
    if (totalVertexCount == 0) {
        return;
    }

    ShaderTraits baseShaderTraits = ShaderTrait::MapTexture;
    if (data.brightness() != 1.0) {
        baseShaderTraits |= ShaderTrait::Modulate;
    }
    if (data.saturation() != 1.0) {
        baseShaderTraits |= ShaderTrait::AdjustSaturation;
    }

    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    vbo->reset();
    vbo->setAttribLayout(GLVertexBuffer::GLVertex2DLayout, 2, sizeof(GLVertex2D));

    GLVertex2D *map = reinterpret_cast<GLVertex2D *>(vbo->map(totalVertexCount * sizeof(GLVertex2D)));
    if (!map) {
        return;
    }

    for (int i = 0, v = 0; i < renderContext.renderNodes.count(); i++) {
        RenderNode &renderNode = renderContext.renderNodes[i];
        if (renderNode.geometry.isEmpty() || !renderNode.texture) {
            continue;
        }

        renderNode.firstVertex = v;
        renderNode.vertexCount = renderNode.geometry.count();

        renderNode.geometry.postProcessTextureCoordinates(renderNode.texture->matrix(renderNode.coordinateType));

        renderNode.geometry.copy(map + v, renderNode.geometry.count());
        v += renderNode.geometry.count();
    }

    vbo->unmap();
    vbo->bindArrays();

    if (renderContext.hardwareClipping) {
        glEnable(GL_SCISSOR_TEST);
    }

    // Make sure the blend function is set up correctly in case we will be doing blending
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    // The scissor region must be in the render target local coordinate system.
    QRegion scissorRegion = infiniteRegion();
    if (renderContext.hardwareClipping) {
        scissorRegion = viewport.mapToRenderTarget(region);
    }

    // Effects that render a window into their own render target (window screenshots, thumbnails)
    // cannot pass a viewport for it, so they override the projection matrix of the paint data.
    // Use it when set; the normal paint path seeds it with viewport.projectionMatrix().
    const QMatrix4x4 projectionMatrix = data.projectionMatrix().isIdentity()
        ? renderContext.projectionMatrix
        : data.projectionMatrix();
    ShaderTraits lastTraits;
    GLShader *shader = data.shader;
    if (shader) {
        shader->setUniform(GLShader::FloatUniform::Saturation, data.saturation());
    }
    for (int i = 0; i < renderContext.renderNodes.count(); i++) {
        const RenderNode &renderNode = renderContext.renderNodes[i];
        if (renderNode.vertexCount == 0 || !renderNode.texture) {
            continue;
        }

        setBlendEnabled(renderNode.hasAlpha || renderNode.opacity < 1.0);

        ShaderTraits traits = baseShaderTraits;
        if (renderNode.opacity != 1.0) {
            traits |= ShaderTrait::Modulate;
        }
        // Dma-buf textures are GL_TEXTURE_EXTERNAL_OES and cannot be sampled with a plain
        // sampler2D; the trait selects the external sampler in the shader.
        if (renderNode.texture->target() == GL_TEXTURE_EXTERNAL_OES) {
            traits |= ShaderTrait::MapExternalTexture;
        }
        if (data.shader) {
            shader = data.shader;
            shader->setUniform(GLShader::MatrixUniform::ModelViewProjectionMatrix, projectionMatrix * renderNode.transformMatrix);
            shader->setUniform(GLShader::Vec4Uniform::ModulationConstant, modulate(renderNode.opacity, data.brightness()));
        } else {
            if (renderNode.colorDescription != renderTarget.colorDescription()) {
                traits |= ShaderTrait::TransformColorspace;
            }
            if (!shader || traits != lastTraits) {
                GLShader *const nodeShader = ShaderManager::instance()->shader(traits);
                if (!nodeShader || !nodeShader->isValid()) {
                    // A shader that failed to compile is cached as an invalid object, not null.
                    // Skip this node instead of drawing with it; binding it would only make the
                    // driver complain about a program that was never linked.
                    continue;
                }
                if (shader) {
                    ShaderManager::instance()->popShader();
                }
                lastTraits = traits;
                ShaderManager::instance()->pushShader(nodeShader);
                shader = nodeShader;
                if (traits & ShaderTrait::AdjustSaturation) {
                    shader->setUniform(GLShader::FloatUniform::Saturation, data.saturation());
                }
            }
            shader->setUniform(GLShader::MatrixUniform::ModelViewProjectionMatrix, projectionMatrix * renderNode.transformMatrix);
            if (traits & ShaderTrait::Modulate) {
                shader->setUniform(GLShader::Vec4Uniform::ModulationConstant, modulate(renderNode.opacity, data.brightness()));
            }
            if (traits & ShaderTrait::TransformColorspace) {
                shader->setColorspaceUniforms(renderNode.colorDescription, renderTarget.colorDescription());
            }
        }

        glActiveTexture(GL_TEXTURE0);
        renderNode.texture->bind();

        vbo->draw(scissorRegion, GL_TRIANGLES, renderNode.firstVertex,
                  renderNode.vertexCount, renderContext.hardwareClipping);

        glActiveTexture(GL_TEXTURE0);
        renderNode.texture->unbind();
    }
    if (shader && !data.shader) {
        glActiveTexture(GL_TEXTURE0);
        ShaderManager::instance()->popShader();
    }

    if (m_debug.fractionalEnabled) {
        visualizeFractional(viewport, scissorRegion, renderContext);
    }

    vbo->unbindArrays();

    setBlendEnabled(false);

    if (renderContext.hardwareClipping) {
        glDisable(GL_SCISSOR_TEST);
    }
}

void ItemRendererOpenGL::visualizeFractional(const RenderViewport &viewport, const QRegion &region, const RenderContext &renderContext)
{
    if (!m_debug.fractionalShader) {
        m_debug.fractionalShader = ShaderManager::instance()->generateShaderFromFile(
            ShaderTrait::MapTexture,
            QStringLiteral(":/scene/shaders/debug_fractional.vert"),
            QStringLiteral(":/scene/shaders/debug_fractional.frag"));
    }

    if (!m_debug.fractionalShader) {
        return;
    }

    ShaderBinder debugShaderBinder(m_debug.fractionalShader.get());
    m_debug.fractionalShader->setUniform("fractionalPrecision", 0.01f);

    auto screenSize = viewport.renderRect().size() * viewport.scale();
    m_debug.fractionalShader->setUniform("screenSize", QVector2D(float(screenSize.width()), float(screenSize.height())));

    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();

    for (int i = 0; i < renderContext.renderNodes.count(); i++) {
        const RenderNode &renderNode = renderContext.renderNodes[i];
        if (renderNode.vertexCount == 0) {
            continue;
        }

        setBlendEnabled(true);

        const QVector2D size(renderNode.texture->width(), renderNode.texture->height());

        m_debug.fractionalShader->setUniform("geometrySize", size);
        m_debug.fractionalShader->setUniform(GLShader::MatrixUniform::ModelViewProjectionMatrix, renderContext.projectionMatrix * renderNode.transformMatrix);

        vbo->draw(region, GL_TRIANGLES, renderNode.firstVertex,
                  renderNode.vertexCount, renderContext.hardwareClipping);
    }
}

} // namespace KWin
