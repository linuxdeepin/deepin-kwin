/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

namespace KWin
{

/**
 * @brief Tracks the hand-over between an ending view session and the next one.
 *
 * Releasing a session unpins wallpapers and drops the window items, which cannot happen inside the
 * paint pass, so the exit hands the release to the next frame. Whether that deferred release still
 * applies is owned here instead of by a bare flag in the controller.
 */
struct SessionLifecycle
{
    bool teardownPending = false;

    /// A session took ownership of the views from here on.
    void sessionStarted()
    {
        teardownPending = false;
    }

    /// The session left and its release is handed to the next paint pass.
    void requestTeardown()
    {
        teardownPending = true;
    }

    /**
     * @brief Takes the deferred release when it may run now.
     *
     * The pending release belongs to the session that asked for it. A view reopened before the next
     * paint pass leaves it stale, and running it would release the fresh session instead: its window
     * items would be dropped while the cells keep painting, leaving bare covers behind.
     * @param running Whether a session is running.
     * @return true when the caller has to release the session, exactly once per request.
     */
    bool takeTeardown(bool running)
    {
        if (!teardownPending || running) {
            return false;
        }
        teardownPending = false;
        return true;
    }
};

}
