/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "candidatewallpaper.h"

namespace KWin
{

class WallpaperManager;

/**
 * @brief Supplies a random unused candidate wallpaper.
 */
class RandomCandidateWallpaper : public CandidateWallpaper
{
public:
    /**
     * @brief Constructs the random candidate wallpaper policy.
     * @param wallpapers Wallpaper manager used to pick an unused wallpaper.
     */
    explicit RandomCandidateWallpaper(const WallpaperManager *wallpapers);

    /**
     * @brief Returns a random unused wallpaper, falling back to the current screen wallpaper.
     * @param screen Screen adding the workspace.
     * @param currentDesktop Current desktop number used for the fallback.
     * @return The candidate wallpaper path.
     */
    QString candidateFor(EffectScreen *screen, int currentDesktop) const override;

private:
    const WallpaperManager *m_wallpapers = nullptr;
};

}
