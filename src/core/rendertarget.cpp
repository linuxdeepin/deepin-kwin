/*
    SPDX-FileCopyrightText: 2022 Vlad Zahorodnii <vlad.zahorodnii@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "rendertarget.h"
#include "kwinglutils.h"

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
#include <QDesktopWidget>
#endif

namespace KWin
{

RenderTarget::RenderTarget()
{
}

RenderTarget::RenderTarget(GLFramebuffer *fbo, const ColorDescription &colorDescription)
    : m_nativeHandle(fbo)
    , m_transform(fbo && fbo->colorAttachment() ? fbo->colorAttachment()->contentTransform() : OutputTransform())
    , m_colorDescription(colorDescription)
{
}

RenderTarget::RenderTarget(QImage *image, const ColorDescription &colorDescription)
    : m_nativeHandle(image)
    , m_colorDescription(colorDescription)
{
}

RenderTarget::RenderTarget(xcb_render_picture_t *renderPicture, const QSize &size, const ColorDescription &colorDescription)
    : m_nativeHandle(renderPicture)
    , m_colorDescription(colorDescription)
    , m_size(size)
{
}

RenderTarget::RenderTarget(xcb_render_picture_t *renderPicture, const ColorDescription &colorDescription)
    : m_nativeHandle(renderPicture)
    , m_colorDescription(colorDescription)
{
}

QSize RenderTarget::size() const
{
    if (auto fbo = std::get_if<GLFramebuffer *>(&m_nativeHandle)) {
        return *fbo ? (*fbo)->size() : QSize();
    } else if (auto image = std::get_if<QImage *>(&m_nativeHandle)) {
        return *image ? (*image)->size() : QSize();
    } else if (auto renderPicture = std::get_if<xcb_render_picture_t *>(&m_nativeHandle)) {
        return m_size;
    } else {
        Q_UNREACHABLE();
    }
}

RenderTarget::NativeHandle RenderTarget::nativeHandle() const
{
    return m_nativeHandle;
}

OutputTransform RenderTarget::transform() const
{
    return m_transform;
}

const ColorDescription &RenderTarget::colorDescription() const
{
    return m_colorDescription;
}

GLFramebuffer *RenderTarget::framebuffer() const
{
    if (auto fbo = std::get_if<GLFramebuffer *>(&m_nativeHandle)) {
        return *fbo;
    }
    return nullptr;
}

GLTexture *RenderTarget::texture() const
{
    if (GLFramebuffer *fbo = framebuffer()) {
        return fbo->colorAttachment();
    }
    return nullptr;
}

QImage *RenderTarget::image() const
{
    if (auto image = std::get_if<QImage *>(&m_nativeHandle)) {
        return *image;
    }
    return nullptr;
}

void RenderTarget::setDevicePixelRatio(qreal ratio)
{
    m_devicePixelRatio = ratio;
}

qreal RenderTarget::devicePixelRatio() const
{
    return m_devicePixelRatio;
}

} // namespace KWin
