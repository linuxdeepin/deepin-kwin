// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QPointF>
#include <QRectF>
#include <QVector>

namespace KWin
{

/**
 * 组合里的一片雪花：相对组合质心的偏移、自身朝向、局部自转与尺寸系数。
 */
struct Snowflake {
    qreal offsetX = 0.0;
    qreal offsetY = 0.0;
    qreal angle = 0.0;
    qreal spin = 0.0;
    qreal scale = 0.7;
};

/**
 * 一个下落粒子，可以是一整片，也可以是 2~4 片黏连成的组合。
 */
struct Particle {
    qreal x = 0.0;
    qreal y = 0.0;
    qreal vx = 0.0;
    qreal vy = 0.0;
    // 个体下落基准速度（已乘上随机系数）。
    qreal fallSpeed = 0.0;
    // 个体横向漂移。
    qreal drift = 0.0;
    // 组合整体旋转。
    qreal rotation = 0.0;
    qreal rotationSpeed = 0.0;
    // 横向摆动。
    qreal swayFrequency = 0.0;
    qreal swayPhase = 0.0;
    // 透明度与尺寸（逻辑像素）。
    qreal alpha = 0.7;
    qreal size = 6.0;
    QVector<Snowflake> flakes;
};

/**
 * 鼠标风场：鼠标移动方向决定风向，鼠标位置决定影响范围。
 */
class WindField
{
public:
    // 鼠标移动到新位置。
    void updateCursor(const QPointF &position, qreal radius);
    // 鼠标停下后风力按指数衰减。
    void decay(qreal dt);

    QPointF direction() const;
    // 二维高斯权重：距离 0 为 1，R 处约 0.607，2R 约 0.135。
    qreal influence(const QPointF &point) const;

private:
    QPointF m_direction;
    QPointF m_cursor;
    QPointF m_lastCursor;
    qreal m_radius = 190.0;
    bool m_haveCursor = false;
};

/**
 * 单个粒子的运动一步：目标速度由下落、漂移、环境横风与鼠标风场合成，
 * 当前速度以 1-e^{-k*dt} 的方式向目标速度逼近（一阶惯性）。
 */
struct WindSample {
    QPointF direction;
    qreal strength = 210.0;
    qreal influence = 0.0;
};

void updateMovement(Particle &particle, qreal dt, qreal elapsed, qreal breeze, const WindSample &wind,
                    qreal rotationSpeed, const QRectF &bounds);

// 目标速度，便于单测直接断言合成结果。
QPointF targetVelocity(const Particle &particle, qreal elapsed, qreal breeze, const WindSample &wind);

// 是否已经落出屏幕（由调用方重生）。
bool isOutside(const Particle &particle, const QRectF &bounds);

} // namespace KWin
