/*
    SPDX-FileCopyrightText: 2022 Vlad Zahorodnii <vlad.zahorodnii@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "cursorsource.h"
#include "backends/drm/drm_backend.h"
#include "backends/drm/drm_gpu.h"
#include "core/output.h"
#include "cursor.h"
#include "main.h"
#include "wayland/clientconnection.h"
#include "wayland/shmclientbuffer.h"
#include "wayland/surface_interface.h"
#include "workspace.h"

#include <algorithm>
#include <cmath>

namespace KWin
{

int clientCursorSizeLimit()
{
    // 硬件光标平面能力（FlemingZ 的 m_gpuCursorSize），缺省按常见硬件能力 64。
    int limit = 64;
    if (auto *app = kwinApp(); app && app->outputBackend()) {
        if (auto *backend = qobject_cast<DrmBackend *>(app->outputBackend())) {
            if (DrmGpu *gpu = backend->primaryGpu()) {
                const QSize max = gpu->maxCursorSize();
                if (!max.isEmpty()) {
                    limit = std::min(max.width(), max.height());
                }
            }
        }
    }
    // 最终绘制大小 = 逻辑尺寸 × 输出缩放；用“硬件上限 / 缩放”作为逻辑上限，
    // 保证绘制到屏幕的物理尺寸不超过光标平面能力。
    qreal scale = 1.0;
    if (Cursors::self() && Cursors::self()->currentCursor()
        && Workspace::self()) {
        if (Output *output = Workspace::self()->outputAt(Cursors::self()->currentCursor()->pos())) {
            scale = std::max(1.0, output->scale());
        }
    }
    return std::max(1, static_cast<int>(std::ceil(limit / scale)));
}

CursorSource::CursorSource(QObject *parent)
    : QObject(parent)
{
}

QImage CursorSource::image() const
{
    return m_image;
}

QSize CursorSource::size() const
{
    return m_size;
}

QPoint CursorSource::hotspot() const
{
    return m_hotspot;
}

ImageCursorSource::ImageCursorSource(QObject *parent)
    : CursorSource(parent)
{
}

void ImageCursorSource::update(const QImage &image, const QPoint &hotspot)
{
    m_image = image;
    m_size = image.size() / image.devicePixelRatio();
    m_hotspot = hotspot;
    Q_EMIT changed();
}

ShapeCursorSource::ShapeCursorSource(QObject *parent)
    : CursorSource(parent)
{
    m_delayTimer.setSingleShot(true);
    connect(&m_delayTimer, &QTimer::timeout, this, &ShapeCursorSource::selectNextSprite);
}

QByteArray ShapeCursorSource::shape() const
{
    return m_shape;
}

void ShapeCursorSource::setShape(const QByteArray &shape)
{
    if (m_shape != shape) {
        m_shape = shape;
        refresh();
    }
}

void ShapeCursorSource::setShape(Qt::CursorShape shape)
{
    setShape(CursorShape(shape).name());
}

KXcursorTheme ShapeCursorSource::theme() const
{
    return m_theme;
}

void ShapeCursorSource::setTheme(const KXcursorTheme &theme)
{
    if (m_theme != theme) {
        m_theme = theme;
        refresh();
    }
}

void ShapeCursorSource::refresh()
{
    m_currentSprite = -1;
    m_delayTimer.stop();

    m_sprites = m_theme.shape(m_shape);
    if (m_sprites.isEmpty()) {
        const auto alternativeNames = Cursor::cursorAlternativeNames(m_shape);
        for (const QByteArray &alternativeName : alternativeNames) {
            m_sprites = m_theme.shape(alternativeName);
            if (!m_sprites.isEmpty()) {
                break;
            }
        }
    }

    if (!m_sprites.isEmpty()) {
        selectSprite(0);
    }
}

void ShapeCursorSource::selectNextSprite()
{
    selectSprite((m_currentSprite + 1) % m_sprites.size());
}

void ShapeCursorSource::selectSprite(int index)
{
    if (m_currentSprite == index) {
        return;
    }
    const KXcursorSprite &sprite = m_sprites[index];
    m_currentSprite = index;
    m_image = sprite.data();
    m_size = m_image.size() / m_image.devicePixelRatio();
    m_hotspot = sprite.hotspot();
    if (sprite.delay().count() && m_sprites.size() > 1) {
        m_delayTimer.start(sprite.delay());
    }
    Q_EMIT changed();
}

SurfaceCursorSource::SurfaceCursorSource(QObject *parent)
    : CursorSource(parent)
{
}

KWaylandServer::SurfaceInterface *SurfaceCursorSource::surface() const
{
    return m_surface;
}

void SurfaceCursorSource::update(KWaylandServer::SurfaceInterface *surface, const QPoint &hotspot)
{
    if (!surface) {
        m_image = QImage();
        m_size = QSize(0, 0);
        m_hotspot = QPoint();
        m_surface = nullptr;
    } else {
        // 光标位图按设备像素解释：Xwayland 不发送 buffer scale，客户端给的位图就是
        // 物理像素，所以位图的 devicePixelRatio 要带上 scaleOverride；表面尺寸在
        // SurfaceInterface 里已除过 scaleOverride，直接取用即为逻辑尺寸。
        // 这样位图像素与屏幕像素一一对应，不会被再次插值放大（模糊），
        // 客户端按 DPI 申请的大位图也不会被二次放大。
        const qreal scaleOverride = surface->client()->scaleOverride();
        auto buffer = qobject_cast<KWaylandServer::ShmClientBuffer *>(surface->buffer());
        if (buffer) {
            m_image = buffer->data().copy();
            m_image.setDevicePixelRatio(surface->bufferScale() * scaleOverride);
        } else {
            m_image = QImage();
        }
        m_size = surface->size().toSize();
        // 限制客户端光标大小：wl_pointer.set_cursor 允许任意尺寸的 wl_surface，
        // 超大表面会被原样渲染成巨型光标；上限与 DRM 硬件光标平面能力一致，
        // 超出部分等比缩小。
        const int maxCursorSize = clientCursorSizeLimit();
        if (m_size.width() > maxCursorSize || m_size.height() > maxCursorSize) {
            const qreal factor = qMin(qreal(maxCursorSize) / m_size.width(),
                                      qreal(maxCursorSize) / m_size.height());
            m_size = QSize(qMax(1, qRound(m_size.width() * factor)),
                           qMax(1, qRound(m_size.height() * factor)));
        }
        // hotspot 由客户端按位图像素给出，换算到逻辑坐标
        m_hotspot = QPoint(qRound(hotspot.x() / scaleOverride),
                           qRound(hotspot.y() / scaleOverride));
        m_surface = surface;
    }
    Q_EMIT changed();
}

} // namespace KWin
