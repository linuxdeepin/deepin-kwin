/*
    SPDX-FileCopyrightText: 2021 Vlad Zahorodnii <vlad.zahorodnii@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "scene/surfaceitem_internal.h"
#include "composite.h"
#include "core/renderbackend.h"
#include "deleted.h"
#include "internalwindow.h"

#include <QOpenGLFramebufferObject>

namespace KWin
{

SurfaceItemInternal::SurfaceItemInternal(InternalWindow *window, Scene *scene, Item *parent)
    : SurfaceItem(scene, parent)
    , m_window(window)
{
    connect(window, &Window::bufferGeometryChanged,
            this, &SurfaceItemInternal::handleBufferGeometryChanged);
    connect(window, &Window::windowClosed,
            this, &SurfaceItemInternal::handleWindowClosed);

    setSize(window->bufferGeometry().size());

    m_bufferSize = window->internalImageObject().size();
    QMatrix4x4 surfaceToBufferMatrix;
    surfaceToBufferMatrix.scale(window->bufferScale());
    setSurfaceToBufferMatrix(surfaceToBufferMatrix);
}

void SurfaceItemInternal::preprocess()
{
    // The pixmap is a snapshot of the window's buffer: its GL texture and the
    // quad UVs are baked against the buffer size. Under fractional scaling the
    // buffer is reallocated at a different device pixel ratio while the logical
    // size (and therefore bufferGeometry) stays the same, so nothing else
    // invalidates the pixmap. Watch the buffer size directly and rebuild the
    // pixmap (and with it the texture and quads) when it changes, otherwise a
    // stale texture is sampled with wrong UVs (content at the wrong size plus
    // clamped-edge garbage).
    const QSize bufferSize = m_window->internalImageObject().size();
    if (bufferSize != m_bufferSize) {
        m_bufferSize = bufferSize;
        QMatrix4x4 surfaceToBufferMatrix;
        surfaceToBufferMatrix.scale(static_cast<InternalWindow *>(m_window)->bufferScale());
        setSurfaceToBufferMatrix(surfaceToBufferMatrix);
        discardPixmap();
    }
    SurfaceItem::preprocess();
}

Window *SurfaceItemInternal::window() const
{
    return m_window;
}

QVector<QRectF> SurfaceItemInternal::shape() const
{
    return {rect()};
}

std::unique_ptr<SurfacePixmap> SurfaceItemInternal::createPixmap()
{
    return std::make_unique<SurfacePixmapInternal>(this);
}

void SurfaceItemInternal::handleBufferGeometryChanged(Window *window, const QRectF &old)
{
    if (window->bufferGeometry().size() != old.size()) {
        discardPixmap();
    }
    setSize(window->bufferGeometry().size());
}

void SurfaceItemInternal::handleWindowClosed(Window *original, Deleted *deleted)
{
    m_window = deleted;
}

SurfacePixmapInternal::SurfacePixmapInternal(SurfaceItemInternal *item, QObject *parent)
    : SurfacePixmap(Compositor::self()->backend()->createSurfaceTextureInternal(this), parent)
    , m_item(item)
{
}

QOpenGLFramebufferObject *SurfacePixmapInternal::fbo() const
{
    return m_fbo.get();
}

QImage SurfacePixmapInternal::image() const
{
    return m_rasterBuffer;
}

void SurfacePixmapInternal::create()
{
    update();
}

void SurfacePixmapInternal::update()
{
    const Window *window = m_item->window();

    if (window->internalFramebufferObject()) {
        m_fbo = window->internalFramebufferObject();
        m_size = m_fbo->size();
        m_hasAlphaChannel = true;
    } else if (!window->internalImageObject().isNull()) {
        m_rasterBuffer = window->internalImageObject();
        m_size = m_rasterBuffer.size();
        m_hasAlphaChannel = m_rasterBuffer.hasAlphaChannel();
    }
}

bool SurfacePixmapInternal::isValid() const
{
    return m_fbo != nullptr || !m_rasterBuffer.isNull();
}

} // namespace KWin
