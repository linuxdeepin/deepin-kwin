/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "model/pointerrouting.h"

namespace KWin
{

namespace
{

/**
 * @brief Finds the screen holding a point.
 * @param screenRects Screen rectangles in global coordinates.
 * @param globalPos Point in global coordinates.
 * @return The screen index, or -1 when the point is on no screen.
 */
int screenAt(const QVector<QRectF> &screenRects, const QPointF &globalPos)
{
    for (int i = 0; i < screenRects.size(); ++i) {
        if (screenRects.at(i).contains(globalPos)) {
            return i;
        }
    }
    return -1;
}

}

int pointerScreen(const QVector<QRectF> &screenRects, int pinnedScreen, const QPointF &globalPos)
{
    if (pinnedScreen >= 0 && pinnedScreen < screenRects.size()) {
        return pinnedScreen;
    }
    return screenAt(screenRects, globalPos);
}

int dropScreenTarget(const QVector<QRectF> &screenRects, int sourceScreen, const QPointF &globalPos)
{
    const int screen = screenAt(screenRects, globalPos);
    return screen != sourceScreen ? screen : -1;
}

}
