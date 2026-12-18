/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include <QRectF>

namespace KWin
{

inline constexpr qreal kButtonSize = 48.0;
inline constexpr qreal kButtonIcon = 24.0;
inline constexpr qreal kButtonIconCenterOffsetY = 2.0;
inline constexpr qreal kWindowIconSize = 48.0;

/**
 * @brief Returns the application icon rectangle centered on a thumbnail's bottom edge.
 * @param thumbnail Thumbnail rectangle.
 * @param osScale System scale factor.
 * @return The icon rectangle whose center lies on the thumbnail's bottom edge, shrunk to fit
 *         a small thumbnail.
 */
inline QRectF windowIconRect(const QRectF &thumbnail, qreal osScale)
{
    if (thumbnail.isEmpty()) {
        return QRectF();
    }
    const qreal side = qMin(kWindowIconSize * osScale, qMin(thumbnail.width(), thumbnail.height()));
    return QRectF(thumbnail.center().x() - side / 2.0, thumbnail.bottom() - side / 2.0,
                  side, side);
}

/**
 * @brief Returns the scaled icon rectangle for a button rectangle.
 * @param button Button rectangle.
 * @param scale System scale factor.
 * @return The icon rectangle, horizontally centered and shifted down by the tuning offset.
 */
inline QRectF buttonIconRect(const QRectF &button, qreal scale = 1.0)
{
    const qreal icon = kButtonIcon * scale;
    return QRectF(button.center().x() - icon / 2,
                  button.center().y() + kButtonIconCenterOffsetY * scale - icon / 2,
                  icon, icon);
}

/**
 * @brief Returns the top button rectangle anchored to a thumbnail's top-left corner.
 * @param thumbnail Thumbnail rectangle.
 * @param osScale System scale factor.
 * @return The top button rectangle.
 */
inline QRectF windowTopButtonRect(const QRectF &thumbnail, qreal osScale = 1.0)
{
    const qreal side = kButtonSize * osScale;
    return QRectF(thumbnail.left() - side / 2.0, thumbnail.top() - side / 2.0, side, side);
}

/**
 * @brief Returns the close button rectangle anchored to a thumbnail's top-right corner.
 * @param thumbnail Thumbnail rectangle.
 * @param osScale System scale factor.
 * @return The close button rectangle.
 */
inline QRectF windowCloseButtonRect(const QRectF &thumbnail, qreal osScale = 1.0)
{
    const qreal side = kButtonSize * osScale;
    return QRectF(thumbnail.right() - side / 2.0, thumbnail.top() - side / 2.0, side, side);
}

class EffectWindow;

struct WindowItem
{
    EffectWindow *window = nullptr;
    QRectF source;
    int cellIndex = -1;
    bool retiring = false;

    /**
     * @brief Sets the window and its source rectangle.
     * @param w Window this item refers to.
     * @param src Source geometry of the window.
     */
    void setStatic(EffectWindow *w, const QRectF &src)
    {
        window = w;
        source = src;
    }
};

}
