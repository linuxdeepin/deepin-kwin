/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "xwaylandsocket.h"

#include <QCoreApplication>
#include <QFile>
#include <QScopeGuard>
#include <QtTest>

using namespace KWin;

static int freeDisplayNumber()
{
    for (int display = 40; display < 100; ++display) {
        if (!QFile::exists(QStringLiteral("/tmp/.X%1-lock").arg(display))
            && !QFile::exists(QStringLiteral("/tmp/.X11-unix/X%1").arg(display))) {
            return display;
        }
    }
    return -1;
}

class TestXwaylandDisplay : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void testDisplayNumber_data();
    void testDisplayNumber();
    void testPreferredDisplayUsed();
    void testOccupiedPreferredDisplayFallsBack();
};

void TestXwaylandDisplay::testDisplayNumber_data()
{
    QTest::addColumn<QString>("name");
    QTest::addColumn<int>("expected");
    QTest::newRow("display 0") << QStringLiteral(":0") << 0;
    QTest::newRow("display 5") << QStringLiteral(":5") << 5;
    QTest::newRow("display 99") << QStringLiteral(":99") << 99;
    QTest::newRow("display 100") << QStringLiteral(":100") << 100;
    QTest::newRow("display 65535") << QStringLiteral(":65535") << 65535;
    QTest::newRow("out of range") << QStringLiteral(":65536") << -1;
    QTest::newRow("screen suffix") << QStringLiteral(":1.0") << -1;
    QTest::newRow("missing colon") << QStringLiteral("5") << -1;
    QTest::newRow("empty number") << QStringLiteral(":") << -1;
    QTest::newRow("empty") << QString() << -1;
    QTest::newRow("text") << QStringLiteral(":abc") << -1;
    QTest::newRow("negative") << QStringLiteral(":-1") << -1;
    QTest::newRow("sign") << QStringLiteral(":+5") << -1;
}

void TestXwaylandDisplay::testDisplayNumber()
{
    QFETCH(QString, name);
    QFETCH(int, expected);
    QCOMPARE(xwaylandDisplayNumber(name), expected);
}

void TestXwaylandDisplay::testPreferredDisplayUsed()
{
    const int preferred = freeDisplayNumber();
    QVERIFY(preferred >= 0);
    XwaylandSocket socket(XwaylandSocket::OperationMode::CloseFdsOnExec, preferred);
    QVERIFY(socket.isValid());
    QCOMPARE(socket.display(), preferred);
    QCOMPARE(socket.name(), QStringLiteral(":%1").arg(preferred));
}

void TestXwaylandDisplay::testOccupiedPreferredDisplayFallsBack()
{
    const int occupied = freeDisplayNumber();
    QVERIFY(occupied >= 0);
    const QString lockPath = QStringLiteral("/tmp/.X%1-lock").arg(occupied);
    QFile lock(lockPath);
    QVERIFY(lock.open(QFile::WriteOnly | QFile::Truncate));
    lock.write(QByteArray::number(QCoreApplication::applicationPid()) + '\n');
    lock.close();
    auto cleanup = qScopeGuard([&lockPath]() {
        QFile::remove(lockPath);
    });
    XwaylandSocket socket(XwaylandSocket::OperationMode::CloseFdsOnExec, occupied);
    QVERIFY(socket.isValid());
    QVERIFY(socket.display() != occupied);
}

QTEST_GUILESS_MAIN(TestXwaylandDisplay)

#include "test_xwayland_display.moc"
