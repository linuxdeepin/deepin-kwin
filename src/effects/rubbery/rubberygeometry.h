// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QSize>
#include <QtGlobal>

namespace KWin
{

// Logical px the blur skirt reaches outside the scaled window material.
constexpr int rubberyExtent = 10;
// Logical px the window material shrinks in width while moving.
constexpr qreal rubberyShrink = 5.0;

// Logical px blur sigma, matching the main blur effect's look.
constexpr qreal rubberyBlurSigma = 24.0;
// Dual Kawase pyramid levels: the captured backdrop is halved once per level.
constexpr int rubberyBlurLevels = 4;
// Backdrop kept around the skirt so the blur has real pixels to sample. The
// composite samples within about 42 logical px of the skirt (16 half
// resolution texels at level 1 plus the 10 px band); this margin covers the
// Gaussian kernel tail those samples reach, 64 px ≈ 2.67 sigma (99.2% of the
// kernel mass).
constexpr int rubberyBlurMargin = 64;
struct RubberyGeometry
{
    QRectF frame; // window frame in screen logical px
    QPointF offset; // translation keeping the scaled material centered in the frame
    QRectF scaledFrame; // window frame scaled by scaleFactor, about its center
    QRectF outer; // scaledFrame grown by the skirt
    qreal scaleFactor = 1.0; // window material scale factor
    qreal cornerRadius = 0.0; // outer skirt corner radius
    qreal materialRadius = 0.0; // window radius scaled with the material
    qreal progress = 0.0; // 0..1 animation progress
};

RubberyGeometry rubberyGeometry(const QRectF &frame, qreal progress, qreal windowRadius);

// Dual Kawase offset that gives rubberyBlurSigma at the given render target
// scale. Measured on an impulse response with four pyramid levels: the kernel
// sigma in device px grows as 6.4 * offset + 2.8 over offsets 1..16, which
// covers render target scales up to about 4.4.
qreal rubberyBlurOffset(qreal scale);

// Size of one blur pyramid level: size divided by divisor, rounded up and
// never smaller than one pixel.
QSize rubberyBlurTextureSize(const QSize &size, int divisor);

// Snaps a value outward to a multiple of grid, also for negative values.
int rubberySnapDown(int value, int grid);
int rubberySnapUp(int value, int grid);

// Backdrop capture rect around the full-progress skirt: the outer rect grown
// by the blur margin, snapped outward to the capture grid and clipped to the
// screen.
QRect rubberySkirtCaptureRect(const QRect &outer, const QRect &screenRect);

// Texture size in device px big enough for the capture rect of the full-progress
// skirt at any screen position and alignment, rounded up to the capture grid so
// every pyramid level halves evenly. It does not depend on where the window is,
// so the textures are allocated once per move instead of whenever the capture
// rect changes.
QSize rubberySkirtCapacity(const QRect &outer, qreal scale);

// Integer logical-pixel rect inside the skirt's fully transparent interior. Every
// device pixel in it has zero composite weight, so it can be cut out of the skirt
// draw region. Empty if the window is too small to have a core.
QRect rubberySkirtCoreRect(const RubberyGeometry &geometry, qreal scale);

} // namespace KWin
