// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "snowsettings.h"

#include <QTest>

using namespace KWin;

class SnowSettingsTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void levelMapping()
    {
        // 三档就是三个数，必须是固定的，否则“低/中/高”在不同版本间会漂移。
        QCOMPARE(snowParticleCount(LowLevel), 140);
        QCOMPARE(snowParticleCount(MediumLevel), 300);
        QCOMPARE(snowParticleCount(HighLevel), 560);

        QCOMPARE(snowFlakeSize(LowLevel), 6.0);
        QCOMPARE(snowFlakeSize(MediumLevel), 9.0);
        QCOMPARE(snowFlakeSize(HighLevel), 14.0);

        QVERIFY(snowParticleCount(LowLevel) < snowParticleCount(MediumLevel));
        QVERIFY(snowParticleCount(MediumLevel) < snowParticleCount(HighLevel));
        QVERIFY(snowFlakeSize(LowLevel) < snowFlakeSize(MediumLevel));
        QVERIFY(snowFlakeSize(MediumLevel) < snowFlakeSize(HighLevel));
    }

    void unknownLevelFallsBackToMedium()
    {
        // 配置文件里写进 -1、7 或者被别的版本写坏，都不能让特效变成空的或满屏白块。
        QCOMPARE(snowParticleCount(-1), 300);
        QCOMPARE(snowParticleCount(7), 300);
        QCOMPARE(snowFlakeSize(-1), 9.0);
        QCOMPARE(snowFlakeSize(7), 9.0);
    }

    void defaultsAreMedium()
    {
        const SnowSettings settings = defaultSnowSettings();
        QCOMPARE(settings.particleCount, 300);
        QCOMPARE(settings.size, 9.0);
        QCOMPARE(settings.fallSpeed, 76.0);
        QCOMPARE(settings.opacity, 0.9);
    }

    void sanitizeClampsEveryField()
    {
        SnowSettings broken;
        broken.size = 0.0;
        broken.particleCount = 1;
        broken.opacity = 5.0;
        broken.fallSpeed = 0.0;
        broken.rotationSpeed = -1.0;
        broken.mouseWind = -5.0;
        broken.windRadius = 1.0;
        broken.clusterChance = 2.0;
        broken.branchLength = 1.0;
        broken.branchWidth = 0.0;
        broken.glow = 9.0;
        broken.ambientWind = -1000.0;

        const SnowSettings clamped = sanitizeSnowSettings(broken);
        QCOMPARE(clamped.size, 2.0);
        QCOMPARE(clamped.particleCount, 30);
        QCOMPARE(clamped.opacity, 1.0);
        QCOMPARE(clamped.fallSpeed, 15.0);
        QCOMPARE(clamped.rotationSpeed, 0.0);
        QCOMPARE(clamped.mouseWind, 0.0);
        QCOMPARE(clamped.windRadius, 50.0);
        QCOMPARE(clamped.clusterChance, 1.0);
        QCOMPARE(clamped.branchLength, 0.34);
        QCOMPARE(clamped.branchWidth, 0.018);
        QCOMPARE(clamped.glow, 0.8);
        QCOMPARE(clamped.ambientWind, -120.0);

        broken.size = 1e9;
        broken.particleCount = 1e9;
        broken.fallSpeed = 1e9;
        broken.ambientWind = 1e9;
        const SnowSettings upper = sanitizeSnowSettings(broken);
        QCOMPARE(upper.size, 40.0);
        QCOMPARE(upper.particleCount, 1800);
        QCOMPARE(upper.fallSpeed, 190.0);
        QCOMPARE(upper.ambientWind, 120.0);
    }

    void sanitizeKeepsValidValuesUntouched()
    {
        SnowSettings valid;
        valid.size = 14.0;
        valid.particleCount = 560;
        const SnowSettings same = sanitizeSnowSettings(valid);
        QCOMPARE(same.size, 14.0);
        QCOMPARE(same.particleCount, 560);
        QCOMPARE(same.fallSpeed, valid.fallSpeed);
    }

    void particleCountFollowsScreenArea()
    {
        const double fullHd = 1920.0 * 1080.0;
        // 1080p 就是配置值本身。
        QCOMPARE(effectiveParticleCount(300, fullHd), 300);
        // 4K 是四倍面积，粒子数也四倍，视觉密度不变。
        QCOMPARE(effectiveParticleCount(300, fullHd * 4.0), 1200);
        QCOMPARE(effectiveParticleCount(140, fullHd * 4.0), 560);
        // 小屏不会掉到看不见。
        QCOMPARE(effectiveParticleCount(300, 100.0 * 100.0), 30);
        // 面积算不出来时退回配置值。
        QCOMPARE(effectiveParticleCount(300, 0.0), 300);
    }
};

QTEST_GUILESS_MAIN(SnowSettingsTest)

#include "test_snow_settings.moc"
