/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include <QHash>
#include <QVariant>

namespace KWin
{

class EffectWindow;
struct ScreenView;

/**
 * @brief Applies and restores the window roles used while the view is active.
 *
 * The view applies the configured window corner radius and forces scissoring so the
 * scaled window contents stay inside their cell. The previous role values are
 * remembered per window and restored when the window leaves the view.
 */
class WindowRoles
{
public:
    /**
     * @brief Applies the view roles to every window of a screen view.
     * @param view Screen view whose windows are shown.
     */
    void apply(ScreenView &view);

    /**
     * @brief Applies the corner radius and scissor roles to every tracked window.
     * @param radius Scaled window corner radius.
     */
    void applyRadius(qreal radius);

    /**
     * @brief Refreshes the saved original roles after a native radius change.
     */
    void refreshOriginalRoles();

    /**
     * @brief Restores the roles of a window.
     * @param w Window whose roles are restored.
     */
    void restore(EffectWindow &w);

    /**
     * @brief Restores the roles of every tracked window and forgets saved values.
     */
    void restoreAll();

    /**
     * @brief Forgets the saved roles of a deleted window.
     * @param w Deleted window.
     */
    void forget(EffectWindow &w);

    /**
     * @brief Forgets every saved role value.
     */
    void clear();

private:
    void applyTo(EffectWindow &w, qreal radius);

    QHash<EffectWindow *, QVariant> m_savedRadius;
    QHash<EffectWindow *, bool> m_savedScissor;
};

}
