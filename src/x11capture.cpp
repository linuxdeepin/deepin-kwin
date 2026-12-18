/* SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd. */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "x11capture.h"

#include "composite.h"
#include "kwinglutils.h"
#include "main.h"
#include "workspace.h"

#include <sys/uio.h>
#include <xcb/xcbext.h>

namespace KWin
{
// The opcodes and request layouts match displayjack's uaceExt.h.
static xcb_extension_t uaceExtension = {"UACE-EXTENSION", 0};
static constexpr uint8_t UACE_CAPTURE_QUERY = 7;
static constexpr uint8_t UACE_CAPTURE_PUBLISH = 8;

struct CaptureQuery
{
    uint8_t major, minor;
    uint16_t length;
    uint32_t window, registering;
};
struct CaptureReply
{
    uint8_t type, success;
    uint16_t sequence;
    uint32_t length, generation, count, provider, consumers, active, desktopProxies;
};
struct CapturePublish
{
    uint8_t major, minor;
    uint16_t length;
    uint32_t pixmap, generation, active;
};

static unsigned sendRequest(void *data, size_t size, uint8_t opcode, bool isVoid)
{
    const xcb_protocol_request_t request = {2, &uaceExtension, opcode, uint8_t(isVoid)};
    iovec parts[4] = {};
    parts[2].iov_base = data;
    parts[2].iov_len = size;
    parts[3].iov_len = -size & 3;
    return xcb_send_request(kwinApp()->x11Connection(), isVoid ? 0 : XCB_REQUEST_CHECKED, parts + 2, &request);
}

X11Capture::X11Capture()
    : X11EventFilter(XCB_CLIENT_MESSAGE)
{
    auto *connection = kwinApp()->x11Connection();
    const auto *extension = xcb_get_extension_data(connection, &uaceExtension);
    m_display = glXGetCurrentDisplay();
    const auto context = glXGetCurrentContext();
    if (!extension || !extension->present || !m_display || !context) {
        return;
    }
    int configId = 0, count = 0;
    glXQueryContext(m_display, context, GLX_FBCONFIG_ID, &configId);
    GLXFBConfig *configs = glXGetFBConfigs(m_display, DefaultScreen(m_display), &count);
    for (int i = 0; i < count; ++i) {
        int id = 0, drawableTypes = 0;
        glXGetFBConfigAttrib(m_display, configs[i], GLX_FBCONFIG_ID, &id);
        glXGetFBConfigAttrib(m_display, configs[i], GLX_DRAWABLE_TYPE, &drawableTypes);
        if (id == configId && (drawableTypes & GLX_PIXMAP_BIT)) {
            m_config = configs[i];
            break;
        }
    }
    XFree(configs);
    if (!m_config || !createBuffer(workspace()->geometry().size())) {
        return;
    }
    m_window = xcb_generate_id(connection);
    xcb_create_window(connection, XCB_COPY_FROM_PARENT, m_window, kwinApp()->x11RootWindow(),
                      0, 0, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_ONLY, 0, 0, nullptr);
    const QByteArray name("_DEEPIN_CAPTURE_STATE");
    auto atom = xcb_intern_atom_reply(connection, xcb_intern_atom(connection, false, name.size(), name.constData()), nullptr);
    if (!atom) {
        return;
    }
    m_stateAtom = atom->atom;
    free(atom);
    m_registered = updateState(true);
}

X11Capture::~X11Capture()
{
    // XServer may have registered us even if its reply failed local validation.
    if (m_window) {
        CaptureQuery request = {};
        request.registering = true;
        const unsigned sequence = sendRequest(&request, sizeof(request), UACE_CAPTURE_QUERY, false);
        free(xcb_wait_for_reply(kwinApp()->x11Connection(), sequence, nullptr));
    }
    destroyBuffer();
    if (m_window) {
        xcb_destroy_window(kwinApp()->x11Connection(), m_window);
    }
}

bool X11Capture::updateState(bool registering)
{
    CaptureQuery request = {};
    request.window = registering ? m_window : 0;
    request.registering = registering;
    const unsigned sequence = sendRequest(&request, sizeof(request), UACE_CAPTURE_QUERY, false);
    xcb_generic_error_t *error = nullptr;
    auto *reply = static_cast<CaptureReply *>(xcb_wait_for_reply(kwinApp()->x11Connection(), sequence, &error));
    const bool success = !error && reply && reply->success && reply->length == reply->count && reply->count <= 4096;
    if (success) {
        m_generation = reply->generation;
        m_consumers = reply->consumers;
        m_desktopProxies = reply->desktopProxies;
        m_captureActive = reply->active;
        m_protected.clear();
        const auto *windows = reinterpret_cast<const uint32_t *>(reply + 1);
        for (unsigned i = 0; i < reply->count; ++i) {
            m_protected.insert(windows[i]);
        }
    }
    free(reply);
    free(error);
    return success;
}

bool X11Capture::isCurrent() const
{
    CaptureQuery request = {};
    const unsigned sequence = sendRequest(&request, sizeof(request), UACE_CAPTURE_QUERY, false);
    auto *reply = static_cast<CaptureReply *>(xcb_wait_for_reply(kwinApp()->x11Connection(), sequence, nullptr));
    const bool current = reply && reply->success && reply->generation == m_generation;
    free(reply);
    return current;
}

bool X11Capture::event(xcb_generic_event_t *event)
{
    const auto *message = reinterpret_cast<xcb_client_message_event_t *>(event);
    if (!m_registered || message->window != m_window || message->type != m_stateAtom) {
        return false;
    }
    const uint32_t previousGeneration = m_generation;
    if (updateState(false) && (m_generation != previousGeneration || (m_consumers > 0 && (m_captureActive || m_desktopProxies)))) {
        Compositor::self()->invalidateCaptureFrames();
    }
    return true;
}

void X11Capture::destroyBuffer()
{
    if (m_drawable) {
        glXDestroyPixmap(m_display, m_drawable);
        m_drawable = 0;
    }
    if (m_pixmap) {
        xcb_free_pixmap(kwinApp()->x11Connection(), m_pixmap);
        m_pixmap = XCB_PIXMAP_NONE;
    }
    m_size = {};
}

bool X11Capture::createBuffer(const QSize &size)
{
    destroyBuffer();
    if (size.isEmpty()) {
        return false;
    }
    auto *connection = kwinApp()->x11Connection();
    const int depth = DefaultDepth(m_display, DefaultScreen(m_display));
    m_pixmap = xcb_generate_id(connection);
    auto error = xcb_request_check(connection, xcb_create_pixmap_checked(connection, depth, m_pixmap, kwinApp()->x11RootWindow(), size.width(), size.height()));
    if (error) {
        free(error);
        m_pixmap = XCB_PIXMAP_NONE;
        return false;
    }
    m_drawable = glXCreatePixmap(m_display, m_config, m_pixmap, nullptr);
    if (!m_drawable) {
        destroyBuffer();
        return false;
    }
    m_size = size;
    return true;
}

void X11Capture::publish(GLFramebuffer *framebuffer, bool protectionActive)
{
    if (!m_registered || !framebuffer) {
        return;
    }
    if (framebuffer->size() != m_size && !createBuffer(framebuffer->size())) {
        return;
    }
    const GLXDrawable draw = glXGetCurrentDrawable();
    const GLXDrawable read = glXGetCurrentReadDrawable();
    const GLXContext context = glXGetCurrentContext();
    GLint originalDrawMode = 0, originalReadMode = 0;
    glGetIntegerv(GL_DRAW_BUFFER, &originalDrawMode);
    glGetIntegerv(GL_READ_BUFFER, &originalReadMode);
    if (!glXMakeContextCurrent(m_display, m_drawable, m_drawable, context)) {
        return;
    }
    // The server copies each publication. Finish that X copy before reusing the pixmap.
    glXWaitX();
    GLint readBuffer = 0, drawBuffer = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readBuffer);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawBuffer);
    const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer->handle());
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glDrawBuffer(GL_FRONT);
    glBlitFramebuffer(0, 0, m_size.width(), m_size.height(), 0, 0, m_size.width(), m_size.height(), GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glXWaitGL();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, readBuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawBuffer);
    if (scissor) {
        glEnable(GL_SCISSOR_TEST);
    }
    glXMakeContextCurrent(m_display, draw, read, context);
    glDrawBuffer(originalDrawMode);
    glReadBuffer(originalReadMode);
    CapturePublish request = {};
    request.pixmap = m_pixmap;
    request.generation = m_generation;
    request.active = protectionActive;
    m_captureActive = protectionActive || !m_protected.isEmpty();
    sendRequest(&request, sizeof(request), UACE_CAPTURE_PUBLISH, true);
    xcb_flush(kwinApp()->x11Connection());
}
}
