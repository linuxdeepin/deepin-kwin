// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "halogeometry.h"

#include <QMarginsF>
#include <QTest>

using namespace KWin;

class HaloGeometryTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void extentAndRings()
    {
        const QRect frame(300, 300, 200, 100);
        const QRect screen(0, 0, 1920, 1080);
        const HaloGeometry geo = haloGeometry(frame, screen, 0.0);

        QCOMPARE(geo.haloRect, QRect(100, 100, 600, 500));
        // frame 在 haloRect 内挖空后剩下的四条带：上、下、左、右各一条，字面量写死。
        QRegion expectedOuter;
        expectedOuter |= QRect(100, 100, 600, 200); // 上带 y=100..299
        expectedOuter |= QRect(100, 400, 600, 200); // 下带 y=400..599
        expectedOuter |= QRect(100, 300, 200, 100); // 左带 x=100..299
        expectedOuter |= QRect(500, 300, 200, 100); // 右带 x=500..699
        QCOMPARE(geo.outerRing, expectedOuter);
        // radius 0 时不加四角块，ring 就是外圈。
        QCOMPARE(geo.ring, geo.outerRing);
        QVERIFY(geo.outerRing.intersected(QRegion(frame)).isEmpty());
        QVERIFY(geo.ring.contains(QRect(100, 100, 10, 10)));
        QVERIFY(!geo.ring.contains(frame.center()));
    }

    void cornerBlocks()
    {
        const QRect frame(300, 300, 200, 100);
        const QRect screen(0, 0, 1920, 1080);
        const HaloGeometry geo = haloGeometry(frame, screen, 12.4);

        // ceil(12.4) = 13，四角各 13x13 块并回 ring。
        const int corner = 13;
        QRegion expected;
        expected |= QRect(100, 100, 600, 200); // 上带 y=100..299
        expected |= QRect(100, 400, 600, 200); // 下带 y=400..599
        expected |= QRect(100, 300, 200, 100); // 左带 x=100..299
        expected |= QRect(500, 300, 200, 100); // 右带 x=500..699
        expected |= QRect(300, 300, corner, corner);
        expected |= QRect(487, 300, corner, corner);
        expected |= QRect(300, 387, corner, corner);
        expected |= QRect(487, 387, corner, corner);
        QCOMPARE(geo.ring, expected);
        QVERIFY(geo.ring.contains(QRect(300, 300, corner, corner)));
        QVERIFY(!geo.ring.contains(QRect(300 + corner, 300 + corner, 5, 5)));
    }

    void radiusClampedToHalfSide()
    {
        const QRect frame(10, 10, 40, 20);
        const QRect screen(0, 0, 400, 400);
        const HaloGeometry clamped = haloGeometry(frame, screen, 500.0);
        const HaloGeometry maxed = haloGeometry(frame, screen, 10.0);

        // 半径夹到 min(w,h)/2 = 10。
        QCOMPARE(clamped.ring, maxed.ring);
        QVERIFY(clamped.ring.contains(QRect(10, 10, 10, 10)));
        QVERIFY(clamped.ring.contains(QRect(40, 10, 10, 10)));
        QVERIFY(clamped.ring.contains(QRect(10, 20, 10, 10)));
        QVERIFY(clamped.ring.contains(QRect(40, 20, 10, 10)));
        QVERIFY(!clamped.ring.contains(QRect(20, 15, 5, 5)));
    }

    void negativeRadiusIsIgnored()
    {
        const QRect frame(300, 300, 200, 100);
        const QRect screen(0, 0, 1920, 1080);
        const HaloGeometry none = haloGeometry(frame, screen, 0.0);
        const HaloGeometry negative = haloGeometry(frame, screen, -8.0);

        QCOMPARE(negative.ring, none.ring);
    }

    void clippedByScreenEdges()
    {
        const QRect frame(1900, 100, 200, 100);
        const QRect screen(0, 0, 1920, 1080);
        const HaloGeometry geo = haloGeometry(frame, screen, 10.0);

        // frame 为 (1900,100,200,100)：向外扩 200 后被屏幕右边界 1919 裁到 220 宽、下边界内不限。
        QCOMPARE(geo.haloRect, QRect(1700, 0, 220, 400));
        // 未裁剪的扩展是 (1700,-100,600,500)，与裁剪结果不同，且三个区域都落在屏幕内。
        QVERIFY(geo.haloRect != frame.adjusted(-200, -200, 200, 200));
        QVERIFY((QRegion(geo.haloRect) - QRegion(screen)).isEmpty());
        QVERIFY((geo.outerRing - QRegion(screen)).isEmpty());
        QVERIFY((geo.ring - QRegion(screen)).isEmpty());
        // 屏幕外的外圈点不应出现在 ring 中（例如 (1960,300) 在未裁剪外圈内、但在屏幕右边界外）。
        QVERIFY(!geo.ring.contains(QPoint(1960, 300)));
        QVERIFY(geo.ring.contains(QPoint(1800, 50)));
        // 左侧两个角块在屏幕内保留；右侧两个角块起点在 2090，落到屏幕外被裁掉。
        QVERIFY(geo.ring.contains(QRect(1900, 100, 10, 10)));
        QVERIFY(geo.ring.contains(QRect(1900, 190, 10, 10)));
        QVERIFY(!geo.ring.contains(QRect(2090, 100, 10, 10)));
    }

    void screenOriginNotZero()
    {
        // 副屏在左侧：screenRect 原点为负。
        const QRect frame(-500, 100, 200, 100);
        const QRect screen(-1920, 0, 1920, 1080);
        const HaloGeometry geo = haloGeometry(frame, screen, 0.0);

        // 未裁剪扩展 (-700,-100,600,500)，顶部被屏幕 y=0 裁掉，左右仍在屏幕内。
        QCOMPARE(geo.haloRect, QRect(-700, 0, 600, 400));
        QVERIFY((geo.ring - QRegion(screen)).isEmpty());
        QVERIFY(geo.ring.contains(QPoint(-700, 0)));
        QVERIFY(!geo.ring.contains(QPoint(-400, 150))); // frame 内部挖空
        QVERIFY(geo.ring.contains(QPoint(-101, 399)));
    }

    void frameBeyondScreenLeftTop()
    {
        // frame 越过屏幕上边和左边：只有屏幕内的部分参与运算。
        const QRect frame(-100, -50, 200, 100);
        const QRect screen(0, 0, 1920, 1080);
        const HaloGeometry geo = haloGeometry(frame, screen, 0.0);

        // 未裁剪扩展 (-300,-250,600,500)，裁剪后只剩屏幕内 (0,0,300,250)。
        QCOMPARE(geo.haloRect, QRect(0, 0, 300, 250));
        // frame 在屏幕内占 x=0..99, y=0..49，挖空后是 L 形，只含屏幕内坐标。
        QCOMPARE(geo.outerRing, QRegion(QRect(0, 0, 300, 250)) - QRegion(QRect(0, 0, 100, 50)));
        QCOMPARE(geo.ring, geo.outerRing);
        QVERIFY((geo.ring - QRegion(screen)).isEmpty());
        QVERIFY(!geo.ring.contains(QPoint(50, 25)));
        QVERIFY(geo.ring.contains(QPoint(50, 200)));
        QVERIFY(geo.ring.contains(QPoint(250, 25)));
    }

    void offscreenWindowHasEmptyRings()
    {
        const QRect frame(5000, 100, 200, 100);
        const QRect screen(0, 0, 1920, 1080);
        const HaloGeometry geo = haloGeometry(frame, screen, 10.0);

        QVERIFY(geo.haloRect.isEmpty());
        QVERIFY(geo.outerRing.isEmpty());
        QVERIFY(geo.ring.isEmpty());
    }

    void emptyFrameRectHasNoCornerBlocks()
    {
        const QRect frame;
        const QRect screen(0, 0, 1920, 1080);
        const HaloGeometry geo = haloGeometry(frame, screen, 10.0);

        // 空 frame (0,0,0,0) 扩 200 后被屏幕裁到 (0,0,200,200)，没有四角块可加，ring 就是被屏幕裁过的外圈。
        QCOMPARE(geo.haloRect, QRect(0, 0, 200, 200));
        QCOMPARE(geo.outerRing, QRegion(QRect(0, 0, 200, 200)));
        QCOMPARE(geo.ring, geo.outerRing);
        QVERIFY(screen.contains(geo.haloRect));
        QVERIFY(screen.contains(geo.ring.boundingRect()));
    }

    void visibleFrameFromExtents()
    {
        const QRectF frame(100, 100, 200, 100);

        // 受管窗口：frameGeometry() 已折算过客户端自绘外框边距，即使传入非零 extents 也原样返回。
        QCOMPARE(haloVisibleFrame(frame, true, QMarginsF(10, 10, 10, 10)), frame);

        // override-redirect 窗口：按 extents 的四边缩进 (10,20,30,40) 后为 (110,120) 宽 160 高 40。
        QCOMPARE(haloVisibleFrame(frame, false, QMarginsF(10, 20, 30, 40)), QRectF(110, 120, 160, 40));

        // 左右各缩进 150 已超出 frame 宽度 200，缩完为空，回退到整个 frame。
        QCOMPARE(haloVisibleFrame(frame, false, QMarginsF(150, 0, 150, 0)), frame);

        // 上下各缩进 60 已超出 frame 高度 100，缩完为空，回退到整个 frame。
        QCOMPARE(haloVisibleFrame(frame, false, QMarginsF(0, 60, 0, 60)), frame);

        // 负 extents 不夹紧：当前行为是可见区域向外扩，左边 -10 使 x 变为 90、宽变为 210（异常客户端的负边距按外扩处理，不夹紧）。
        QCOMPARE(haloVisibleFrame(frame, false, QMarginsF(-10, 0, 0, 0)), QRectF(90, 100, 210, 100));
    }
};

QTEST_GUILESS_MAIN(HaloGeometryTest)

#include "test_halo_geometry.moc"
