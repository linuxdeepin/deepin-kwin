// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "snowflake.h"

#include <algorithm>
#include <cmath>

namespace KWin
{

namespace
{
// 纵向摆动：速度幅值（逻辑像素/秒）与时间系数。
constexpr qreal SwayAmplitude = 7.0;
constexpr qreal SwayTimeScale = 0.7;
// 速度向目标速度逼近的一阶惯性系数。
constexpr qreal VelocityInertia = 2.6;
// 垂直风只有水平风的 22%，避免上下晃鼠标把雪花甩上去。
constexpr qreal VerticalWindShare = 0.22;
// 鼠标停止后风的衰减系数，半衰期约 0.42 秒。
constexpr qreal WindDecay = 1.65;
constexpr qreal WindSmoothing = 0.72;
} // namespace

void WindField::updateCursor(const QPointF &position, qreal radius)
{
    m_radius = std::max(radius, 1.0);
    if (m_haveCursor) {
        const QPointF delta = position - m_lastCursor;
        const qreal length = std::hypot(delta.x(), delta.y());
        if (length > 0.5) {
            m_direction = m_direction * (1.0 - WindSmoothing) + (delta / length) * WindSmoothing;
        }
    }
    m_lastCursor = position;
    m_cursor = position;
    m_haveCursor = true;
}

void WindField::decay(qreal dt)
{
    m_direction *= std::exp(-WindDecay * dt);
}

QPointF WindField::direction() const
{
    return m_direction;
}

qreal WindField::influence(const QPointF &point) const
{
    const QPointF delta = point - m_cursor;
    const qreal squared = delta.x() * delta.x() + delta.y() * delta.y();
    return std::exp(-squared / (2.0 * m_radius * m_radius));
}

QPointF targetVelocity(const Particle &particle, qreal elapsed, qreal breeze, const WindSample &wind)
{
    const qreal sway = std::sin(elapsed * SwayTimeScale * particle.swayFrequency + particle.swayPhase) * SwayAmplitude;
    const qreal push = wind.strength * wind.influence;
    const qreal vx = particle.drift + breeze + sway + wind.direction.x() * push;
    const qreal vy = particle.fallSpeed + wind.direction.y() * push * VerticalWindShare;
    return QPointF(vx, std::max(vy, particle.fallSpeed * 0.05));
}

void updateMovement(Particle &particle, qreal dt, qreal elapsed, qreal breeze, const WindSample &wind,
                    qreal rotationSpeed, const QRectF &bounds)
{
    Q_UNUSED(bounds)

    const QPointF target = targetVelocity(particle, elapsed, breeze, wind);
    const qreal blend = 1.0 - std::exp(-VelocityInertia * dt);
    particle.vx += (target.x() - particle.vx) * blend;
    particle.vy += (target.y() - particle.vy) * blend;

    particle.x += particle.vx * dt;
    particle.y += particle.vy * dt;

    particle.rotation += particle.rotationSpeed * rotationSpeed * dt;
    for (Snowflake &flake : particle.flakes) {
        flake.angle += flake.spin * dt;
    }
}

bool isOutside(const Particle &particle, const QRectF &bounds)
{
    return particle.y - particle.size * 2.0 > bounds.bottom();
}

} // namespace KWin
