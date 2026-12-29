/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include <QtGlobal>

namespace KWin
{

struct CoverVisual
{
    int r = 0xA0;
    int g = 0xA0;
    int b = 0xA0;
    qreal opacity = 0.5;
};

/**
 * @brief Returns the default cover visual used for placeholder cells.
 * @return The default cover color and opacity.
 */
inline CoverVisual coverVisual()
{
    return CoverVisual{};
}

/**
 * @brief Returns the scaled corner radius for a window.
 * @param radius Window corner radius configured by the desktop.
 * @param osScale System scale factor.
 * @return The non-negative scaled corner radius.
 */
inline qreal windowCornerRadius(qreal radius, qreal osScale = 1.0)
{
    return qMax<qreal>(0.0, radius) * osScale;
}

/**
 * @brief Scales a window-space corner radius into canvas space.
 * @param radius Window-space corner radius.
 * @param sourceWidth Window source width.
 * @param paintedWidth Painted thumbnail width.
 * @return The scaled radius; the input radius when the source width is invalid.
 */
inline qreal scaledCornerRadius(qreal radius, qreal sourceWidth, qreal paintedWidth)
{
    return sourceWidth > 0.0 ? radius * paintedWidth / sourceWidth : radius;
}

}
