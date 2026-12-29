/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2026 KWin contributors

    SPDX-License-Identifier: GPL-2.0-or-later
*/
#pragma once

#include <QRegion>
#include <QVector>

#include <drm_mode.h>

namespace KWin
{

inline QVector<drm_mode_rect> damageToRects(const QRegion &region)
{
    QVector<drm_mode_rect> rects;
    rects.reserve(region.rectCount());
    for (const QRect &rect : region) {
        rects.append(drm_mode_rect{
            .x1 = rect.left(),
            .y1 = rect.top(),
            .x2 = rect.left() + rect.width(),
            .y2 = rect.top() + rect.height(),
        });
    }
    return rects;
}

} // namespace KWin
