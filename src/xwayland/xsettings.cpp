/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2026 Yixue Wang <wangyixue@uniontech.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "xsettings.h"

#include "utils/xcbutils.h"

#include <QtEndian>

#include <QVector>

#include <algorithm>
#include <cmath>

namespace KWin
{

namespace
{
// XSETTINGS value types (freedesktop spec)
enum XSettingsType {
    TypeInteger = 0,
    TypeString = 1,
    TypeColor = 2,
};

// Byte order of the settings blob (first byte of the property)
enum XSettingsByteOrder {
    LsbFirst = 0,
    MsbFirst = 1,
};

static const char s_selectionName[] = "_XSETTINGS_S0";
static const char s_propertyName[] = "_XSETTINGS_SETTINGS";

xcb_atom_t internAtom(xcb_connection_t *c, const char *name)
{
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(
        c, xcb_intern_atom_unchecked(c, 0, qstrlen(name), name), nullptr);
    if (!reply) {
        return XCB_ATOM_NONE;
    }
    const xcb_atom_t atom = reply->atom;
    free(reply);
    return atom;
}

void appendPadding(QByteArray &buf, int multiple)
{
    while (buf.size() % multiple != 0) {
        buf.append('\0');
    }
}

QByteArray toLe32(quint32 value)
{
    const quint32 v = qToLittleEndian(value);
    return QByteArray(reinterpret_cast<const char *>(&v), 4);
}

QByteArray toLe16(quint16 value)
{
    const quint16 v = qToLittleEndian(value);
    return QByteArray(reinterpret_cast<const char *>(&v), 2);
}

quint16 readU16(const char *data, bool lsbFirst)
{
    return lsbFirst ? qFromLittleEndian<quint16>(data) : qFromBigEndian<quint16>(data);
}

quint32 readU32(const char *data, bool lsbFirst)
{
    return lsbFirst ? qFromLittleEndian<quint32>(data) : qFromBigEndian<quint32>(data);
}

void appendSetting(QByteArray &buf, quint32 serial, const QByteArray &name, quint8 type,
                   const QByteArray &value)
{
    buf.append(char(type));
    buf.append('\0');

    buf.append(toLe16(quint16(name.size())));
    buf.append(name);
    appendPadding(buf, 4);

    buf.append(toLe32(serial));

    // Note: deepin's XSETTINGS variant (what the session daemon writes and the
    // DDE readers expect) stores integer values directly in the field that the
    // freedesktop spec uses for the value length, without a separate value.
    buf.append(value);
    appendPadding(buf, 4);
}

// A setting inside a raw settings blob.
struct Setting
{
    QByteArray name;
    int start = -1;
    int end = -1;
    // Offset of the integer value, only set for integer settings.
    int valueOffset = -1;
};

// Reads the settings of the blob the same way the readers do, up to the first
// malformed one.
QVector<Setting> readSettings(const QByteArray &blob)
{
    QVector<Setting> settings;
    if (blob.size() < 12 || quint8(blob.at(0)) != LsbFirst) {
        return settings;
    }
    const quint32 count = readU32(blob.constData() + 8, true);
    int offset = 12;
    for (quint32 i = 0; i < count; ++i) {
        if (offset + 8 > blob.size()) {
            break;
        }
        Setting setting;
        setting.start = offset;
        const quint8 type = quint8(blob.at(offset));
        offset += 2;
        const quint16 nameLength = readU16(blob.constData() + offset, true);
        offset += 2;
        if (offset + nameLength > blob.size()) {
            break;
        }
        setting.name = blob.mid(offset, nameLength);
        offset += nameLength;
        offset = (offset + 3) & ~3;
        if (offset + 4 > blob.size()) {
            break;
        }
        offset += 4; // serial
        if (type == TypeString) {
            if (offset + 4 > blob.size()) {
                break;
            }
            const quint32 valueLength = readU32(blob.constData() + offset, true);
            // The length is read from the blob, so it has to be checked against
            // the bytes that are left before it is used: adding a bogus length
            // would wrap the offset and turn the walk below into an out of
            // bounds read.
            if (valueLength > quint32(blob.size() - offset - 4)) {
                break;
            }
            offset += 4 + valueLength;
            offset = (offset + 3) & ~3;
        } else if (type == TypeInteger) {
            setting.valueOffset = offset;
            offset += 4;
        } else if (type == TypeColor) {
            offset += 8;
        } else {
            break;
        }
        if (offset > blob.size()) {
            break;
        }
        setting.end = offset;
        settings.append(setting);
    }
    return settings;
}

// Locates the setting with this exact name. An exact name match is required:
// the name of an output is used both padded and trimmed, so one name is a
// prefix of the other.
Setting findSetting(const QByteArray &blob, const QByteArray &name)
{
    const QVector<Setting> settings = readSettings(blob);
    for (const Setting &setting : settings) {
        if (setting.name == name) {
            return setting;
        }
    }
    return Setting();
}
} // namespace

X11XSettings::X11XSettings(xcb_connection_t *connection, xcb_window_t root, QObject *parent)
    : QObject(parent)
    , m_connection(connection)
    , m_root(root)
{
    m_ownWindow = xcb_generate_id(connection);
    const uint32_t values[] = {XCB_EVENT_MASK_STRUCTURE_NOTIFY};
    xcb_create_window(connection, XCB_COPY_FROM_PARENT, m_ownWindow,
                      root, -1, -1, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_ONLY,
                      XCB_COPY_FROM_PARENT, XCB_CW_EVENT_MASK, values);
    xcb_flush(connection);

    m_selectionAtom = internAtom(connection, s_selectionName);
    m_propertyAtom = internAtom(connection, s_propertyName);

    // Remember who publishes the settings before we (possibly) take over, so
    // the window the clients read from keeps being updated.
    const xcb_get_selection_owner_reply_t *ownerReply =
        xcb_get_selection_owner_reply(connection, xcb_get_selection_owner(connection, m_selectionAtom), nullptr);
    if (ownerReply) {
        m_otherWindow = ownerReply->owner;
        free(const_cast<xcb_get_selection_owner_reply_t *>(ownerReply));
    }

    // The settings are published from setScale(), which the Xwayland
    // integration calls once the Xwayland scale is known. Nothing is written
    // before that, and afterwards only when the scale dependent values change.
}

X11XSettings::~X11XSettings()
{
    if (m_connection) {
        xcb_destroy_window(m_connection, m_ownWindow);
        xcb_flush(m_connection);
    }
}

void X11XSettings::setScale(qreal scale, int cursorThemeSize)
{
    // The XSETTINGS Xft/DPI value is expressed in 1024ths of a dot per inch
    // (the same convention as Qt's QXcbXSettings and GTK's X11 backend, which
    // both divide it by 1024).
    const int dpi = qRound(scale * 96.0 * 1024.0);
    // GDK's window scale is an integer. For an integer scale it carries the
    // whole scale, while Gdk/UnscaledDPI keeps the unscaled font DPI; GTK then
    // derives the font DPI as Gdk/WindowScalingFactor * Gdk/UnscaledDPI. A
    // fractional scale cannot be expressed by that integer, so keep the window
    // scale at 1 and let the DPI carry the fraction. This does not scale every
    // widget proportionally, but it avoids GTK reading a DPI that contradicts
    // the Xwayland scale.
    const bool hasIntegerScale = std::floor(scale) == std::ceil(scale);
    const int gdkWindowScale = hasIntegerScale ? qMax(1, int(std::round(scale))) : 1;
    const int gdkUnscaledDpi = hasIntegerScale ? 96 * 1024 : dpi;
    // GTK resolves the cursor size from Gtk/CursorThemeSize and hands it to
    // XcursorSetDefaultSize(), which then wins over the Xcursor.size X resource.
    // Published unscaled, the key would pin every GTK client to a small cursor
    // bitmap whatever Xcursor.size says, so it carries the scale here.
    const int scaledCursorThemeSize = qMax(1, qRound(cursorThemeSize * scale));
    m_dpi = dpi;
    m_gdkWindowScale = gdkWindowScale;
    m_gdkUnscaledDpi = gdkUnscaledDpi;
    m_scaledCursorThemeSize = scaledCursorThemeSize;
    // writeSettings() itself skips the write when nothing changed, so the
    // settings are only published when the scale actually changes.
    writeSettings();
}

void X11XSettings::claimSelection()
{
    if (!m_connection) {
        return;
    }
    // CurrentTime makes the server treat the request as "now".
    xcb_set_selection_owner(m_connection, m_ownWindow, m_selectionAtom, XCB_CURRENT_TIME);
    xcb_flush(m_connection);
}

xcb_window_t X11XSettings::currentOwner() const
{
    if (!m_connection) {
        return XCB_NONE;
    }
    xcb_get_selection_owner_reply_t *reply = xcb_get_selection_owner_reply(
        m_connection, xcb_get_selection_owner(m_connection, m_selectionAtom), nullptr);
    if (!reply) {
        return XCB_NONE;
    }
    const xcb_window_t owner = reply->owner;
    free(reply);
    return owner;
}

QByteArray X11XSettings::readProperty(xcb_window_t window) const
{
    QByteArray data;
    if (!m_connection) {
        return data;
    }
    int offset = 0;
    while (true) {
        xcb_get_property_reply_t *reply = xcb_get_property_reply(
            m_connection,
            xcb_get_property(m_connection, false, window, m_propertyAtom,
                             XCB_GET_PROPERTY_TYPE_ANY, offset / 4, 8192),
            nullptr);
        if (!reply) {
            break;
        }
        data.append(static_cast<const char *>(xcb_get_property_value(reply)),
                    xcb_get_property_value_length(reply));
        const bool more = reply->bytes_after != 0;
        offset += xcb_get_property_value_length(reply);
        free(reply);
        if (!more) {
            break;
        }
    }
    return data;
}

xcb_window_t X11XSettings::findSettingsWindow() const
{
    if (!m_connection) {
        return XCB_NONE;
    }
    xcb_query_tree_reply_t *tree = xcb_query_tree_reply(
        m_connection, xcb_query_tree(m_connection, m_root), nullptr);
    if (!tree) {
        return XCB_NONE;
    }
    xcb_window_t result = XCB_NONE;
    const xcb_window_t *children = xcb_query_tree_children(tree);
    const int count = xcb_query_tree_children_length(tree);
    for (int i = 0; i < count; ++i) {
        const xcb_window_t window = children[i];
        if (window == m_ownWindow) {
            continue;
        }
        // Anything with a real settings blob (ours only carries a few keys).
        if (readProperty(window).size() > 64) {
            result = window;
            break;
        }
    }
    free(tree);
    return result;
}

bool X11XSettings::patchInteger(QByteArray &blob, const QByteArray &name, quint32 value, quint32 serial)
{
    const Setting location = findSetting(blob, name);
    if (location.start < 0 || location.valueOffset < 0) {
        return false;
    }
    // Give the setting our current serial: it must keep growing for readers
    // that only apply a value whose per setting serial is newer than the one
    // they saw before (DXcbXSettings and friends), otherwise a changed value
    // would be ignored and clients would not rescale at runtime.
    const int serialOffset = location.valueOffset - 4;
    blob.replace(serialOffset, 4, toLe32(serial));
    // deepin's variant stores the integer value in this field directly, with
    // no separate value length and value.
    blob.replace(location.valueOffset, 4, toLe32(value));
    return true;
}

void X11XSettings::setInteger(QByteArray &blob, const QByteArray &name, quint32 value)
{
    if (patchInteger(blob, name, value, m_serial)) {
        return;
    }
    // The setting does not exist yet (the session daemon only publishes what
    // the desktop settings provide). Insert it right after the blob header:
    // readers walk the settings in order and stop at the first malformed one,
    // and the daemon's own blob contains values some readers cannot get past,
    // so the scale settings have to come first to be seen at all.
    if (blob.size() < 12 || quint8(blob.at(0)) != LsbFirst) {
        return;
    }
    QByteArray setting;
    appendSetting(setting, m_serial, name, TypeInteger, toLe32(value));
    blob.insert(12, setting);
    blob.replace(8, 4, toLe32(readU32(blob.constData() + 8, true) + 1));
}

void X11XSettings::removeInteger(QByteArray &blob, const QByteArray &name)
{
    const Setting location = findSetting(blob, name);
    if (location.start < 0) {
        return;
    }
    blob.remove(location.start, location.end - location.start);
    blob.replace(8, 4, toLe32(readU32(blob.constData() + 8, true) - 1));
}

QByteArrayList X11XSettings::connectedScreenDpiKeys() const
{
    // The Qt XCB platform plugin resolves the DPI of a screen under
    // "Qt/DPI/<screen name>", where the name is QScreen::name(), that is the
    // RandR output name as reported to X clients. Taking the name from RandR
    // rather than from the Wayland output keeps the key identical to what Qt
    // derives.
    QByteArrayList keys;
    Xcb::RandR::ScreenResources resources(m_root);
    if (resources.isNull()) {
        return keys;
    }
    const xcb_randr_crtc_t *crtcs = resources.crtcs();
    if (!crtcs) {
        return keys;
    }
    for (int i = 0; i < resources->num_crtcs; ++i) {
        Xcb::RandR::CrtcInfo crtcInfo(crtcs[i], resources->config_timestamp);
        const xcb_randr_output_t *outputs = crtcInfo.outputs();
        if (!outputs) {
            continue;
        }
        for (int j = 0; j < crtcInfo->num_outputs; ++j) {
            Xcb::RandR::OutputInfo outputInfo(outputs[j], resources->config_timestamp);
            const auto *info = outputInfo.data();
            if (!info || info->crtc == XCB_NONE || info->connection != XCB_RANDR_CONNECTION_CONNECTED) {
                continue;
            }
            // Use the raw bytes, exactly like QScreen::name() does.
            const QByteArray name(reinterpret_cast<const char *>(xcb_randr_get_output_info_name(info)),
                                  info->name_len);
            if (name.isEmpty()) {
                continue;
            }
            const QByteArray key = QByteArrayLiteral("Qt/DPI/") + name;
            if (!keys.contains(key)) {
                keys.append(key);
            }

            // Also cover the name up to its first NUL. Xwayland used to report
            // the name padded to the maximum length it reserves and the session
            // daemon publishes the short name, and which of the two a client
            // matches depends on the Xwayland version.
            const int nul = name.indexOf('\0');
            const QByteArray shortName = nul < 0 ? QByteArray() : name.left(nul);
            if (!shortName.isEmpty() && shortName != name) {
                const QByteArray shortKey = QByteArrayLiteral("Qt/DPI/") + shortName;
                if (!keys.contains(shortKey)) {
                    keys.append(shortKey);
                }
            }
        }
    }
    // The order of the outputs is not stable, and only the set matters.
    std::sort(keys.begin(), keys.end());
    return keys;
}

void X11XSettings::publishScreenDpis(QByteArray &blob, const QByteArrayList &keys)
{
    // Drop every per screen key we do not publish ourselves. The session daemon
    // publishes keys of its own, with the DPI of the scale unaware settings: an
    // output that is gone would keep a stale value behind, and a key of a live
    // output that we do not overwrite would pin that screen to a DPI that
    // disagrees with the global one.
    const QVector<Setting> settings = readSettings(blob);
    for (const Setting &setting : settings) {
        if (setting.name.startsWith(QByteArrayLiteral("Qt/DPI/")) && !keys.contains(setting.name)) {
            removeInteger(blob, setting.name);
        }
    }
    // Xwayland has a single global scale, so every screen carries the same
    // value: publish it under every output name.
    for (const QByteArray &key : keys) {
        setInteger(blob, key, quint32(m_dpi));
    }
}

QByteArray X11XSettings::buildOwnBlob() const
{
    QByteArray data;
    data.append(char(LsbFirst)); // byte order
    data.append(3, '\0'); // unused
    data.append(toLe32(m_serial));
    data.append(toLe32(3));
    appendSetting(data, m_serial, QByteArrayLiteral("Xft/DPI"), TypeInteger,
                  toLe32(quint32(m_dpi)));
    appendSetting(data, m_serial, QByteArrayLiteral("Gdk/WindowScalingFactor"), TypeInteger,
                  toLe32(quint32(m_gdkWindowScale)));
    appendSetting(data, m_serial, QByteArrayLiteral("Gdk/UnscaledDPI"), TypeInteger,
                  toLe32(quint32(m_gdkUnscaledDpi)));
    return data;
}

void X11XSettings::writeBlob(xcb_window_t window, const QByteArray &data)
{
    xcb_change_property(m_connection, XCB_PROP_MODE_REPLACE, window,
                        m_propertyAtom, m_propertyAtom, 8,
                        data.size(), data.constData());
    xcb_flush(m_connection);
}

void X11XSettings::writeSettings()
{
    if (!m_connection) {
        return;
    }

    // The set of outputs, and with it the set of per screen keys, can change
    // while the scale stays the same (an output is plugged in or removed), so
    // it is part of the "did anything change" check.
    const QByteArrayList screenKeys = connectedScreenDpiKeys();

    // Publish only when one of the scale dependent values actually changes.
    // Re-writing unchanged settings would make every reader re-apply them (and
    // repaint), and would also overwrite the settings the session daemon
    // updates in between.
    if (m_published && quint32(m_dpi) == m_publishedDpi && m_gdkWindowScale == m_publishedScale
        && m_gdkUnscaledDpi == m_publishedUnscaledDpi
        && m_scaledCursorThemeSize == m_publishedCursorThemeSize
        && screenKeys == m_publishedScreenDpiKeys) {
        return;
    }

    // Never take the selection away from the session daemon: clients resolve
    // the settings window once at startup and only get property change
    // notifications for the window they picked, so updating the daemon's
    // property is what makes live updates reach already running clients. Only
    // claim it when nobody publishes settings at all.
    if (currentOwner() == XCB_NONE) {
        claimSelection();
    }

    // Resolve the window the session daemon publishes from.
    if (m_otherWindow == XCB_NONE) {
        const xcb_window_t owner = currentOwner();
        if (owner != XCB_NONE && owner != m_ownWindow) {
            m_otherWindow = owner;
        }
    }
    if (m_otherWindow == XCB_NONE) {
        m_otherWindow = findSettingsWindow();
    }

    // Start from the blob the session daemon publishes right now, verbatim, so
    // that every setting we do not override (themes, colors, DTK values, ...)
    // is preserved exactly as it currently is.
    QByteArray data;
    if (m_otherWindow != XCB_NONE && m_otherWindow != m_ownWindow) {
        data = readProperty(m_otherWindow);
    }
    if (data.size() <= 64) {
        data = buildOwnBlob();
    }

    ++m_serial;
    m_published = true;
    m_publishedDpi = m_dpi;
    m_publishedScale = m_gdkWindowScale;
    m_publishedUnscaledDpi = m_gdkUnscaledDpi;
    m_publishedCursorThemeSize = m_scaledCursorThemeSize;
    m_publishedScreenDpiKeys = screenKeys;

    // Keep the blob serial in sync so readers see that the settings changed.
    if (data.size() >= 8) {
        data.replace(4, 4, toLe32(m_serial));
    }
    // The scale dependent values are published with the daemon's unscaled
    // cursor theme size as the base. Reading it back from the blob would double
    // apply the scale, because the blob we write is also the one we read.
    setInteger(data, QByteArrayLiteral("Xft/DPI"), quint32(m_dpi));
    setInteger(data, QByteArrayLiteral("Gdk/WindowScalingFactor"), quint32(m_gdkWindowScale));
    setInteger(data, QByteArrayLiteral("Gdk/UnscaledDPI"), quint32(m_gdkUnscaledDpi));
    setInteger(data, QByteArrayLiteral("Gtk/CursorThemeSize"), quint32(m_scaledCursorThemeSize));
    publishScreenDpis(data, screenKeys);

    // The root window is where the standard readers look, our own window is
    // where the DDE readers look when we are the owner, and the daemon's
    // window is where they look otherwise.
    writeBlob(m_ownWindow, data);
    writeBlob(m_root, data);
    if (m_otherWindow != XCB_NONE && m_otherWindow != m_ownWindow) {
        writeBlob(m_otherWindow, data);
    }
}

} // namespace KWin
