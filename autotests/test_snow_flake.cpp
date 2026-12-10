// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "../src/effects/snow/snowflake.h"
#include "../src/effects/snow/snowsettings.h"

#include <QPointF>
#include <QRectF>
#include <QTest>

#include <cmath>

using namespace KWin;

namespace
{
constexpr qreal Tolerance = 1e-6;

Particle makeParticle(qreal x, qreal y, qreal fallSpeed = 80.0)
{
    Particle particle;
    particle.x = x;
    particle.y = y;
    particle.fallSpeed = fallSpeed;
    particle.vy = fallSpeed;
    particle.drift = 0.0;
    particle.swayFrequency = 0.0;
    particle.swayPhase = 0.0;
    particle.rotationSpeed = 0.0;
    particle.size = 6.0;
    Snowflake flake;
    flake.scale = 0.73;
    particle.flakes.append(flake);
    return particle;
}

WindSample noWind()
{
    WindSample sample;
    sample.direction = QPointF(0.0, 0.0);
    sample.strength = 210.0;
    sample.influence = 0.0;
    return sample;
}

const QRectF field(0.0, 0.0, 1280.0, 720.0);
} // namespace

class SnowFlakeTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void fallsDownAtItsOwnSpeed();
    void neverDriftsUpwards();
    void windInfluenceFollowsGaussian();
    void windDirectionFollowsCursor();
    void windDirectionIsSmoothed();
    void windDecaysWhenCursorStops();
    void verticalWindIsWeakerThanHorizontal();
    void velocityApproachesTargetGradually();
    void rotationAndSpinAdvance();
    void leavesTheScreenBelow();
    void settingsAreClamped();
    void particleCountFollowsScreenArea();
};

void SnowFlakeTest::fallsDownAtItsOwnSpeed()
{
    Particle particle = makeParticle(100.0, 100.0, 80.0);
    for (int i = 0; i < 100; ++i) {
        updateMovement(particle, 0.01, i * 0.01, 0.0, noWind(), 1.0, field);
    }
    QVERIFY(std::abs(particle.y - 180.0) < 1.0);
    QVERIFY(std::abs(particle.x - 100.0) < Tolerance);
}

void SnowFlakeTest::neverDriftsUpwards()
{
    // 风从下往上狂吹，垂直分量也只有 22%，加上下限保护，雪花不会倒着升。
    Particle particle = makeParticle(100.0, 400.0, 48.0);
    WindSample sample;
    sample.direction = QPointF(0.0, -1.0);
    sample.strength = 480.0;
    sample.influence = 1.0;

    qreal previous = particle.y;
    for (int i = 0; i < 300; ++i) {
        updateMovement(particle, 0.016, i * 0.016, 0.0, sample, 1.0, field);
        QVERIFY(particle.y >= previous - Tolerance);
        previous = particle.y;
    }

    // 下限是按个体下落速度的比例给的，所以取配置允许的最小速度（sanitize 的下限 15）再压一遍：
    // 风力最大时仍必须严格下落，否则就是「被吹上去」。
    Particle slow = makeParticle(100.0, 400.0, 15.0);
    previous = slow.y;
    for (int i = 0; i < 300; ++i) {
        updateMovement(slow, 0.016, i * 0.016, 0.0, sample, 1.0, field);
        QVERIFY(slow.y > previous);
        previous = slow.y;
    }
}

void SnowFlakeTest::windInfluenceFollowsGaussian()
{
    WindField field2;
    field2.updateCursor(QPointF(500.0, 500.0), 190.0);

    QVERIFY(std::abs(field2.influence(QPointF(500.0, 500.0)) - 1.0) < 1e-9);
    QVERIFY(std::abs(field2.influence(QPointF(690.0, 500.0)) - 0.6065) < 1e-3);
    QVERIFY(std::abs(field2.influence(QPointF(880.0, 500.0)) - 0.1353) < 1e-3);
    QVERIFY(std::abs(field2.influence(QPointF(1070.0, 500.0)) - 0.0111) < 1e-3);
}

void SnowFlakeTest::windDirectionFollowsCursor()
{
    WindField wind;
    wind.updateCursor(QPointF(100.0, 100.0), 190.0);
    wind.updateCursor(QPointF(140.0, 100.0), 190.0);

    QVERIFY(std::abs(wind.direction().x() - 0.72) < 1e-9);
    QVERIFY(std::abs(wind.direction().y()) < 1e-9);
}

void SnowFlakeTest::windDirectionIsSmoothed()
{
    WindField wind;
    wind.updateCursor(QPointF(100.0, 100.0), 190.0);
    wind.updateCursor(QPointF(200.0, 100.0), 190.0);
    // 突然改向上移动，风向不会立刻跳到正上方，而是保留 28% 的旧方向。
    wind.updateCursor(QPointF(200.0, 60.0), 190.0);

    QVERIFY(std::abs(wind.direction().x() - 0.72 * 0.28) < 1e-9);
    QVERIFY(std::abs(wind.direction().y() + 0.72) < 1e-9);
}

void SnowFlakeTest::windDecaysWhenCursorStops()
{
    WindField wind;
    wind.updateCursor(QPointF(100.0, 100.0), 190.0);
    wind.updateCursor(QPointF(200.0, 100.0), 190.0);
    const qreal start = wind.direction().x();

    wind.decay(0.42);
    QVERIFY(std::abs(wind.direction().x() - start * 0.5) < 0.01);

    wind.decay(0.42);
    QVERIFY(wind.direction().x() < start * 0.6);
}

