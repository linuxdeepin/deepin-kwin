/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "randomcandidatewallpaper.h"
#include "wallpapermanager.h"

namespace KWin
{

RandomCandidateWallpaper::RandomCandidateWallpaper(const WallpaperManager *wallpapers)
    : m_wallpapers(wallpapers)
{
}

QString RandomCandidateWallpaper::candidateFor(EffectScreen *screen, int currentDesktop) const
{
    const QString unused = m_wallpapers->randomUnusedPath();
    return unused.isEmpty() ? m_wallpapers->clearPath(currentDesktop, screen) : unused;
}

}
