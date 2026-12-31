// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "rubberygeometry.h"

#include <algorithm>
#include <cmath>

namespace KWin
{

RubberyGeometry rubberyGeometry(const QRectF &frame, qreal progress, qreal windowRadius)
{
    RubberyGeometry geo;
    geo.frame = frame;
    geo.progress = std::clamp(progress, 0.0, 1.0);

    const qreal width = frame.width();
    // Never shrink a tiny window below half its width, so scaleFactor stays positive.
    const qreal shrink = width > 0.0 ? std::min<qreal>(rubberyShrink * geo.progress, width * 0.5) / width : 0.0;
    geo.scaleFactor = 1.0 - shrink;
    const qreal scaledWidth = width * geo.scaleFactor;
    const qreal scaledHeight = frame.height() * geo.scaleFactor;
    const QPointF center = frame.center();
    geo.scaledFrame = QRectF(center.x() - scaledWidth * 0.5,
                             center.y() - scaledHeight * 0.5,
                             scaledWidth,
                             scaledHeight);
    geo.offset = geo.scaledFrame.topLeft() - frame.topLeft();

    const qreal skirt = rubberyExtent * geo.progress;
    geo.outer = geo.scaledFrame.adjusted(-skirt, -skirt, skirt, skirt);

    geo.materialRadius = std::max<qreal>(0.0, windowRadius) * geo.scaleFactor;
    qreal radius = geo.materialRadius + skirt;
    radius = std::min(radius, std::min(geo.outer.width(), geo.outer.height()) * 0.5);
    geo.cornerRadius = std::max<qreal>(0.0, radius);
    return geo;
}

qreal rubberyBlurOffset(qreal scale)
{
    return std::clamp((rubberyBlurSigma * scale - 2.8) / 6.4, 1.0, 16.0);
}

QSize rubberyBlurTextureSize(const QSize &size, int divisor)
{
    return QSize((size.width() + divisor - 1) / divisor,
                 (size.height() + divisor - 1) / divisor)
        .expandedTo(QSize(1, 1));
}

int rubberySnapDown(int value, int grid)
{
    const int remainder = ((value % grid) + grid) % grid;
    return value - remainder;
}

int rubberySnapUp(int value, int grid)
{
    const int remainder = ((value % grid) + grid) % grid;
    return remainder == 0 ? value : value + (grid - remainder);
}

QRect rubberySkirtCaptureRect(const QRect &outer, const QRect &screenRect)
{
    const QRect margin = outer.adjusted(-rubberyBlurMargin, -rubberyBlurMargin, rubberyBlurMargin, rubberyBlurMargin);
    const int grid = 1 << rubberyBlurLevels;
    const int x1 = rubberySnapDown(margin.x(), grid);
    const int y1 = rubberySnapDown(margin.y(), grid);
    const int x2 = rubberySnapUp(margin.x() + margin.width(), grid);
    const int y2 = rubberySnapUp(margin.y() + margin.height(), grid);
    return QRect(x1, y1, x2 - x1, y2 - y1) & screenRect;
}

QSize rubberySkirtCapacity(const QRect &outer, qreal scale)
{
    if (scale <= 0.0) {
        return QSize();
    }
    const int grid = 1 << rubberyBlurLevels;
    const int marginWidth = outer.width() + 2 * rubberyBlurMargin;
    const int marginHeight = outer.height() + 2 * rubberyBlurMargin;
    // rubberySkirtCaptureRect() snaps outward, which can add up to grid - 1
    // logical px per axis; reserve a full grid step to cover any alignment.
    const int logicalWidth = rubberySnapUp(marginWidth, grid) + grid;
    const int logicalHeight = rubberySnapUp(marginHeight, grid) + grid;
    return QSize(rubberySnapUp(int(std::ceil(logicalWidth * scale)), grid),
                 rubberySnapUp(int(std::ceil(logicalHeight * scale)), grid));
}

QRect rubberySkirtCoreRect(const RubberyGeometry &geometry, qreal scale)
{
    if (scale <= 0.0) {
        return QRect();
    }
    const qreal width = geometry.scaledFrame.width() * scale;
    const qreal height = geometry.scaledFrame.height() * scale;
    const qreal radius = std::max<qreal>(0.0, std::min(geometry.materialRadius * scale, std::min(width, height) * 0.5));
    // The composite weight drops to zero 0.5 device px inside the inner rounded
    // rect. The largest axis-aligned rect inscribed in a rounded rect stays
    // radius * (1 - sqrt(2) / 2) away from its corners; two extra device px cover
    // the integer rounding of the shader's local box coordinates.
    const qreal inset = (radius * (1.0 - M_SQRT1_2) + 2.0) / scale;
    const QRectF core = geometry.scaledFrame.adjusted(inset, inset, -inset, -inset);
    const int left = int(std::ceil(core.left()));
    const int top = int(std::ceil(core.top()));
    const int right = int(std::floor(core.right()));
    const int bottom = int(std::floor(core.bottom()));
    if (right <= left || bottom <= top) {
        return QRect();
    }
    return QRect(left, top, right - left, bottom - top);
}

} // namespace KWin
