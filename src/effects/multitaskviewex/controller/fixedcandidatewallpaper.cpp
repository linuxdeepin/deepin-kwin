/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "fixedcandidatewallpaper.h"
#include "wallpapermanager.h"

namespace KWin
{

FixedCandidateWallpaper::FixedCandidateWallpaper(const WallpaperManager *wallpapers)
    : m_wallpapers(wallpapers)
{
}

QString FixedCandidateWallpaper::candidateFor(EffectScreen *screen, [[maybe_unused]] int currentDesktop) const
{
    return m_wallpapers->clearPath(1, screen);
}

}
