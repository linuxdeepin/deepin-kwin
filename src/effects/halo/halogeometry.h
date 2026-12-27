// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QRect>
#include <QRegion>
#include <QtGlobal>

namespace KWin
{

// Logical px the halo reaches outside the window frame.
constexpr int haloExtent = 200;

struct HaloGeometry
{
    QRect haloRect; // frame rect grown by haloExtent, clipped to the screen
    QRegion outerRing; // haloRect minus the frame rect (haloRect is already clipped to the screen)
    QRegion ring; // outerRing plus the rounded corner blocks inside the frame
};

HaloGeometry haloGeometry(const QRect &frameRect, const QRect &screenRect, qreal radius);

} // namespace KWin
