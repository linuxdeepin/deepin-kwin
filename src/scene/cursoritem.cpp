/*
    SPDX-FileCopyrightText: 2022 Vlad Zahorodnii <vlad.zahorodnii@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "scene/cursoritem.h"
#include "cursor.h"
#include "cursorsource.h"
#include "scene/imageitem.h"
#include "scene/itemrenderer.h"
#include "scene/scene.h"
#include "scene/surfaceitem_wayland.h"
#include "wayland/surface_interface.h"
#include "wayland_server.h"

namespace KWin
{

CursorItem::CursorItem(Scene *scene, Item *parent)
    : Item(scene, parent)
{
    refresh();
    connect(Cursors::self(), &Cursors::currentCursorChanged, this, &CursorItem::refresh);
}

CursorItem::~CursorItem()
{
}

void CursorItem::refresh()
{
    const CursorSource *source = Cursors::self()->currentCursor()->source();
    if (auto surfaceSource = qobject_cast<const SurfaceCursorSource *>(source)) {
        // TODO Plasma 6: Stop setting XCURSOR_SIZE and scale Xcursor.size in xrdb.
        if (surfaceSource->surface() && surfaceSource->surface()->client() == waylandServer()->xWaylandConnection()) {
            setImage(surfaceSource->image());
        } else {
            setSurface(surfaceSource->surface());
        }
    } else if (auto imageSource = qobject_cast<const ImageCursorSource *>(source)) {
        setImage(imageSource->image());
    } else if (auto shapeSource = qobject_cast<const ShapeCursorSource *>(source)) {
        setImage(shapeSource->image());
    }
}

void CursorItem::setSurface(KWaylandServer::SurfaceInterface *surface)
{
    m_imageItem.reset();

    if (!m_surfaceItem || m_surfaceItem->surface() != surface) {
        if (surface) {
            m_surfaceItem = std::make_unique<SurfaceItemWayland>(surface, scene(), this);
        } else {
            m_surfaceItem.reset();
        }
    }

    // 客户端光标表面大小限制：wl_pointer.set_cursor 允许任意尺寸的 wl_surface，
    // 超大表面会被原样渲染成巨型光标；上限与 DRM 硬件光标平面能力一致，
    // 超出部分按 item 变换等比缩小。
    const int maxCursorSize = clientCursorSizeLimit();
    if (m_surfaceItem && surface) {
        const QSizeF surfaceSize = surface->size();
        if (surfaceSize.width() > maxCursorSize || surfaceSize.height() > maxCursorSize) {
            const qreal factor = qMin(qreal(maxCursorSize) / surfaceSize.width(),
                                      qreal(maxCursorSize) / surfaceSize.height());
            QMatrix4x4 scaleMatrix;
            scaleMatrix.scale(factor, factor, 1.0);
            m_surfaceItem->setTransform(scaleMatrix);
        } else {
            m_surfaceItem->setTransform(QMatrix4x4());
        }
    }
}

void CursorItem::setImage(const QImage &image)
{
    m_surfaceItem.reset();

    if (!m_imageItem) {
        m_imageItem.reset(scene()->renderer()->createImageItem(scene(), this));
    }
    m_imageItem->setImage(image);
    m_imageItem->setSize(image.size() / image.devicePixelRatio());
}

} // namespace KWin
