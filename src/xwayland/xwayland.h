/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2019 Roman Gilg <subdiff@gmail.com>
    SPDX-FileCopyrightText: 2020 Vlad Zahorodnii <vlad.zahorodnii@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/
#pragma once

#include <memory>

#include <QPointer>

#include "xsettings.h"
#include "xwayland_interface.h"

class KSelectionOwner;
class QSocketNotifier;

namespace KWin
{
class Output;
class Cursor;
class Application;

namespace Xwl
{
class XrandrEventFilter;
class XwaylandInputSpy;
class XwaylandLauncher;
class DataBridge;

class KWIN_EXPORT Xwayland : public QObject, public XwaylandInterface
{
    Q_OBJECT

public:
    Xwayland(Application *app);
    ~Xwayland() override;

    void start();

    XwaylandLauncher *xwaylandLauncher() const;

Q_SIGNALS:
    /**
     * This signal is emitted when the Xwayland server has been started successfully and it is
     * ready to accept and manage X11 clients.
     */
    void started();

    /**
     * This signal is emitted when an error occurs with the Xwayland server.
     */
    void errorOccurred();

private Q_SLOTS:
    void handleXwaylandFinished();
    void handleXwaylandReady(const QString &displayName, const QString &xauthority, int xcbConnectionFd);

    void handleSelectionLostOwnership();
    void handleSelectionFailedToClaimOwnership();
    void handleSelectionClaimedOwnership();

private:
    friend class XrandrEventFilter;

    enum class DispatchEventsMode {
        Poll,
        EventQueue
    };
    void dispatchEvents(DispatchEventsMode mode);

    void installSocketNotifier();
    void uninstallSocketNotifier();
    void updatePrimary();
    void updateXSettings();
    void refreshEavesdropping();

    bool createX11Connection(int xcbConnectionFd);
    void destroyX11Connection();

    DragEventReply dragMoveFilter(Window *target, const QPoint &pos) override;
    KWaylandServer::AbstractDropHandler *xwlDropHandler() override;
    QSocketNotifier *m_socketNotifier = nullptr;

    Application *m_app;
    std::unique_ptr<KSelectionOwner> m_selectionOwner;
    std::unique_ptr<DataBridge> m_dataBridge;
    // Provides freedesktop XSETTINGS (Xft/DPI etc.) to X11 clients so that
    // GTK and other toolkits scale their content when the Xwayland scale changes.
    std::unique_ptr<X11XSettings> m_xsettings;
    // The mouse cursor whose theme changes are watched, so that the cursor
    // related XSETTINGS keys follow the theme size as well as the scale.
    QPointer<Cursor> m_xsettingsCursor;

    XrandrEventFilter *m_xrandrEventsFilter = nullptr;
    XwaylandLauncher *m_launcher;
    std::unique_ptr<XwaylandInputSpy> m_inputSpy;

    Q_DISABLE_COPY(Xwayland)
};

} // namespace Xwl
} // namespace KWin
