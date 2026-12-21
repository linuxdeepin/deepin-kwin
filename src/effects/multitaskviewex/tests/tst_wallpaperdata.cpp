/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "model/wallpaperdata.h"

#include <QtTest>

using namespace KWin;

class TestWallpaperData : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void compileTimeEndpointsMatchBuild();
    void unusedWallpapersSkipsUsed();
    void parsesWallpaperPolicy();
};

void TestWallpaperData::compileTimeEndpointsMatchBuild()
{
#ifdef BUILD_ON_V25
    QCOMPARE(QLatin1String(WallpaperDBus::appearanceService), QStringLiteral("org.deepin.dde.Appearance1"));
    QCOMPARE(QLatin1String(WallpaperDBus::appearanceObject), QStringLiteral("/org/deepin/dde/Appearance1"));
    QCOMPARE(QLatin1String(WallpaperDBus::appearanceInterface), QStringLiteral("org.deepin.dde.Appearance1"));
#else
    QCOMPARE(QLatin1String(WallpaperDBus::appearanceService), QStringLiteral("com.deepin.daemon.Appearance"));
    QCOMPARE(QLatin1String(WallpaperDBus::appearanceObject), QStringLiteral("/com/deepin/daemon/Appearance"));
    QCOMPARE(QLatin1String(WallpaperDBus::appearanceInterface), QStringLiteral("com.deepin.daemon.Appearance"));
#endif
    QCOMPARE(QLatin1String(fallback_background_name),
             QStringLiteral("file:///usr/share/wallpapers/deepin/desktop.jpg"));
}

void TestWallpaperData::unusedWallpapersSkipsUsed()
{
    const QStringList candidates{
        QStringLiteral("/wallpapers/a.jpg"),
        QStringLiteral("/wallpapers/b.jpg"),
        QStringLiteral("/wallpapers/c.jpg")};
    const QStringList used{QStringLiteral("/wallpapers/b.jpg")};
    const QStringList expected{
        QStringLiteral("/wallpapers/a.jpg"),
        QStringLiteral("/wallpapers/c.jpg")};

    QCOMPARE(unusedWallpapers(candidates, QStringList()), candidates);
    QCOMPARE(unusedWallpapers(candidates, used), expected);
    QCOMPARE(unusedWallpapers(candidates, candidates), QStringList());
    QCOMPARE(unusedWallpapers(QStringList(), used), QStringList());
}

void TestWallpaperData::parsesWallpaperPolicy()
{
    QCOMPARE(wallpaperPolicyFromString(QStringLiteral("random")), WallpaperPolicy::Random);
    QCOMPARE(wallpaperPolicyFromString(QStringLiteral("fixed")), WallpaperPolicy::Fixed);
    QCOMPARE(wallpaperPolicyFromString(QString()), WallpaperPolicy::Fixed);
    QCOMPARE(wallpaperPolicyFromString(QStringLiteral("Unknown")), WallpaperPolicy::Fixed);
}

QTEST_MAIN(TestWallpaperData)
#include "tst_wallpaperdata.moc"
