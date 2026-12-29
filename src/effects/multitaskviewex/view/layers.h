/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include <QPointF>
#include <QRectF>
#include <QVector>

#include <array>

namespace KWin
{

enum class SceneLayer {
    Background = 0,
    Cells = 5,
    Windows = 10,
    WindowIcons = 12,
    Hint = 15,
    Bar = 60,
    Overlay = 70,
    Ghost = 100,
};

/**
 * @brief Returns the z value of a scene layer.
 * @param layer Scene layer.
 * @return The layer z ordering value.
 */
inline constexpr int layerZ(SceneLayer layer)
{
    return static_cast<int>(layer);
}

/**
 * @brief Returns the scene layers ordered back to front.
 * @return The layer order used for painting.
 */
inline constexpr std::array<SceneLayer, 8> sceneLayerOrder()
{
    return {SceneLayer::Background, SceneLayer::Cells, SceneLayer::Windows,
            SceneLayer::WindowIcons, SceneLayer::Hint, SceneLayer::Bar,
            SceneLayer::Overlay, SceneLayer::Ghost};
}

enum class WindowLayer {
    Desktop,
    Normal,
    Dock,
    Skip,
};

/**
 * @brief Classifies a window into a paint layer.
 * @param isDesktop Whether the window is a desktop.
 * @param isDock Whether the window is a dock.
 * @param isNotification Whether the window is a notification.
 * @param isOutline Whether the window is an outline.
 * @return The window layer the window belongs to.
 */
inline WindowLayer windowLayerOf(bool isDesktop, bool isDock, bool isNotification, bool isOutline)
{
    if (isDesktop) {
        return WindowLayer::Desktop;
    }
    if (isDock) {
        return WindowLayer::Dock;
    }
    if (isNotification || isOutline) {
        return WindowLayer::Skip;
    }
    return WindowLayer::Normal;
}

/**
 * @brief Tests whether a point lies inside any dock area.
 * @param dockAreas Dock rectangles.
 * @param pos Point to test.
 * @return True when the point is inside a dock area.
 */
inline bool pointerBelongsToDock(const QVector<QRectF> &dockAreas, const QPointF &pos)
{
    for (const QRectF &r : dockAreas) {
        if (r.contains(pos)) {
            return true;
        }
    }
    return false;
}

/**
 * @brief Tests whether a mouse button triggers a dock click.
 * @param button Mouse button to test.
 * @return True when the button exits the view on a dock click, that is, the
 *         left or the right one. The middle button and every other button are
 *         ignored.
 */
inline bool isDockClickButton(Qt::MouseButton button)
{
    return button == Qt::LeftButton || button == Qt::RightButton;
}

/**
 * @brief Tests whether a button release completes a dock click.
 * @param pressButton Button recorded when the pointer was pressed on a dock target.
 * @param releaseButton Button of the release event.
 * @param sameScreen Whether the release happened on the screen that received the press.
 * @param releaseOnTarget Whether the release happened on a dock passthrough target.
 * @return True when the view must exit for the dock click.
 */
inline bool isDockClickRelease(Qt::MouseButton pressButton, Qt::MouseButton releaseButton, bool sameScreen, bool releaseOnTarget)
{
    return pressButton != Qt::NoButton && pressButton == releaseButton && sameScreen && releaseOnTarget
        && isDockClickButton(pressButton);
}

/**
 * @brief Tests whether window properties describe a dock preview window.
 * @param managed Whether the window is managed by the window manager.
 * @param tooltip Whether the window has the tooltip window type.
 * @return True when the window is an unmanaged tooltip window.
 */
inline bool isDockPreviewWindowProperties(bool managed, bool tooltip)
{
    return !managed && tooltip;
}

/**
 * @brief Tests whether the view can hand pointer input over to a dock target.
 * @param running Whether the view is running.
 * @param captureSuspended Whether capture input suspension is active.
 * @param exiting Whether the view is exiting.
 * @param alreadyHandoff Whether the view already handed pointer input over.
 * @param viewGestureActive Whether a view press/drag gesture owns the pointer sequence.
 * @return True when pointer interception may be released to the target.
 */
inline bool shouldEnterPointerHandoff(bool running, bool captureSuspended, bool exiting,
                                      bool alreadyHandoff, bool viewGestureActive)
{
    return running && !captureSuspended && !exiting && !alreadyHandoff && !viewGestureActive;
}

/**
 * @brief Tests whether a pointer press should become a dock click record.
 * @param firstPress Whether this is the first pressed button in the sequence.
 * @param targetHit Whether the pointer is on a dock target.
 * @param button Pressed mouse button.
 * @return True when the press starts a recordable dock click sequence.
 */
inline bool shouldRecordDockPress(bool firstPress, bool targetHit, Qt::MouseButton button)
{
    return firstPress && targetHit && isDockClickButton(button);
}

/**
 * @brief Tests whether leaving a dock target should schedule restoring interception.
 * @param handoff Whether pointer handoff is active.
 * @param scheduled Whether a leave restore is already scheduled.
 * @param running Whether the view is running.
 * @param captureSuspended Whether capture input suspension is active.
 * @param buttonsHeld Whether any mouse button is still pressed.
 * @param targetHit Whether the pointer still hits a dock target.
 * @return True when a delayed leave restore should be scheduled.
 */
inline bool shouldSchedulePointerHandoffLeave(bool handoff, bool scheduled, bool running,
                                              bool captureSuspended, bool buttonsHeld, bool targetHit)
{
    return handoff && !scheduled && running && !captureSuspended && !buttonsHeld && !targetHit;
}

}
