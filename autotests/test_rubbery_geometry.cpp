// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "rubberygeometry.h"

#include <QPointF>
#include <QRect>
#include <QRectF>
#include <QTest>

#include <algorithm>
#include <cmath>

using namespace KWin;

class RubberyGeometryTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void progressZeroKeepsFrame()
    {
        const QRectF frame(100, 100, 400, 200);
        const RubberyGeometry geo = rubberyGeometry(frame, 0.0, 12.0);

        QCOMPARE(geo.progress, 0.0);
        QCOMPARE(geo.scaleFactor, 1.0);
        QCOMPARE(geo.scaledFrame, frame);
        QCOMPARE(geo.offset, QPointF(0.0, 0.0));
        QCOMPARE(geo.outer, frame);
        QCOMPARE(geo.materialRadius, 12.0);
        QCOMPARE(geo.cornerRadius, 12.0);
    }

    void progressOneShrinksBy5AndGrowsBy10()
    {
        const QRectF frame(100, 100, 400, 200);
        const RubberyGeometry geo = rubberyGeometry(frame, 1.0, 12.0);

        // 整体缩 5px 宽：400x200 -> 395x197.5，仍以 frame 中心居中。
        QCOMPARE(geo.scaleFactor, 0.9875);
        QCOMPARE(geo.scaledFrame, QRectF(102.5, 101.25, 395.0, 197.5));
        QCOMPARE(geo.offset, QPointF(2.5, 1.25));
        // 从缩放后材质边缘向外 10px：395x197.5 -> 415x217.5。
        QCOMPARE(geo.outer, QRectF(92.5, 91.25, 415.0, 217.5));
        // 圆角随材质缩放后再加外扩量。
        QCOMPARE(geo.materialRadius, 11.85);
        QCOMPARE(geo.cornerRadius, 21.85);
    }

    void cornerRadiusClampedToHalfOuterSide()
    {
        const QRectF frame(100, 100, 40, 20);
        const RubberyGeometry geo = rubberyGeometry(frame, 1.0, 500.0);

        // 半径夹到 min(outer.w, outer.h) / 2。
        QCOMPARE(geo.cornerRadius, 18.75);
        QVERIFY(geo.cornerRadius > 0.0);
    }

    void negativeRadiusIsIgnored()
    {
        const QRectF frame(100, 100, 400, 200);
        const RubberyGeometry none = rubberyGeometry(frame, 1.0, 0.0);
        const RubberyGeometry negative = rubberyGeometry(frame, 1.0, -8.0);

        QCOMPARE(negative.materialRadius, 0.0);
        QCOMPARE(negative.cornerRadius, none.cornerRadius);
    }

    void tinyWindowKeepsPositiveScale()
    {
        const QRectF frame(100, 100, 4, 4);
        const RubberyGeometry geo = rubberyGeometry(frame, 1.0, 0.0);

        // 宽度不足两倍 shrink 时收缩被夹到半宽，scaleFactor 保持 0.5 而不是负数。
        QCOMPARE(geo.scaleFactor, 0.5);
        QCOMPARE(geo.scaledFrame, QRectF(101.0, 101.0, 2.0, 2.0));
        QVERIFY(geo.scaleFactor > 0.0);
    }

    void zeroWidthFrameDoesNotDivide()
    {
        const QRectF frame(100, 100, 0, 50);
        const RubberyGeometry geo = rubberyGeometry(frame, 1.0, 0.0);

        // 零宽 frame 不做除法，scaleFactor 保持 1，几何退化为空矩形也不出现 NaN。
        QCOMPARE(geo.scaleFactor, 1.0);
        QCOMPARE(geo.scaledFrame, frame);
        QVERIFY(!qIsNaN(geo.outer.width()));
    }

    void progressIsClamped()
    {
        const QRectF frame(100, 100, 400, 200);
        const RubberyGeometry below = rubberyGeometry(frame, -1.0, 12.0);
        const RubberyGeometry above = rubberyGeometry(frame, 2.0, 12.0);

        QCOMPARE(below.progress, 0.0);
        QCOMPARE(above.progress, 1.0);
        QCOMPARE(below.outer, frame);
        QCOMPARE(above.outer, rubberyGeometry(frame, 1.0, 12.0).outer);
    }

    void fractionalProgressInterpolates()
    {
        const QRectF frame(100, 100, 400, 200);
        const RubberyGeometry geo = rubberyGeometry(frame, 0.5, 12.0);

        // 半程：收缩 2.5px、外扩 5px。
        QCOMPARE(geo.scaleFactor, 0.99375);
        QCOMPARE(geo.scaledFrame.width(), 397.5);
        QCOMPARE(geo.outer.width(), 407.5);
        QCOMPARE(geo.scaledFrame.center(), frame.center());
        QCOMPARE(geo.outer.center(), frame.center());
    }
    void snapRoundsNegativeCoordinates()
    {
        QCOMPARE(rubberySnapDown(-13, 16), -16);
        QCOMPARE(rubberySnapDown(-16, 16), -16);
        QCOMPARE(rubberySnapDown(13, 16), 0);
        QCOMPARE(rubberySnapUp(-13, 16), 0);
        QCOMPARE(rubberySnapUp(32, 16), 32);
        QCOMPARE(rubberySnapUp(33, 16), 48);
    }

    void skirtCaptureRectSnapsToPyramidGrid()
    {
        const QRect capture = rubberySkirtCaptureRect(QRect(100, 100, 400, 200), QRect(0, 0, 1920, 1080));
        QCOMPARE(capture, QRect(32, 32, 544, 336));
    }

    void skirtCaptureRectClampsToScreen()
    {
        const QRect screen(0, 0, 1920, 1080);
        const QRect capture = rubberySkirtCaptureRect(QRect(10, 100, 400, 200), screen);
        QCOMPARE(capture, QRect(0, 32, 480, 336));
    }

    void skirtCapacityCoversCaptureRectAtAnyPhase()
    {
        const RubberyGeometry geometry = rubberyGeometry(QRectF(100, 100, 400, 200), 1.0, 12.0);
        const QRect outer = geometry.outer.toAlignedRect();
        QCOMPARE(outer, QRect(92, 91, 416, 218));

        const QSize capacity = rubberySkirtCapacity(outer, 1.0);
        QCOMPARE(capacity, QSize(560, 368));

        // Any snapping phase of the capture rect fits into the capacity: the
        // capture rect snaps outward to the 16 px grid, so sweeping one full
        // grid period on both axes visits every alignment.
        const QRect screen(0, 0, 4000, 4000);
        int minWidth = capacity.width();
        int maxWidth = 0;
        int minHeight = capacity.height();
        int maxHeight = 0;
        for (int dy = 0; dy < 16; ++dy) {
            for (int dx = 0; dx < 16; ++dx) {
                const QRect capture = rubberySkirtCaptureRect(outer.translated(dx, dy), screen);
                QVERIFY(capacity.width() >= capture.width());
                QVERIFY(capacity.height() >= capture.height());
                minWidth = std::min(minWidth, capture.width());
                maxWidth = std::max(maxWidth, capture.width());
                minHeight = std::min(minHeight, capture.height());
                maxHeight = std::max(maxHeight, capture.height());
            }
        }
        // The sweep has to visit more than one phase, otherwise it proves nothing.
        QVERIFY(minWidth < maxWidth);
        QVERIFY(minHeight < maxHeight);
    }

    void skirtCapacityScalesWithRenderTarget()
    {
        const QRect outer(92, 91, 416, 218);
        QCOMPARE(rubberySkirtCapacity(outer, 2.0), QSize(1120, 736));
        QCOMPARE(rubberySkirtCapacity(outer, 0.0), QSize());
    }

    void skirtCoreRectSitsInsideMaterial()
    {
        const RubberyGeometry geometry = rubberyGeometry(QRectF(100, 100, 400, 200), 1.0, 12.0);
        const QRect core = rubberySkirtCoreRect(geometry, 1.0);

        QCOMPARE(core, QRect(108, 107, 384, 186));
        QVERIFY(geometry.scaledFrame.contains(QRectF(core)));
        QVERIFY(geometry.outer.toAlignedRect().contains(core));
    }

    void skirtCoreRectEmptyForTinyWindow()
    {
        const RubberyGeometry geometry = rubberyGeometry(QRectF(100, 100, 4, 4), 1.0, 0.0);
        QVERIFY(rubberySkirtCoreRect(geometry, 1.0).isEmpty());
    }

    void blurOffsetClampsToRange()
    {
        // 1x 时为 (24 - 2.8) / 6.4 = 3.3125，低于下界/高于上界时夹到 1/16。
        QCOMPARE(rubberyBlurOffset(1.0), 3.3125);
        QCOMPARE(rubberyBlurOffset(0.25), 1.0);
        QCOMPARE(rubberyBlurOffset(5.0), 16.0);
    }

    void blurTextureSizeHalvesAndRoundsUp()
    {
        QCOMPARE(rubberyBlurTextureSize(QSize(960, 768), 1), QSize(960, 768));
        QCOMPARE(rubberyBlurTextureSize(QSize(960, 768), 2), QSize(480, 384));
        QCOMPARE(rubberyBlurTextureSize(QSize(960, 768), 16), QSize(60, 48));
        // 奇数尺寸向上取整，极小尺寸至少 1x1。
        QCOMPARE(rubberyBlurTextureSize(QSize(33, 17), 4), QSize(9, 5));
        QCOMPARE(rubberyBlurTextureSize(QSize(1, 1), 16), QSize(1, 1));
    }

    void skirtCapacityCoversFractionalDpr()
    {
        // outer 宽高都不是 16 的整数倍，覆盖 1.25 / 1.5 分数 DPR。
        const QRect outer(10, 20, 417, 203);
        const QRect screen(0, 0, 4000, 4000);
        for (const qreal scale : {1.25, 1.5}) {
            const QSize capacity = rubberySkirtCapacity(outer, scale);
            QVERIFY(!capacity.isEmpty());
            int minWidth = capacity.width();
            int maxWidth = 0;
            int minHeight = capacity.height();
            int maxHeight = 0;
            for (int dy = 0; dy < 16; ++dy) {
                for (int dx = 0; dx < 16; ++dx) {
                    const QRect capture = rubberySkirtCaptureRect(outer.translated(dx, dy), screen);
                    QVERIFY(capacity.width() >= int(std::ceil(capture.width() * scale)));
                    QVERIFY(capacity.height() >= int(std::ceil(capture.height() * scale)));
                    minWidth = std::min(minWidth, capture.width());
                    maxWidth = std::max(maxWidth, capture.width());
                    minHeight = std::min(minHeight, capture.height());
                    maxHeight = std::max(maxHeight, capture.height());
                }
            }
            QVERIFY(minWidth < maxWidth);
            QVERIFY(minHeight < maxHeight);
        }
        QCOMPARE(rubberySkirtCapacity(outer, 1.25), QSize(720, 448));
        QCOMPARE(rubberySkirtCapacity(outer, 1.5), QSize(864, 528));
    }
};

QTEST_MAIN(RubberyGeometryTest)
#include "test_rubbery_geometry.moc"