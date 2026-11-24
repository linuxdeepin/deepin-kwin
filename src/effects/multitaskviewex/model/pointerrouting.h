/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include <QPointF>
#include <QRectF>
#include <QVector>

namespace KWin
{

/**
 * @brief Resolves which screen a pointer position belongs to.
 *
 * A stroke that already started on a screen stays pinned to it, so a drag that leaves the source
 * screen keeps being delivered to the scene that owns the pressed control instead of being handed
 * to the scene under the pointer.
 *
 * @param screenRects Screen rectangles in global coordinates, in view order.
 * @param pinnedScreen Index of the screen owning the active press, or -1 when no stroke is active.
 * @param globalPos Pointer position in global coordinates.
 * @return The screen index, or -1 when the pointer is on no screen.
 */
int pointerScreen(const QVector<QRectF> &screenRects, int pinnedScreen, const QPointF &globalPos);

/**
 * @brief Resolves the screen a drop would land on.
 * @param screenRects Screen rectangles in global coordinates, in view order.
 * @param sourceScreen Index of the drag source screen.
 * @param globalPos Drop position in global coordinates.
 * @return The target screen index when it differs from the source, otherwise -1.
 */
int dropScreenTarget(const QVector<QRectF> &screenRects, int sourceScreen, const QPointF &globalPos);

}
