/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
    SPDX-License-Identifier: GPL-2.0-or-later
*/
#include "xwaylandcoordinatemapper.h"

#include "main.h"
#include "utils/xcbutils.h"
#include "wayland/display.h"
#include "wayland/subcompositor_interface.h"
#include "wayland/surface_interface.h"
#include "wayland_server.h"
#include "window.h"

#include "qwayland-server-dde-xwayland-coordinate-v1.h"

#include <QPointer>
#include <QTimer>

#include <cmath>
#include <limits>

namespace KWin
{
using namespace KWaylandServer;

class XwaylandCoordinate : public QObject, public QtWaylandServer::dde_xwayland_coordinate_v1
{
public:
    XwaylandCoordinate(QObject *parent, SurfaceInterface *surface, wl_resource *resource)
        : QObject(parent)
        , QtWaylandServer::dde_xwayland_coordinate_v1(resource)
        , m_surface(surface)
    {
        connect(kwinApp(), &Application::xwaylandScaleChanged, this, &XwaylandCoordinate::scheduleUpdate);
        connect(kwinApp(), &Application::x11ConnectionChanged, this, [this] {
            m_x11Available = kwinApp()->x11Connection();
            scheduleUpdate();
        });
        connect(kwinApp(), &Application::x11ConnectionAboutToBeDestroyed, this, [this] {
            m_x11Available = false;
            invalidate();
        });
        connect(waylandServer(), &WaylandServer::windowAdded, this, &XwaylandCoordinate::scheduleUpdate);
        // A subsurface's position is relative to its immediate parent. Observe
        // the complete ancestry, not merely the toplevel's frame geometry.
        for (auto ancestor = surface; ancestor;) {
            connect(ancestor, &SurfaceInterface::mapped, this, &XwaylandCoordinate::scheduleUpdate);
            connect(ancestor, &SurfaceInterface::unmapped, this, &XwaylandCoordinate::scheduleUpdate);
            connect(ancestor, &SurfaceInterface::committed, this, &XwaylandCoordinate::scheduleUpdate);
            connect(ancestor, &QObject::destroyed, this, &XwaylandCoordinate::scheduleUpdate);
            auto sub = ancestor->subSurface();
            if (!sub) {
                break;
            }
            connect(sub, &SubSurfaceInterface::positionChanged, this, &XwaylandCoordinate::scheduleUpdate);
            ancestor = sub->parentSurface();
        }
        m_x11Available = kwinApp()->x11Connection();
    }

private:
    void dde_xwayland_coordinate_v1_destroy(Resource *resource) override
    {
        wl_resource_destroy(resource->handle);
    }

    void dde_xwayland_coordinate_v1_destroy_resource(Resource *) override
    {
        delete this;
    }

    void dde_xwayland_coordinate_v1_set_rectangle(Resource *resource, uint32_t serial, wl_fixed_t x, wl_fixed_t y, wl_fixed_t width, wl_fixed_t height) override
    {
        if (width < 0 || height < 0) {
            wl_resource_post_error(resource->handle, error_invalid_rectangle, "negative rectangle size");
            return;
        }
        m_serial = serial;
        m_rect = QRectF(wl_fixed_to_double(x), wl_fixed_to_double(y), wl_fixed_to_double(width), wl_fixed_to_double(height));
        m_hasRect = true;
        m_forceUpdate = true;
        scheduleUpdate();
    }

    void scheduleUpdate()
    {
        if (!m_pending) {
            m_pending = true;
            QTimer::singleShot(0, this, [this] {
                m_pending = false;
                update();
            });
        }
    }

    void invalidate()
    {
        if (m_hasRect && (m_valid || m_forceUpdate)) {
            send_unavailable(m_serial, ++m_generation);
        }
        m_valid = false;
        m_forceUpdate = false;
    }

