/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2015 Martin Gräßlin <mgraesslin@kde.org>
    SPDX-FileCopyrightText: 2019 Vlad Zahorodnii <vlad.zahorodnii@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/
#include "window.h"
#include "core/outputbackend.h"
#include "eglhelpers.h"

#include "internalwindow.h"
#include "screen.h"

#include <logging.h>

#include <QOpenGLFramebufferObject>
#include <QScreen>
#include <qpa/qwindowsysteminterface.h>

namespace KWin
{
namespace QPA
{
static quint32 s_windowId = 0;

Window::Window(QWindow *window)
    : QPlatformWindow(window)
    , m_eglDisplay(kwinApp()->outputBackend()->sceneEglDisplay())
    , m_windowId(++s_windowId)
    , m_scale(kwinApp()->devicePixelRatio())
{
    handleScreenChanged(window->screen());
    // QPlatformWindow is not a QObject in Qt 5.  The QWindow can outlive this
    // platform window, so it is not a safe context object; the QObject member
    // dies with us instead, and the handle is disconnected explicitly in the
    // destructor before unmap() can emit further screen changes.
    m_screenChangedConnection = QObject::connect(window, &QWindow::screenChanged, &m_connectionContext, [this](QScreen *screen) {
        handleScreenChanged(screen);
    });
}

Window::~Window()
{
    if (m_screenChangedConnection) {
        QObject::disconnect(m_screenChangedConnection);
        m_screenChangedConnection = QMetaObject::Connection();
    }
    if (m_screenScaleConnection) {
        QObject::disconnect(m_screenScaleConnection);
        m_screenScaleConnection = QMetaObject::Connection();
    }
    unmap();
}

void Window::setVisible(bool visible)
{
    if (visible) {
        map();
    } else {
        unmap();
    }

    QPlatformWindow::setVisible(visible);
}

QSurfaceFormat Window::format() const
{
    return m_format;
}

void Window::requestActivateWindow()
{
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QWindowSystemInterface::handleWindowActivated(window());
#else
    QWindowSystemInterface::handleFocusWindowChanged(window());
#endif
}

void Window::setGeometry(const QRect &rect)
{
    const QRect oldGeometry = geometry();
    QPlatformWindow::setGeometry(rect);

    if (window()->isVisible() && rect.isValid()) {
        const QSize nativeSize = rect.size() * devicePixelRatio();
        if (m_contentFBO) {
            if (m_contentFBO->size() != nativeSize) {
                m_resized = true;
            }
        }
        QWindowSystemInterface::handleGeometryChange(window(), geometry());
    }

    if (isExposed() && oldGeometry.size() != rect.size()) {
        QWindowSystemInterface::handleExposeEvent(window(), QRect(QPoint(), rect.size()));
    }
}

WId Window::winId() const
{
    return m_windowId;
}

qreal Window::devicePixelRatio() const
{
    // Follow the output scale synchronously. The QScreen wrapper cannot be
    // used here: QWindowSystemInterface::handleScreenGeometryChange is
    // delivered asynchronously, so QScreen keeps reporting the old scale for
    // a few event loop iterations after the output scale changed. Reading the
    // platform screen directly keeps the backing store allocation, the
    // geometry math and InternalWindow::bufferScale() consistent within one
    // frame; mixing old and new values commits half-size frames and leaves
    // stale surface regions behind.
    if (const Screen *platformScreen = dynamic_cast<const Screen *>(screen())) {
        return platformScreen->devicePixelRatio();
    }
    return m_scale;
}

void Window::handleScreenChanged(QScreen *screen)
{
    if (m_screenScaleConnection) {
        QObject::disconnect(m_screenScaleConnection);
        m_screenScaleConnection = QMetaObject::Connection();
    }
    if (!screen) {
        return;
    }
    if (Screen *platformScreen = dynamic_cast<Screen *>(screen->handle())) {
        // The connection must die with this window.  Use the member context so
        // Qt removes it if the Screen or the QWindow is destroyed first; store
        // the handle as well so the destructor can disconnect deterministically
        // before unmap().
        m_screenScaleConnection = QObject::connect(platformScreen, &Screen::scaleChanged, &m_connectionContext, [this]() {
            handleScreenScaleChanged();
        });
    }
}

void Window::handleScreenScaleChanged()
{
    // The logical window size does not change when the output scale changes,
    // so Qt will not resize the backing store or the content FBO on its own.
    // Force a full repaint: the backing store picks up the new device pixel
    // ratio before painting, and the FBO is recreated through m_resized on the
    // next bind. requestUpdate() reaches the widget layer as an update request
    // (a full synchronous repaint) without poking at private Qt API.
    m_resized = true;
    if (window()->isVisible()) {
        keepOnScreen();
        window()->requestUpdate();
    }
}

void Window::keepOnScreen()
{
    // The logical screen geometry shrinks/grows with the output scale while
    // existing windows keep their logical position, so a window placed on a
    // large screen can end up partially outside a smaller one. Clamp it back.
    // Read the geometry from the platform screen (the output), not from the
    // QScreen wrapper: QWindowSystemInterface::handleScreenGeometryChange is
    // delivered asynchronously, so the QScreen still reports the old geometry
    // at this point.
    QPlatformScreen *platformScreen = screen();
    if (!platformScreen) {
        return;
    }
    const QRect screenGeometry = platformScreen->geometry();
    QRect geo = geometry();
    if (screenGeometry.contains(geo)) {
        return;
    }
    geo.moveLeft(qBound(screenGeometry.left(), geo.left(), screenGeometry.right() - geo.width() + 1));
    geo.moveTop(qBound(screenGeometry.top(), geo.top(), screenGeometry.bottom() - geo.height() + 1));
    window()->setGeometry(geo);
}

void Window::bindContentFBO()
{
    if (m_resized || !m_contentFBO) {
        createFBO();
    }
    m_contentFBO->bind();
}

const std::shared_ptr<QOpenGLFramebufferObject> &Window::contentFBO() const
{
    return m_contentFBO;
}

std::shared_ptr<QOpenGLFramebufferObject> Window::swapFBO()
{
    std::shared_ptr<QOpenGLFramebufferObject> fbo;
    m_contentFBO.swap(fbo);
    return fbo;
}

InternalWindow *Window::internalWindow() const
{
    return m_handle;
}

void Window::createFBO()
{
    const QRect &r = geometry();
    if (m_contentFBO && r.size().isEmpty()) {
        return;
    }
    const QSize nativeSize = r.size() * devicePixelRatio();
    m_contentFBO.reset(new QOpenGLFramebufferObject(nativeSize.width(), nativeSize.height(), QOpenGLFramebufferObject::CombinedDepthStencil));
    if (!m_contentFBO->isValid()) {
        qCWarning(KWIN_QPA) << "Content FBO is not valid";
    }
    m_resized = false;
}

void Window::map()
{
    if (m_handle) {
        return;
    }

    m_handle = new InternalWindow(window());
}

void Window::unmap()
{
    if (!m_handle) {
        return;
    }

    m_handle->destroyWindow();
    m_handle = nullptr;

    m_contentFBO = nullptr;
}

EGLSurface Window::eglSurface() const
{
    return EGL_NO_SURFACE; // EGL_KHR_surfaceless_context is required.
}

}
}
