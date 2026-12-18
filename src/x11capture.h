/* SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd. */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once

#include "x11eventfilter.h"

#include <QSet>
#include <QSize>

#include <epoxy/glx.h>
#include <fixx11h.h>

namespace KWin
{
class GLFramebuffer;

// Publishes compositor frames to XServer, which owns the protection registry and capture snapshot.
class X11Capture : public X11EventFilter
{
public:
    X11Capture();
    ~X11Capture() override;
    bool isEnabled() const
    {
        return m_registered;
    }
    bool isProtected(xcb_window_t window) const
    {
        return m_protected.contains(window);
    }
    bool hasProtection() const
    {
        return !m_protected.isEmpty();
    }
    bool isCurrent() const;
    bool event(xcb_generic_event_t *event) override;
    // Desktop GPU handles need live frames while protection is off too.
    bool needsFrame(bool protectionActive) const
    {
        return m_consumers > 0 && (protectionActive || m_captureActive || m_desktopProxies);
    }
    void publish(GLFramebuffer *framebuffer, bool protectionActive);

private:
    bool updateState(bool registering);
    bool createBuffer(const QSize &size);
    void destroyBuffer();
    Display *m_display = nullptr;
    GLXFBConfig m_config = nullptr;
    xcb_window_t m_window = XCB_WINDOW_NONE;
    xcb_atom_t m_stateAtom = XCB_ATOM_NONE;
    xcb_pixmap_t m_pixmap = XCB_PIXMAP_NONE;
    GLXPixmap m_drawable = 0;
    QSize m_size;
    uint32_t m_generation = 0;
    uint32_t m_consumers = 0;
    uint32_t m_desktopProxies = 0;
    bool m_captureActive = false;
    QSet<xcb_window_t> m_protected;
    bool m_registered = false;
};
}
