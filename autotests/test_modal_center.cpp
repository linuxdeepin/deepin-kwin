/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "window.h"

#include <QtTest>

using namespace KWin;

class TestModalCenter : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void testCenterOnParent();
    void testParentMoved();
    void testFractionalParentCenter();
    void testClampGeometryToArea_data();
    void testClampGeometryToArea();
    void testShouldCenterModalOnParent_data();
    void testShouldCenterModalOnParent();
};

void TestModalCenter::testCenterOnParent()
{
    const QRectF parent(100, 200, 800, 600);
    const QRectF dialog(0, 0, 400, 300);
    const QRectF centered = Window::centeredGeometryOnParent(parent, dialog);
    QCOMPARE(centered, QRectF(300, 350, 400, 300));
    QCOMPARE(centered.size(), dialog.size());
    QCOMPARE(centered.center(), parent.center());
    QCOMPARE(Window::centeredGeometryOnParent(parent, centered), centered);
}

void TestModalCenter::testParentMoved()
{
    const QRectF parent(1000, 500, 800, 600);
    const QRectF dialog(300, 350, 400, 300);
    QCOMPARE(Window::centeredGeometryOnParent(parent, dialog), QRectF(1200, 650, 400, 300));
}

void TestModalCenter::testFractionalParentCenter()
{
    const QRectF parent(0, 0, 1921, 1081);
    const QRectF dialog(0, 0, 400, 300);
    // Half pixel centers are snapped to whole pixels so the client and the compositor
    // agree on the position.
    QCOMPARE(Window::centeredGeometryOnParent(parent, dialog), QRectF(761, 391, 400, 300));
}

void TestModalCenter::testClampGeometryToArea_data()
{
    QTest::addColumn<QRectF>("geometry");
    QTest::addColumn<QRectF>("area");
    QTest::addColumn<QRectF>("expected");

    const QRectF area(0, 0, 1920, 1080);
    QTest::newRow("inside") << QRectF(100, 100, 400, 300) << area << QRectF(100, 100, 400, 300);
    QTest::newRow("off right") << QRectF(1160, 250, 800, 700) << area << QRectF(1120, 250, 800, 700);
    QTest::newRow("off left") << QRectF(-50, 100, 400, 300) << area << QRectF(0, 100, 400, 300);
    QTest::newRow("off bottom") << QRectF(100, 900, 400, 300) << area << QRectF(100, 780, 400, 300);
    QTest::newRow("off top") << QRectF(100, -20, 400, 300) << area << QRectF(100, 0, 400, 300);
    QTest::newRow("larger than area") << QRectF(50, 60, 2000, 1200) << area << QRectF(0, 0, 2000, 1200);
    QTest::newRow("invalid area") << QRectF(100, 100, 400, 300) << QRectF() << QRectF(100, 100, 400, 300);
}

void TestModalCenter::testClampGeometryToArea()
{
    QFETCH(QRectF, geometry);
    QFETCH(QRectF, area);
    QFETCH(QRectF, expected);
    QCOMPARE(Window::clampGeometryToArea(geometry, area), expected);
}

void TestModalCenter::testShouldCenterModalOnParent_data()
{
    QTest::addColumn<bool>("featureEnabled");
    QTest::addColumn<bool>("modal");
    QTest::addColumn<bool>("fullScreen");
    QTest::addColumn<bool>("requestedFullScreen");
    QTest::addColumn<bool>("maximizeRequested");
    QTest::addColumn<bool>("quickTiled");
    QTest::addColumn<bool>("hasParent");
    QTest::addColumn<bool>("expected");

    QTest::newRow("active") << true << true << false << false << false << false << true << true;
    QTest::newRow("switch off") << false << true << false << false << false << false << true << false;
    QTest::newRow("not modal") << true << false << false << false << false << false << true << false;
    QTest::newRow("fullscreen") << true << true << true << false << false << false << true << false;
    QTest::newRow("requested fullscreen") << true << true << false << true << false << false << true << false;
    QTest::newRow("maximize requested") << true << true << false << false << true << false << true << false;
    QTest::newRow("quick tiled") << true << true << false << false << false << true << true << false;
    QTest::newRow("no parent") << true << true << false << false << false << false << false << false;
}

void TestModalCenter::testShouldCenterModalOnParent()
{
    QFETCH(bool, featureEnabled);
    QFETCH(bool, modal);
    QFETCH(bool, fullScreen);
    QFETCH(bool, requestedFullScreen);
    QFETCH(bool, maximizeRequested);
    QFETCH(bool, quickTiled);
    QFETCH(bool, hasParent);
    QFETCH(bool, expected);

    QCOMPARE(Window::shouldCenterModalOnParent(featureEnabled, modal, fullScreen, requestedFullScreen, maximizeRequested, quickTiled, hasParent), expected);
}

QTEST_GUILESS_MAIN(TestModalCenter)
#include "test_modal_center.moc"
