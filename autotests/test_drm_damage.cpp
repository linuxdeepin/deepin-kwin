/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2026 KWin contributors

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "drm_damage.h"

#include <QTest>

using namespace KWin;

class DrmDamageTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void testEmpty();
    void testSingleRect();
    void testMultipleRects();
};

void DrmDamageTest::testEmpty()
{
    QVERIFY(damageToRects(QRegion()).isEmpty());
}

void DrmDamageTest::testSingleRect()
{
    const auto rects = damageToRects(QRegion(10, 20, 100, 50));
    QCOMPARE(rects.size(), 1);
    QCOMPARE(rects[0].x1, 10);
    QCOMPARE(rects[0].y1, 20);
    QCOMPARE(rects[0].x2, 110);
    QCOMPARE(rects[0].y2, 70);
}

void DrmDamageTest::testMultipleRects()
{
    QRegion region(0, 0, 10, 10);
    region += QRegion(50, 60, 20, 30);

    const auto rects = damageToRects(region);
    QCOMPARE(rects.size(), 2);
    QCOMPARE(rects[0].x1, 0);
    QCOMPARE(rects[0].y1, 0);
    QCOMPARE(rects[0].x2, 10);
    QCOMPARE(rects[0].y2, 10);
    QCOMPARE(rects[1].x1, 50);
    QCOMPARE(rects[1].y1, 60);
    QCOMPARE(rects[1].x2, 70);
    QCOMPARE(rects[1].y2, 90);
}

QTEST_APPLESS_MAIN(DrmDamageTest)

#include "test_drm_damage.moc"
