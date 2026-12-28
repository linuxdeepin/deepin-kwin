/*
    SPDX-FileCopyrightText: 2022 Vlad Zahorodnii <vlad.zahorodnii@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "scene/cursordelegate_opengl.h"
#include "composite.h"
#include "core/output.h"
#include "core/pixelgrid.h"
#include "core/renderlayer.h"
#include "core/rendertarget.h"
#include "core/renderviewport.h"
#include "cursor.h"
#include "kwingltexture.h"
#include "kwinglutils.h"
#include "kwineffects.h"
#include "scene/cursorscene.h"

#include <cmath>

namespace KWin
{

CursorDelegateOpenGL::CursorDelegateOpenGL(Output *output)
    : m_output(output)
{
}

CursorDelegateOpenGL::~CursorDelegateOpenGL()
{
}

void CursorDelegateOpenGL::paint(const RenderTarget &renderTarget, const QRegion &region)
{
    const QRegion dirty = region.intersected(QRegion(layer()->mapToGlobal(layer()->rect())));
    if (dirty.isEmpty()) {
        return;
    }

    // Show the rendered cursor scene on the screen.
    const QRect cursorRect = snapToPixelGrid(scaledRect(layer()->mapToGlobal(layer()->rect()), m_output->scale()));

    // Render the cursor scene in an offscreen render target.
    const QSize bufferSize = cursorRect.size();
    const GLenum bufferFormat = renderTarget.colorDescription() == ColorDescription::sRGB ? GL_RGBA8 : GL_RGBA16F;
    if (!m_texture || m_texture->size() != bufferSize || m_texture->internalFormat() != bufferFormat) {
        m_texture = GLTexture::allocate(bufferFormat, bufferSize);
        if (!m_texture) {
            return;
        }
        m_framebuffer = std::make_unique<GLFramebuffer>(m_texture.get());
        if (Compositor::self()->isEdgeSoftCursor()) {
            m_texture->setYInverted(true);
        }
    }

    RenderTarget offscreenRenderTarget(m_framebuffer.get(), renderTarget.colorDescription());

    RenderLayer renderLayer(layer()->loop());
    renderLayer.setDelegate(std::make_unique<SceneDelegate>(Compositor::self()->cursorScene(), m_output));
    renderLayer.delegate()->prePaint();
    renderLayer.delegate()->paint(offscreenRenderTarget, infiniteRegion());
    renderLayer.delegate()->postPaint();

    QMatrix4x4 mvp;
    mvp.scale(1, -1); // flip the y axis back
    mvp *= renderTarget.transform().toMatrix();
    mvp.scale(1, -1); // undo ortho() flipping the y axis
    mvp.ortho(QRectF(QPointF(0, 0), OutputTransform(m_output->transform()).map(QSizeF(renderTarget.size()))));
    mvp.translate(cursorRect.x(), cursorRect.y());

    GLFramebuffer *fbo = renderTarget.framebuffer();
    GLFramebuffer::pushFramebuffer(fbo);

    const bool clipping = region != infiniteRegion();
    // The cursor layer lives in output-local coordinates, so the clip region has to be mapped
    // with an output-local viewport; fractionalGeometry() carries the output's global position
    // and would shift the scissor outside of the cursor buffer on secondary outputs.
    const QRegion clipRegion = clipping ? RenderViewport(QRectF(QPoint(0, 0), m_output->fractionalGeometry().size()), m_output->scale(), renderTarget).mapToRenderTarget(dirty) : infiniteRegion();

    if (clipping) {
        glEnable(GL_SCISSOR_TEST);
    }

    // Don't need to call GLVertexBuffer::beginFrame() and GLVertexBuffer::endOfFrame() because
    // the GLVertexBuffer::streamingBuffer() is not being used when painting cursor.
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    ShaderBinder binder(ShaderTrait::MapTexture);
    binder.shader()->setUniform(GLShader::MatrixUniform::ModelViewProjectionMatrix, mvp);
    if (!Compositor::self()->isEdgeSoftCursor()) {
        m_texture->bind();
    } else {
        glBindTexture(GL_TEXTURE_1D, m_texture->texture());
    }
    m_texture->render(clipRegion, QRect(QPoint(0, 0), cursorRect.size()), 1.0, clipping);
    if (!Compositor::self()->isEdgeSoftCursor()) {
        m_texture->unbind();
    } else {
        glBindTexture(GL_TEXTURE_1D, 0);
    }
    glDisable(GL_BLEND);

    if (clipping) {
        glDisable(GL_SCISSOR_TEST);
    }

    GLFramebuffer::popFramebuffer();
}

} // namespace KWin

#include "moc_cursordelegate_opengl.cpp"
