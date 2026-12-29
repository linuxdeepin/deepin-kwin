/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "animation/visualnode.h"
#include "model/windowitem.h"

#include <QRectF>

namespace KWin
{

class EffectWindow;

inline constexpr qreal kHoverOutlineExpand = 3.0;
inline constexpr qreal kHoverOutlineWidth = 4.0;

struct WindowNode
{
    VisualNode interp;
    Animation overlayTimeline;
    qreal overlayFrom = 0.0;
    qreal overlayTarget = 0.0;
    qreal overlay = 0.0;

    EffectWindow *window = nullptr;
    QRectF source;
    int cellIndex = -1;
    bool retiring = false;

    /**
     * @brief Starts a transition toward a new geometry and opacity.
     * @param r Target rectangle.
     * @param opacity Target opacity.
     * @param durationMs Transition duration in milliseconds.
     * @param easing Easing curve.
     */
    void setTarget(const QRectF &r, qreal opacity, int durationMs, Easing easing)
    {
        interp.setTarget(VisualState{r.x(), r.y(), r.width(), r.height(), opacity}, durationMs, easing);
    }

    /**
     * @brief Completes the running geometry and overlay transitions at their targets.
     */
    void finish()
    {
        interp.finish();
        if (overlayTimeline.running()) {
            overlayFrom = overlayTarget;
            overlay = overlayTarget;
            overlayTimeline.reset();
        }
    }

    /**
     * @brief Jumps immediately to a visual state without animating.
     * @param s State to snap to.
     */
    void snap(const VisualState &s)
    {
        interp.snap(s);
    }

    /**
     * @brief Starts a transition of the overlay (button) opacity.
     * @param alpha Target overlay alpha.
     * @param durationMs Transition duration in milliseconds; zero snaps immediately.
     * @param easing Easing curve.
     */
    void setOverlayTarget(qreal alpha, int durationMs, Easing easing)
    {
        if (durationMs <= 0) {
            overlayFrom = alpha;
            overlayTarget = alpha;
            overlay = alpha;
            overlayTimeline.reset();
            return;
        }
        if (qFuzzyCompare(overlayTarget, alpha)) {
            return;
        }
        overlayFrom = overlay;
        overlayTarget = alpha;
        overlayTimeline.configure(durationMs, easing);
        overlayTimeline.start();
    }

    /**
     * @brief Advances the overlay transition by a frame delta.
     * @param dtMs Elapsed time in milliseconds.
     */
    void advanceOverlay(int dtMs)
    {
        if (!overlayTimeline.running()) {
            return;
        }
        overlayTimeline.advance(dtMs);
        overlay = overlayFrom + (overlayTarget - overlayFrom) * overlayTimeline.value();
        if (overlayTimeline.done()) {
            overlay = overlayTarget;
        }
    }

    /**
     * @brief Advances both the geometry and the overlay transitions.
     * @param dtMs Elapsed time in milliseconds.
     */
    void advance(int dtMs)
    {
        interp.advance(dtMs);
        advanceOverlay(dtMs);
    }

    /**
     * @brief Tests whether the geometry transition is running.
     * @return True while the geometry is animating.
     */
    bool animating() const
    {
        return interp.animating();
    }

    /**
     * @brief Tests whether the overlay transition is running.
     * @return True while the overlay is animating.
     */
    bool overlayAnimating() const
    {
        return overlayTimeline.running();
    }

    /**
     * @brief Returns the current window rectangle.
     * @return The current geometry.
     */
    QRectF rect() const
    {
        return interp.rect();
    }

    /**
     * @brief Returns the rectangle the node is animating toward.
     * @return The target rectangle.
     */
    QRectF targetRect() const
    {
        return QRectF(interp.to.x, interp.to.y, interp.to.w, interp.to.h);
    }

    /**
     * @brief Returns the current window opacity.
     * @return The current opacity.
     */
    qreal opacity() const
    {
        return interp.cur.opacity;
    }

    /**
     * @brief Returns the current overlay opacity.
     * @return The current overlay alpha.
     */
    qreal overlayOpacity() const
    {
        return overlay;
    }

    /**
     * @brief Returns the window rectangle expanded for the overlay outline.
     * @param s Scale factor.
     * @return The outline rectangle.
     */
    QRectF overlayRect(qreal s = 1.0) const
    {
        return rect().adjusted(-kHoverOutlineExpand * s, -kHoverOutlineExpand * s,
                               kHoverOutlineExpand * s, kHoverOutlineExpand * s);
    }

    /**
     * @brief Returns the close button rectangle for the window.
     * @param s Scale factor.
     * @return The close button rectangle.
     */
    QRectF closeButtonRect(qreal s = 1.0) const
    {
        return windowCloseButtonRect(rect(), s);
    }

    /**
     * @brief Returns the "move to top" button rectangle for the window.
     * @param s Scale factor.
     * @return The top button rectangle.
     */
    QRectF topButtonRect(qreal s = 1.0) const
    {
        return windowTopButtonRect(rect(), s);
    }
};

}
