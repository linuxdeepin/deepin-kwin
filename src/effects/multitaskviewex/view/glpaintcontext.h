/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "windowpainter.h"

#include <QMatrix4x4>
#include <QPointF>
#include <QRectF>
#include <QSize>

namespace KWin
{

class GLPaintContext
{
public:
    /**
     * @brief Constructs a paint context bound to a window painter.
     * @param painter Window painter used for window drawing.
     */
    explicit GLPaintContext(const WindowPainter *painter)
        : m_painter(painter)
    {
    }

    QSize viewportSize;
    QPointF origin;

    /**
     * @brief Translates a local rectangle into global coordinates.
     * @param local Rectangle in local coordinates.
     * @return The translated rectangle.
     */
    QRectF globalRect(const QRectF &local) const
    {
        return local.translated(origin);
    }

    /**
     * @brief Builds an orthographic projection for a local rectangle.
     * @param localRect Local rectangle to project.
     */
    void setProjection(const QRectF &localRect)
    {
        m_projection.setToIdentity();
        m_projection.ortho(localRect);
    }

    /**
     * @brief Returns the current projection matrix.
     * @return The projection matrix.
     */
    const QMatrix4x4 &projection() const
    {
        return m_projection;
    }

    /**
     * @brief Paints a window through the injected window painter.
     * @param w Window to paint.
     * @param from Source geometry.
     * @param to Destination geometry.
     * @param opacity Paint opacity.
     */
    void drawEffectWindow(EffectWindow *w, const QRectF &from, const QRectF &to, qreal opacity) const
    {
        WindowCanvas canvas;
        canvas.projection = m_projection;
        canvas.origin = origin;
        m_painter->paintWindowInCanvas(w, from, to, opacity, canvas);
    }

    /**
     * @brief Returns whether a window is kept above.
     * @param w Window to query.
     * @return True when the window is kept above.
     */
    bool isKeepAbove(EffectWindow *w) const
    {
        return m_painter && m_painter->isKeepAbove(w);
    }

    /**
     * @brief Returns the application icon of a window.
     * @param w Window to query.
     * @return The icon, or a null icon when unavailable.
     */
    QIcon icon(EffectWindow *w) const
    {
        return m_painter ? m_painter->icon(w) : QIcon();
    }

    /**
     * @brief Tests whether a window is a deleted-window snapshot.
     * @param w Window to query.
     * @return True when the window has been deleted.
     */
    bool isDeleted(EffectWindow *w) const
    {
        return m_painter && m_painter->isDeleted(w);
    }

    /**
     * @brief Returns the stable identity of a window.
     * @param w Window to query.
     * @return The window identity, or a null UUID when unavailable.
     */
    QUuid internalId(EffectWindow *w) const
    {
        return m_painter ? m_painter->internalId(w) : QUuid();
    }

private:
    QMatrix4x4 m_projection;
    const WindowPainter *m_painter;
};

}
