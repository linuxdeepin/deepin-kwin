/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "screenviewset.h"

#include <QPointF>
#include <QRectF>
#include <QVector>

namespace KWin
{

/**
 * @brief Routes pointer strokes to the per-screen views.
 *
 * Owns the whole press/move/release stroke so that every event of one stroke is delivered to the
 * view that owns it, rather than to whichever view happens to be under the pointer.
 */
class PointerRouter
{
public:
    /**
     * @brief Constructs a router over a view set.
     * @param set Views to route to.
     */
    explicit PointerRouter(ScreenViewSet &set);

    /**
     * @brief Delivers a mouse press.
     * @param globalPos Pointer position in global coordinates.
     */
    void press(const QPointF &globalPos);

    /**
     * @brief Delivers a mouse move.
     * @param globalPos Pointer position in global coordinates.
     */
    void move(const QPointF &globalPos);

    /**
     * @brief Delivers a mouse release, ending the stroke.
     * @param globalPos Pointer position in global coordinates.
     */
    void release(const QPointF &globalPos);

private:
    ScreenView *strokeView(const QPointF &globalPos) const;

    ScreenViewSet &m_set;
};

}
