/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include <QRectF>
#include <QtGlobal>

namespace KWin
{

class EffectWindow;

/**
 * @brief One application icon to paint this frame.
 */
struct WindowIconTarget
{
    EffectWindow *window = nullptr;
    QRectF rect;
    qreal opacity = 1.0;
};

} // namespace KWin
