/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "scene/quickviewitem.h"

#include "kwingltexture.h"
#include "platformsupport/scenes/opengl/openglsurfacetexture.h"
#include "scene/imageitem.h"
#include "scene/itemrenderer.h"
#include "scene/surfaceitem.h"
#include "scene/workspacescene.h"

#include <QPointer>

namespace KWin
{

namespace
{

/**
 * Exposes the texture an OffscreenQuickView renders into. The texture is owned by the view,
 * this wrapper only hands it to the renderer and never deletes it.
 */
class QuickViewSurfaceTexture final : public OpenGLSurfaceTexture
{
public:
    QuickViewSurfaceTexture(quint32 textureId, quint32 internalFormat, const QSize &bufferSize)
        : OpenGLSurfaceTexture(nullptr)
    {
        m_texture = std::make_unique<GLTexture>(textureId, internalFormat, bufferSize);
        m_texture->setFilter(GL_LINEAR);
        m_texture->setWrapMode(GL_CLAMP_TO_EDGE);
        m_texture->setYInverted(false);
    }

    bool create() override
    {
        return true;
    }

    void update(const QRegion &region) override
    {
    }
};

std::unique_ptr<SurfaceTexture> createQuickViewTexture(quint32 textureId, quint32 internalFormat, const QSize &bufferSize)
{
    if (textureId == 0 || bufferSize.isEmpty()) {
        // GLTexture divides by the buffer size when updating its matrix.
        return nullptr;
    }
    return std::make_unique<QuickViewSurfaceTexture>(textureId, internalFormat, bufferSize);
}

class QuickViewSurfacePixmap final : public SurfacePixmap
{
public:
    QuickViewSurfacePixmap(quint32 textureId, quint32 internalFormat, const QSize &bufferSize)
        : SurfacePixmap(createQuickViewTexture(textureId, internalFormat, bufferSize))
        , m_textureId(textureId)
        , m_bufferSize(bufferSize)
    {
        m_size = bufferSize;
        m_hasAlphaChannel = true;
    }

    void create() override
    {
    }

    bool isValid() const override
    {
        // A discarded pixmap refers to a texture the view has already destroyed, it must
        // not be picked up by SurfaceItem::pixmap().
        return m_textureId != 0 && !m_bufferSize.isEmpty() && !isDiscarded();
    }

private:
    quint32 m_textureId = 0;
    QSize m_bufferSize;
};

class QuickViewSurfaceItem final : public SurfaceItem
{
public:
    explicit QuickViewSurfaceItem(Item *parent = nullptr);

    void setGeometry(const QRect &geometry);
    void setTexture(quint32 textureId, quint32 internalFormat, const QSize &bufferSize);

    QList<QRectF> shape() const override;

protected:
    std::unique_ptr<SurfacePixmap> createPixmap() override;

private:
    quint32 m_textureId = 0;
    quint32 m_internalFormat = 0;
    QSize m_bufferSize;
};

QuickViewSurfaceItem::QuickViewSurfaceItem(Item *parent)
    : SurfaceItem(parent)
{
}

void QuickViewSurfaceItem::setGeometry(const QRect &geometry)
{
    setPosition(geometry.topLeft());
    setDestinationSize(geometry.size());
}

void QuickViewSurfaceItem::setTexture(quint32 textureId, quint32 internalFormat, const QSize &bufferSize)
{
    if (m_textureId != textureId || m_internalFormat != internalFormat) {
        m_textureId = textureId;
        m_internalFormat = internalFormat;
        // The pixmap refers to the previous texture, let it be recreated with the new one.
        destroyPixmap();
    }
    if (m_bufferSize != bufferSize) {
        m_bufferSize = bufferSize;
        setBufferSize(bufferSize);
        setBufferSourceBox(QRectF(QPointF(0, 0), bufferSize));
    }
    if (m_textureId != 0 && !m_bufferSize.isEmpty() && !m_destinationSize.isEmpty() && scene()) {
        addDamage(QRegion(QRect(QPoint(0, 0), m_bufferSize)));
    }
}

QList<QRectF> QuickViewSurfaceItem::shape() const
{
    return {rect()};
}

std::unique_ptr<SurfacePixmap> QuickViewSurfaceItem::createPixmap()
{
    return std::make_unique<QuickViewSurfacePixmap>(m_textureId, m_internalFormat, m_bufferSize);
}

class QuickViewItem final : public OffscreenQuickViewItem
{
public:
    QuickViewItem(WorkspaceScene *scene, bool texture);
    ~QuickViewItem() override;

    void setGeometry(const QRect &geometry) override;
    void setVisible(bool visible) override;
    void setOpacity(qreal opacity) override;
    void setTexture(quint32 textureId, quint32 internalFormat, const QSize &bufferSize) override;
    void setImage(const QImage &image) override;

private:
    QPointer<WorkspaceScene> m_scene;
    QPointer<QuickViewSurfaceItem> m_surfaceItem;
    QPointer<ImageItem> m_imageItem;
};

QuickViewItem::QuickViewItem(WorkspaceScene *scene, bool texture)
    : m_scene(scene)
{
    Item *overlayItem = scene->overlayItem();
    Item *sceneItem = nullptr;
    if (texture) {
        m_surfaceItem = new QuickViewSurfaceItem(overlayItem);
        sceneItem = m_surfaceItem.data();
    } else {
        m_imageItem = scene->renderer()->createImageItem(overlayItem).release();
        sceneItem = m_imageItem.data();
    }
    scene->registerQuickViewItem(sceneItem);
}

QuickViewItem::~QuickViewItem()
{
    if (m_scene) {
        if (m_surfaceItem) {
            m_scene->unregisterQuickViewItem(m_surfaceItem.data());
        } else if (m_imageItem) {
            m_scene->unregisterQuickViewItem(m_imageItem.data());
        }
    }
    delete m_surfaceItem.data();
    delete m_imageItem.data();
}

void QuickViewItem::setGeometry(const QRect &geometry)
{
    if (m_surfaceItem) {
        m_surfaceItem->setGeometry(geometry);
    } else if (m_imageItem) {
        m_imageItem->setPosition(geometry.topLeft());
        m_imageItem->setSize(geometry.size());
    }
}

void QuickViewItem::setVisible(bool visible)
{
    if (m_surfaceItem) {
        m_surfaceItem->setVisible(visible);
    } else if (m_imageItem) {
        m_imageItem->setVisible(visible);
    }
}

void QuickViewItem::setOpacity(qreal opacity)
{
    if (m_surfaceItem) {
        m_surfaceItem->setOpacity(opacity);
    } else if (m_imageItem) {
        m_imageItem->setOpacity(opacity);
    }
}

void QuickViewItem::setTexture(quint32 textureId, quint32 internalFormat, const QSize &bufferSize)
{
    if (m_surfaceItem) {
        m_surfaceItem->setTexture(textureId, internalFormat, bufferSize);
    }
}

void QuickViewItem::setImage(const QImage &image)
{
    if (m_imageItem) {
        m_imageItem->setImage(image);
        // ImageItem::setImage() doesn't schedule a repaint on its own.
        m_imageItem->scheduleRepaint(m_imageItem->rect());
    }
}

} // namespace

std::unique_ptr<OffscreenQuickViewItem> createQuickViewItem(WorkspaceScene *scene, bool texture)
{
    return std::make_unique<QuickViewItem>(scene, texture);
}

} // namespace KWin
