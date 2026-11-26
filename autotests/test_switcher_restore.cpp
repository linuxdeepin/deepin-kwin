// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "tabbox/switchermoverestore.h"

#include <QTest>

using namespace KWin;

class TestSwitcherRestore : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testUntracked();
    void testPickedAgainKeepsWindow();
    void testNextSwitchRestores_data();
    void testNextSwitchRestores();
    void testExhaustive();
    void testStackingSuccessor();
    void testCenterInArea();
};

void TestSwitcherRestore::testUntracked()
{
    for (const bool nextIsMoved : {false, true}) {
        for (const bool originalAvailable : {false, true}) {
            for (const bool stillOnMoved : {false, true}) {
                SwitcherRestoreState state;
                state.tracking = false;
                state.nextActivateIsMovedWindow = nextIsMoved;
                state.originalOutputAvailable = originalAvailable;
                state.stillOnMovedOutput = stillOnMoved;
                QCOMPARE(evaluateSwitcherRestore(state), SwitcherRestoreAction::Forget);
            }
        }
    }
}

void TestSwitcherRestore::testPickedAgainKeepsWindow()
{
    SwitcherRestoreState state;
    state.tracking = true;
    state.nextActivateIsMovedWindow = true;
    state.originalOutputAvailable = true;
    state.stillOnMovedOutput = true;
    QCOMPARE(evaluateSwitcherRestore(state), SwitcherRestoreAction::Keep);
}

void TestSwitcherRestore::testNextSwitchRestores_data()
{
    QTest::addColumn<bool>("originalOutputAvailable");
    QTest::addColumn<bool>("stillOnMovedOutput");
    QTest::addColumn<int>("expected");

    QTest::newRow("back-to-original-output") << true << true << int(SwitcherRestoreAction::Restore);
    QTest::newRow("original-output-gone") << false << true << int(SwitcherRestoreAction::Forget);
    QTest::newRow("user-moved-away") << true << false << int(SwitcherRestoreAction::Forget);
    QTest::newRow("both-gone") << false << false << int(SwitcherRestoreAction::Forget);
}

void TestSwitcherRestore::testNextSwitchRestores()
{
    QFETCH(bool, originalOutputAvailable);
    QFETCH(bool, stillOnMovedOutput);
    QFETCH(int, expected);

    SwitcherRestoreState state;
    state.tracking = true;
    state.nextActivateIsMovedWindow = false;
    state.originalOutputAvailable = originalOutputAvailable;
    state.stillOnMovedOutput = stillOnMovedOutput;

    QCOMPARE(int(evaluateSwitcherRestore(state)), expected);
}

void TestSwitcherRestore::testExhaustive()
{
    struct Row
    {
        bool tracking;
        bool nextIsMoved;
        bool originalAvailable;
        bool stillOnMoved;
        SwitcherRestoreAction expected;
    };
    const Row rows[] = {
        {false, false, false, false, SwitcherRestoreAction::Forget},
        {false, false, false, true, SwitcherRestoreAction::Forget},
        {false, false, true, false, SwitcherRestoreAction::Forget},
        {false, false, true, true, SwitcherRestoreAction::Forget},
        {false, true, false, false, SwitcherRestoreAction::Forget},
        {false, true, false, true, SwitcherRestoreAction::Forget},
        {false, true, true, false, SwitcherRestoreAction::Forget},
        {false, true, true, true, SwitcherRestoreAction::Forget},
        {true, true, false, false, SwitcherRestoreAction::Keep},
        {true, true, false, true, SwitcherRestoreAction::Keep},
        {true, true, true, false, SwitcherRestoreAction::Keep},
        {true, true, true, true, SwitcherRestoreAction::Keep},
        {true, false, true, true, SwitcherRestoreAction::Restore},
        {true, false, false, true, SwitcherRestoreAction::Forget},
        {true, false, true, false, SwitcherRestoreAction::Forget},
        {true, false, false, false, SwitcherRestoreAction::Forget},
    };

    for (const Row &row : rows) {
        SwitcherRestoreState state;
        state.tracking = row.tracking;
        state.nextActivateIsMovedWindow = row.nextIsMoved;
        state.originalOutputAvailable = row.originalAvailable;
        state.stillOnMovedOutput = row.stillOnMoved;
        QCOMPARE(evaluateSwitcherRestore(state), row.expected);
    }
}

void TestSwitcherRestore::testStackingSuccessor()
{
    QCOMPARE(stackingSuccessorIndex(-1, 5), -1);
    QCOMPARE(stackingSuccessorIndex(0, 0), -1);
    QCOMPARE(stackingSuccessorIndex(0, 1), -1);
    QCOMPARE(stackingSuccessorIndex(4, 5), -1);
    QCOMPARE(stackingSuccessorIndex(5, 5), -1);
    QCOMPARE(stackingSuccessorIndex(0, 5), 1);
    QCOMPARE(stackingSuccessorIndex(3, 5), 4);

    for (int count = 1; count <= 8; ++count) {
        for (int index = 0; index < count; ++index) {
            const int successor = stackingSuccessorIndex(index, count);
            if (index + 1 == count) {
                QCOMPARE(successor, -1);
            } else {
                QCOMPARE(successor, index + 1);
                QVERIFY(successor > index);
                QVERIFY(successor < count);
            }
        }
    }
}

void TestSwitcherRestore::testCenterInArea()
{
    const QRectF area(1920, 0, 3840, 2160);
    const QRectF frame(4140, 1853, 1402, 883);
    const QRectF centered = centeredInArea(area, frame);
    QCOMPARE(centered.x(), 3139.0);
    QCOMPARE(centered.y(), 638.5);
    QCOMPARE(centered.width(), 1402.0);
    QCOMPARE(centered.height(), 883.0);

    const QRectF elsewhere = centeredInArea(area, QRectF(0, 1607, 1402, 883));
    QCOMPARE(elsewhere, centered);

    QCOMPARE(centeredInArea(area, area), area);

    const QRectF oversized(0, 0, 5000, 3000);
    const QRectF centeredOversized = centeredInArea(area, oversized);
    QCOMPARE(centeredOversized.width(), 5000.0);
    QCOMPARE(centeredOversized.height(), 3000.0);
    QCOMPARE(centeredOversized.center().x(), area.center().x());
    QCOMPARE(centeredOversized.center().y(), area.center().y());
    QVERIFY(centeredOversized.left() < area.left());
    QVERIFY(centeredOversized.right() > area.right());

    for (const QSizeF size : {QSizeF(1, 1), QSizeF(640, 480), QSizeF(1402, 883), QSizeF(1920, 1034), QSizeF(3840, 2160)}) {
        const QRectF result = centeredInArea(area, QRectF(QPointF(-9999, 9999), size));
        QCOMPARE(result.width(), size.width());
        QCOMPARE(result.height(), size.height());
        QCOMPARE(result.center().x(), area.center().x());
        QCOMPARE(result.center().y(), area.center().y());
        QVERIFY(area.contains(result));
    }
}

QTEST_GUILESS_MAIN(TestSwitcherRestore)
#include "test_switcher_restore.moc"
