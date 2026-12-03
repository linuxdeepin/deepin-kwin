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
