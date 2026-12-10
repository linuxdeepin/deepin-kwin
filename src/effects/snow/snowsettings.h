// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QtGlobal>

namespace KWin
{

struct SnowSettings {
    double size = 9.0;
    double fallSpeed = 76.0;
    double rotationSpeed = 0.65;
    double opacity = 0.9;
    double branchLength = 0.22;
    double branchWidth = 0.045;
    double glow = 0.22;
    double ambientWind = 8.0;
    double mouseWind = 210.0;
    double windRadius = 190.0;
    double clusterChance = 0.28;
    int particleCount = 300;
};

// 数量与尺寸只暴露三档：数值藏在 snowParticleCount()/snowFlakeSize() 里，
// 免得用户把半径调到 1px 看不见、或调到 40px 满屏白块。
enum SnowLevel {
    LowLevel = 0,
    MediumLevel = 1,
    HighLevel = 2,
};

SnowSettings defaultSnowSettings();

// 1080p 屏幕上的粒子数：低 140 / 中 300 / 高 560；越界一律按中档。
int snowParticleCount(int level);

// 雪花逻辑半径：低 6 / 中 9 / 高 14 像素；越界一律按中档。
double snowFlakeSize(int level);

// 把读到的值收进可用区间：配置文件被手改成 0、负数或离谱大小时，着色器和几何都不能崩。
SnowSettings sanitizeSnowSettings(const SnowSettings &settings);

// 粒子数按屏幕逻辑面积换算，保证 1080p 与 4K 的视觉密度一致。
int effectiveParticleCount(int configuredCount, double fieldArea);

} // namespace KWin
