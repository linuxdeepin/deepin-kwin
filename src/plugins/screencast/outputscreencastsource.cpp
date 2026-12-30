/*
    SPDX-FileCopyrightText: 2021 Vlad Zahorodnii <vlad.zahorodnii@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "outputscreencastsource.h"
#include "screencastutils.h"

#include "composite.h"
#include "core/output.h"
#include "core/renderloop.h"
#include "kwineffects.h"
#include "kwingltexture.h"
#include "kwinglutils.h"
#include "scene/workspacescene.h"

namespace KWin
{

OutputScreenCastSource::OutputScreenCastSource(Output *output, QObject *parent)
    : ScreenCastSource(parent)
    , m_output(output)
{
    connect(m_output, &QObject::destroyed, this, &ScreenCastSource::closed);
    connect(m_output, &Output::enabledChanged, this, [this] {
        if (!m_output->isEnabled()) {
            Q_EMIT closed();
        }
    });

    if (Compositor::self()) {
        Compositor::self()->addCaptureClient(m_output);
    }
}

OutputScreenCastSource::~OutputScreenCastSource()
{
    if (m_output && Compositor::self()) {
        Compositor::self()->removeCaptureClient(m_output);
    }
}

bool OutputScreenCastSource::hasAlphaChannel() const
{
    return true;
}

QSize OutputScreenCastSource::textureSize() const
{
    return m_output->pixelSize();
}

bool OutputScreenCastSource::isFrameReady() const
{
    const auto *compositor = Compositor::self();
    return compositor && compositor->captureFrameForOutput(m_output);
}

void OutputScreenCastSource::render(spa_data *spa, spa_video_format format)
{
    Compositor *compositor = Compositor::self();
    if (!compositor) {
        return;
    }
    const std::shared_ptr<GLTexture> outputTexture = compositor->captureFrameForOutput(m_output);
    if (outputTexture) {
        grabTexture(outputTexture.get(), spa, format);
    }
}

void OutputScreenCastSource::render(GLFramebuffer *target)
{
    Compositor *compositor = Compositor::self();
    if (!compositor) {
        return;
    }
    const std::shared_ptr<GLTexture> outputTexture = compositor->captureFrameForOutput(m_output);
    if (!outputTexture) {
        return;
    }

    const QRect geometry(QPoint(), textureSize());

    ShaderBinder shaderBinder(ShaderTrait::MapTexture);
    QMatrix4x4 projectionMatrix;
    projectionMatrix.ortho(scaledRect(geometry, m_output->scale()));
    shaderBinder.shader()->setUniform(GLShader::ModelViewProjectionMatrix, projectionMatrix);

    GLFramebuffer::pushFramebuffer(target);
    outputTexture->bind();
    outputTexture->render(geometry, m_output->scale());
    outputTexture->unbind();
    GLFramebuffer::popFramebuffer();
}

std::chrono::nanoseconds OutputScreenCastSource::clock() const
{
    return m_output->renderLoop()->lastPresentationTimestamp();
}

} // namespace KWin
