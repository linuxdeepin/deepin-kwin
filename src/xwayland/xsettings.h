/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2026 Yixue Wang <wangyixue@uniontech.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include <QByteArray>
#include <QObject>

#include <xcb/xcb.h>

namespace KWin
{

/**
 * Minimal freedesktop XSETTINGS manager.
 *
 * Publishes the settings that follow the Xwayland scale (Xft/DPI, the GDK
 * ones and the per screen Qt/DPI/<screen> values) through the
 * _XSETTINGS_SETTINGS property, so that X11 clients rescale their content when
 * the output scale changes.
 *
 * Xwayland has a single global scale, so every screen carries the same value:
 * the per screen keys are published for each output name, and the keys of
 * outputs that are gone are removed, so that a client cannot read a stale DPI
 * that disagrees with the global one.
 *
 * The session daemon also publishes XSETTINGS, on its own window, with the DPI
 * taken from the (scale unaware) com.deepin.xsettings settings. Its blob is
 * taken as the base and every other setting it carries (themes, colors, DTK
 * values, ...) is preserved: only the scale dependent values are overwritten
 * and the blob is republished where both the standard readers (the root
 * window) and the DDE clients (the window of the selection owner) look for it.
 */
class X11XSettings : public QObject
{
    Q_OBJECT

public:
    explicit X11XSettings(xcb_connection_t *connection, xcb_window_t root, QObject *parent = nullptr);
    ~X11XSettings() override;

    void setScale(qreal scale, int cursorThemeSize);

private:
    void claimSelection();
    void writeSettings();
    void writeBlob(xcb_window_t window, const QByteArray &data);
    QByteArray readProperty(xcb_window_t window) const;
    xcb_window_t currentOwner() const;
    // Finds a window (other than ours) that publishes a settings blob.
    xcb_window_t findSettingsWindow() const;
    // Replaces the value of an integer setting inside a raw settings blob.
    static bool patchInteger(QByteArray &blob, const QByteArray &name, quint32 value, quint32 serial);
    // Patches the setting, adding it when the blob does not carry it yet.
    void setInteger(QByteArray &blob, const QByteArray &name, quint32 value);
    // Removes a setting from the blob, if it is present.
    static void removeInteger(QByteArray &blob, const QByteArray &name);
    // The Qt XCB platform plugin looks the DPI of a screen up under
    // "Qt/DPI/<screen name>", for every output X11 clients can be on.
    QByteArrayList connectedScreenDpiKeys() const;
    // Publishes the per screen keys with the global DPI, and removes the keys
    // of outputs that are gone.
    void publishScreenDpis(QByteArray &blob, const QByteArrayList &keys);
    // Builds a blob from our own settings, used when the session daemon does
    // not publish anything.
    QByteArray buildOwnBlob() const;

    xcb_connection_t *m_connection;
    xcb_window_t m_root;
    xcb_window_t m_ownWindow;
    xcb_atom_t m_selectionAtom;
    xcb_atom_t m_propertyAtom;
    quint32 m_serial = 0;
    // 96 DPI in 1024ths, the unit used by the XSETTINGS Xft/DPI value.
    int m_dpi = 96 * 1024;
    // GDK's window scaling factor, kept at 1 for a fractional Xwayland scale.
    int m_gdkWindowScale = 1;
    // GDK's unscaled DPI in 1024ths. It carries the fractional Xwayland scale
    // because the integer GDK window factor cannot express it.
    int m_gdkUnscaledDpi = 96 * 1024;
    // Gtk/CursorThemeSize as published, i.e. the theme size times the scale.
    int m_scaledCursorThemeSize = 24;
    // Window the settings were read from before taking over the selection.
    xcb_window_t m_otherWindow = XCB_NONE;
    // Published values, so the settings are only written when they actually
    // change (readers must not be asked to re-apply an unchanged scale).
    bool m_published = false;
    quint32 m_publishedDpi = 0;
    int m_publishedScale = 0;
    int m_publishedUnscaledDpi = 0;
    int m_publishedCursorThemeSize = 0;
    // The per screen keys published last time, so that a change of the set of
    // outputs publishes the settings again even when the scale did not change.
    QByteArrayList m_publishedScreenDpiKeys;
};

} // namespace KWin
