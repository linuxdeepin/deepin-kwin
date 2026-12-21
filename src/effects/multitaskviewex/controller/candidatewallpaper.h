/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include <QString>

namespace KWin
{

class EffectScreen;

/**
 * @brief Supplies the candidate wallpaper for a newly created workspace.
 */
class CandidateWallpaper
{
public:
    /**
     * @brief Destroys the candidate wallpaper policy.
     */
    virtual ~CandidateWallpaper() = default;

    /**
     * @brief Returns the candidate wallpaper for a screen.
     * @param screen Screen adding the workspace.
     * @param currentDesktop Current desktop number.
     * @return The candidate wallpaper path.
     */
    virtual QString candidateFor(EffectScreen *screen, int currentDesktop) const = 0;
};

}
