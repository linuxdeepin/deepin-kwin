/*
    SPDX-FileCopyrightText: 2022 Vlad Zahorodnii <vlad.zahorodnii@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "colorspace.h"
#include "kwineffects_export.h"
#include "output.h"

#include <QImage>
#include <variant>
#include <xcb/render.h>

namespace KWin
{

class GLFramebuffer;
class GLTexture;

class KWINEFFECTS_EXPORT RenderTarget
{
public:
    RenderTarget();
    explicit RenderTarget(GLFramebuffer *fbo, const ColorDescription &colorDescription = ColorDescription::sRGB);
    explicit RenderTarget(QImage *image, const ColorDescription &colorDescription = ColorDescription::sRGB);
    explicit RenderTarget(xcb_render_picture_t *renderPicture, const QSize &size, const ColorDescription &colorDescription = ColorDescription::sRGB);
    explicit RenderTarget(xcb_render_picture_t *renderPicture, const ColorDescription &colorDescription = ColorDescription::sRGB);

    QSize size() const;

    using NativeHandle = std::variant<GLFramebuffer *, QImage *, xcb_render_picture_t *>;
    NativeHandle nativeHandle() const;

    OutputTransform transform() const;
    const ColorDescription &colorDescription() const;
    GLFramebuffer *framebuffer() const;
    GLTexture *texture() const;
    QImage *image() const;

    void setDevicePixelRatio(qreal ratio);
    qreal devicePixelRatio() const;

private:
    NativeHandle m_nativeHandle;
    OutputTransform m_transform;
    ColorDescription m_colorDescription = ColorDescription::sRGB;
    qreal m_devicePixelRatio = 1;
    QSize m_size;
};

} // namespace KWin
