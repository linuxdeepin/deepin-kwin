/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2022 Xaver Hugl <xaver.hugl@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/
#include "placementtracker.h"
#include "core/output.h"
#include "utils/xcbutils.h"
#include "window.h"
#include "workspace.h"
#include "x11window.h"

namespace KWin
{

namespace
{
QRectF storedGeometry(const Window *window, const QRectF &frameGeometry)
{
    if (const auto x11Window = qobject_cast<const X11Window *>(window)) {
        const QSizeF clientSize = x11Window->clientSize();
        return QRectF(Xcb::toXNative(QRect(frameGeometry.topLeft().toPoint(), QSize(1, 1))).topLeft(),
                      QSizeF(Xcb::toXNative(clientSize.width()), Xcb::toXNative(clientSize.height())));
    }
    return frameGeometry;
}

QRectF appliedGeometry(const Window *window, const QRectF &geometry)
{
    if (qobject_cast<const X11Window *>(window)) {
        const QPointF framePos = Xcb::fromXNative(QRect(geometry.x(), geometry.y(), 1, 1)).topLeft();
        const QSizeF clientSize = QSizeF(Xcb::fromXNative(qRound(geometry.width())),
                                         Xcb::fromXNative(qRound(geometry.height())));
        const QSizeF decoration = window->frameGeometry().size() - window->clientSize();
        return QRectF(framePos, clientSize + decoration);
    }
    return geometry;
}
} // namespace

PlacementTracker::PlacementTracker(Workspace *workspace)
    : m_workspace(workspace)
{
}

PlacementTracker::WindowData PlacementTracker::dataForWindow(Window *window) const
{
    return WindowData{
        .outputUuid = window->moveResizeOutput()->uuid(),
        .geometry = storedGeometry(window, window->moveResizeGeometry()),
        .maximize = window->requestedMaximizeMode(),
        .quickTile = window->quickTileMode(),
        .geometryRestore = storedGeometry(window, window->geometryRestore()),
        .fullscreen = window->isFullScreen(),
        .fullscreenGeometryRestore = storedGeometry(window, window->fullscreenGeometryRestore()),
        .interactiveMoveResizeCount = window->interactiveMoveResizeCount(),
    };
}

void PlacementTracker::add(Window *window)
{
    if (window->isUnmanaged() || window->isAppletPopup() || window->isSpecialWindow()) {
        return;
    }
    connect(window, &Window::frameGeometryChanged, this, &PlacementTracker::saveGeometry);
    connect(window, qOverload<Window *, MaximizeMode, bool>(&Window::clientMaximizedStateChanged), this, &PlacementTracker::saveMaximize);
    connect(window, &Window::quickTileModeChanged, this, &PlacementTracker::saveQuickTile);
    connect(window, &Window::fullScreenChanged, this, &PlacementTracker::saveFullscreen);
    connect(window, &Window::clientFinishUserMovedResized, this, &PlacementTracker::saveInteractionCounter);
    WindowData data = dataForWindow(window);
    m_data[m_currentKey][window] = data;
    m_savedWindows.push_back(window);
}

void PlacementTracker::remove(Window *window)
{
    if (m_savedWindows.contains(window)) {
        disconnect(window, &Window::frameGeometryChanged, this, &PlacementTracker::saveGeometry);
        disconnect(window, qOverload<Window *, MaximizeMode, bool>(&Window::clientMaximizedStateChanged), this, &PlacementTracker::saveMaximize);
        disconnect(window, &Window::quickTileModeChanged, this, &PlacementTracker::saveQuickTile);
        disconnect(window, &Window::fullScreenChanged, this, &PlacementTracker::saveFullscreen);
        disconnect(window, &Window::clientFinishUserMovedResized, this, &PlacementTracker::saveInteractionCounter);
        for (auto &dataMap : m_data) {
            dataMap.remove(window);
        }
        m_savedWindows.removeOne(window);
    }
}

void PlacementTracker::restore(const QString &key, bool restoreX11Windows)
{
    if (key == m_currentKey) {
        return;
    }
    auto &dataMap = m_data[key];
    auto &oldDataMap = m_data[m_currentKey];
    const auto outputs = m_workspace->outputs();

    inhibit();
    for (const auto window : std::as_const(m_savedWindows)) {
        // An X11 client only knows pixels; a change that leaves the native pixel
        // layout untouched (a compositor scale change, or outputs moved around)
        // must not paste back a geometry remembered for another layout, which is
        // typically the one where the window was still on the primary output.
        if (!restoreX11Windows && qobject_cast<X11Window *>(window)) {
            dataMap[window] = dataForWindow(window);
            continue;
        }
        const auto it = dataMap.find(window);
        if (it != dataMap.end()) {
            const WindowData &newData = it.value();

            // don't touch windows where the user intentionally changed their state
            bool restore = window->interactiveMoveResizeCount() == newData.interactiveMoveResizeCount
                && window->requestedMaximizeMode() == newData.maximize
                && window->quickTileMode() == newData.quickTile
                && window->isFullScreen() == newData.fullscreen;
            if (!restore) {
                // the logic above can have false negatives if PlacementTracker changed the window state
                // to prevent that, also restore if the window still has the same state from that
                if (const auto it = m_lastRestoreData.find(window); it != m_lastRestoreData.end()) {
                    restore = window->interactiveMoveResizeCount() == it->interactiveMoveResizeCount
                        && window->requestedMaximizeMode() == it->maximize
                        && window->quickTileMode() == it->quickTile
                        && window->isFullScreen() == it->fullscreen
                        && window->moveResizeOutput()->uuid() == it->outputUuid;
                }
            }
            if (!restore) {
                // restore anyways if the output the window was on got removed
                if (const auto oldData = oldDataMap.find(window); oldData != oldDataMap.end()) {
                    restore = std::none_of(outputs.begin(), outputs.end(), [&oldData](const auto output) {
                        return output->uuid() == oldData->outputUuid;
                    });
                }
            }
            if (restore) {
                window->setFullScreen(false);
                window->setQuickTileMode(QuickTileFlag::None, true);
                window->setMaximize(false, false);
                if (newData.quickTile || newData.maximize) {
                    window->moveResize(appliedGeometry(window, newData.geometryRestore));
                    window->setQuickTileMode(newData.quickTile, true);
                    window->setMaximize(newData.maximize & MaximizeMode::MaximizeVertical, newData.maximize & MaximizeMode::MaximizeHorizontal);
                }
                if (newData.fullscreen && window->isFullScreenable()) {
                    window->moveResize(appliedGeometry(window, newData.fullscreenGeometryRestore));
                    window->setFullScreen(newData.fullscreen);
                }
                if (newData.quickTile || newData.maximize || newData.fullscreen) {
                    // restore geometry isn't necessarily on the output the window was, so explicitly restore it
                    const auto outputIt = std::find_if(outputs.begin(), outputs.end(), [&newData](const auto output) {
                        return output->uuid() == newData.outputUuid;
                    });
                    if (outputIt != outputs.end()) {
                        window->sendToOutput(*outputIt);
                    }
                } else {
                    window->moveResize(appliedGeometry(window, newData.geometry));
                }
                m_lastRestoreData[window] = dataForWindow(window);
            }
        }
        // ensure data in current map is always up to date
        dataMap[window] = dataForWindow(window);
    }
    uninhibit();
    m_currentKey = key;
}

void PlacementTracker::init(const QString &key)
{
    m_currentKey = key;
}

void PlacementTracker::saveGeometry(Window *window)
{
    if (m_inhibitCount == 0) {
        auto &data = m_data[m_currentKey][window];
        data.geometry = storedGeometry(window, window->moveResizeGeometry());
        data.outputUuid = window->moveResizeOutput()->uuid();
    }
}

void PlacementTracker::saveInteractionCounter(Window *window)
{
    if (m_inhibitCount == 0) {
        m_data[m_currentKey][window].interactiveMoveResizeCount = window->interactiveMoveResizeCount();
    }
}

void PlacementTracker::saveMaximize(Window *window, MaximizeMode mode, bool animated)
{
    if (m_inhibitCount == 0) {
        auto &data = m_data[m_currentKey][window];
        data.maximize = mode;
        data.geometryRestore = storedGeometry(window, window->geometryRestore());
    }
}

void PlacementTracker::saveQuickTile()
{
    Window *window = qobject_cast<Window *>(QObject::sender());
    Q_ASSERT(window);
    if (m_inhibitCount == 0) {
        auto &data = m_data[m_currentKey][window];
        data.quickTile = window->quickTileMode();
        data.geometryRestore = storedGeometry(window, window->geometryRestore());
    }
}

void PlacementTracker::saveFullscreen()
{
    Window *window = qobject_cast<Window *>(QObject::sender());
    Q_ASSERT(window);
    if (m_inhibitCount == 0) {
        auto &data = m_data[m_currentKey][window];
        data.fullscreen = window->isFullScreen();
        data.fullscreenGeometryRestore = storedGeometry(window, window->fullscreenGeometryRestore());
    }
}

void PlacementTracker::inhibit()
{
    m_inhibitCount++;
}

void PlacementTracker::uninhibit()
{
    Q_ASSERT(m_inhibitCount > 0);
    m_inhibitCount--;
}
}
