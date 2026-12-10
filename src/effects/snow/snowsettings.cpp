// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "snowsettings.h"

#include <algorithm>
#include <cmath>

namespace KWin
{

namespace
{
// 1080p 逻辑面积的像素数：粒子数与它成正比，换屏幕不改密度。
constexpr double ReferenceArea = 1920.0 * 1080.0;
// 高密度 4K 屏会算到 2000 片以上，这里只防配置被改成极端值。
constexpr int MaxParticleCount = 1800;
} // namespace

SnowSettings defaultSnowSettings()
{
    return SnowSettings();
}

int snowParticleCount(int level)
{
    switch (level) {
    case LowLevel:
        return 140;
    case HighLevel:
        return 560;
    case MediumLevel:
    default:
        return 300;
    }
}

double snowFlakeSize(int level)
{
    switch (level) {
    case LowLevel:
        return 6.0;
    case HighLevel:
        return 14.0;
    case MediumLevel:
    default:
        return 9.0;
    }
}

SnowSettings sanitizeSnowSettings(const SnowSettings &settings)
{
    SnowSettings result = settings;

    result.size = std::clamp(result.size, 2.0, 40.0);
    result.fallSpeed = std::clamp(result.fallSpeed, 15.0, 190.0);
    result.rotationSpeed = std::clamp(result.rotationSpeed, 0.0, 2.5);
    result.opacity = std::clamp(result.opacity, 0.0, 1.0);
    result.branchLength = std::clamp(result.branchLength, 0.08, 0.34);
    result.branchWidth = std::clamp(result.branchWidth, 0.018, 0.085);
    result.glow = std::clamp(result.glow, 0.0, 0.8);
    result.ambientWind = std::clamp(result.ambientWind, -120.0, 120.0);
    result.mouseWind = std::clamp(result.mouseWind, 0.0, 480.0);
    result.windRadius = std::clamp(result.windRadius, 50.0, 480.0);
    result.clusterChance = std::clamp(result.clusterChance, 0.0, 1.0);
    result.particleCount = std::clamp(result.particleCount, 30, MaxParticleCount);

    return result;
}

int effectiveParticleCount(int configuredCount, double fieldArea)
{
    if (!(fieldArea > 0.0)) {
        return std::max(configuredCount, 0);
    }
    const double scaled = double(configuredCount) * fieldArea / ReferenceArea;
    return std::clamp(int(std::lround(scaled)), 30, MaxParticleCount);
}

} // namespace KWin
