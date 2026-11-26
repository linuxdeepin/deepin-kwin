/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2019 Roman Gilg <subdiff@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/
#include "selection_source.h"
#include "selection.h"
#include "transfer.h"

#include "atoms.h"
#include "wayland/datadevice_interface.h"
#include "wayland/datasource_interface.h"
#include "wayland/seat_interface.h"
#include "wayland_server.h"

#include <unistd.h>
#include <fcntl.h>

#include <xwayland_logging.h>

namespace KWin
{
namespace Xwl
{

SelectionSource::SelectionSource(Selection *selection)
    : QObject(selection)
    , m_selection(selection)
    , m_window(selection->window())
{
}

WlSource::WlSource(Selection *selection)
    : SelectionSource(selection)
{
}

void WlSource::setDataSourceIface(KWaylandServer::AbstractDataSource *dsi)
{
    if (m_dsi == dsi) {
        return;
    }
    for (const auto &mime : dsi->mimeTypes()) {
        m_offers << mime;
    }

    // TODO, this can probably be removed after some testing
    // all mime types should be constant after a data source is set
    m_offerConnection = connect(dsi,
                                &KWaylandServer::DataSourceInterface::mimeTypeOffered,
                                this, &WlSource::receiveOffer);

    m_dsi = dsi;
}

void WlSource::receiveOffer(const QString &mime)
{
    m_offers << mime;
}

void WlSource::sendSelectionNotify(xcb_selection_request_event_t *event, bool success)
{
    Selection::sendSelectionNotify(event, success);
}

bool WlSource::handleSelectionRequest(xcb_selection_request_event_t *event)
{
    if (event->target == atoms->targets) {
        verifySendTargets(event);
    } else if (event->target == atoms->timestamp) {
        sendTimestamp(event);
    } else if (event->target == atoms->delete_atom) {
        sendSelectionNotify(event, true);
    } else {
        // try to send mime data
        if (!checkStartTransfer(event)) {
            sendSelectionNotify(event, false);
        }
    }
    return true;
}

void WlSource::sendTargets(xcb_selection_request_event_t *event, bool success)
{
    QVector<xcb_atom_t> targets;
    targets << atoms->timestamp << atoms->targets;

    if (success) {
        for (const auto &mime : std::as_const(m_offers)) {
            const auto atom = Selection::mimeTypeToAtom(mime);
            if (atom != XCB_ATOM_NONE) {
                targets.append(atom);
            }
            const auto rawAtom = Selection::mimeTypeToAtomLiteral(mime);
            if (rawAtom != atom && rawAtom != XCB_ATOM_NONE) {
                targets.append(rawAtom);
            }
        }
    }

    xcb_change_property(kwinApp()->x11Connection(),
                        XCB_PROP_MODE_REPLACE,
                        event->requestor,
                        event->property,
                        XCB_ATOM_ATOM,
                        32, targets.size(), targets.data());
    qCWarning(KWIN_XWL) << "send targets from " << (m_dsi ? m_dsi->processId() : -1)
            << " to requestor " << event->requestor << selection()->getWindowPID(event->requestor);
    sendSelectionNotify(event, success);
}

void WlSource::verifySendTargets(xcb_selection_request_event_t *event)
{
    uint32_t serial = waylandServer()->seat()->verifySelectionForX11(m_dsi, selection()->getWindowPID(event->requestor));
    qCWarning(KWIN_XWL) << "verify targets from " << m_dsi->processId() << " to requestor "
            << event << event->requestor << selection()->getWindowPID(event->requestor)<< " serial " << serial;
    if (serial <= 0) {
        sendTargets(event);
    }
    m_verifyingEvents.insert(serial, new xcb_selection_request_event_t(*event));
    connect(waylandServer()->seat(), &KWaylandServer::SeatInterface::x11CopySecurityVerified,
            this, &WlSource::handleTargetVerified);
}

void WlSource::handleTargetVerified(uint32_t serial, bool success)
{
    qCWarning(KWIN_XWL) << "handle targets verified serial " << serial << " success " << success;
    if (!m_verifyingEvents.contains(serial)) {
        return;
    }
    xcb_selection_request_event_t *event = m_verifyingEvents.value(serial);
    qCWarning(KWIN_XWL) << "handle targets verified from " << (m_dsi ? m_dsi->processId() : -1)
            << " to requestor " << event << event->requestor << selection()->getWindowPID(event->requestor);
    sendTargets(event, success);
    m_verifyingEvents.remove(serial);
 }

void WlSource::sendTimestamp(xcb_selection_request_event_t *event)
{
    const xcb_timestamp_t time = timestamp();
    xcb_change_property(kwinApp()->x11Connection(),
                        XCB_PROP_MODE_REPLACE,
                        event->requestor,
                        event->property,
                        XCB_ATOM_INTEGER,
                        32, 1, &time);

    sendSelectionNotify(event, true);
}

bool WlSource::checkStartTransfer(xcb_selection_request_event_t *event)
{
    // check interfaces available
    if (!m_dsi) {
        return false;
    }

    const auto targets = Selection::atomToMimeTypes(event->target);
    if (targets.isEmpty()) {
        qCDebug(KWIN_XWL) << "Unknown selection atom. Ignoring request.";
        return false;
    }
    const auto firstTarget = targets[0];

    auto cmp = [firstTarget](const QString &b) {
        if (firstTarget == "text/uri-list") {
            // Wayland sources might announce the old mime or the new standard
            return firstTarget == b || b == "text/x-uri";
        }
        return firstTarget == b;
    };
    // check supported mimes
    const auto offers = m_dsi->mimeTypes();
    const auto mimeIt = std::find_if(offers.begin(), offers.end(), cmp);
    if (mimeIt == offers.end()) {
        // Requested Mime not supported. Not sending selection.
        return false;
    }

    int p[2];
    if (pipe2(p, O_CLOEXEC) == -1) {
        qCWarning(KWIN_XWL) << "Pipe failed. Not sending selection.";
        return false;
    }

    m_dsi->requestData(*mimeIt, p[1]);

    Q_EMIT transferReady(new xcb_selection_request_event_t(*event), p[0]);
    return true;
}

X11Source::X11Source(Selection *selection, xcb_xfixes_selection_notify_event_t *event)
    : SelectionSource(selection)
    , m_owner(event->owner)
{
    setTimestamp(event->timestamp);
    m_targetsTimer.setSingleShot(true);
    connect(&m_targetsTimer, &QTimer::timeout, this, [this] {
        finishTargetsRequest();
        Q_EMIT targetsRequestFailed();
    });

    pid = selection->getWindowPID(event->owner);
    qCWarning(KWIN_XWL) << "xwl:sel " << selection << " getWindowPID " << event->owner << " pid " << pid;
    if (pid > 0) {
        return;
    }

    auto *xcbConn = kwinApp()->x11Connection();
    xcb_get_property_cookie_t cookie = xcb_get_property(xcbConn, 0, event->owner, atoms->wm_pid, XCB_ATOM_CARDINAL, 0, 1);
    xcb_get_property_reply_t *reply = xcb_get_property_reply(xcbConn, cookie, nullptr);
    if (reply) {
        if (reply->value_len == 1 && reply->format == sizeof(uint32_t) * 8) {
            pid = *reinterpret_cast<uint32_t *>(xcb_get_property_value(reply));
        }
        free(reply);
    }
}

void X11Source::getTargets()
{
    xcb_connection_t *xcbConn = kwinApp()->x11Connection();
    // Isolate both the notification and the property from earlier queries.
    m_targetsWindow.create(QRectF(0, 0, 10, 10), XCB_WINDOW_CLASS_INPUT_ONLY, 0, nullptr, window());
    m_targetsTimer.start(5000);
    /* will lead to a selection request event for the new owner */
    xcb_convert_selection(xcbConn,
                          m_targetsWindow,
                          selection()->atom(),
                          atoms->targets,
                          atoms->wl_selection,
                          timestamp());
    xcb_flush(xcbConn);
}

void X11Source::finishTargetsRequest()
{
    m_targetsTimer.stop();
    m_targetsWindow.reset();
    xcb_flush(kwinApp()->x11Connection());
}

using Mime = QPair<QString, xcb_atom_t>;

void X11Source::handleTargets()
{
    // receive targets
    xcb_connection_t *xcbConn = kwinApp()->x11Connection();
    xcb_get_property_cookie_t cookie = xcb_get_property(xcbConn,
                                                        1,
                                                        m_targetsWindow,
                                                        atoms->wl_selection,
                                                        XCB_GET_PROPERTY_TYPE_ANY,
                                                        0,
                                                        4096);
    auto *reply = xcb_get_property_reply(xcbConn, cookie, nullptr);
    finishTargetsRequest();
    if (!reply) {
        qCDebug(KWIN_XWL) << "Failed to get selection property";
        Q_EMIT targetsRequestFailed();
        return;
    }
    if (reply->type != XCB_ATOM_ATOM || reply->format != 32) {
        qCDebug(KWIN_XWL) << "Wrong reply type";
        free(reply);
        Q_EMIT targetsRequestFailed();
        return;
    }

    QStringList added;
    QStringList removed;

    Mimes all;
    xcb_atom_t *value = static_cast<xcb_atom_t *>(xcb_get_property_value(reply));
    for (uint32_t i = 0; i < reply->value_len; i++) {
        if (value[i] == XCB_ATOM_NONE) {
            continue;
        }

        const auto mimeStrings = Selection::atomToMimeTypes(value[i]);
        if (mimeStrings.isEmpty()) {
            // TODO: this should never happen? assert?
            continue;
        }

        const auto mimeIt = std::find_if(m_offers.begin(), m_offers.end(),
                                         [value, i](const Mime &mime) {
                                             return mime.second == value[i];
                                         });

        auto mimePair = Mime(mimeStrings[0], value[i]);
        if (mimeIt == m_offers.end()) {
            added << mimePair.first;
        } else {
            m_offers.removeAll(mimePair);
        }
        all << mimePair;
    }
    // all left in m_offers are not in the updated targets
    for (const auto &mimePair : std::as_const(m_offers)) {
        removed << mimePair.first;
    }
    m_offers = all;
    free(reply);

    if (!added.isEmpty() || !removed.isEmpty()) {
        Q_EMIT offersChanged(added, removed);
    } else if (m_offers.isEmpty()) {
        Q_EMIT targetsRequestFailed();
    }
}

void X11Source::setOffers(const Mimes &offers)
{
    m_offers = offers;
}

bool X11Source::handleSelectionNotify(xcb_selection_notify_event_t *event)
{
    if (!isWaitingForTargets() || event->requestor != m_targetsWindow
        || event->selection != selection()->atom() || event->target != atoms->targets) {
        return false;
    }
    if (event->property != atoms->wl_selection) {
        qCWarning(KWIN_XWL) << "Incoming X selection conversion failed";
        finishTargetsRequest();
        Q_EMIT targetsRequestFailed();
    } else {
        handleTargets();
    }
    return true;
}

void X11Source::startTransfer(const QString &mimeName, qint32 fd)
{
    const auto mimeIt = std::find_if(m_offers.begin(), m_offers.end(),
                                     [mimeName](const Mime &mime) {
                                         return mime.first == mimeName;
                                     });
    if (mimeIt == m_offers.end()) {
        qCDebug(KWIN_XWL) << "Sending X11 clipboard to Wayland failed: unsupported MIME.";
        close(fd);
        return;
    }

    Q_EMIT transferReady((*mimeIt).second, fd);
}

} // namespace Xwl
} // namespace KWin
