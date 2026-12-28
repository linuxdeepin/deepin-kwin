// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QMarginsF>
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

// Visible frame used to shape the halo. Managed windows already have their
// client frame extents folded into frameGeometry(); override-redirect windows
// draw their own (transparent) frame extents around the content, so they are
// subtracted here.
QRectF haloVisibleFrame(const QRectF &frame, bool managed, const QMarginsF &extents);

} // namespace KWin