void SnowFlakeTest::verticalWindIsWeakerThanHorizontal()
{
    Particle particle = makeParticle(100.0, 100.0, 100.0);
    WindSample sample;
    sample.direction = QPointF(0.6, 0.8);
    sample.strength = 200.0;
    sample.influence = 0.5;

    const QPointF target = targetVelocity(particle, 0.0, 0.0, sample);
    const qreal horizontalPush = target.x();
    const qreal verticalPush = target.y() - particle.fallSpeed;

    QVERIFY(std::abs(horizontalPush - 60.0) < 1e-6);
    QVERIFY(std::abs(verticalPush - 80.0 * 0.22) < 1e-6);
}

void SnowFlakeTest::velocityApproachesTargetGradually()
{
    Particle particle = makeParticle(100.0, 100.0, 100.0);
    WindSample sample;
    sample.direction = QPointF(1.0, 0.0);
    sample.strength = 210.0;
    sample.influence = 1.0;

    const QPointF target = targetVelocity(particle, 0.0, 0.0, sample);
    updateMovement(particle, 0.016, 0.0, 0.0, sample, 1.0, field);

    // 一阶惯性：一帧之后速度只走了一部分，不会立刻等于目标速度。
    QVERIFY(particle.vx > 0.0);
    QVERIFY(particle.vx < target.x() * 0.1);
}

void SnowFlakeTest::rotationAndSpinAdvance()
{
    Particle particle = makeParticle(100.0, 100.0);
    particle.rotationSpeed = 1.0;
    particle.flakes[0].spin = 0.09;

    updateMovement(particle, 0.5, 0.0, 0.0, noWind(), 0.65, field);

    QVERIFY(std::abs(particle.rotation - 0.325) < 1e-9);
    QVERIFY(std::abs(particle.flakes.at(0).angle - 0.045) < 1e-9);
}

void SnowFlakeTest::leavesTheScreenBelow()
{
    Particle particle = makeParticle(100.0, 700.0, 100.0);
    QVERIFY(!isOutside(particle, field));
    particle.y = field.bottom() + particle.size * 2.0 + 1.0;
    QVERIFY(isOutside(particle, field));
}

void SnowFlakeTest::settingsAreClamped()
{
    SnowSettings wild;
    wild.size = -5.0;
    wild.fallSpeed = 1e6;
    wild.opacity = 2.0;
    wild.particleCount = 100000;
    wild.clusterChance = -1.0;
    wild.windRadius = 0.0;

    const SnowSettings safe = sanitizeSnowSettings(wild);
    QCOMPARE(safe.size, 2.0);
    QCOMPARE(safe.fallSpeed, 190.0);
    QCOMPARE(safe.opacity, 1.0);
    QCOMPARE(safe.particleCount, 1800);
    QCOMPARE(safe.clusterChance, 0.0);
    QCOMPARE(safe.windRadius, 50.0);

    // 默认值必须原样通过，配置正确时不能被改掉。
    const SnowSettings untouched = sanitizeSnowSettings(defaultSnowSettings());
    QCOMPARE(untouched.size, defaultSnowSettings().size);
    QCOMPARE(untouched.particleCount, defaultSnowSettings().particleCount);
}

void SnowFlakeTest::particleCountFollowsScreenArea()
{
    // 1080p 是基准：配置值原样使用。
    QCOMPARE(effectiveParticleCount(300, 1920.0 * 1080.0), 300);
    // 4K 面积是 4 倍，粒子数也要 4 倍，视觉密度才不变。
    QCOMPARE(effectiveParticleCount(300, 3840.0 * 2160.0), 1200);
    QCOMPARE(effectiveParticleCount(560, 3840.0 * 2160.0), 1800);
    // 更小的屏按比例变少，但不低于下限。
    QCOMPARE(effectiveParticleCount(300, 1280.0 * 720.0), 133);
    QCOMPARE(effectiveParticleCount(10, 1280.0 * 720.0), 30);

    QCOMPARE(snowParticleCount(LowLevel), 140);
    QCOMPARE(snowParticleCount(MediumLevel), 300);
    QCOMPARE(snowParticleCount(HighLevel), 560);
    QCOMPARE(snowParticleCount(9), 300);
    QCOMPARE(snowParticleCount(-1), 300);
    QCOMPARE(snowFlakeSize(LowLevel), 6.0);
    QCOMPARE(snowFlakeSize(MediumLevel), 9.0);
    QCOMPARE(snowFlakeSize(HighLevel), 14.0);
    QCOMPARE(snowFlakeSize(9), 9.0);
    QVERIFY(snowParticleCount(HighLevel) > snowParticleCount(MediumLevel));
    QVERIFY(snowParticleCount(MediumLevel) > snowParticleCount(LowLevel));
    QVERIFY(snowFlakeSize(HighLevel) > snowFlakeSize(MediumLevel));
    QVERIFY(snowFlakeSize(MediumLevel) > snowFlakeSize(LowLevel));
}

QTEST_GUILESS_MAIN(SnowFlakeTest)
#include "test_snow_flake.moc"
