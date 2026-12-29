/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include <algorithm>
#include <cmath>

namespace KWin
{

inline constexpr int kDefaultMaxWorkspaces = 6;

inline constexpr int kDefaultWorkspaceMoveDurationMs = 400;
inline constexpr int kDefaultWindowChangeDurationMs = 300;
inline constexpr int kDefaultViewEnterDurationMs = 400;

inline constexpr double kDefaultAnimationSpeedMultiplier = 1.0;

inline constexpr double kMinAnimationSpeedMultiplier = 0.1;
inline constexpr double kMaxAnimationSpeedMultiplier = 5.0;

inline constexpr int kMinAnimationDurationMs = 16;

inline constexpr int kBarEnterFadeMs = 100;
inline constexpr int kOutgoingSlideMs = 300;
inline constexpr int kWindowQuickMs = 120;
inline constexpr int kOverlayFadeMs = 120;
inline constexpr int kGhostSnapMs = 400;
inline constexpr int kBarReorderDragMs = 150;

struct MotionOptions
{
    int workspaceMoveDurationMs = kDefaultWorkspaceMoveDurationMs;
    int windowChangeDurationMs = kDefaultWindowChangeDurationMs;
    int viewEnterDurationMs = kDefaultViewEnterDurationMs;
    double animationSpeedMultiplier = kDefaultAnimationSpeedMultiplier;
    bool motionEnabled = true;
};

/**
 * @brief Clamps a speed multiplier into the supported range.
 * @param multiplier Requested speed multiplier.
 * @return The multiplier clamped to [kMinAnimationSpeedMultiplier, kMaxAnimationSpeedMultiplier].
 */
inline double clampAnimationSpeedMultiplier(double multiplier)
{
    return std::clamp(multiplier, kMinAnimationSpeedMultiplier, kMaxAnimationSpeedMultiplier);
}

/**
 * @brief Resolves a base duration under a speed multiplier.
 * @param baseMs Base duration in milliseconds.
 * @param multiplier Speed multiplier; a higher value means a faster (shorter) animation.
 * @return The scaled duration in milliseconds, clamped to at least kMinAnimationDurationMs.
 */
inline int resolveMs(int baseMs, double multiplier)
{
    const double clamped = clampAnimationSpeedMultiplier(multiplier);
    const int scaled = int(std::lround(double(baseMs) / clamped));
    return std::max(kMinAnimationDurationMs, scaled);
}

/**
 * @brief Resolves a base duration under the motion switch and speed multiplier.
 * @param options Motion options including the motion switch.
 * @param baseMs Base duration in milliseconds.
 * @return 0 when motion is disabled, otherwise the resolved duration in milliseconds.
 */
inline int resolveMs(const MotionOptions &options, int baseMs)
{
    if (!options.motionEnabled) {
        return 0;
    }
    return resolveMs(baseMs, options.animationSpeedMultiplier);
}

/**
 * @brief Resolves whether motion is enabled from kwinrc switches and compositor state.
 * @param wayland Whether the session runs on Wayland.
 * @param completeOpenGL Whether the compositor effect type is OpenGLComplete.
 * @param motionEffect Value of the MultitaskViewMotionEffect switch.
 * @param windowAnimation Value of the window_animation switch.
 * @return True when animations are allowed under these settings.
 */
inline bool resolveMotionEnabled(bool wayland, bool completeOpenGL, bool motionEffect, bool windowAnimation)
{
    if (!motionEffect) {
        return false;
    }
    return wayland || (completeOpenGL && windowAnimation);
}

}
