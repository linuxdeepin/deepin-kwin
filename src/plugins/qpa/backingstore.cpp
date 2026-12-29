/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2015 Martin Gräßlin <mgraesslin@kde.org>
    SPDX-FileCopyrightText: 2019 Vlad Zahorodnii <vlad.zahorodnii@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/
#include "backingstore.h"
#include "window.h"

#include "internalwindow.h"

#include <QPainter>

namespace KWin
{
namespace QPA
{

BackingStore::BackingStore(QWindow *window)
    : QPlatformBackingStore(window)
{
}

BackingStore::~BackingStore() = default;

QPaintDevice *BackingStore::paintDevice()
{
    return &m_buffer;
}

void BackingStore::resize(const QSize &size, const QRegion &staticContents)
{
    if (m_buffer.size() == size) {
        return;
    }

    const QPlatformWindow *platformWindow = static_cast<QPlatformWindow *>(window()->handle());
    const qreal devicePixelRatio = platformWindow->devicePixelRatio();

    m_buffer = QImage(size * devicePixelRatio, QImage::Format_ARGB32_Premultiplied);
    m_buffer.setDevicePixelRatio(devicePixelRatio);
}

void BackingStore::ensureBufferMatchesDevicePixelRatio()
{
    const qreal devicePixelRatio = window()->handle()->devicePixelRatio();
    if (m_buffer.isNull() || m_buffer.devicePixelRatio() == devicePixelRatio) {
        return;
    }

    // The output scale changed while the logical window size stayed the same.
    // Qt resizes the backing store only on logical size changes, so the buffer
    // would keep the stale device pixel ratio forever; reallocate it here,
    // before anything is painted into it for the current pass.
    const QSizeF logicalSize(m_buffer.width() / m_buffer.devicePixelRatio(),
                             m_buffer.height() / m_buffer.devicePixelRatio());
    const QSize nativeSize = logicalSize.toSize() * devicePixelRatio;
    m_buffer = QImage(nativeSize, QImage::Format_ARGB32_Premultiplied);
    m_buffer.setDevicePixelRatio(devicePixelRatio);
}

void BackingStore::beginPaint(const QRegion &region)
{
    ensureBufferMatchesDevicePixelRatio();

    if (m_buffer.hasAlphaChannel()) {
        QPainter p(paintDevice());
        p.setCompositionMode(QPainter::CompositionMode_Source);
        const QColor blank = Qt::transparent;
        for (const QRect &rect : region) {
            p.fillRect(rect, blank);
        }
    }
}

void BackingStore::flush(QWindow *window, const QRegion &region, const QPoint &offset)
{
    Window *platformWindow = static_cast<Window *>(window->handle());
    InternalWindow *internalWindow = platformWindow->internalWindow();
    if (!internalWindow) {
        return;
    }

    // The damage region must be reported in surface (logical) coordinates:
    // SurfaceItem::addDamage() maps it to buffer coordinates through the
    // surface-to-buffer matrix, which already carries the device pixel ratio.
    // Scaling the region here too would double-scale the damage and corrupt
    // partial texture updates when the output scale is fractional.
    internalWindow->present(m_buffer, region);
}

}
}