    void update()
    {
        if (!m_hasRect) {
            return;
        }
        auto surface = m_surface.data();
        if (!surface || !surface->isMapped() || !m_x11Available) {
            invalidate();
            return;
        }
        QPointF offset;
        while (auto sub = surface->subSurface()) {
            offset += sub->position();
            surface = sub->parentSurface();
            if (!surface) {
                invalidate();
                return;
            }
        }
        Window *window = waylandServer()->findWindow(surface);
        if (!window) {
            invalidate();
            return;
        }
        if (m_window != window) {
            disconnect(m_geometryConnection);
            m_window = window;
            m_geometryConnection = connect(window, &Window::bufferGeometryChanged, this, &XwaylandCoordinate::scheduleUpdate);
        }
        if (window->bufferGeometry().isEmpty()) {
            invalidate();
            return;
        }
        const QRectF global(window->mapFromLocal(offset + m_rect.topLeft()), m_rect.size());
        // Match KWin's X11 geometry conversion, including signed coordinates
        // and rounding. Rendering DPR and physical monitor sizes are irrelevant
        // at this boundary; xwaylandScale is the compositor's authoritative map.
        for (qreal value : {global.x(), global.y(), global.width(), global.height()}) {
            const qreal native = std::round(value * kwinApp()->xwaylandScale());
            if (!std::isfinite(native) || native < std::numeric_limits<int32_t>::min() || native > std::numeric_limits<int32_t>::max()) {
                invalidate();
                return;
            }
        }
        // QRect stores inclusive right/bottom endpoints; avoid overflowing
        // their construction for malformed but individually in-range fields.
        const qint64 right = qint64(std::round(global.x() * kwinApp()->xwaylandScale())) + qint64(std::round(global.width() * kwinApp()->xwaylandScale())) - 1;
        const qint64 bottom = qint64(std::round(global.y() * kwinApp()->xwaylandScale())) + qint64(std::round(global.height() * kwinApp()->xwaylandScale())) - 1;
        if (right < std::numeric_limits<int32_t>::min() || right > std::numeric_limits<int32_t>::max() || bottom < std::numeric_limits<int32_t>::min() || bottom > std::numeric_limits<int32_t>::max()) {
            invalidate();
            return;
        }
        const QRect native = Xcb::toXNative(global);
        const QString displayName = kwinApp()->processStartupEnvironment().value(QStringLiteral("DISPLAY"));
        const uint32_t root = kwinApp()->x11RootWindow();
        if (displayName.isEmpty() || !root) {
            invalidate();
            return;
        }
        if (m_forceUpdate || !m_valid || native != m_lastRect || root != m_lastRoot || displayName != m_lastDisplay) {
            send_mapped(m_serial, ++m_generation, displayName, root, native.x(), native.y(), native.width(), native.height());
            m_lastRect = native;
            m_lastRoot = root;
            m_lastDisplay = displayName;
        }
        m_valid = true;
        m_forceUpdate = false;
    }

    QPointer<SurfaceInterface> m_surface;
    QPointer<Window> m_window;
    QMetaObject::Connection m_geometryConnection;
    QRectF m_rect;
    QRect m_lastRect;
    QString m_lastDisplay;
    uint32_t m_lastRoot = 0;
    uint32_t m_serial = 0;
    uint32_t m_generation = 0;
    bool m_hasRect = false;
    bool m_forceUpdate = false;
    bool m_pending = false;
    bool m_valid = false;
    bool m_x11Available = false;
};

class XwaylandCoordinateManager : public QObject, public QtWaylandServer::dde_xwayland_coordinate_manager_v1
{
public:
    explicit XwaylandCoordinateManager(KWaylandServer::Display *display)
        : QObject(display)
        , QtWaylandServer::dde_xwayland_coordinate_manager_v1(*display, 1)
    {
    }

private:
    void dde_xwayland_coordinate_manager_v1_destroy(Resource *resource) override
    {
        wl_resource_destroy(resource->handle);
    }

    void dde_xwayland_coordinate_manager_v1_get_mapping(Resource *resource, uint32_t id, wl_resource *surfaceResource) override
    {
        auto handle = wl_resource_create(resource->client(), &dde_xwayland_coordinate_v1_interface, 1, id);
        if (!handle) {
            wl_resource_post_no_memory(resource->handle);
            return;
        }
        new XwaylandCoordinate(this, SurfaceInterface::get(surfaceResource), handle);
    }
};

void createXwaylandCoordinateMapper(KWaylandServer::Display *display)
{
    new XwaylandCoordinateManager(display);
}
}
