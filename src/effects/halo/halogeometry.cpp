// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "halogeometry.h"

#include <algorithm>
#include <cmath>

namespace KWin
{

HaloGeometry haloGeometry(const QRect &frameRect, const QRect &screenRect, qreal radius)
{
    HaloGeometry geo;
    geo.haloRect = frameRect.adjusted(-haloExtent, -haloExtent, haloExtent, haloExtent) & screenRect;
    geo.outerRing = QRegion(geo.haloRect) - QRegion(frameRect);

    QRegion corners;
    if (!frameRect.isEmpty()) {
        const qreal clamped = std::min(radius, std::min(frameRect.width(), frameRect.height()) * 0.5);
        const int corner = int(std::ceil(clamped));
        if (corner > 0) {
            corners |= QRect(frameRect.x(), frameRect.y(), corner, corner);
            corners |= QRect(frameRect.x() + frameRect.width() - corner, frameRect.y(), corner, corner);
            corners |= QRect(frameRect.x(), frameRect.y() + frameRect.height() - corner, corner, corner);
            corners |= QRect(frameRect.x() + frameRect.width() - corner, frameRect.y() + frameRect.height() - corner, corner, corner);
        }
    }

    geo.ring = (geo.outerRing | corners) & screenRect;
    return geo;
}

QRectF haloVisibleFrame(const QRectF &frame, bool managed, const QMarginsF &extents)
{
    if (managed) {
        return frame;
    }
    const QRectF visible = frame.adjusted(extents.left(), extents.top(), -extents.right(), -extents.bottom());
    return visible.isValid() ? visible : frame;
}

} // namespace KWin
