/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2026 Yixue Wang <wangyixue@uniontech.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "xsettings.h"

#include "utils/xcbutils.h"

#include <QtEndian>

#include <cmath>
#include <utility>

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

// Where a setting lives inside a raw settings blob.
struct SettingLocation
{
    bool valid = false;
    int start = -1;
    int end = -1;
    // Offset of the integer value, only set for integer settings.
    int valueOffset = -1;
};

// Walks the blob the same way the readers do and locates the setting with this
// exact name. An exact name match is required: the name of an output is used
// both padded and trimmed, so one name is a prefix of the other.
SettingLocation findSetting(const QByteArray &blob, const QByteArray &name)
{
    SettingLocation location;
    if (blob.size() < 12 || quint8(blob.at(0)) != LsbFirst) {
        return location;
    }
    const quint32 count = readU32(blob.constData() + 8, true);
    int offset = 12;
    for (quint32 i = 0; i < count; ++i) {
        if (offset + 8 > blob.size()) {
            return location;
        }
        const int start = offset;
        const quint8 type = quint8(blob.at(offset));
        offset += 2;
        const quint16 nameLength = readU16(blob.constData() + offset, true);
        offset += 2;
        if (offset + nameLength > blob.size()) {
            return location;
        }
        const QByteArray settingName = blob.mid(offset, nameLength);
        offset += nameLength;
        offset = (offset + 3) & ~3;
        if (offset + 4 > blob.size()) {
            return location;
        }
        offset += 4; // serial
        int valueOffset = -1;
        if (type == TypeString) {
            if (offset + 4 > blob.size()) {
                return location;
            }
            const quint32 valueLength = readU32(blob.constData() + offset, true);
            // The length is read from the blob, so it has to be checked against
            // the bytes that are left before it is used: adding a bogus length
            // would wrap the offset and turn the walk below into an out of
            // bounds read.
            if (valueLength > quint32(blob.size() - offset - 4)) {
                return location;
            }
            offset += 4 + valueLength;
            offset = (offset + 3) & ~3;
        } else if (type == TypeInteger) {
            valueOffset = offset;
            offset += 4;
        } else if (type == TypeColor) {
            offset += 8;
        } else {
            return location;
        }
        if (offset > blob.size()) {
            return location;
        }
        if (settingName == name) {
            location.valid = true;
            location.start = start;
            location.end = offset;
            location.valueOffset = valueOffset;
            return location;
        }
    }
    return location;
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
    const int integerScale = qMax(1, int(std::ceil(scale)));
    // GTK resolves the cursor size from Gtk/CursorThemeSize and hands it to
    // XcursorSetDefaultSize(), which then wins over the Xcursor.size X resource.
    // Published unscaled, the key would pin every GTK client to a small cursor
    // bitmap whatever Xcursor.size says, so it carries the scale here.
    const int scaledCursorThemeSize = qMax(1, qRound(cursorThemeSize * scale));
    m_dpi = dpi;
    m_integerScale = integerScale;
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
    const SettingLocation location = findSetting(blob, name);
    if (!location.valid || location.valueOffset < 0) {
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

void X11XSettings::setScreenDpis(QByteArray &blob)
{
    // Qt's XCB platform plugin resolves the DPI of a screen under
    // "Qt/DPI/<screen name>", where the name is QScreen::name(), that is the
    // RandR output name as reported to X clients. Taking the name from RandR
    // rather than from the Wayland output keeps the key identical to what Qt
    // derives, including when the name carries trailing padding.
    Xcb::RandR::ScreenResources resources(m_root);
    if (resources.isNull()) {
        return;
    }
    const xcb_randr_crtc_t *crtcs = resources.crtcs();
    if (!crtcs) {
        return;
    }

    QByteArrayList keys;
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
            // Use the raw bytes, exactly like QScreen::name() does: Xwayland
            // reports the name padded to the maximum length it reserves, and
            // decodes to a string with the padding included.
            const QByteArray name(reinterpret_cast<const char *>(xcb_randr_get_output_info_name(info)),
                                  info->name_len);
            if (name.isEmpty()) {
                continue;
            }
            setInteger(blob, QByteArrayLiteral("Qt/DPI/") + name, quint32(m_dpi));
            keys.append(name);

            // Also publish the name up to its first NUL. The session daemon
            // publishes "Qt/DPI/<short name>" with a DPI that does not follow
            // the scale, and whether a client matches the padded or the plain
            // name depends on the Xwayland version. Both must carry the same
            // value, otherwise the stale one would pin the scale.
            const int nul = name.indexOf('\0');
            const QByteArray shortName = nul < 0 ? QByteArray() : name.left(nul);
            if (!shortName.isEmpty() && shortName != name) {
                setInteger(blob, QByteArrayLiteral("Qt/DPI/") + shortName, quint32(m_dpi));
                keys.append(shortName);
            }
        }
    }

    // Drop the keys of screens that are gone, so a disconnected output does
    // not keep publishing a stale DPI.
    for (const QByteArray &key : std::as_const(m_publishedScreenDpiKeys)) {
        if (!keys.contains(key)) {
            removeInteger(blob, QByteArrayLiteral("Qt/DPI/") + key);
        }
    }
    m_publishedScreenDpiKeys = keys;
}

void X11XSettings::removeInteger(QByteArray &blob, const QByteArray &name)
{
    const SettingLocation location = findSetting(blob, name);
    if (!location.valid) {
        return;
    }
    blob.remove(location.start, location.end - location.start);
    blob.replace(8, 4, toLe32(readU32(blob.constData() + 8, true) - 1));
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
                  toLe32(quint32(m_integerScale)));
    appendSetting(data, m_serial, QByteArrayLiteral("Gdk/UnscaledDPI"), TypeInteger,
                  toLe32(quint32(96 * 1024)));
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

    // Publish only when one of the scale dependent values actually changes.
    // Re-writing unchanged settings would make every reader re-apply them (and
    // repaint), and would also overwrite the settings the session daemon
    // updates in between.
    if (m_published && quint32(m_dpi) == m_publishedDpi && m_integerScale == m_publishedScale
        && m_scaledCursorThemeSize == m_publishedCursorThemeSize) {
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
    m_publishedScale = m_integerScale;
    m_publishedCursorThemeSize = m_scaledCursorThemeSize;

    // Keep the blob serial in sync so readers see that the settings changed.
    if (data.size() >= 8) {
        data.replace(4, 4, toLe32(m_serial));
    }
    // The scale dependent values are published with the daemon's unscaled
    // cursor theme size as the base. Reading it back from the blob would double
    // apply the scale, because the blob we write is also the one we read.
    setInteger(data, QByteArrayLiteral("Xft/DPI"), quint32(m_dpi));
    setInteger(data, QByteArrayLiteral("Gdk/WindowScalingFactor"), quint32(m_integerScale));
    setInteger(data, QByteArrayLiteral("Gdk/UnscaledDPI"), quint32(96 * 1024));
    setInteger(data, QByteArrayLiteral("Gtk/CursorThemeSize"), quint32(m_scaledCursorThemeSize));
    setScreenDpis(data);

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
