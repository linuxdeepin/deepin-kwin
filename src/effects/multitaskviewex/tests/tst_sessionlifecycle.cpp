/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "model/sessionlifecycle.h"

#include <QTest>

using namespace KWin;

class SessionLifecycleTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void releasesAClosedSessionOnce();
    void keepsASessionOpenedAfterAnExit();
    void keepsThePendingReleaseUntilTheViewIsClosed();
    void releasesTheSessionOfASecondClose();
};

void SessionLifecycleTest::releasesAClosedSessionOnce()
{
    SessionLifecycle session;
    session.sessionStarted();
    session.requestTeardown();

    QVERIFY(session.takeTeardown(false));
    QVERIFY(!session.takeTeardown(false));
}

// 复现：点任务栏图标关掉视图后，那次转发的点击又把视图打开；此时上一轮排队的释放不能砸在新会话上，
// 否则新会话的窗口条目会被清空，格子里只剩封面。
void SessionLifecycleTest::keepsASessionOpenedAfterAnExit()
{
    SessionLifecycle session;
    session.sessionStarted();
    session.requestTeardown();
    session.sessionStarted();

    QVERIFY(!session.takeTeardown(true));
}

void SessionLifecycleTest::keepsThePendingReleaseUntilTheViewIsClosed()
{
    SessionLifecycle session;
    session.requestTeardown();

    QVERIFY(!session.takeTeardown(true));
    QVERIFY(session.takeTeardown(false));
}

void SessionLifecycleTest::releasesTheSessionOfASecondClose()
{
    SessionLifecycle session;
    session.sessionStarted();
    session.requestTeardown();
    session.sessionStarted();
    session.requestTeardown();

    QVERIFY(session.takeTeardown(false));
}

QTEST_MAIN(SessionLifecycleTest)
#include "tst_sessionlifecycle.moc"
