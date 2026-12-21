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
 * @brief Supplies the fixed candidate wallpaper of a screen.
 */
class FixedCandidateWallpaper : public CandidateWallpaper
{
public:
    /**
     * @brief Constructs the fixed candidate wallpaper policy.
     * @param wallpapers Wallpaper manager used to look up the screen wallpaper.
     */
    explicit FixedCandidateWallpaper(const WallpaperManager *wallpapers);

    /**
     * @brief Returns the fixed wallpaper of the screen.
     * @param screen Screen adding the workspace.
     * @param currentDesktop Current desktop number, ignored by this policy.
     * @return The candidate wallpaper path.
     */
    QString candidateFor(EffectScreen *screen, int currentDesktop) const override;

private:
    const WallpaperManager *m_wallpapers = nullptr;
};

}
