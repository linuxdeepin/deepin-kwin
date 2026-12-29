/*
 * Copyright (C) 2017 ~ 2019 Deepin Technology Co., Ltd.
 *
 * Author:     zccrs <zccrs@live.com>
 *
 * Maintainer: zccrs <zhangjide@deepin.com>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
#include "kwinutils.h"

#include <QLibrary>
#include <QGuiApplication>
#include <QDebug>
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
#include <QX11Info>
#else
#include <private/qtx11extras_p.h>
#endif
#include <QMargins>
#include <QDateTime>
#include <QQmlEngine>
#include <QQmlContext>
#include <QAbstractNativeEventFilter>

#include "main.h"
#include "unmanaged.h"
#include "workspace.h"
#include "x11window.h"

#include "composite.h"
#include "scripting/scripting.h"
#include "tabbox/tabbox.h"
// #include "../../../utils/common.h"
#include "utils/xcbutils.h"

#include "xdgshellwindow.h"

// 为了访问 KWinEffects 的保护成员变量
#define protected public
#include <kwineffects.h>
#undef protected

#include <xcb/xcb.h>
#include <xcb/shape.h>

#include <functional>

#include "workspace.h"

using namespace KWin;

QHash<QObject *, QObject *> KWinUtils::waylandChameleonClients;

xcb_connection_t *KWinUtils::xcbConnection()
{
    // kwin_wayland 下 KWinUtils::xcbConnection() 为 NULL（平台名不是 xcb），
    // kwin 自己持有 XWayland 的连接；kwin_x11 下两者相同。
    if (xcb_connection_t *c = kwinApp()->x11Connection())
        return c;

    return QX11Info::connection();
}

xcb_window_t KWinUtils::rootWindow()
{
    if (kwinApp()->x11Connection())
        return kwinApp()->x11RootWindow();

    return QX11Info::appRootWindow();
}

static inline bool isPlatformX11()
{
    static bool x11 = QX11Info::isPlatformX11();
    return x11;
}

static xcb_atom_t internAtom(const char *name, bool only_if_exists)
{
    if (!name || *name == 0)
        return XCB_NONE;

    // Wayland 会话里 KWinUtils::xcbConnection() 为 NULL，必须用 kwin 持有的
    // XWayland 连接创建原子，否则 chameleon 的 _deepin_no_titlebar 等
    // 原子全部拿不到。
    xcb_connection_t *connection = KWinUtils::xcbConnection();
    if (!connection)
        return XCB_NONE;

    xcb_intern_atom_cookie_t cookie = xcb_intern_atom(connection, only_if_exists, strlen(name), name);
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(connection, cookie, 0);

    if (!reply)
        return XCB_NONE;

    xcb_atom_t atom = reply->atom;
    free(reply);

    return atom;
}

static QByteArray windowProperty(xcb_window_t WId, xcb_atom_t propAtom, xcb_atom_t typeAtom)
{
    QByteArray data;
    xcb_connection_t *xcb_connection = KWinUtils::xcbConnection();

    // kwin_wayland 下连接来自 kwin 持有的 XWayland 连接，不能按平台名拦截。
    if (!xcb_connection)
        return data;

    int offset = 0;
    int remaining = 0;

    do {
        xcb_get_property_cookie_t cookie = xcb_get_property(xcb_connection, false, WId,
                                                            propAtom, typeAtom, offset, 1024);
        xcb_get_property_reply_t *reply = xcb_get_property_reply(xcb_connection, cookie, NULL);
        if (!reply)
            break;

        remaining = 0;

        if (reply->type == typeAtom) {
            int len = xcb_get_property_value_length(reply);
            char *datas = (char *)xcb_get_property_value(reply);
            data.append(datas, len);
            remaining = reply->bytes_after;
            offset += len;
        }

        free(reply);
    } while (remaining > 0);

    return data;
}

static void setWindowProperty(xcb_window_t WId, xcb_atom_t propAtom, xcb_atom_t typeAtom, int format, const QByteArray &data)
{
    if (!isPlatformX11())
        return;

    xcb_connection_t *conn = KWinUtils::xcbConnection();

    if (format == 0 && data.isEmpty()) {
        xcb_delete_property(conn, WId, propAtom);
    } else {
        xcb_change_property(conn, XCB_PROP_MODE_REPLACE, WId, propAtom, typeAtom, format, data.length() * 8 / format, data.constData());
    }
}

static xcb_window_t getParentWindow(xcb_window_t WId)
{
    if (!isPlatformX11())
        return XCB_NONE;

    xcb_connection_t *xcb_connection = KWinUtils::xcbConnection();
    xcb_query_tree_cookie_t cookie = xcb_query_tree_unchecked(xcb_connection, WId);
    xcb_query_tree_reply_t *reply = xcb_query_tree_reply(xcb_connection, cookie, NULL);

    if (reply) {
        xcb_window_t parent = reply->parent;

        free(reply);

        return parent;
    }

    return XCB_WINDOW_NONE;
}

class KWinInterface
{
    typedef QObject *(*WorkspaceFindShellClient)(void *, quint32);

public:
    KWinInterface()
    {
    }

    WorkspaceFindShellClient findWaylandWindow{nullptr};
};

Q_GLOBAL_STATIC(KWinInterface, interface)

class KWinUtilsPrivate : public QAbstractNativeEventFilter
{
public:
    KWinUtilsPrivate(KWinUtils *utils)
        : q(utils)
    {
        // 不能按 isPlatformX11() 拦截：Wayland 会话里 kwin_wayland 也是
        // XWayland 客户端的窗口管理器。这里连接可能还没建立，惰性创建
        // 放到 updateWMSupported() 里。
        if (KWinUtils::xcbConnection()) {
            _NET_SUPPORTED = internAtom("_NET_SUPPORTED", false);
        }

        // 监视根窗口 _NET_SUPPORTED：kwin_wayland 下 chameleon 在 X11 连接刚
        // 建立时就会写入 deepin 原子，但此时该属性可能尚未被其他组件创建，
        // 随后会被整体覆盖。监听该属性的变化，在它被改写后重新补齐。
        monitorRootWindowProperty = true;
    }

    static bool isShapeNotifyEvent(int type)
    {
        return Xcb::Extensions::self()->shapeNotifyEvent() == type;
    }

    void updateWMSupported() {
        // Wayland 会话里 kwin_wayland 是 XWayland 客户端的窗口管理器，XWayland 根窗口
        // 就是 X11 客户端查询 _NET_SUPPORTED 的根窗口，所以这里不能按 QX11Info::isPlatformX11()
        // （它只认平台名为 xcb）拦截；改为检查 X11 连接是否可用。否则 deepin
        // 原子（_deepin_no_titlebar 等）不会出现在 _NET_SUPPORTED 中，平台插件
        // hasNoTitlebar() 检测失败，X11 DTK 窗口无法启用无标题栏/剪裁等特性。
        if (!KWinUtils::xcbConnection())
            return;

        if (wmSupportedList.isEmpty() && removedWMSupportedList.isEmpty()) {
            return;
        }

        // 连接建立晚于 KWinUtilsPrivate 构造时（Wayland 会话），_NET_SUPPORTED
        // 原子可能还没创建，这里补创建。
        if (!_NET_SUPPORTED)
            _NET_SUPPORTED = internAtom("_NET_SUPPORTED", false);

        QByteArray net_wm_atoms = windowProperty(KWinUtils::rootWindow(), _NET_SUPPORTED, XCB_ATOM_ATOM);
        QVector<xcb_atom_t> atom_list;

        atom_list.resize(net_wm_atoms.size() / sizeof(xcb_atom_t));
        memcpy(atom_list.data(), net_wm_atoms.constData(), net_wm_atoms.size());

        if (!removedWMSupportedList.isEmpty()) {
            bool removed = false;

            for (xcb_atom_t atom : removedWMSupportedList) {
                if (atom_list.removeAll(atom) > 0) {
                    removed = true;
                }
            }

            if (removed) {
                xcb_change_property(KWinUtils::xcbConnection(), XCB_PROP_MODE_REPLACE, KWinUtils::rootWindow(),
                                    _NET_SUPPORTED, XCB_ATOM_ATOM, 32, atom_list.size(), atom_list.constData());
            }

            removedWMSupportedList.clear();
        }

        QVector<xcb_atom_t> new_atoms;

        for (xcb_atom_t atom : wmSupportedList) {
            if (!atom_list.contains(atom)) {
                new_atoms.append(atom);;
            }
        }

        if (!new_atoms.isEmpty()) {
            // 用 APPEND 只追加缺失的原子：若此时根窗口 _NET_SUPPORTED 还不存在
            // （XWayland 刚建立连接、其他组件尚未创建），追加会失败但不会破坏
            // 后续由其他组件写入的完整列表，之后由 _d_onPropertyChanged 再补齐。
            xcb_change_property(KWinUtils::xcbConnection(), XCB_PROP_MODE_APPEND, KWinUtils::rootWindow(),
                                _NET_SUPPORTED, XCB_ATOM_ATOM, 32, new_atoms.size(), new_atoms.constData());
        }
    }

    void _d_onPropertyChanged(xcb_atom_t atom)
    {
        if (atom != _NET_SUPPORTED)
            return;

        quint64 current_time = QDateTime::currentMSecsSinceEpoch();

        // 防止被短时间内多次调用形成死循环
        if (current_time - lastUpdateTime < 500) {
            lastUpdateTime = current_time;
            return;
        } else {
            lastUpdateTime = current_time;
        }

        updateWMSupported();
    }
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    bool nativeEventFilter(const QByteArray &eventType, void *message, long *result) override
#else
    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override
#endif
    {
        Q_UNUSED(eventType)
        Q_UNUSED(result)

        xcb_generic_event_t *event = reinterpret_cast<xcb_generic_event_t*>(message);
        uint response_type = event->response_type & ~0x80;

        // kwin_wayland 下事件来自 kwin 持有的 XWayland 连接，不能按平台名拦截，
        // 否则 chameleon 收不到根窗口属性变化，无法在 _NET_SUPPORTED 被覆盖后补齐。
        if (!KWinUtils::xcbConnection())
            return false;

        if (response_type == XCB_PROPERTY_NOTIFY) {
            xcb_property_notify_event_t *ev = reinterpret_cast<xcb_property_notify_event_t*>(event);

            if (Q_UNLIKELY(monitorProperties.contains(ev->atom))) {
                Q_EMIT q->windowPropertyChanged(ev->window, ev->atom);
            }

            if (Q_LIKELY(monitorRootWindowProperty)) {
                static xcb_window_t root = static_cast<xcb_window_t>(KWinUtils::rootWindow());

                if (Q_UNLIKELY(ev->window == root)) {
                    _d_onPropertyChanged(ev->atom);
                }
            }
        } else if (isShapeNotifyEvent(response_type)) {
            xcb_window_t window = reinterpret_cast<xcb_shape_notify_event_t*>(event)->affected_window;

            Q_EMIT q->windowShapeChanged(window);
        } else if (response_type == XCB_CLIENT_MESSAGE) {
            xcb_client_message_event_t *message = reinterpret_cast<xcb_client_message_event_t*>(event);

            static xcb_atom_t WM_PROTOCOLS = ::internAtom("WM_PROTOCOLS", false);
            static xcb_atom_t _NET_WM_PING = ::internAtom("_NET_WM_PING", false);

            if (message->type == WM_PROTOCOLS && message->data.data32[0] == _NET_WM_PING) {
                xcb_timestamp_t timestamp = message->data.data32[1];
                xcb_window_t window = message->data.data32[2];

                Q_EMIT q->pingEvent(window, timestamp);
            }
        }

        return false;
    }

    void ensureInstallFilter() {
        if (filterInstalled)
            return;

        filterInstalled = true;
        qApp->installNativeEventFilter(this);
    }

    void maybeRemoveFilter() {
        if (!filterInstalled)
            return;

        if (monitorProperties.isEmpty()) {
            filterInstalled = false;
            qApp->removeNativeEventFilter(this);
        }
    }

    KWinUtils *q;

    QList<xcb_atom_t> wmSupportedList;
    QList<xcb_atom_t> removedWMSupportedList;
    QSet<xcb_atom_t> monitorProperties;
    // 必须初始化为 XCB_ATOM_NONE：Wayland 会话下构造时 XWayland 连接还没建立，
    // 若不初始化则保留未定义垃圾值，updateWMSupported() 里的惰性创建判断
    // （if (!_NET_SUPPORTED)）会因垃圾值非 0 而跳过，随后用垃圾原子调用
    // xcb_change_property 得到 BadAtom，deepin 原子永远写不进 _NET_SUPPORTED。
    xcb_atom_t _NET_SUPPORTED = XCB_ATOM_NONE;
    qint64 lastUpdateTime = 0;
    bool initialized = false;
    bool filterInstalled = false;
    bool monitorRootWindowProperty = false;
};

KWinUtils::KWinUtils(QObject *parent)
    : QObject(parent)
    , d(new KWinUtilsPrivate(this))
{
}

void KWinUtils::setInitialized()
{
    if (d->initialized)
        return;

    d->initialized = true;

    Q_EMIT initialized();
}

KWinUtils::~KWinUtils()
{

}

KWinUtils *KWinUtils::instance()
{
    static KWinUtils *self = new KWinUtils();

    return self;
}

QObject *KWinUtils::findObjectByClassName(const QByteArray &name, const QObjectList &list)
{
    for (QObject *obj : list) {
        if (obj->metaObject()->className() == name) {
            return obj;
        }
    }

    return nullptr;
}

KWin::Workspace *KWinUtils::workspace()
{
    return KWin::Workspace::self();
}

QObject *KWinUtils::compositor()
{
    return KWin::Compositor::self();
}

QObject *KWinUtils::scripting()
{
    return KWin::Scripting::self();
}

void KWinUtils::scriptingRegisterObject(const QString& name, QObject* o)
{
    if (scripting()) {
        auto engine = scripting()->findChild<QQmlEngine*>();
        if (engine) {
            engine->rootContext()->setContextProperty(name, o);
        }
    }
}

QObject *KWinUtils::tabBox()
{
    return workspace() ? workspace()->tabbox() : nullptr;
}

QObject *KWinUtils::virtualDesktop()
{
    if (!workspace())
        return nullptr;

    return findObjectByClassName("KWin::VirtualDesktopManager", workspace()->children());
}

QObjectList KWinUtils::clientList()
{
    if (!workspace())
        return {};

    QList<KWin::Window*> clients = workspace()->allClientList();
    QObjectList list;
    for (KWin::Window *c : clients) {
        list << c;
    }

    return list;
}

QObjectList KWinUtils::unmanagedList()
{
    QObjectList list;
    if (!workspace())
        return list;

    // 在查找函数中将所有Unmanaged对象保存起来
    auto get_all = [&list] (const KWin::Unmanaged *unmanaged) {
        list << reinterpret_cast<QObject*>(const_cast<KWin::Unmanaged*>(unmanaged));
        return false;
    };

    Workspace::self()->findUnmanaged(get_all);

    return list;
}

QObject *KWinUtils::findClient(KWinUtils::Predicate predicate, quint32 window)
{
    if (!workspace())
        return nullptr;
    if (!QX11Info::isPlatformX11()) {
        QObject *shellClient = interface->findWaylandWindow(workspace(), window);
        if (shellClient) {
            return shellClient;
        }
    }

    return Workspace::self()->findClient(KWin::Predicate(static_cast<int>(predicate)), window);
}

bool KWinUtils::isShowSplitMenu()
{
    if (!workspace())
        return false;

    return workspace()->isSplitMenuVisible();
}

void KWinUtils::showSplitMenu(const QRect &rect, uint32_t client_id)
{
    if (workspace())
        workspace()->showSplitMenu(rect, client_id);
}

void KWinUtils::hideSplitMenu(bool delay)
{
    if (workspace())
        workspace()->hideSplitMenu(delay);
}

void KWinUtils::setSplitMenuKeepShowing(bool keep)
{
    if (workspace())
        workspace()->setSplitMenuKeepShowing(keep);
}

QObject *KWinUtils::findUnmanaged(quint32 window)
{
    return workspace() ? workspace()->findUnmanaged(window) : nullptr;
}

void KWinUtils::clientCheckNoBorder(QObject *client)
{
    if (QX11Info::isPlatformX11()) {
        KWin::X11Window* x11Client = dynamic_cast<KWin::X11Window*>(client);
        x11Client->checkNoBorder();
    }
}

bool KWinUtils::sendPingToWindow(quint32 WId, quint32 timestamp)
{
    //Workspace::self()->sendPingToWindow(WId, timestamp);
    return true;
}

bool KWinUtils::sendPingToWindow(QObject *client, quint32 timestamp)
{
    bool ok = false;
    xcb_window_t wid = getWindowId(client, &ok);

    if (!ok) {
        return false;
    }

    return sendPingToWindow(wid, timestamp);
}

qulonglong KWinUtils::getWindowId(const QObject *client, bool *ok)
{
    // kwin class: Toplevel
    return client->property("windowId").toLongLong(ok);
}

int KWinUtils::getWindowDepth(const QObject *client)
{
    bool ok = false;
    xcb_window_t win_id = getWindowId(client, &ok);

    if (!ok)
        return 0;

    if (!isPlatformX11())
        return 0;

    xcb_get_geometry_cookie_t cookit = xcb_get_geometry(KWinUtils::xcbConnection(), win_id);
    xcb_generic_error_t *error = nullptr;
    xcb_get_geometry_reply_t *reply = xcb_get_geometry_reply(KWinUtils::xcbConnection(), cookit, &error);

    if (error) {
        return 0;
    }

    int depth = reply->depth;
    free(reply);

    return depth;
}

QByteArray KWinUtils::readWindowProperty(quint32 WId, quint32 atom, quint32 type)
{
    return windowProperty(WId, atom, type);
}

QByteArray KWinUtils::readWindowProperty(const QObject *client, quint32 atom, quint32 type)
{
    bool ok = false;
    xcb_window_t wid = getWindowId(client, &ok);

    if (!ok) {
        return QByteArray();
    }

    return windowProperty(wid, atom, type);
}

void KWinUtils::setWindowProperty(quint32 WId, quint32 atom, quint32 type, int format, const QByteArray &data)
{
    ::setWindowProperty(WId, atom, type, format, data);
}

void KWinUtils::setWindowProperty(const QObject *client, quint32 atom, quint32 type, int format, const QByteArray &data)
{
    bool ok = false;
    xcb_window_t wid = getWindowId(client, &ok);

    if (!ok) {
        return;
    }

    ::setWindowProperty(wid, atom, type, format, data);
}

uint KWinUtils::virtualDesktopCount()
{
    if (virtualDesktop()) {
        return virtualDesktop()->property("count").toUInt();
    }

    return 0;
}

uint KWinUtils::currentVirtualDesktop()
{
    if (virtualDesktop()) {
        return virtualDesktop()->property("current").toUInt();
    }

    return 0;
}

bool KWinUtils::compositorIsActive()
{
    QObject *c = compositor();

    if (!c)
        return false;

    QObject *c_dbus = findObjectByClassName("KWin::CompositorDBusInterface", c->children());

    if (!c_dbus) {
        return QX11Info::isCompositingManagerRunning();
    }

    return c_dbus->property("active").toBool();
}

quint32 KWinUtils::internAtom(const QByteArray &name, bool only_if_exists)
{
    return ::internAtom(name.constData(), only_if_exists);
}

quint32 KWinUtils::getXcbAtom(const QString &name, bool only_if_exists) const
{
    return internAtom(name.toLatin1(), only_if_exists);
}

bool KWinUtils::isSupportedAtom(quint32 atom) const
{
    if (atom == XCB_ATOM_NONE) {
        return false;
    }

    static xcb_atom_t _NET_SUPPORTED = internAtom("_NET_SUPPORTED", true);

    if (_NET_SUPPORTED == XCB_ATOM_NONE) {
        return false;
    }

    const QByteArray &datas = windowProperty(KWinUtils::rootWindow(), _NET_SUPPORTED, XCB_ATOM_ATOM);
    const xcb_atom_t *atoms = reinterpret_cast<const xcb_atom_t *>(static_cast<const void *>(datas.constData()));

    for (int i = 0; i < datas.size() / (int)sizeof(xcb_atom_t); ++i ) {
        if (atoms[i] == atom) {
            return true;
        }
    }

    return false;
}

QVariant KWinUtils::getGtkFrame(const QObject *window) const
{
    if (!window) {
        return QVariant();
    }

    bool ok = false;
    qulonglong wid = getWindowId(window, &ok);

    if (!ok) {
        return QVariant();
    }

    static xcb_atom_t property_atom = internAtom("_GTK_FRAME_EXTENTS", true);

    if (property_atom == XCB_ATOM_NONE) {
        return QVariant();
    }

    const QByteArray &data = windowProperty(wid, property_atom, XCB_ATOM_CARDINAL);

    if (data.size() != 4 * 4)
        return QVariant();

    const int32_t *datas = reinterpret_cast<const int32_t *>(static_cast<const void *>(data.constData())); // left right top bottom
    QVariantMap frame_margins {
        {"left", datas[0]},
        {"right", datas[1]},
        {"top", datas[2]},
        {"bottom", datas[3]}
    };

    return frame_margins;
}

bool KWinUtils::isDeepinOverride(const QObject *window) const
{
    bool ok = false;
    qulonglong wid;
    QByteArray data;

    if (!isPlatformX11()) {
        return false;
    }

    static xcb_atom_t property_atom = internAtom("_DEEPIN_OVERRIDE", true);
    if (property_atom == XCB_ATOM_NONE) {
        goto out;
    }

    if (!window) {
        goto out;
    }

    wid = getWindowId(window, &ok);
    if (!ok) {
        goto out;
    }

    data = windowProperty(wid, property_atom, XCB_ATOM_CARDINAL);
    if (data.size() != 4)
        goto out;

    return *reinterpret_cast<const int32_t *>(static_cast<const void *>(data.constData())) == 1;

out:
    return false;
}

QVariant KWinUtils::getParentWindow(const QObject *window) const
{
    bool ok = false;
    if (!isPlatformX11()) {
        return QVariant();
    }

    qulonglong wid = getWindowId(window, &ok);

    if (!ok) {
        return QVariant();
    }

    return ::getParentWindow(wid);
}

void KWinUtils::setDarkTheme(bool isDark)
{
    KWin::Workspace *ws = static_cast<KWin::Workspace *>(workspace());
    if (ws) {
        ws->setDarkTheme(isDark);
    }
}

void KWinUtils::addSupportedProperty(quint32 atom, bool enforce)
{
    // X11 连接未就绪时原子可能还是 XCB_NONE（0），把它加进列表会让后续
    // xcb_change_property 携带非法原子而整体失败，必须跳过。
    if (atom == XCB_NONE)
        return;

    if (d->wmSupportedList.contains(atom))
        return;

    d->wmSupportedList.append(atom);

    if (enforce) {
        d->updateWMSupported();
    }
}

void KWinUtils::removeSupportedProperty(quint32 atom, bool enforce)
{
    if (atom == XCB_NONE)
        return;

    d->wmSupportedList.removeOne(atom);
    d->removedWMSupportedList.append(atom);

    if (enforce) {
        d->updateWMSupported();
    }
}

void KWinUtils::addWindowPropertyMonitor(quint32 property_atom)
{
    d->monitorProperties.insert(property_atom);
    d->ensureInstallFilter();
}

void KWinUtils::removeWindowPropertyMonitor(quint32 property_atom)
{
    d->monitorProperties.remove(property_atom);
    d->maybeRemoveFilter();
}

bool KWinUtils::isCompositing()
{
    return compositorIsActive();
}

bool KWinUtils::buildNativeSettings(QObject *baseObject, quint32 windowID)
{
    static QFunctionPointer build_function = qApp->platformFunction("_d_buildNativeSettings");

    if (!build_function) {
        return false;
    }

    return reinterpret_cast<bool(*)(QObject*, quint32)>(build_function)(baseObject, windowID);
}

bool KWinUtils::isInitialized() const
{
    return d->initialized;
}

void KWinUtils::WalkThroughWindows()
{
    KWin::TabBox::TabBox *tabbox = static_cast<KWin::TabBox::TabBox *>(tabBox());
    if (tabbox) {
        tabbox->slotWalkThroughWindows();
    }
}

void KWinUtils::WalkBackThroughWindows()
{
    KWin::TabBox::TabBox *tabbox = static_cast<KWin::TabBox::TabBox *>(tabBox());
    if (tabbox) {
        tabbox->slotWalkBackThroughWindows();
    }
}

void KWinUtils::WindowMove()
{
    KWin::Workspace *ws = static_cast<KWin::Workspace *>(workspace());
    if (ws) {
        ws->slotWindowMove();
    }
}

void KWinUtils::WindowMaximize()
{
    KWin::Workspace *ws = static_cast<KWin::Workspace *>(workspace());
    if (ws) {
        ws->slotWindowMaximize();
    }
}

void KWinUtils::ShowWorkspacesView()
{

}

void KWinUtils::ShowAllWindowsView()
{

}

void KWinUtils::ShowWindowsView()
{

}

KWaylandServer::DDEShellSurfaceInterface *KWinUtils::getDDEShellSurface(QObject * shellClient)
{
    if (!shellClient) {
        return nullptr;
    }

    KWin::Window* c = dynamic_cast<KWin::Window*>(shellClient);
    return Workspace::self()->getDDEShellSurface(c);
}

void KWinUtils::insertChameleon(QObject *decorationClient, QObject *client)
{
    if (decorationClient) {
        waylandChameleonClients.insert(decorationClient, client);
    }
}

QObject *KWinUtils::findObjectByDecorationClient(QObject *decorationClient)
{
    auto it = waylandChameleonClients.find(decorationClient);
    if (it != waylandChameleonClients.end()) {
        return it.value();
    }
    return nullptr;
}
#include "moc_kwinutils.cpp"
