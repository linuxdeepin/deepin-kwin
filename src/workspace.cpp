/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 1999, 2000 Matthias Ettrich <ettrich@kde.org>
    SPDX-FileCopyrightText: 2003 Lubos Lunak <l.lunak@kde.org>
    SPDX-FileCopyrightText: 2019 Vlad Zahorodnii <vlad.zahorodnii@kde.org>
    SPDX-FileCopyrightText: 2022 Natalie Clarius <natalie_clarius@yahoo.de>

    SPDX-License-Identifier: GPL-2.0-or-later
*/
// own
#include "workspace.h"
// kwin libs
#include <kwinglplatform.h>
// kwin
#include "core/output.h"
#if KWIN_BUILD_ACTIVITIES
#include "activities.h"
#endif
#include "appmenu.h"
#include "atoms.h"
#include "composite.h"
#include "core/outputbackend.h"
#include "core/outputconfiguration.h"
#include "core/renderbackend.h"
#include "cursor.h"
#include "dbusinterface.h"
#include "deleted.h"
#include "dockrect.h"
#include "effects.h"
#include "focuschain.h"
#include "group.h"
#include "input.h"
#include "internalwindow.h"
#include "killwindow.h"
#include "moving_client_x11_filter.h"
#include "netinfo.h"
#include "outline.h"
#include "placement.h"
#include "pluginmanager.h"
#include "rules.h"
#include "screenedge.h"
#include "scripting/scripting.h"
#include "syncalarmx11filter.h"
#include "tiles/tilemanager.h"
#include "x11window.h"
#if KWIN_BUILD_TABBOX
#include "tabbox.h"
#endif
#include "decorations/decorationbridge.h"
#include "main.h"
#include "mirrormodecursor.h"
#include "mirrormodedbus.h"
#include "placeholderinputeventfilter.h"
#include "placeholderoutput.h"
#include "placementtracker.h"
#include "tiles/tilemanager.h"
#include "unmanaged.h"
#include "useractions.h"
#include "utils/xcbutils.h"
#include "virtualdesktops.h"
#include "was_user_interaction_x11_filter.h"
#include "wayland_server.h"
#include "xwaylandwindow.h"
#include "xdgshellwindow.h"
#include "splitscreen/splitmanage.h"
#include "splitscreen/splitmenu.h"
#include "configreader.h"
#include "composite.h"
#include "windowstyle/windowstylemanager.h"
#include "utils/dconfig_reader.h"
#include "debugpixmap.h"
#include "ddedock_interface.h"

// KDE
#include <KConfig>
#include <KConfigGroup>
#include <KLocalizedString>
#include <KStartupInfo>
// Qt
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingReply>
#include <QFont>
#include <QFuture>
#include <QFutureWatcher>
#include <QPainter>
#include <QScreen>
#include <QtConcurrentRun>

// xcb
#include <xcb/xinerama.h>

#ifdef BUILD_ON_V25
#define DBUS_APPEARANCE_SERVICE "org.deepin.dde.Appearance1"
#define DBUS_APPEARANCE_OBJ "/org/deepin/dde/Appearance1"
#define DBUS_APPEARANCE_INTF "org.deepin.dde.Appearance1"
#else
#define DBUS_APPEARANCE_SERVICE "com.deepin.daemon.Appearance"
#define DBUS_APPEARANCE_OBJ "/com/deepin/daemon/Appearance"
#define DBUS_APPEARANCE_INTF "com.deepin.daemon.Appearance"
#endif

#define CONFIGMANAGER_SERVICE   "org.desktopspec.ConfigManager"
#define CONFIGMANAGER_INTERFACE "org.desktopspec.ConfigManager"
#define CONFIGMANAGER_MANAGER_INTERFACE "org.desktopspec.ConfigManager.Manager"

#ifdef BUILD_ON_V25
#define DOCK_SERVICE_NAME "org.deepin.dde.daemon.Dock1"
#define DOCK_OBJECT_NAME "/org/deepin/dde/Dock1"
#define DOCK_INTERFACE_NAME "org.deepin.dde.daemon.Dock1"
#else
#define DOCK_SERVICE_NAME "com.deepin.dde.daemon.Dock"
#define DOCK_OBJECT_NAME "/com/deepin/dde/daemon/Dock"
#endif

namespace KWin
{

X11EventFilterContainer::X11EventFilterContainer(X11EventFilter *filter)
    : m_filter(filter)
{
}

X11EventFilter *X11EventFilterContainer::filter() const
{
    return m_filter;
}

ColorMapper::ColorMapper(QObject *parent)
    : QObject(parent)
{
    const xcb_screen_t *screen = Xcb::defaultScreen();
    m_default = screen->default_colormap;
    m_installed = screen->default_colormap;
}

ColorMapper::~ColorMapper()
{
}

void ColorMapper::update()
{
    xcb_colormap_t cmap = m_default;
    if (X11Window *c = dynamic_cast<X11Window *>(Workspace::self()->activeWindow())) {
        if (c->colormap() != XCB_COLORMAP_NONE) {
            cmap = c->colormap();
        }
    }
    if (cmap != m_installed) {
        xcb_install_colormap(kwinApp()->x11Connection(), cmap);
        m_installed = cmap;
    }
}

Workspace *Workspace::_self = nullptr;
Workspace::DelayedRaisingClientMode Workspace::_delayedRaisingClientMode = Workspace::DRCM_None;

Workspace::Workspace()
    : QObject(nullptr)
    // Unsorted
    , m_quickTileCombineTimer(nullptr)
    , active_popup(nullptr)
    , m_activePopupWindow(nullptr)
    , m_initialDesktop(1)
    , m_activeWindow(nullptr)
    , m_lastActiveWindow(nullptr)
    , m_moveResizeWindow(nullptr)
    , m_delayFocusWindow(nullptr)
    , force_restacking(false)
    , showing_desktop(false)
    , showing_desktop_effect(false)
    , showing_desktop_timestamp(-1U)
    , was_user_interaction(false)
    , block_focus(0)
    , m_userActionsMenu(new UserActionsMenu(this))
    , gesture_disabled_for_client(false)
    , m_sessionManager(new SessionManager(this))
    , m_focusChain(std::make_unique<FocusChain>())
    , m_applicationMenu(std::make_unique<ApplicationMenu>())
    , m_placementTracker(std::make_unique<PlacementTracker>(this))
    , m_splitManage(std::make_unique<SplitManage>())
    , m_splitBarState(false)
    , m_supportDmabufExt(false)
{
    // If KWin was already running it saved its configuration after loosing the selection -> Reread
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QFuture<void> reparseConfigFuture = QtConcurrent::run(options, &Options::reparseConfiguration);
#else
    QFuture<void> reparseConfigFuture = QtConcurrent::run(&Options::reparseConfiguration, options);
#endif

    _self = this;

#if KWIN_BUILD_ACTIVITIES
    if (kwinApp()->usesKActivities()) {
        m_activities = std::make_unique<Activities>();
    }
    if (m_activities) {
        connect(m_activities.get(), &Activities::currentChanged, this, &Workspace::updateCurrentActivity);
    }
#endif

    // PluginMgr needs access to the config file, so we need to wait for it for finishing
    reparseConfigFuture.waitForFinished();

    options->loadConfig();
    options->loadCompositingConfig(false);

    delayFocusTimer = nullptr;

    m_quickTileCombineTimer = new QTimer(this);
    m_quickTileCombineTimer->setSingleShot(true);

    m_rulebook = std::make_unique<RuleBook>();
    m_rulebook->load();

    m_screenEdges = std::make_unique<ScreenEdges>();

    // VirtualDesktopManager needs to be created prior to init shortcuts
    // and prior to TabBox, due to TabBox connecting to signals
    // actual initialization happens in init()
    VirtualDesktopManager::create(this);
    // dbus interface
    new VirtualDesktopManagerDBusInterface(VirtualDesktopManager::self());

#if KWIN_BUILD_TABBOX
    // need to create the tabbox before compositing scene is setup
    m_tabbox = std::make_unique<TabBox::TabBox>();
#endif

    if (!Compositor::self()) {
        Q_ASSERT(kwinApp()->operationMode() == Application::OperationMode::OperationModeX11);
        X11Compositor::create(this);
    }
    m_windowStyleManager = std::make_unique<WindowStyleManager>();
    m_debugPixmapManager = std::make_unique<DebugPixmap>();
    m_decorationBridge = std::make_unique<Decoration::DecorationBridge>();
    m_decorationBridge->init();
    connect(this, &Workspace::configChanged, m_decorationBridge.get(), &Decoration::DecorationBridge::reconfigure);

    m_outline = std::make_unique<Outline>();

    initShortcuts();

    init();

    new DBusInterface(this);
#ifdef BUILD_ON_V25
    QDBusConnection::sessionBus().connect(QString(), QString(), DBUS_DEEPIN_WM_INTF, "TileActiveWindowChanged", this, SLOT(tileActiveWindow(int)));
    QDBusConnection::sessionBus().connect(QString(), QString(), DBUS_DEEPIN_WM_INTF, "ToggleActiveWindowMaximizeChanged", this, SLOT(slotToggleWindowMaximize()));
    QDBusConnection::sessionBus().connect(QString(), QString(), DBUS_DEEPIN_WM_INTF, "MaximizeActiveWindowChanged", this, SLOT(slotWindowMaximize()));
    QDBusConnection::sessionBus().connect(QString(), QString(), DBUS_DEEPIN_WM_INTF, "UnMaximizeActiveWindowChanged", this, SLOT(slotWindowUnMaximize()));
#else
    QDBusConnection::sessionBus().connect(QString(), QString(), DBUS_DEEPIN_WM_INTF, "QuickTileWindow", this, SLOT(tileActiveWindow(uint)));
    QDBusConnection::sessionBus().connect(QString(), QString(), DBUS_DEEPIN_WM_INTF, "WindowMaximize", this, SLOT(slotToggleWindowMaximize()));
#endif

    QTimer::singleShot(3000, [] {
        struct ProhibitThread : public QThread
        {
            void run() override
            {
                QDBusInterface interfaceRequire(CONFIGMANAGER_SERVICE, "/", CONFIGMANAGER_INTERFACE, QDBusConnection::systemBus());
                interfaceRequire.setTimeout(100);
                QDBusReply<QDBusObjectPath> reply = interfaceRequire.call("acquireManager", "org.kde.kwin", "org.kde.kwin.icbc", "");
                if (reply.isValid()) {
                    QString path = reply.value().path();
                    QDBusInterface interfaceValue(CONFIGMANAGER_SERVICE, path, CONFIGMANAGER_MANAGER_INTERFACE, QDBusConnection::systemBus());
                    interfaceValue.setTimeout(100);
                    QDBusReply<QVariant> replyValue = interfaceValue.call("value", "ICBCProhibitEnabled");
                    if (replyValue.isValid() && replyValue.value().toBool()) {
                        //here,in icbc prohibit screen shot must auto start
                        //to check special client status.
                        QDBusInterface remoteApp(DBUS_PROHIBITSCREENSHOT_SERVICE, DBUS_PROHIBITSCREENSHOT_OBJ, DBUS_PROHIBITSCREENSHOT_INTF);
                        remoteApp.asyncCall("prohibited");
                    }
                }
            }
        } *prohibitThread = new ProhibitThread();
        connect(prohibitThread, &ProhibitThread::finished, prohibitThread, &ProhibitThread::deleteLater);
        prohibitThread->start();
    });
}

void Workspace::init()
{

    KSharedConfigPtr config = kwinApp()->config();
    m_screenEdges->setConfig(config);
    m_screenEdges->init();
    connect(options, &Options::configChanged, m_screenEdges.get(), &ScreenEdges::reconfigure);
    connect(VirtualDesktopManager::self(), &VirtualDesktopManager::layoutChanged, m_screenEdges.get(), &ScreenEdges::updateLayout);
    connect(this, &Workspace::windowActivated, m_screenEdges.get(), &ScreenEdges::checkBlocking);
    connect(this, &Workspace::windowMinimizedChanged, this, &Workspace::slotClientMinimizeChanged);

    connect(this, &Workspace::windowRemoved, m_focusChain.get(), &FocusChain::remove);
    connect(this, &Workspace::windowActivated, m_focusChain.get(), &FocusChain::setActiveWindow);
    connect(VirtualDesktopManager::self(), &VirtualDesktopManager::currentChanged, m_focusChain.get(), [this]() {
        m_focusChain->setCurrentDesktop(VirtualDesktopManager::self()->currentDesktop());
    });
    connect(options, &Options::separateScreenFocusChanged, m_focusChain.get(), &FocusChain::setSeparateScreenFocus);
    m_focusChain->setSeparateScreenFocus(options->isSeparateScreenFocus());

    slotOutputBackendOutputsQueried();
    connect(kwinApp()->outputBackend(), &OutputBackend::outputsQueried, this, &Workspace::slotOutputBackendOutputsQueried);

    // create VirtualDesktopManager and perform dependency injection
    VirtualDesktopManager *vds = VirtualDesktopManager::self();
    connect(vds, &VirtualDesktopManager::desktopCreated, this, &Workspace::slotDesktopAdded);
    connect(vds, &VirtualDesktopManager::desktopRemoved, this, &Workspace::slotDesktopRemoved);
    connect(vds, &VirtualDesktopManager::currentChanged, this, &Workspace::slotCurrentDesktopChanged);
    connect(vds, &VirtualDesktopManager::currentChanging, this, &Workspace::slotCurrentDesktopChanging);
    connect(vds, &VirtualDesktopManager::currentChangingCancelled, this, &Workspace::slotCurrentDesktopChangingCancelled);
    vds->setNavigationWrappingAround(options->isRollOverDesktops());
    connect(options, &Options::rollOverDesktopsChanged, vds, &VirtualDesktopManager::setNavigationWrappingAround);
    vds->setConfig(config);

    // Now we know how many desktops we'll have, thus we initialize the positioning object
    m_placement = std::make_unique<Placement>();

    // positioning object needs to be created before the virtual desktops are loaded.
    vds->load();
    vds->updateLayout();
    // makes sure any autogenerated id is saved, necessary as in case of xwayland, load will be called 2 times
    //  load is needed to be called again when starting xwayalnd to sync to RootInfo, see BUG 385260
    vds->save();

    m_clientDraggingWithContent = getDraggingWithContentStatus();

    m_initialDesktop = config->group("Workspace").readEntry("CurrentDesktop", 1);

    if (!VirtualDesktopManager::self()->setCurrent(m_initialDesktop)) {
        VirtualDesktopManager::self()->setCurrent(1);
    }

    reconfigureTimer.setSingleShot(true);
    updateToolWindowsTimer.setSingleShot(true);

    connect(&reconfigureTimer, &QTimer::timeout, this, &Workspace::slotReconfigure);
    connect(&updateToolWindowsTimer, &QTimer::timeout, this, &Workspace::slotUpdateToolWindows);

    // TODO: do we really need to reconfigure everything when fonts change?
    // maybe just reconfigure the decorations? Move this into libkdecoration?
    QDBusConnection::sessionBus().connect(QString(),
                                          QStringLiteral("/KDEPlatformTheme"),
                                          QStringLiteral("org.kde.KDEPlatformTheme"),
                                          QStringLiteral("refreshFonts"),
                                          this, SLOT(reconfigure()));

    m_activeWindow = nullptr;

    // We want to have some xcb connection while tearing down X11 components. We don't really
    // care if the xcb connection is broken or has an error.
    connect(kwinApp(), &Application::x11ConnectionChanged, this, &Workspace::initializeX11);
    connect(kwinApp(), &Application::x11ConnectionAboutToBeDestroyed, this, &Workspace::cleanupX11);

    connect(this, &Workspace::windowAdded, m_windowStyleManager.get(), &WindowStyleManager::onWindowAdded);
    connect(this, &Workspace::unmanagedAdded, m_windowStyleManager.get(), &WindowStyleManager::onWindowAdded);
    connect(this, &Workspace::internalWindowAdded, m_windowStyleManager.get(), &WindowStyleManager::onWindowAdded);

    initializeX11();

    Scripting::create(this);
    connect(this, &Workspace::windowStateChanged, this, &Workspace::updateWindowStates);

    if (auto server = waylandServer()) {
        connect(server, &WaylandServer::windowAdded, this, &Workspace::addWaylandWindow);
        connect(server, &WaylandServer::windowRemoved, this, &Workspace::removeWaylandWindow);
    }

    // broadcast that Workspace is ready, but first process all events.
    QMetaObject::invokeMethod(this, &Workspace::workspaceInitialized, Qt::QueuedConnection);

    // TODO: ungrabXServer()

    connect(this, &Workspace::windowAdded, m_placementTracker.get(), &PlacementTracker::add);
    connect(this, &Workspace::windowRemoved, m_placementTracker.get(), &PlacementTracker::remove);

    connect(this, &Workspace::windowAdded, m_splitManage.get(), &SplitManage::add);
    connect(this, &Workspace::windowRemoved, m_splitManage.get(), &SplitManage::remove);
    connect(this, &Workspace::unmanagedAdded, m_splitManage.get(), &SplitManage::add);
    connect(this, &Workspace::internalWindowAdded, m_splitManage.get(), &SplitManage::add);
    connect(this, &Workspace::preRemoveInternalWindow, m_splitManage.get(), &SplitManage::removeInternal);

    // Xcursor.size has to follow the cursor theme size as well as the scale.
    // The mouse cursor does not exist yet at this point (input is created
    // later), so bind once it becomes available.
    connect(Cursors::self(), &Cursors::currentCursorChanged, this, [this](Cursor *cursor) {
        if (!cursor || m_xcursorThemeCursor == cursor) {
            return;
        }
        m_xcursorThemeCursor = cursor;
        connect(
            cursor, &Cursor::themeChanged, this, [this]() {
                updateXcursorSize(kwinApp()->xwaylandScale());
            },
            Qt::UniqueConnection);
    });
#ifdef BUILD_ON_V25
    m_colorConfigReader = std::make_unique<ConfigReader>(DBUS_APPEARANCE_SERVICE, DBUS_APPEARANCE_OBJ, DBUS_APPEARANCE_INTF, "QtActiveColor");
    connect(m_colorConfigReader.get(), &ConfigReader::sigPropertyChanged, this, &Workspace::slotActiveColorChanged);
    m_iconConfigReader = std::make_unique<ConfigReader>(DBUS_APPEARANCE_SERVICE, DBUS_APPEARANCE_OBJ, DBUS_APPEARANCE_INTF, "IconTheme");
    connect(m_iconConfigReader.get(), &ConfigReader::sigPropertyChanged, this, &Workspace::slotIconThemeChanged);
#else
    QDBusConnection::sessionBus().connect(KWinDBusService, KWinDBusPath, KWinDBusPropertyInterface,
                                          "PropertiesChanged", this, SLOT(qtActiveColorChanged()));
    QDBusConnection::sessionBus().connect(DBUS_APPEARANCE_SERVICE, DBUS_APPEARANCE_OBJ, DBUS_APPEARANCE_INTF,
                                          "Changed", this, SLOT(slotIconThemeChanged(const QString &, const QString &)));
#endif
    m_placementTracker->init(getPlacementTrackerHash());

    m_fontSizeConfigReader = std::make_unique<ConfigReader>(DBUS_APPEARANCE_SERVICE, DBUS_APPEARANCE_OBJ, DBUS_APPEARANCE_INTF, "FontSize");
    m_fontFamilyConfigReader = std::make_unique<ConfigReader>(DBUS_APPEARANCE_SERVICE, DBUS_APPEARANCE_OBJ, DBUS_APPEARANCE_INTF, "StandardFont");

    DconfigRead<QString>("org.kde.kwin.cursor", "perferredOutput", m_perferredCursorOutput);

    m_dockServiceWatcher = new QDBusServiceWatcher(
        DOCK_SERVICE_NAME,
        QDBusConnection::sessionBus(),
        QDBusServiceWatcher::WatchForRegistration | QDBusServiceWatcher::WatchForUnregistration,
        this
    );

    connect(m_dockServiceWatcher, &QDBusServiceWatcher::serviceRegistered,
            this, &Workspace::slotDockServiceRegistered);
    connect(m_dockServiceWatcher, &QDBusServiceWatcher::serviceUnregistered,
            this, &Workspace::slotDockServiceUnregistered);

    if (QDBusConnection::sessionBus().interface()->isServiceRegistered(DOCK_SERVICE_NAME)) {
        slotDockServiceRegistered(DOCK_SERVICE_NAME);
    }

    setProcessSessionPath();

    QDBusInterface interfaceRequire(CONFIGMANAGER_SERVICE, "/", CONFIGMANAGER_INTERFACE, QDBusConnection::systemBus());
    QDBusReply<QDBusObjectPath> reply = interfaceRequire.call("acquireManager", "org.kde.kwin", "org.kde.kwin.compositing", "");
    if (reply.isValid()) {
        QString path = reply.value().path();
        QDBusInterface interfaceValue(CONFIGMANAGER_SERVICE, path, CONFIGMANAGER_MANAGER_INTERFACE, QDBusConnection::systemBus());
        QDBusReply<QVariant> replyValue = interfaceValue.call("value", "supportDmabufExt");
        m_supportDmabufExt = replyValue.value().toBool();
    } else {
        qCWarning(KWIN_CORE) << "[Workspace]Error in DConfig read supportDmabufExt reply: " << reply.error();
        m_supportDmabufExt = false;
    }
}

void Workspace::setProcessSessionPath()
{
    const QString sessionId = qEnvironmentVariable("XDG_SESSION_ID", QStringLiteral("auto"));
    QDBusMessage message = QDBusMessage::createMethodCall(DBUS_LOGIN_SERVICE, DBUS_MANAGER_PATH,
            DBUS_MANAGER_INTF, "GetSession");
    message.setArguments({sessionId});
    QDBusMessage reply = QDBusConnection::systemBus().call(message, QDBus::Block, 1000);
    if (reply.type() != QDBusMessage::ErrorMessage) {
        m_sessionPath = reply.arguments().constFirst().value<QDBusObjectPath>().path();
    }
}

QString Workspace::getProcessSessionPath() const
{
    return m_sessionPath;
}

QString Workspace::getPlacementTrackerHash()
{
    QStringList hashes;
    for (const auto &output : std::as_const(m_outputs)) {
        QCryptographicHash hash(QCryptographicHash::Md5);
        if (!output->edid().isEmpty()) {
            hash.addData(output->edid());
        } else {
            hash.addData(output->name().toLatin1());
        }
        const auto geometry = output->geometry();
        hash.addData(reinterpret_cast<const char *>(&geometry), sizeof(geometry));
        hashes.push_back(QString::fromLatin1(hash.result().toHex()));
    }
    std::sort(hashes.begin(), hashes.end());
    const auto hash = QCryptographicHash::hash(hashes.join(QString()).toLatin1(), QCryptographicHash::Md5);
    return QString::fromLatin1(hash.toHex());
}

void Workspace::updateWindowStates()
{
    qDeleteAll(m_windowStates);
    m_windowStates.clear();

    for(Window *client : stacking_order) {
        if (m_allClients.indexOf(client) < 0)
            continue;
        auto windowState = new WindowState();

        windowState->pid                = client->pid();
        windowState->windowId           = client->window() ? client->window() : client->frameId();
        windowState->isMinimized        = client->isMinimized();
        windowState->isFullScreen       = client->isFullScreen();
        windowState->isActive           = client->isActive();
        windowState->geometry.x         = client->frameGeometry().x();
        windowState->geometry.y         = client->frameGeometry().y();
        windowState->geometry.width     = client->frameGeometry().width();
        windowState->geometry.height    = client->frameGeometry().height();
        memcpy(windowState->resourceName, client->resourceName().data(), client->resourceName().size());

        m_windowStates.append(windowState);
    }
}

void Workspace::slotClientMinimizeChanged(KWin::Window *window)
{
    QDBusMessage message = QDBusMessage::createSignal("/KWin", "org.kde.KWin", "ClientMinimizeChanged");
    // D-Bus 参数类型保持 int，传入的是窗口 id 的 32 位位模式。
    message << static_cast<int32_t>(window->window()) << bool(window->isMinimized());
    QDBusConnection::sessionBus().send(message);
}

void Workspace::initializeX11()
{
    if (!kwinApp()->x11Connection()) {
        qCDebug(KWIN_CORE) << "[Workspace]No X11 connection, skipping X11 initialization";
        return;
    }

    atoms->retrieveHelpers();

    // first initialize the extensions
    Xcb::Extensions::self();
    m_colorMapper.reset(new ColorMapper(this));
    connect(this, &Workspace::windowActivated, m_colorMapper.get(), &ColorMapper::update);

    // Call this before XSelectInput() on the root window
    m_startup.reset(new KStartupInfo(
        KStartupInfo::DisableKWinModule | KStartupInfo::AnnounceSilenceChanges, this));

    // Select windowmanager privileges
    selectWmInputEventMask();

    if (kwinApp()->operationMode() == Application::OperationModeX11) {
        m_wasUserInteractionFilter.reset(new WasUserInteractionX11Filter);
        m_movingClientFilter.reset(new MovingClientX11Filter);
    }
    initMirrorMode();
    if (Xcb::Extensions::self()->isSyncAvailable()) {
        m_syncAlarmFilter.reset(new SyncAlarmX11Filter);
    }
    kwinApp()->updateXTime(); // Needed for proper initialization of user_time in Client ctor

    const uint32_t nullFocusValues[] = {true};
    m_nullFocus.reset(new Xcb::Window(QRect(-1, -1, 1, 1), XCB_WINDOW_CLASS_INPUT_ONLY, XCB_CW_OVERRIDE_REDIRECT, nullFocusValues));
    m_nullFocus->map();

    RootInfo *rootInfo = RootInfo::create();
    const auto vds = VirtualDesktopManager::self();
    vds->setRootInfo(rootInfo);
    rootInfo->activate();

    // TODO: only in X11 mode
    // Extra NETRootInfo instance in Client mode is needed to get the values of the properties
    NETRootInfo client_info(kwinApp()->x11Connection(), NET::ActiveWindow | NET::CurrentDesktop);
    bool sessionRestored = false;
#ifndef QT_NO_SESSIONMANAGER
    sessionRestored = qApp->isSessionRestored();
#endif
    if (!sessionRestored) {
        m_initialDesktop = client_info.currentDesktop();
        vds->setCurrent(m_initialDesktop);
    }

    // TODO: better value
    rootInfo->setActiveWindow(XCB_WINDOW_NONE);
    focusToNull();

    if (!sessionRestored) {
        ++block_focus; // Because it will be set below
    }

    {
        // Begin updates blocker block
        StackingUpdatesBlocker blocker(this);

        Xcb::Tree tree(kwinApp()->x11RootWindow());
        xcb_window_t *wins = xcb_query_tree_children(tree.data());

        QVector<Xcb::WindowAttributes> windowAttributes(tree->children_len);
        QVector<Xcb::WindowGeometry> windowGeometries(tree->children_len);

        // Request the attributes and geometries of all toplevel windows
        for (int i = 0; i < tree->children_len; i++) {
            windowAttributes[i] = Xcb::WindowAttributes(wins[i]);
            windowGeometries[i] = Xcb::WindowGeometry(wins[i]);
        }

        // Get the replies
        for (int i = 0; i < tree->children_len; i++) {
            Xcb::WindowAttributes attr(windowAttributes.at(i));

            if (attr.isNull()) {
                continue;
            }

            if (attr->override_redirect) {
                if (attr->map_state == XCB_MAP_STATE_VIEWABLE && attr->_class != XCB_WINDOW_CLASS_INPUT_ONLY) {
                    // ### This will request the attributes again
                    createUnmanaged(wins[i]);
                }
            } else if (attr->map_state != XCB_MAP_STATE_UNMAPPED) {
                if (Application::wasCrash()) {
                    fixPositionAfterCrash(wins[i], windowGeometries.at(i).data());
                }

                // ### This will request the attributes again
                createX11Window(wins[i], true);
            }
        }

        // Propagate windows, will really happen at the end of the updates blocker block
        updateStackingOrder(true);

        saveOldScreenSizes();
        updateClientArea();

        // NETWM spec says we have to set it to (0,0) if we don't support it
        NETPoint *viewports = new NETPoint[VirtualDesktopManager::self()->count()];
        rootInfo->setDesktopViewport(VirtualDesktopManager::self()->count(), *viewports);
        delete[] viewports;

        NETSize desktop_geometry;
        desktop_geometry.width = m_geometry.width();
        desktop_geometry.height = m_geometry.height();
        rootInfo->setDesktopGeometry(desktop_geometry);
        setShowingDesktop(false);
        setPreviewClientList({});

    } // End updates blocker block

    // TODO: only on X11?
    Window *newActiveWindow = nullptr;
    if (!sessionRestored) {
        --block_focus;
        newActiveWindow = findClient(Predicate::WindowMatch, client_info.activeWindow());
    }
    if (newActiveWindow == nullptr && activeWindow() == nullptr && should_get_focus.count() == 0) {
        // No client activated in manage()
        if (newActiveWindow == nullptr) {
            newActiveWindow = topWindowOnDesktop(VirtualDesktopManager::self()->currentDesktop());
        }
        if (newActiveWindow == nullptr) {
            newActiveWindow = findDesktop(true, VirtualDesktopManager::self()->currentDesktop());
        }
    }
    if (newActiveWindow != nullptr) {
        activateWindow(newActiveWindow);
    }
}

void Workspace::cleanupX11()
{
    // We expect that other components will unregister their X11 event filters after the
    // connection to the X server has been lost.

    StackingUpdatesBlocker blocker(this);

    // Use stacking_order, so that kwin --replace keeps stacking order.
    const QList<X11Window *> orderedClients = ensureStackingOrder(m_x11Clients);
    for (X11Window *client : orderedClients) {
        removeFromStack(client);
        client->releaseWindow(true);
    }

    // We need a shadow copy because windows get removed as we go through them.
    const QList<Unmanaged *> unmanaged = m_unmanaged;
    for (Unmanaged *overrideRedirect : unmanaged) {
        removeFromStack(overrideRedirect);
        overrideRedirect->release(ReleaseReason::KWinShutsDown);
    }

    manual_overlays.clear();

    VirtualDesktopManager *desktopManager = VirtualDesktopManager::self();
    desktopManager->setRootInfo(nullptr);

    X11Window::cleanupX11();
    RootInfo::destroy();
    Xcb::Extensions::destroy();

    m_colorMapper.reset();
    m_movingClientFilter.reset();
    m_startup.reset();
    m_nullFocus.reset();
    m_syncAlarmFilter.reset();
    m_wasUserInteractionFilter.reset();
}

Workspace::~Workspace()
{
    blockStackingUpdates(true);

    cleanupX11();

    if (waylandServer()) {
        const QList<Window *> waylandWindows = waylandServer()->windows();
        for (Window *window : waylandWindows) {
            window->destroyWindow();
            Q_EMIT windowStateChanged();
        }
    }

    // We need a shadow copy because windows get removed as we go through them.
    const QList<InternalWindow *> internalWindows = m_internalWindows;
    for (InternalWindow *window : internalWindows) {
        window->destroyWindow();
    }

    for (auto it = deleted.begin(); it != deleted.end();) {
        Q_EMIT deletedRemoved(*it);
        (*it)->finishCompositing();
        it = deleted.erase(it);
    }

    m_rulebook.reset();
    kwinApp()->config()->sync();

    qDeleteAll(m_windowStates);
    m_windowStates.clear();

    m_placement.reset();
    delete m_windowKeysDialog;

    if (m_placeholderOutput) {
        m_placeholderOutput->unref();
    }
    m_tileManagers.clear();

    for (Output *output : std::as_const(m_outputs)) {
        output->unref();
    }

    _self = nullptr;
}

namespace KWinKScreenIntegration
{
/// See KScreen::Output::hashMd5
QString outputHash(Output *output)
{
    if (!output->edid().isEmpty()) {
        QCryptographicHash hash(QCryptographicHash::Md5);
        hash.addData(output->edid());
        return QString::fromLatin1(hash.result().toHex());
    } else {
        return output->name();
    }
}

/// See KScreen::Config::connectedOutputsHash in libkscreen
QString connectedOutputsHash(const QVector<Output *> &outputs)
{
    QStringList hashedOutputs;
    hashedOutputs.reserve(outputs.count());
    for (auto output : std::as_const(outputs)) {
        if (!output->isPlaceholder() && !output->isNonDesktop()) {
            hashedOutputs << outputHash(output);
        }
    }
    std::sort(hashedOutputs.begin(), hashedOutputs.end());
    const auto hash = QCryptographicHash::hash(hashedOutputs.join(QString()).toLatin1(), QCryptographicHash::Md5);
    return QString::fromLatin1(hash.toHex());
}

QMap<Output *, QJsonObject> outputsConfig(const QVector<Output *> &outputs, const QString &hash)
{
    const QString kscreenJsonPath = QStandardPaths::locate(QStandardPaths::GenericDataLocation, QStringLiteral("kscreen/") % hash);
    if (kscreenJsonPath.isEmpty()) {
        return {};
    }

    QFile f(kscreenJsonPath);
    if (!f.open(QIODevice::ReadOnly)) {
        qCWarning(KWIN_CORE) << "[Workspace]Could not open file: " << kscreenJsonPath;
        return {};
    }

    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(f.readAll(), &error);
    if (error.error != QJsonParseError::NoError) {
        qCWarning(KWIN_CORE) << "[Workspace]Failed to parse: " << kscreenJsonPath << " " << error.errorString();
        return {};
    }

    QHash<Output *, bool> duplicate;
    QHash<Output *, QString> outputHashes;
    for (Output *output : outputs) {
        const QString hash = outputHash(output);
        const auto it = std::find_if(outputHashes.cbegin(), outputHashes.cend(), [hash](const auto &value) {
            return value == hash;
        });
        if (it == outputHashes.cend()) {
            duplicate[output] = false;
        } else {
            duplicate[output] = true;
            duplicate[it.key()] = true;
        }
        outputHashes[output] = hash;
    }

    QMap<Output *, QJsonObject> ret;
    const auto outputsJson = doc.array();
    for (const auto &outputJson : outputsJson) {
        const auto outputObject = outputJson.toObject();
        const auto id = outputObject["id"];
        const auto output = std::find_if(outputs.begin(), outputs.end(), [&duplicate, &id, &outputObject](Output *output) {
            if (outputHash(output) != id.toString()) {
                return false;
            }
            if (duplicate[output]) {
                // can't distinguish between outputs by hash alone, need to look at connector names
                const auto metadata = outputObject[QStringLiteral("metadata")];
                const auto outputName = metadata[QStringLiteral("name")].toString();
                return outputName == output->name();
            } else {
                return true;
            }
        });
        if (output != outputs.end()) {
            ret[*output] = outputObject;
        }
    }
    return ret;
}

/// See KScreen::Output::Rotation
enum Rotation {
    None = 1,
    Left = 2,
    Inverted = 4,
    Right = 8,
};

Output::Transform toDrmTransform(int rotation)
{
    switch (Rotation(rotation)) {
    case None:
        return Output::Transform::Normal;
    case Left:
        return Output::Transform::Rotated90;
    case Inverted:
        return Output::Transform::Rotated180;
    case Right:
        return Output::Transform::Rotated270;
    default:
        Q_UNREACHABLE();
    }
}

std::shared_ptr<OutputMode> parseMode(Output *output, const QJsonObject &modeInfo)
{
    const QJsonObject size = modeInfo["size"].toObject();
    const QSize modeSize = QSize(size["width"].toInt(), size["height"].toInt());
    const uint32_t refreshRate = std::round(modeInfo["refresh"].toDouble() * 1000);

    const auto modes = output->modes();
    auto it = std::find_if(modes.begin(), modes.end(), [&modeSize, &refreshRate](const auto &mode) {
        return mode->size() == modeSize && mode->refreshRate() == refreshRate;
    });
    return (it != modes.end()) ? *it : nullptr;
}
}

static OutputConfiguration copyOutputConfiguration(const OutputConfiguration &config,
                                                   const QVector<Output *> &outputs)
{
    OutputConfiguration copy;
    for (Output *output : outputs) {
        if (const auto changes = config.constChangeSet(output)) {
            *copy.changeSet(output) = *changes;
        }
    }
    if (Output *primaryOutput = config.primaryOutput()) {
        copy.setPrimaryOutput(primaryOutput);
    }
    return copy;
}

// A scale change changes the logical size of an output. A client that only
// sends the new scale (for example the display daemon when the user picks
// another scale) leaves the other outputs at their old positions, which opens
// a dead strip between them when the output got smaller or makes them overlap
// when it got bigger. Keep the outputs that were adjacent to the rescaled one
// adjacent by moving them with the edge that moved. Outputs with an explicit
// position in the configuration are left alone.
static void keepOutputsAdjacentAfterScaleChange(OutputConfiguration &config, const QVector<Output *> &outputs)
{
    for (Output *output : outputs) {
        const auto changes = config.constChangeSet(output);
        if (!changes || !changes->scale.has_value()) {
            continue;
        }
        if (changes->mode.has_value() || changes->transform.has_value()) {
            continue;
        }
        const qreal oldScale = output->scale();
        const qreal newScale = *changes->scale;
        if (qFuzzyCompare(oldScale, newScale)) {
            continue;
        }
        const QRect oldGeometry = output->geometry();
        const QSizeF newSize = QSizeF(output->pixelSize()) / newScale;
        const QPointF delta(newSize.width() - oldGeometry.width(),
                            newSize.height() - oldGeometry.height());
        if (qFuzzyIsNull(delta.x()) && qFuzzyIsNull(delta.y())) {
            continue;
        }

        for (Output *other : outputs) {
            if (other == output) {
                continue;
            }
            const auto otherChanges = config.constChangeSet(other);
            if (otherChanges && otherChanges->pos.has_value()) {
                continue; // the layout was sent explicitly
            }
            const QRect otherGeometry = other->geometry();
            const bool verticalOverlap = otherGeometry.top() <= oldGeometry.bottom()
                && otherGeometry.bottom() >= oldGeometry.top();
            const bool horizontalOverlap = otherGeometry.left() <= oldGeometry.right()
                && otherGeometry.right() >= oldGeometry.left();
            QPoint newPosition = otherGeometry.topLeft();
            bool moved = false;
            if (verticalOverlap && otherGeometry.left() == oldGeometry.right() + 1) {
                // output to the right: follow the right edge
                newPosition.setX(qRound(newPosition.x() + delta.x()));
                moved = true;
            } else if (horizontalOverlap && otherGeometry.top() == oldGeometry.bottom() + 1) {
                // output below: follow the bottom edge
                newPosition.setY(qRound(newPosition.y() + delta.y()));
                moved = true;
            }
            if (moved) {
                config.changeSet(other)->pos = newPosition;
            }
        }
    }
}

bool Workspace::applyOutputConfiguration(const OutputConfiguration &config, const QVector<Output *> &outputOrder)
{
    qCDebug(KWIN_CORE) << "[Workspace]Applying output configuration: outputOrder size: " << outputOrder.size();

    Q_ASSERT(kwinApp() && kwinApp()->outputBackend());

    const auto outputs = kwinApp()->outputBackend()->outputs();
    OutputConfiguration adjustedConfig = copyOutputConfiguration(config, outputs);
    keepOutputsAdjacentAfterScaleChange(adjustedConfig, outputs);
    const bool hasStructuralChanges = std::any_of(outputs.begin(), outputs.end(),
                                                  [&adjustedConfig](Output *output) {
                                                      const auto cs = adjustedConfig.constChangeSet(output);
                                                      return cs && cs->hasStructuralChanges();
                                                  });

    if (!kwinApp()->outputBackend()->applyOutputChanges(adjustedConfig)) {
        qCWarning(KWIN_CORE) << "[Workspace]Apply output changes failed!";
        return false;
    }
    // Skip updateOutputs when only cosmetic properties (brightness, color, etc.)
    // were changed — no output topology resynchronization is needed.
    if (!outputOrder.isEmpty() || hasStructuralChanges) {
        updateOutputs(outputOrder);
    } else {
        qCDebug(KWIN_CORE) << "[Workspace]Skipping updateOutputs: only cosmetic changes detected.";
    }
    if (config.primaryOutput()) {
        m_primaryOutput = config.primaryOutput();
    }
    return true;
}

void Workspace::updateOutputConfiguration()
{
    // There's conflict between this code and setVirtualOutputs(), need to adjust the tests.
    qCDebug(KWIN_CORE) << "[Workspace]Updating output configuration.";
    if (QStandardPaths::isTestModeEnabled()) {
        qCDebug(KWIN_CORE) << "[Workspace]Test mode enabled, skipping.";
        return;
    }

    const auto outputs = kwinApp()->outputBackend()->outputs();
    if (outputs.empty()) {
        qCDebug(KWIN_CORE) << "[Workspace]No outputs, nothing to do.";
        return;
    }
    const QString hash = KWinKScreenIntegration::connectedOutputsHash(outputs);
    const auto outputsInfo = KWinKScreenIntegration::outputsConfig(outputs, hash);
    m_outputsHash = hash;

    // Update the output order to a fallback list, to avoid dangling pointers
    const auto setFallbackOutputOrder = [this, &outputs]() {
        auto newOrder = outputs;
        newOrder.erase(std::remove_if(newOrder.begin(), newOrder.end(), [](Output *o) {
                           return !o->isEnabled();
                       }),
                       newOrder.end());
        std::sort(newOrder.begin(), newOrder.end(), [](Output *left, Output *right) {
            return left->name() < right->name();
        });
        setOutputOrder(newOrder);
    };

    std::vector<std::pair<uint32_t, Output *>> outputOrder;
    OutputConfiguration cfg;
    // default position goes from left to right
    QPoint pos(0, 0);
    for (const auto &output : std::as_const(outputs)) {
        if (output->isPlaceholder() || output->isNonDesktop()) {
            continue;
        }
        auto props = cfg.changeSet(output);
        const QJsonObject outputInfo = outputsInfo[output];
        qCDebug(KWIN_CORE) << "[Workspace]Reading output configuration for " << output;
        if (!outputInfo.isEmpty()) {
            props->enabled = outputInfo["enabled"].toBool(true);
            if (outputInfo["primary"].toBool()) {
                outputOrder.push_back(std::make_pair(1, output));
                if (!props->enabled) {
                    qCWarning(KWIN_CORE) << "[Workspace]KScreen config would disable the primary output!";
                    setFallbackOutputOrder();
                    return;
                }
            } else if (int prio = outputInfo["priority"].toInt(); prio > 0) {
                outputOrder.push_back(std::make_pair(prio, output));
                if (!props->enabled) {
                    qCWarning(KWIN_CORE) << "[Workspace]KScreen config would disable an output with priority!";
                    setFallbackOutputOrder();
                    return;
                }
            } else {
                outputOrder.push_back(std::make_pair(0, output));
            }
            if (const QJsonObject pos = outputInfo["pos"].toObject(); !pos.isEmpty()) {
                props->pos = QPoint(pos["x"].toInt(), pos["y"].toInt());
            }
            qCDebug(KWIN_CORE) << "[Workspace]Reading output configuration for " << output << " pos " << *props->pos << " current pos " << output->geometry().topLeft();
            if (const QJsonValue scale = outputInfo["scale"]; !scale.isUndefined()) {
                props->scale = scale.toDouble(1.);
            }
            if (const QJsonValue rotation = outputInfo["rotation"]; !rotation.isUndefined()) {
                props->transform = KWinKScreenIntegration::toDrmTransform(rotation.toInt());
            }
            if (const QJsonValue overscan = outputInfo["overscan"]; !overscan.isUndefined()) {
                props->overscan = outputInfo["overscan"].toInt();
            }
            if (const QJsonValue vrrpolicy = outputInfo["vrrpolicy"]; !vrrpolicy.isUndefined()) {
                props->vrrPolicy = static_cast<RenderLoop::VrrPolicy>(vrrpolicy.toInt());
            }
            if (const QJsonValue rgbrange = outputInfo["rgbrange"]; !rgbrange.isUndefined()) {
                props->rgbRange = static_cast<Output::RgbRange>(rgbrange.toInt());
            }

            if (const QJsonObject modeInfo = outputInfo["mode"].toObject(); !modeInfo.isEmpty()) {
                if (auto mode = KWinKScreenIntegration::parseMode(output, modeInfo)) {
                    props->mode = mode;
                }
            }
        } else {
            props->enabled = true;
            QPoint output_pos = output->geometry().topLeft();
            if (output_pos != QPoint(-1, -1)) {
                props->pos = output_pos;
                props->transform = output->transform();
            } else {
                props->pos = pos;
                props->transform = output->panelOrientation();
            }
            qCDebug(KWIN_CORE) << "[Workspace]Reading none configuration for " << output << " pos " << *props->pos << " current pos " << output->geometry().topLeft();
            outputOrder.push_back(std::make_pair(0, output));
        }
        pos.setX(pos.x() + output->geometry().width());
    }
    const bool allDisabled = !std::any_of(outputs.begin(), outputs.end(), [&cfg](const auto &output) {
        const auto changeset = cfg.constChangeSet(output);
        if (changeset && changeset->enabled.has_value()) {
            return *changeset->enabled;
        } else {
            return output->isEnabled();
        }
    });
    if (allDisabled) {
        qCWarning(KWIN_CORE) << "[Workspace]KScreen config would disable all outputs!";
        setFallbackOutputOrder();
        return;
    }
    for (auto it = outputOrder.begin(); it != outputOrder.end();) {
        if (!cfg.constChangeSet(it->second)->enabled.value_or(it->second->isEnabled())) {
            it = outputOrder.erase(it);
        } else {
            ++it;
        }
    }
    std::sort(outputOrder.begin(), outputOrder.end(), [](const auto &left, const auto &right) {
        if (left.first == right.first) {
            // sort alphabetically as a fallback
            return left.second->name() < right.second->name();
        } else if (left.first == 0) {
            return false;
        } else {
            return left.first < right.first;
        }
    });
    if (!kwinApp()->outputBackend()->applyOutputChanges(cfg)) {
        qCWarning(KWIN_CORE) << "[Workspace]Applying KScreen config failed!";
        setFallbackOutputOrder();
        return;
    }
    QVector<Output *> order;
    order.reserve(outputOrder.size());
    std::transform(outputOrder.begin(), outputOrder.end(), std::back_inserter(order), [](const auto &pair) {
        return pair.second;
    });
    setOutputOrder(order);
}

void Workspace::setupWindowConnections(Window *window)
{
    connect(window, &Window::desktopPresenceChanged, this, &Workspace::desktopPresenceChanged);
    connect(window, &Window::minimizedChanged, this, std::bind(&Workspace::windowMinimizedChanged, this, window));
    connect(window, &Window::fullScreenChanged, m_screenEdges.get(), &ScreenEdges::checkBlocking);
    connect(window, &Window::screenChanged, this, [this]() {
        QMetaObject::invokeMethod(this, &Workspace::updateXwaylandScale, Qt::QueuedConnection);
    });
}

// Publishes @p value for @p name in the X resource database, i.e. in the
// RESOURCE_MANAGER property of the root window, without dropping the entries
// that are already there.
//
// This is what xrdb -merge does, but it cannot be used here: the value has to be
// in place before the cursors are loaded from it, and a child process can fail
// or stall while Xwayland is still starting. Writing the property directly also
// means the value is published as soon as the X connection exists.
static void setX11Resource(const QByteArray &name, const QByteArray &value)
{
    xcb_connection_t *connection = kwinApp()->x11Connection();
    const xcb_window_t rootWindow = kwinApp()->x11RootWindow();
    if (!connection || rootWindow == XCB_WINDOW_NONE) {
        return;
    }

    const QByteArray atomName = QByteArrayLiteral("RESOURCE_MANAGER");
    xcb_intern_atom_reply_t *atomReply = xcb_intern_atom_reply(
        connection, xcb_intern_atom(connection, false, atomName.size(), atomName.constData()), nullptr);
    if (!atomReply) {
        return;
    }
    const xcb_atom_t atom = atomReply->atom;
    free(atomReply);

    QByteArray database;
    xcb_get_property_reply_t *propertyReply = xcb_get_property_reply(
        connection, xcb_get_property(connection, false, rootWindow, atom, XCB_ATOM_STRING, 0, UINT32_MAX), nullptr);
    if (propertyReply) {
        database = QByteArray(static_cast<const char *>(xcb_get_property_value(propertyReply)),
                              xcb_get_property_value_length(propertyReply));
        free(propertyReply);
    }

    // The database is a text file with one "name:\tvalue" entry per line, as
    // xrdb writes it. The tab matters: Qt's xcb backend only recognizes an
    // entry whose name is followed by ":\\t" (it matches "Xft.dpi:\t"), so a
    // space here would hide Xft.dpi from every Qt application that does not
    // get the value from XSETTINGS.
    QList<QByteArray> lines;
    if (!database.isEmpty()) {
        lines = database.split('\n');
        while (!lines.isEmpty() && lines.last().isEmpty()) {
            lines.removeLast();
        }
    }

    const QByteArray entry = name + ':' + '\t' + value;
    bool replaced = false;
    for (QByteArray &line : lines) {
        if (line.startsWith(name) && line.size() > name.size() && line.at(name.size()) == ':') {
            line = entry;
            replaced = true;
        }
    }
    if (!replaced) {
        lines.append(entry);
    }

    const QByteArray merged = lines.join('\n') + '\n';
    xcb_change_property(connection, XCB_PROP_MODE_REPLACE, rootWindow, atom, XCB_ATOM_STRING, 8, merged.size(), merged.constData());
    xcb_flush(connection);
}

void Workspace::updateXwaylandScale()
{
    if (kwinApp()->operationMode() != Application::OperationModeXwayland) {
        return;
    }

    // Xwayland has one global scale. Use the largest output scale so a client
    // remains sharp when its window moves to any output.
    qreal newScale = 0.0;
    for (const Output *output : std::as_const(m_outputs)) {
        newScale = std::max(newScale, output->scale());
    }
    if (newScale < 1.0) {
        return;
    }
    // Xcursor.size has to match the output scale, but it also has to be
    // published when the scale itself did not change (for example after a
    // cursor theme change), so keep it ahead of the early return below.
    updateXcursorSize(newScale);
    if (qFuzzyCompare(newScale, kwinApp()->xwaylandScale())) {
        return;
    }
    kwinApp()->setXwaylandScale(newScale);

    // Scale X11 content by updating the X server's Xft.dpi resource so apps
    // rasterize fonts and scale layout elements proportionally (96*scale).
    updateXwaylandDpi();

    // Re-apply each window's native geometry with the new scale, then discard
    // stale pixmaps so X11 windows get repainted. Without the reapplication
    // clients keep their old pixel size: they render at the new DPI (announced
    // through XSETTINGS and Xft.dpi) but their window buffer stays sized for
    // the old scale, so the content looks clipped.

    const auto clients = clientList();
    for (X11Window *window : clients) {
        window->notifyNativeGeometryChanged();
        window->discardWindowPixmap();
    }
}

void Workspace::updateXwaylandDpi()
{
    // kwin publishes the Xft.dpi resource in the standard "name:\tvalue" form
    // that xrdb writes, because Qt's xcb backend parses exactly "Xft.dpi:\t"
    // and silently falls back to the (96 dpi) X screen otherwise. The value
    // cannot be written before Xwayland runs, so it is also applied as soon as
    // the X connection exists.
    setX11Resource(QByteArrayLiteral("Xft.dpi"),
                   QByteArray::number(qRound(kwinApp()->xwaylandScale() * 96.0)));
}

void Workspace::updateXcursorSize(qreal scale)
{
    if (kwinApp()->operationMode() != Application::OperationModeXwayland) {
        return;
    }

    // The compositor draws an X11 cursor bitmap one device pixel per pixel, so
    // X11 clients have to be told which sprite size to load: Xcursor.size is in
    // device pixels, i.e. the logical theme size times the output scale. With a
    // stale value clients keep handing over a smaller bitmap, which then has to
    // be upscaled and looks blurred. It also has to follow cursor theme changes,
    // hence the separate function. The value is always written: the session
    // manager publishes its own Xcursor.size, which has to be kept in sync.
    const Cursor *pointerCursor = Cursors::self()->mouse();
    const int themeSize = pointerCursor ? pointerCursor->themeSize() : Cursor::defaultThemeSize();
    const int cursorSize = qMax(1, qRound(themeSize * scale));

    setX11Resource(QByteArrayLiteral("Xcursor.size"), QByteArray::number(cursorSize));

    // The cursors kwin hands to X11 clients are loaded from that resource, so
    // they have to be recreated from the value just published. This is also what
    // restores the cursor of the root window at startup, where the value cannot
    // be published before Xwayland is running.
    if (Cursor *mouseCursor = Cursors::self()->mouse()) {
        mouseCursor->reloadX11Cursors();
    }
}

void Workspace::constrain(Window *below, Window *above)
{
    if (below == above) {
        return;
    }

    QList<Constraint *> parents;
    QList<Constraint *> children;
    for (Constraint *constraint : std::as_const(m_constraints)) {
        if (constraint->below == below && constraint->above == above) {
            return;
        }
        if (constraint->below == above) {
            children << constraint;
        } else if (constraint->above == below) {
            parents << constraint;
        }
    }

    Constraint *constraint = new Constraint();
    constraint->parents = parents;
    constraint->below = below;
    constraint->above = above;
    constraint->children = children;
    m_constraints << constraint;

    for (Constraint *parent : std::as_const(parents)) {
        parent->children << constraint;
    }

    for (Constraint *child : std::as_const(children)) {
        child->parents << constraint;
    }

    updateStackingOrder();
}

void Workspace::unconstrain(Window *below, Window *above)
{
    Constraint *constraint = nullptr;
    for (int i = 0; i < m_constraints.count(); ++i) {
        if (m_constraints[i]->below == below && m_constraints[i]->above == above) {
            constraint = m_constraints.takeAt(i);
            break;
        }
    }

    if (!constraint) {
        return;
    }

    const QList<Constraint *> parents = constraint->parents;
    for (Constraint *parent : parents) {
        parent->children.removeOne(constraint);
    }

    const QList<Constraint *> children = constraint->children;
    for (Constraint *child : children) {
        child->parents.removeOne(constraint);
    }

    delete constraint;
    updateStackingOrder();
}

void Workspace::addToStack(Window *window)
{
    // If the stacking order of a window has been restored from the session, that
    // window will already be in the stack when Workspace::addX11Window() is called.
    if (!unconstrained_stacking_order.contains(window)) {
        unconstrained_stacking_order.append(window);
    }
    if (!stacking_order.contains(window)) {
        stacking_order.append(window);
    }
    connect(window, &Window::windowShown, this, &Workspace::windowShown, Qt::UniqueConnection);
}

void Workspace::replaceInStack(Window *original, Deleted *deleted)
{
    const int unconstraintedIndex = unconstrained_stacking_order.indexOf(original);
    if (unconstraintedIndex != -1) {
        unconstrained_stacking_order.replace(unconstraintedIndex, deleted);
    }

    const int index = stacking_order.indexOf(original);
    if (index != -1) {
        stacking_order.replace(index, deleted);
    }

    for (Constraint *constraint : std::as_const(m_constraints)) {
        if (constraint->below == original) {
            constraint->below = deleted;
        } else if (constraint->above == original) {
            constraint->above = deleted;
        }
    }
    disconnect(original, &Window::windowShown, this, &Workspace::windowShown);
}

void Workspace::removeFromStack(Window *window)
{
    unconstrained_stacking_order.removeAll(window);
    stacking_order.removeAll(window);

    for (int i = m_constraints.count() - 1; i >= 0; --i) {
        Constraint *constraint = m_constraints[i];
        const bool isBelow = (constraint->below == window);
        const bool isAbove = (constraint->above == window);
        if (!isBelow && !isAbove) {
            continue;
        }
        if (isBelow) {
            for (Constraint *child : std::as_const(constraint->children)) {
                child->parents.removeOne(constraint);
            }
        } else {
            for (Constraint *parent : std::as_const(constraint->parents)) {
                parent->children.removeOne(constraint);
            }
        }
        delete m_constraints.takeAt(i);
    }
    disconnect(window, &Window::windowShown, this, &Workspace::windowShown);
}

X11Window *Workspace::createX11Window(xcb_window_t windowId, bool is_mapped)
{
    FUNC_DEBUG_LOG(Q_FUNC_INFO, windowId);
    StackingUpdatesBlocker blocker(this);
    struct timeval createTimeval;
    gettimeofday(&createTimeval, nullptr);
    X11Window *window = nullptr;
    if (kwinApp()->operationMode() == Application::OperationModeX11) {
        window = new X11Window();
    } else {
        window = new XwaylandWindow();
    }
    setupWindowConnections(window);
    if (X11Compositor *compositor = X11Compositor::self()) {
        connect(window, &X11Window::blockingCompositingChanged, compositor, &X11Compositor::updateClientCompositeBlocking);
    }
    if (!window->manage(windowId, is_mapped)) {
        X11Window::deleteClient(window);
        qCDebug(KWIN_CORE) << "[Workspace]Create x11 win faild, winId: " << windowId;
        return nullptr;
    }
    addX11Window(window);
    if (window->isResizable())
        setWinSplitState(window, true);
    Q_EMIT windowAdded(window);
    reportTimeToSpanEventTracking(createTimeval, window);
    return window;
}

Unmanaged *Workspace::createUnmanaged(xcb_window_t windowId)
{
    FUNC_DEBUG_LOG(Q_FUNC_INFO, windowId);
    if (X11Compositor *compositor = X11Compositor::self()) {
        if (compositor->checkForOverlayWindow(windowId)) {
            return nullptr;
        }
    }
    struct timeval createTimeval;
    gettimeofday(&createTimeval, nullptr);
    Unmanaged *window = new Unmanaged();
    if (!window->track(windowId)) {
        Unmanaged::deleteUnmanaged(window);
        qCDebug(KWIN_CORE) << "[Workspace]Create unmanaged win faild, winId: " << windowId;
        return nullptr;
    }
    addUnmanaged(window);
    if (!window->isSwitcherWin())
        window->setStartUpEffectType(2);
    Q_EMIT unmanagedAdded(window);
    reportTimeToSpanEventTracking(createTimeval, window);
    return window;
}

void Workspace::addX11Window(X11Window *window)
{
    Group *grp = findGroup(window->window());
    if (grp != nullptr) {
        grp->gotLeader(window);
    }

    if (window->isDesktop()) {
        if (m_activeWindow == nullptr && should_get_focus.isEmpty() && window->isOnCurrentDesktop()) {
            requestFocus(window); // TODO: Make sure desktop is active after startup if there's no other window active
        }
    } else {
        m_focusChain->update(window, FocusChain::Update);
    }
    m_x11Clients.append(window);
    m_allClients.append(window);
    addToStack(window);
    updateClientArea(); // This cannot be in manage(), because the window got added only now
    window->updateLayer();
    if (window->isDesktop()) {
        raiseWindow(window);
        // If there's no active window, make this desktop the active one
        if (activeWindow() == nullptr && should_get_focus.count() == 0) {
            activateWindow(findDesktop(true, VirtualDesktopManager::self()->currentDesktop()));
        }
    }
    window->checkActiveModal();
    checkTransients(window->window()); // SELI TODO: Does this really belong here?
    updateStackingOrder(true); // Propagate new window
    if (window->isUtility() || window->isMenu() || window->isToolbar()) {
        updateToolWindows(true);
    }
    updateTabbox();
    qCDebug(KWIN_CORE) << "[Workspace]Create a new win: " << window->resourceName() << " layer=" << window->layer() << " type=" << window->windowType();
}

void Workspace::addUnmanaged(Unmanaged *window)
{
    m_unmanaged.append(window);
    addToStack(window);
    if (updateXStackingOrder()) {
        updateStackingOrder(true);
    }
}

/**
 * Destroys the window \a window
 */
void Workspace::removeX11Window(X11Window *window)
{
    Q_ASSERT(m_x11Clients.contains(window));
    // TODO: if marked window is removed, notify the marked list
    m_x11Clients.removeAll(window);
    Group *group = findGroup(window->window());
    if (group != nullptr) {
        group->lostLeader();
    }
    removeWindow(window);
    qCDebug(KWIN_CORE) << "[Workspace]Removed x11 window:" << window->window() << " " << window->resourceName();
}

void Workspace::removeUnmanaged(Unmanaged *window)
{
    Q_ASSERT(m_unmanaged.contains(window));
    m_unmanaged.removeAll(window);
    removeFromStack(window);
    if (m_mirrorModeListed.remove(window->window())) {
        Q_EMIT mirrorModeListChanged();
    }
    Q_EMIT unmanagedRemoved(window);
}

void Workspace::addDeleted(Deleted *c, Window *orig)
{
    Q_ASSERT(!deleted.contains(c));
    deleted.append(c);
    replaceInStack(orig, c);
}

void Workspace::removeDeleted(Deleted *c)
{
    Q_ASSERT(deleted.contains(c));
    Q_EMIT deletedRemoved(c);
    deleted.removeAll(c);
    removeFromStack(c);
    if (!c->wasClient()) {
        return;
    }
    if (X11Compositor *compositor = X11Compositor::self()) {
        compositor->updateClientCompositeBlocking();
    }
}

void Workspace::addWaylandWindow(Window *window)
{
    setupWindowConnections(window);
    window->updateLayer();
    bool placed = false;
    if (window->isPlaceable()) {
        const QRectF area = clientArea(PlacementArea, window, activeOutput());
        bool placementDone = false;
        if (window->isRequestedFullScreen()) {
            placementDone = true;
        }
        if (window->requestedMaximizeMode() == MaximizeMode::MaximizeFull) {
            placementDone = true;
        }
        if (window->rules()->checkPosition(invalidPoint, true) != invalidPoint) {
            placementDone = true;
        }
        if (!placementDone) {
            m_placement->place(window, area);
            placed = true;
        }
    }
    m_allClients.append(window);
    addToStack(window);

    updateStackingOrder(true);
    if (placed) {
        window->maximizeIfInitialGeometryOversized();
    }
    updateClientArea();
    sendWorkArea(window);
    if (window->wantsInput() && !window->isMinimized() && !window->isDesktop()) {
        activateWindow(window);
    }
    updateTabbox();
    Q_EMIT windowAdded(window);
    qCDebug(KWIN_CORE) << "[Workspace]Added wayland window:" << window->window();
}

void Workspace::removeWaylandWindow(Window *window)
{
    windowHidden(window);
    removeWindow(window);
    qCDebug(KWIN_CORE) << "[Workspace]Removed wayland window:" << window->window();
}

void Workspace::removeWindow(Window *window)
{
    if (window == m_activePopupWindow) {
        closeActivePopup();
    }
    if (m_userActionsMenu->isMenuWindow(window)) {
        m_userActionsMenu->close();
    }

    if (m_mirrorModeListed.remove(window->window())) {
        Q_EMIT mirrorModeListChanged();
    }

    m_allClients.removeAll(window);
    if (window == m_delayFocusWindow) {
        cancelDelayFocus();
    }
    attention_chain.removeAll(window);
    should_get_focus.removeAll(window);
    if (window == m_activeWindow) {
        m_activeWindow = nullptr;
    }
    if (window == m_lastActiveWindow) {
        m_lastActiveWindow = nullptr;
    }
    if (m_windowKeysWindow == window) {
        setupWindowShortcutDone(false);
    }
    if (!window->shortcut().isEmpty()) {
        window->setShortcut(QString()); // Remove from client_keys
        windowShortcutUpdated(window); // Needed, since this is otherwise delayed by setShortcut() and wouldn't run
    }

    Q_EMIT windowRemoved(window);

    updateStackingOrder(true);
    updateClientArea();
    updateTabbox();
}

void Workspace::updateToolWindows(bool also_hide)
{
    // TODO: What if Client's transiency/group changes? should this be called too? (I'm paranoid, am I not?)
    if (!options->isHideUtilityWindowsForInactive()) {
        for (auto it = m_x11Clients.constBegin(); it != m_x11Clients.constEnd(); ++it) {
            (*it)->showClient();
        }
        return;
    }
    const Group *group = nullptr;
    auto window = m_activeWindow;
    // Go up in transiency hiearchy, if the top is found, only tool transients for the top mainwindow
    // will be shown; if a group transient is group, all tools in the group will be shown
    while (window != nullptr) {
        if (!window->isTransient()) {
            break;
        }
        if (window->groupTransient()) {
            group = window->group();
            break;
        }
        window = window->transientFor();
    }
    // Use stacking order only to reduce flicker, it doesn't matter if block_stacking_updates == 0,
    // I.e. if it's not up to date

    // SELI TODO: But maybe it should - what if a new window has been added that's not in stacking order yet?
    QVector<Window *> to_show, to_hide;
    for (auto it = stacking_order.constBegin(); it != stacking_order.constEnd(); ++it) {
        auto c = *it;
        if (!c->isClient()) {
            continue;
        }
        if (c->isUtility() || c->isMenu() || c->isToolbar()) {
            bool show = true;
            if (!c->isTransient()) {
                if (!c->group() || c->group()->members().count() == 1) { // Has its own group, keep always visible
                    show = true;
                } else if (window != nullptr && c->group() == window->group()) {
                    show = true;
                } else {
                    show = false;
                }
            } else {
                if (group != nullptr && c->group() == group) {
                    show = true;
                } else if (window != nullptr && window->hasTransient(c, true)) {
                    show = true;
                } else {
                    show = false;
                }
            }
            if (!show && also_hide) {
                const auto mainwindows = c->mainWindows();
                // Don't hide utility windows which are standalone(?) or
                // have e.g. kicker as mainwindow
                if (mainwindows.isEmpty()) {
                    show = true;
                }
                for (auto it2 = mainwindows.constBegin(); it2 != mainwindows.constEnd(); ++it2) {
                    if ((*it2)->isSpecialWindow()) {
                        show = true;
                    }
                }
                if (!show) {
                    to_hide.append(c);
                }
            }
            if (show) {
                to_show.append(c);
            }
        }
    } // First show new ones, then hide
    for (int i = to_show.size() - 1; i >= 0; --i) { // From topmost
        // TODO: Since this is in stacking order, the order of taskbar entries changes :(
        to_show.at(i)->showClient();
    }
    if (also_hide) {
        for (auto it = to_hide.constBegin(); it != to_hide.constEnd(); ++it) { // From bottommost
            (*it)->hideClient();
        }
        updateToolWindowsTimer.stop();
    } else { // setActiveWindow() is after called with NULL window, quickly followed
        // by setting a new window, which would result in flickering
        resetUpdateToolWindowsTimer();
    }
}

void Workspace::resetUpdateToolWindowsTimer()
{
    updateToolWindowsTimer.start(200);
}

void Workspace::slotUpdateToolWindows()
{
    updateToolWindows(true);
}

void Workspace::slotReloadConfig()
{
    qCDebug(KWIN_CORE) << "[Workspace]Reload config requested";
    reconfigure();
}

void Workspace::reconfigure()
{
    reconfigureTimer.start(200);
}

/**
 * Reread settings
 */

void Workspace::slotReconfigure()
{
    qCDebug(KWIN_CORE) << "[Workspace]Reconfigure requested";
    reconfigureTimer.stop();

    bool borderlessMaximizedWindows = options->borderlessMaximizedWindows();

    kwinApp()->config()->reparseConfiguration();
    options->updateSettings();

    m_clientDraggingWithContent = getDraggingWithContentStatus();

    Q_EMIT configChanged();
    m_userActionsMenu->discard();
    updateToolWindows(true);

    m_rulebook->load();
    for (Window *window : std::as_const(m_allClients)) {
        if (window->supportsWindowRules()) {
            window->evaluateWindowRules();
            m_rulebook->discardUsed(window, false);
        }
    }

    if (borderlessMaximizedWindows != options->borderlessMaximizedWindows() && !options->borderlessMaximizedWindows()) {
        // in case borderless maximized windows option changed and new option
        // is to have borders, we need to unset the borders for all maximized windows
        for (auto it = m_allClients.cbegin(); it != m_allClients.cend(); ++it) {
            if ((*it)->maximizeMode() == MaximizeFull) {
                (*it)->checkNoBorder();
            }
        }
    }
}

void Workspace::slotCurrentDesktopChanged(uint oldDesktop, uint newDesktop)
{
    closeActivePopup();
    ++block_focus;
    StackingUpdatesBlocker blocker(this);
    updateWindowVisibilityOnDesktopChange(VirtualDesktopManager::self()->desktopForX11Id(newDesktop));
    // Restore the focus on this desktop
    --block_focus;

    activateWindowOnNewDesktop(VirtualDesktopManager::self()->desktopForX11Id(newDesktop));
    kwinApp()->config()->group("Workspace").writeEntry("CurrentDesktop", newDesktop);
    kwinApp()->config()->sync();
    Q_EMIT currentDesktopChanged(oldDesktop, m_moveResizeWindow);
}

// 判断系统是否存在受保护窗口（无论是否最小化/在其他桌面/效果是否激活）。
bool Workspace::hasAnyProhibitWindow()
{
    for (Window *win : std::as_const(m_allClients)) {
        if (win->isProhibitScreenshotWindow()) {
            return true;
        }
    }
    if (!waylandServer() && !(Compositor::self() && Compositor::self()->hasX11Capture())) {
        return false;
    }
    // Closing windows remain visible during their animation.
    for (Deleted *win : std::as_const(deleted)) {
        if (win->isProhibitScreenshotWindow()) {
            return true;
        }
    }
    return false;
}

void Workspace::slotCurrentDesktopChanging(uint currentDesktop, QPointF offset)
{
    closeActivePopup();
    Q_EMIT currentDesktopChanging(currentDesktop, offset, m_moveResizeWindow);
}

void Workspace::slotCurrentDesktopChangingCancelled()
{
    Q_EMIT currentDesktopChangingCancelled();
}

void Workspace::updateWindowVisibilityOnDesktopChange(VirtualDesktop *newDesktop)
{
    for (auto it = stacking_order.constBegin(); it != stacking_order.constEnd(); ++it) {
        X11Window *c = qobject_cast<X11Window *>(*it);
        if (!c) {
            continue;
        }
        if (!c->isOnDesktop(newDesktop) && c != m_moveResizeWindow && c->isOnCurrentActivity()) {
            (c)->updateVisibility();
        }
    }
    // Now propagate the change, after hiding, before showing
    if (rootInfo()) {
        rootInfo()->setCurrentDesktop(VirtualDesktopManager::self()->current());
    }

    if (m_moveResizeWindow && !m_moveResizeWindow->isOnDesktop(newDesktop)) {
        m_moveResizeWindow->setDesktops({newDesktop});
    }

    for (int i = stacking_order.size() - 1; i >= 0; --i) {
        X11Window *c = qobject_cast<X11Window *>(stacking_order.at(i));
        if (!c) {
            continue;
        }
        if (c->isOnDesktop(newDesktop) && c->isOnCurrentActivity()) {
            c->updateVisibility();
        }
    }
    if (showingDesktop()) { // Do this only after desktop change to avoid flicker
        setShowingDesktop(false);
    }
    setPreviewClientList({});
}

void Workspace::activateWindowOnNewDesktop(VirtualDesktop *desktop)
{
    Window *window = nullptr;
    if (options->focusPolicyIsReasonable()) {
        window = findWindowToActivateOnDesktop(desktop);
    }
    // If "unreasonable focus policy" and m_activeWindow is on_all_desktops and
    // under mouse (Hence == old_active_window), conserve focus.
    // (Thanks to Volker Schatz <V.Schatz at thphys.uni-heidelberg.de>)
    else if (m_activeWindow && m_activeWindow->isShown() && m_activeWindow->isOnCurrentDesktop()) {
        window = m_activeWindow;
    }

    if (!window) {
        window = findDesktop(true, desktop);
    }

    if (window != m_activeWindow) {
        setActiveWindow(nullptr);
    }

    if (window) {
        requestFocus(window);
    } else {
        focusToNull();
    }
}

Window *Workspace::findWindowToActivateOnDesktop(VirtualDesktop *desktop)
{
    if (m_moveResizeWindow != nullptr && m_activeWindow == m_moveResizeWindow && m_focusChain->contains(m_activeWindow, desktop) && m_activeWindow->isShown() && m_activeWindow->isOnCurrentDesktop()) {
        // A requestFocus call will fail, as the window is already active
        return m_activeWindow;
    }
    // from actiavtion.cpp
    if (options->isNextFocusPrefersMouse()) {
        auto it = stackingOrder().constEnd();
        while (it != stackingOrder().constBegin()) {
            auto window = *(--it);
            if (!window->isClient()) {
                continue;
            }

            if (!(!window->isShade() && window->isShown() && window->isOnDesktop(desktop) && window->isOnCurrentActivity() && window->isOnActiveOutput())) {
                continue;
            }

            // port to hit test
            if (window->frameGeometry().toRect().contains(Cursors::self()->mouse()->pos())) {
                if (!window->isDesktop()) {
                    return window;
                }
                break; // unconditional break  - we do not pass the focus to some window below an unusable one
            }
        }
    }
    return m_focusChain->getForActivation(desktop);
}

/**
 * Updates the current activity when it changes
 * do *not* call this directly; it does not set the activity.
 *
 * Shows/Hides windows according to the stacking order
 */

void Workspace::updateCurrentActivity(const QString &new_activity)
{
#if KWIN_BUILD_ACTIVITIES
    if (!m_activities) {
        return;
    }
    // closeActivePopup();
    ++block_focus;
    // TODO: Q_ASSERT( block_stacking_updates == 0 ); // Make sure stacking_order is up to date
    StackingUpdatesBlocker blocker(this);

    // Optimized Desktop switching: unmapping done from back to front
    // mapping done from front to back => less exposure events
    // Notify::raise((Notify::Event) (Notify::DesktopChange+new_desktop));

    for (auto it = stacking_order.constBegin(); it != stacking_order.constEnd(); ++it) {
        X11Window *window = qobject_cast<X11Window *>(*it);
        if (!window) {
            continue;
        }
        if (!window->isOnActivity(new_activity) && window != m_moveResizeWindow && window->isOnCurrentDesktop()) {
            window->updateVisibility();
        }
    }

    // Now propagate the change, after hiding, before showing
    // rootInfo->setCurrentDesktop( currentDesktop() );

    /* TODO someday enable dragging windows to other activities
    if ( m_moveResizeWindow && !m_moveResizeWindow->isOnDesktop( new_desktop ))
        {
        m_moveResizeWindow->setDesktop( new_desktop );
        */

    for (int i = stacking_order.size() - 1; i >= 0; --i) {
        X11Window *window = qobject_cast<X11Window *>(stacking_order.at(i));
        if (!window) {
            continue;
        }
        if (window->isOnActivity(new_activity)) {
            window->updateVisibility();
        }
    }

    // FIXME not sure if I should do this either
    if (showingDesktop()) { // Do this only after desktop change to avoid flicker
        setShowingDesktop(false);
    }

    setPreviewClientList({});

    // Restore the focus on this desktop
    --block_focus;
    Window *window = nullptr;

    // FIXME below here is a lot of focuschain stuff, probably all wrong now
    //  Keep active window focused if it's on the new activity
    if (m_activeWindow && m_activeWindow->isShown() && m_activeWindow->isOnCurrentDesktop() && m_activeWindow->isOnCurrentActivity()) {
        window = m_activeWindow;
    } else if (options->focusPolicyIsReasonable()) {
        // Search in focus chain
        window = m_focusChain->getForActivation(VirtualDesktopManager::self()->currentDesktop());
    }

    if (!window) {
        window = findDesktop(true, VirtualDesktopManager::self()->currentDesktop());
    }

    if (window != m_activeWindow) {
        setActiveWindow(nullptr);
    }

    if (window) {
        requestFocus(window);
    } else {
        focusToNull();
    }

    Q_EMIT currentActivityChanged();
#endif
}

Output *Workspace::outputAt(const QPointF &pos) const
{
    Output *bestOutput = nullptr;
    qreal minDistance;

    for (Output *output : std::as_const(m_outputs)) {
        const QRectF geo = output->geometry();

        const QPointF closestPoint(std::clamp(pos.x(), geo.x(), geo.x() + geo.width() - 1),
                                   std::clamp(pos.y(), geo.y(), geo.y() + geo.height() - 1));

        const QPointF ray = closestPoint - pos;
        const qreal distance = ray.x() * ray.x() + ray.y() * ray.y();
        if (!bestOutput || distance < minDistance
            || (distance == minDistance && output == m_primaryOutput)) {
            minDistance = distance;
            bestOutput = output;
        }
    }
    return bestOutput;
}

Output *Workspace::findOutput(Output *reference, Direction direction, bool wrapAround) const
{
    QList<Output *> relevantOutputs;
    std::copy_if(m_outputs.begin(), m_outputs.end(), std::back_inserter(relevantOutputs), [reference, direction](Output *output) {
        switch (direction) {
        case DirectionEast:
        case DirectionWest:
            // filter for outputs on same horizontal line
            return output->geometry().top() <= reference->geometry().bottom() && output->geometry().bottom() >= reference->geometry().top();
        case DirectionSouth:
        case DirectionNorth:
            // filter for outputs on same vertical line
            return output->geometry().left() <= reference->geometry().right() && output->geometry().right() >= reference->geometry().left();
        default:
            // take all outputs
            return true;
        }
    });

    std::sort(relevantOutputs.begin(), relevantOutputs.end(), [direction](const Output *o1, const Output *o2) {
        switch (direction) {
        case DirectionEast:
        case DirectionWest:
            // order outputs from left to right
            return o1->geometry().center().x() < o2->geometry().center().x();
        case DirectionSouth:
        case DirectionNorth:
            // order outputs from top to bottom
            return o1->geometry().center().y() < o2->geometry().center().y();
        default:
            // order outputs from top to bottom, then left to right
            return (o1->geometry().center().y() < o2->geometry().center().y() || (o1->geometry().center().y() == o2->geometry().center().y() && o1->geometry().center().x() < o2->geometry().center().x()));
        }
    });

    const int index = relevantOutputs.indexOf(reference);
    Q_ASSERT(index != -1);
    switch (direction) {
    case DirectionEast:
    case DirectionSouth:
    case DirectionNext:
        // go forward in the list
        return relevantOutputs[wrapAround ? (index + 1) % relevantOutputs.count() : std::min(index + 1, (int)relevantOutputs.count() - 1)];
    case DirectionWest:
    case DirectionNorth:
    case DirectionPrev:
        // go backward in the list
        return relevantOutputs[wrapAround ? (index + relevantOutputs.count() - 1) % relevantOutputs.count() : std::max(index - 1, 0)];
    default:
        Q_UNREACHABLE();
    }
}

void Workspace::slotOutputBackendOutputsQueried()
{
    updateOutputs();
}

void Workspace::updateOutputs(const QVector<Output *> &outputOrder)
{
    qCDebug(KWIN_CORE) << "[Workspace]Update outputs: outputOrder size: " << outputOrder.size();
    const auto availableOutputs = kwinApp()->outputBackend()->outputs();
    const auto oldOutputs = m_outputs;

    m_outputs.clear();
    for (Output *output : availableOutputs) {
        if (!output->isNonDesktop() && output->isEnabled()) {
            m_outputs.append(output);
        }
    }

    // The workspace requires at least one output connected.
    if (m_outputs.isEmpty()) {
        if (!m_placeholderOutput) {
            m_placeholderOutput = new PlaceholderOutput(QSize(1920, 1080), 1);
            m_placeholderFilter = std::make_unique<PlaceholderInputEventFilter>();
            input()->prependInputEventFilter(m_placeholderFilter.get());
        }
        m_outputs.append(m_placeholderOutput);
    } else {
        if (m_placeholderOutput) {
            m_placeholderOutput->unref();
            m_placeholderOutput = nullptr;
            m_placeholderFilter.reset();
        }
    }

    if (!m_activeOutput || !m_outputs.contains(m_activeOutput)) {
        setActiveOutput(m_outputs[0]);
    }
    if (m_primaryOutput && !m_outputs.contains(m_primaryOutput)) {
        m_primaryOutput = nullptr;
    }
    if (!m_outputs.contains(m_activeCursorOutput)) {
        m_activeCursorOutput = nullptr;
    }

    if (!outputOrder.empty()) {
        setOutputOrder(outputOrder);
    } else {
        // ensure all enabled but no disabled outputs are in the output order
        for (Output *output : std::as_const(m_outputs)) {
            if (output->isEnabled() && !m_outputOrder.contains(output)) {
                m_outputOrder.push_back(output);
            }
        }
        m_outputOrder.erase(std::remove_if(m_outputOrder.begin(), m_outputOrder.end(), [](Output *output) {
                                return !output->isEnabled();
                            }),
                            m_outputOrder.end());
        Q_EMIT outputOrderChanged();
    }

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    const QSet<Output *> oldOutputsSet(oldOutputs.toSet());
    const QSet<Output *> outputsSet(m_outputs.toSet());
#else
    const QSet<Output *> oldOutputsSet(oldOutputs.begin(), oldOutputs.end());
    const QSet<Output *> outputsSet(m_outputs.begin(), m_outputs.end());
#endif
    const auto added = outputsSet - oldOutputsSet;
    for (Output *output : added) {
        qCDebug(KWIN_CORE) << "[Workspace]Output added: " << output->name();
        output->ref();
        m_tileManagers[output] = std::make_unique<TileManager>(output);
        Q_EMIT outputAdded(output);
        connect(
            output, &Output::scaleChanged, this, &Workspace::updateXwaylandScale,
            Qt::UniqueConnection);
    }

    const auto removed = oldOutputsSet - outputsSet;
    for (Output *output : removed) {
        qCDebug(KWIN_CORE) << "[Workspace]Output removed: " << output->name();
        Q_EMIT outputRemoved(output);
        auto tileManager = std::move(m_tileManagers[output]);
        m_tileManagers.erase(output);

        // Evacuate windows from the defunct custom tile tree.
        tileManager->rootTile()->visitDescendants([](const Tile *child) {
            const QList<Window *> windows = child->windows();
            for (Window *window : windows) {
                window->setTile(nullptr);
            }
        });

        // Migrate windows from the defunct quick tile to a quick tile tree on another output.
        static constexpr QuickTileMode quickTileModes[] = {
            QuickTileFlag::Left,
            QuickTileFlag::Right,
            QuickTileFlag::Top,
            QuickTileFlag::Bottom,
            QuickTileFlag::Top | QuickTileFlag::Left,
            QuickTileFlag::Top | QuickTileFlag::Right,
            QuickTileFlag::Bottom | QuickTileFlag::Left,
            QuickTileFlag::Bottom | QuickTileFlag::Right,
        };

        for (const QuickTileMode &quickTileMode : quickTileModes) {
            Tile *quickTile = tileManager->quickTile(quickTileMode);
            const QList<Window *> windows = quickTile->windows();
            if (windows.isEmpty()) {
                continue;
            }

            Output *bestOutput = outputAt(output->geometry().center());
            Tile *bestTile = m_tileManagers[bestOutput]->quickTile(quickTileMode);

            for (Window *window : windows) {
                window->setTile(bestTile);
            }
        }
    }

    desktopResized();

    for (Output *output : removed) {
        if (m_outputOrder.removeAll(output) > 0) {
            Q_EMIT outputOrderChanged();
        }

        output->unref();
    }

    Q_EMIT outputsChanged();

    // The initial output scale never produces a scaleChanged signal, so
    // propagate it once here: without this Xwayland keeps the default
    // xwaylandScale() of 1.0 and X11 clients render unscaled until the scale
    // happens to change at runtime.
    updateXwaylandScale();
}

void Workspace::slotDesktopAdded(VirtualDesktop *desktop)
{
    qCDebug(KWIN_CORE) << "[Workspace]Desktop added:" << desktop->x11DesktopNumber();
    m_focusChain->addDesktop(desktop);
    m_placement->reinitCascading(0);
    updateClientArea();
}

void Workspace::slotDesktopRemoved(VirtualDesktop *desktop)
{
    qCDebug(KWIN_CORE) << "[Workspace]Desktop removed:" << desktop->x11DesktopNumber();
    for (auto it = m_allClients.constBegin(); it != m_allClients.constEnd(); ++it) {
        if (!(*it)->desktops().contains(desktop)) {
            continue;
        }
        if ((*it)->desktops().count() > 1) {
            (*it)->leaveDesktop(desktop);
        } else {
            sendWindowToDesktop(*it, std::min(desktop->x11DesktopNumber(), VirtualDesktopManager::self()->count()), true);
        }
    }

    updateClientArea();
    m_placement->reinitCascading(0);
    m_focusChain->removeDesktop(desktop);
}

void Workspace::selectWmInputEventMask()
{
    uint32_t presentMask = 0;
    Xcb::WindowAttributes attr(kwinApp()->x11RootWindow());
    if (!attr.isNull()) {
        presentMask = attr->your_event_mask;
    }

    const uint32_t wmMask = XCB_EVENT_MASK_KEY_PRESS
        | XCB_EVENT_MASK_PROPERTY_CHANGE
        | XCB_EVENT_MASK_COLOR_MAP_CHANGE
        | XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT
        | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY
        | XCB_EVENT_MASK_FOCUS_CHANGE // For NotifyDetailNone
        | XCB_EVENT_MASK_EXPOSURE;

    Xcb::selectInput(kwinApp()->x11RootWindow(), presentMask | wmMask);
}

/**
 * Sends window \a window to desktop \a desk.
 *
 * Takes care of transients as well.
 */
void Workspace::sendWindowToDesktop(Window *window, int desk, bool dont_activate)
{
    if (!window || window->isOnAllDesktops() || window == workspace()->moveResizeWindow()) {
        return;
    }
    if ((desk < 1 && desk != NET::OnAllDesktops) || desk > static_cast<int>(VirtualDesktopManager::self()->count())) {
        return;
    }
    int old_desktop = window->desktop();
    const bool wasOnCurrent = window->isOnCurrentDesktop();
    window->setDesktop(desk);
    if (window->desktop() != desk) { // No change or desktop forced
        return;
    }
    desk = window->desktop(); // Window did range checking

    if (window->isOnCurrentDesktop()) {
        if (window->wantsTabFocus() && options->focusPolicyIsReasonable() && !wasOnCurrent && // for stickyness changes
            !dont_activate) {
            requestFocus(window);
        } else {
            restackWindowUnderActive(window);
        }
    } else {
        raiseWindow(window);
    }

    window->checkWorkspacePosition(QRect(), VirtualDesktopManager::self()->desktopForX11Id(old_desktop));

    auto transients_stacking_order = ensureStackingOrder(window->transients());
    for (auto it = transients_stacking_order.constBegin(); it != transients_stacking_order.constEnd(); ++it) {
        sendWindowToDesktop(*it, desk, dont_activate);
    }
    updateClientArea();
}

void Workspace::sendWindowToOutput(Window *window, Output *output)
{
    window->sendToOutput(output);
}

/**
 * Delayed focus functions
 */
void Workspace::delayFocus()
{
    requestFocus(m_delayFocusWindow);
    cancelDelayFocus();
}

void Workspace::requestDelayFocus(Window *window)
{
    m_delayFocusWindow = window;
    delete delayFocusTimer;
    delayFocusTimer = new QTimer(this);
    connect(delayFocusTimer, &QTimer::timeout, this, &Workspace::delayFocus);
    delayFocusTimer->setSingleShot(true);
    delayFocusTimer->start(options->delayFocusInterval());
}

void Workspace::cancelDelayFocus()
{
    delete delayFocusTimer;
    delayFocusTimer = nullptr;
    m_delayFocusWindow = nullptr;
}

bool Workspace::checkStartupNotification(xcb_window_t w, KStartupInfoId &id, KStartupInfoData &data)
{
    return m_startup->checkStartup(w, id, data) == KStartupInfo::Match;
}

/**
 * Puts the focus on a dummy window
 * Just using XSetInputFocus() with None would block keyboard input
 */
void Workspace::focusToNull()
{
    if (m_nullFocus) {
        should_get_focus.clear();
        m_nullFocus->focus();
    }
}

void Workspace::setShowingDesktop(bool showing, bool animated, bool fromActivation)
{
    const bool changed = showing != showing_desktop;

    showing_desktop_timestamp = kwinApp()->x11Time();
    Window *topDesk = nullptr;

    if (!showing ||
        !Compositor::compositing() ||
        !(effects && static_cast<EffectsHandlerImpl *>(effects)->loadedEffects().contains("kwin4_effect_eyeonscreen")  && animated)) {
        showing_desktop_effect = showing;
        showing_desktop = showing;
        topDesk = updateDesktopLayer(showing);
    }

    if (showing_desktop && topDesk) {
        requestFocus(topDesk);
    } else if (!showing_desktop && changed && !fromActivation) {
        const auto window = m_focusChain->getForActivation(VirtualDesktopManager::self()->currentDesktop());
        activateWindow(window ? window : findDesktop(true, VirtualDesktopManager::self()->currentDesktop()));
    }

    if (changed) {
        Q_EMIT showingDesktopChanged(showing, animated);
    }

    if (changed) {
        QDBusMessage message = QDBusMessage::createSignal("/KWin", "org.kde.KWin", "ShowingDesktopStateChanged");
        message << bool(showing);
        QDBusConnection::sessionBus().send(message);
    }
}

void Workspace::slotShowingDesktopEffectChanged(bool showing)
{
    if (!showing ||
        showing == showing_desktop_effect)
        return;

    showing_desktop_effect = showing;
    Window *topDesk = nullptr;

    if (showing) {
        showing_desktop = showing;
        topDesk = updateDesktopLayer(showing);
    }

    if (showing && topDesk)
        requestFocus(topDesk);
}

Window *Workspace::updateDesktopLayer(bool showing)
{
    Window *topDesk = nullptr;
    if (rootInfo()) {
        rootInfo()->setShowingDesktop(showing);
    }
    StackingUpdatesBlocker blocker(this); // updateLayer & lowerWindow would invalidate stacking_order
    for (int i = stacking_order.count() - 1; i > -1; --i) {
        auto window = stacking_order.at(i);
        if (window->isClient() && window->isOnCurrentDesktop()) {
            if (window->isDock()) {
                window->updateLayer();
            } else if (window->isDesktop() && window->isShown()) {
                window->updateLayer();
                lowerWindow(window);
                if (!topDesk) {
                    topDesk = window;
                }
                if (auto group = window->group()) {
                    const auto members = group->members();
                    for (X11Window *cm : members) {
                        cm->updateLayer();
                    }
                }
            } else if (window->keepAbove()) {
                window->updateLayer();
            }
        }
    }
    return topDesk;
}

void Workspace::setDisableGlobalShortcutsByUser(bool yes)
{
    if (m_globalShortcutsDisabledByUser != yes) {
        m_globalShortcutsDisabledByUser = yes;
    }
}

void Workspace::disableGlobalShortcutsForClient(bool disable)
{
    if (m_globalShortcutsDisabledForWindow == disable) {
        return;
    }

    if (m_globalShortcutsDisabledByUser && !disable) {
        return;
    }

    QDBusMessage message = QDBusMessage::createMethodCall(QStringLiteral("org.kde.kglobalaccel"),
                                                          QStringLiteral("/kglobalaccel"),
                                                          QStringLiteral("org.kde.KGlobalAccel"),
                                                          QStringLiteral("blockGlobalShortcuts"));
    message.setArguments(QList<QVariant>() << disable);
    QDBusConnection::sessionBus().asyncCall(message);

    m_globalShortcutsDisabledForWindow = disable;
    // Update also Meta+LMB actions etc.
    for (auto it = m_x11Clients.constBegin(); it != m_x11Clients.constEnd(); ++it) {
        (*it)->updateMouseGrab();
    }
}

bool Workspace::isDisableGesture()
{
    return gesture_disabled_for_client;
}

void Workspace::disableGestureForClient(bool disable)
{
    if (gesture_disabled_for_client == disable)
        return;

    gesture_disabled_for_client = disable;
}

QString Workspace::supportInformation() const
{
    QString support;
    const QString yes = QStringLiteral("yes\n");
    const QString no = QStringLiteral("no\n");

    support.append(QStringLiteral("\n==========================\n\n"));
    // all following strings are intended for support. They need to be pasted to e.g forums.kde.org
    // it is expected that the support will happen in English language or that the people providing
    // help understand English. Because of that all texts are not translated
    support.append(QStringLiteral("Version\n"));
    support.append(QStringLiteral("=======\n"));
    support.append(QStringLiteral("KWin version: "));
    support.append(QStringLiteral(KWIN_VERSION_STRING));
    support.append(QStringLiteral("\n"));
    support.append(QStringLiteral("Qt Version: "));
    support.append(QString::fromUtf8(qVersion()));
    support.append(QStringLiteral("\n"));
    support.append(QStringLiteral("Qt compile version: %1\n").arg(QStringLiteral(QT_VERSION_STR)));
    support.append(QStringLiteral("XCB compile version: %1\n\n").arg(QStringLiteral(XCB_VERSION_STRING)));
    support.append(QStringLiteral("Operation Mode: "));
    switch (kwinApp()->operationMode()) {
    case Application::OperationModeX11:
        support.append(QStringLiteral("X11 only"));
        break;
    case Application::OperationModeWaylandOnly:
        support.append(QStringLiteral("Wayland Only"));
        break;
    case Application::OperationModeXwayland:
        support.append(QStringLiteral("Xwayland"));
        break;
    }
    support.append(QStringLiteral("\n\n"));

    support.append(QStringLiteral("Build Options\n"));
    support.append(QStringLiteral("=============\n"));

    support.append(QStringLiteral("KWIN_BUILD_DECORATIONS: "));
    support.append(KWIN_BUILD_DECORATIONS ? yes : no);
    support.append(QStringLiteral("KWIN_BUILD_TABBOX: "));
    support.append(KWIN_BUILD_TABBOX ? yes : no);
    support.append(QStringLiteral("KWIN_BUILD_ACTIVITIES: "));
    support.append(KWIN_BUILD_ACTIVITIES ? yes : no);
    support.append(QStringLiteral("HAVE_X11_XCB: "));
    support.append(HAVE_X11_XCB ? yes : no);
    support.append(QStringLiteral("HAVE_EPOXY_GLX: "));
    support.append(HAVE_EPOXY_GLX ? yes : no);
    support.append(QStringLiteral("\n"));

    if (auto c = kwinApp()->x11Connection()) {
        support.append(QStringLiteral("X11\n"));
        support.append(QStringLiteral("===\n"));
        auto x11setup = xcb_get_setup(c);
        support.append(QStringLiteral("Vendor: %1\n").arg(QString::fromUtf8(QByteArray::fromRawData(xcb_setup_vendor(x11setup), xcb_setup_vendor_length(x11setup)))));
        support.append(QStringLiteral("Vendor Release: %1\n").arg(x11setup->release_number));
        support.append(QStringLiteral("Protocol Version/Revision: %1/%2\n").arg(x11setup->protocol_major_version).arg(x11setup->protocol_minor_version));
        const auto extensions = Xcb::Extensions::self()->extensions();
        for (const auto &e : extensions) {
            support.append(QStringLiteral("%1: %2; Version: 0x%3\n")
                               .arg(QString::fromUtf8(e.name), e.present ? yes.trimmed() : no.trimmed(), QString::number(e.version, 16)));
        }
        support.append(QStringLiteral("\n"));
    }

    if (m_decorationBridge) {
        support.append(QStringLiteral("Decoration\n"));
        support.append(QStringLiteral("==========\n"));
        support.append(m_decorationBridge->supportInformation());
        support.append(QStringLiteral("\n"));
    }
    support.append(QStringLiteral("Output backend\n"));
    support.append(QStringLiteral("==============\n"));
    support.append(kwinApp()->outputBackend()->supportInformation());
    support.append(QStringLiteral("\n"));

    const Cursor *cursor = Cursors::self()->mouse();
    support.append(QLatin1String("Cursor\n"));
    support.append(QLatin1String("======\n"));
    support.append(QLatin1String("themeName: ") + cursor->themeName() + QLatin1Char('\n'));
    support.append(QLatin1String("themeSize: ") + QString::number(cursor->themeSize()) + QLatin1Char('\n'));
    support.append(QLatin1Char('\n'));

    support.append(QStringLiteral("Options\n"));
    support.append(QStringLiteral("=======\n"));
    const QMetaObject *metaOptions = options->metaObject();
    auto printProperty = [](const QVariant &variant) {
        if (variant.type() == QVariant::Size) {
            const QSize &s = variant.toSize();
            return QStringLiteral("%1x%2").arg(s.width()).arg(s.height());
        }
        if (QLatin1String(variant.typeName()) == QLatin1String("KWin::OpenGLPlatformInterface") || QLatin1String(variant.typeName()) == QLatin1String("KWin::Options::WindowOperation")) {
            return QString::number(variant.toInt());
        }
        return variant.toString();
    };
    for (int i = 0; i < metaOptions->propertyCount(); ++i) {
        const QMetaProperty property = metaOptions->property(i);
        if (QLatin1String(property.name()) == QLatin1String("objectName")) {
            continue;
        }
        support.append(QStringLiteral("%1: %2\n").arg(property.name(), printProperty(options->property(property.name()))));
    }
    support.append(QStringLiteral("\nScreen Edges\n"));
    support.append(QStringLiteral("============\n"));
    const QMetaObject *metaScreenEdges = m_screenEdges->metaObject();
    for (int i = 0; i < metaScreenEdges->propertyCount(); ++i) {
        const QMetaProperty property = metaScreenEdges->property(i);
        if (QLatin1String(property.name()) == QLatin1String("objectName")) {
            continue;
        }
        support.append(QStringLiteral("%1: %2\n").arg(property.name(), printProperty(m_screenEdges->property(property.name()))));
    }
    support.append(QStringLiteral("\nScreens\n"));
    support.append(QStringLiteral("=======\n"));
    support.append(QStringLiteral("Active screen follows mouse: "));
    if (options->activeMouseScreen()) {
        support.append(QStringLiteral(" yes\n"));
    } else {
        support.append(QStringLiteral(" no\n"));
    }
    const QVector<Output *> outputs = kwinApp()->outputBackend()->outputs();
    support.append(QStringLiteral("Number of Screens: %1\n\n").arg(outputs.count()));
    for (int i = 0; i < outputs.count(); ++i) {
        const auto output = outputs[i];
        const QRect geo = outputs[i]->geometry();
        support.append(QStringLiteral("Screen %1:\n").arg(i));
        support.append(QStringLiteral("---------\n"));
        support.append(QStringLiteral("Name: %1\n").arg(output->name()));
        support.append(QStringLiteral("Enabled: %1\n").arg(output->isEnabled()));
        if (output->isEnabled()) {
            support.append(QStringLiteral("Geometry: %1,%2,%3x%4\n")
                               .arg(geo.x())
                               .arg(geo.y())
                               .arg(geo.width())
                               .arg(geo.height()));
            support.append(QStringLiteral("Scale: %1\n").arg(output->scale()));
            support.append(QStringLiteral("Refresh Rate: %1\n").arg(output->refreshRate()));
            QString vrr = QStringLiteral("incapable");
            if (output->capabilities() & Output::Capability::Vrr) {
                switch (output->vrrPolicy()) {
                case RenderLoop::VrrPolicy::Never:
                    vrr = QStringLiteral("never");
                    break;
                case RenderLoop::VrrPolicy::Always:
                    vrr = QStringLiteral("always");
                    break;
                case RenderLoop::VrrPolicy::Automatic:
                    vrr = QStringLiteral("automatic");
                    break;
                }
            }
            support.append(QStringLiteral("Adaptive Sync: %1\n").arg(vrr));
        }
    }
    support.append(QStringLiteral("\nCompositing\n"));
    support.append(QStringLiteral("===========\n"));
    if (effects) {
        support.append(QStringLiteral("Compositing is active\n"));
        switch (effects->compositingType()) {
        case OpenGLCompositing: {
            GLPlatform *platform = GLPlatform::instance();
            if (platform->isGLES()) {
                support.append(QStringLiteral("Compositing Type: OpenGL ES 2.0\n"));
            } else {
                support.append(QStringLiteral("Compositing Type: OpenGL\n"));
            }
            support.append(QStringLiteral("OpenGL vendor string: ") + QString::fromUtf8(platform->glVendorString()) + QStringLiteral("\n"));
            support.append(QStringLiteral("OpenGL renderer string: ") + QString::fromUtf8(platform->glRendererString()) + QStringLiteral("\n"));
            support.append(QStringLiteral("OpenGL version string: ") + QString::fromUtf8(platform->glVersionString()) + QStringLiteral("\n"));
            support.append(QStringLiteral("OpenGL platform interface: "));
            switch (platform->platformInterface()) {
            case GlxPlatformInterface:
                support.append(QStringLiteral("GLX"));
                break;
            case EglPlatformInterface:
                support.append(QStringLiteral("EGL"));
                break;
            default:
                support.append(QStringLiteral("UNKNOWN"));
            }
            support.append(QStringLiteral("\n"));

            if (platform->supports(LimitedGLSL) || platform->supports(GLSL)) {
                support.append(QStringLiteral("OpenGL shading language version string: ") + QString::fromUtf8(platform->glShadingLanguageVersionString()) + QStringLiteral("\n"));
            }

            support.append(QStringLiteral("Driver: ") + GLPlatform::driverToString(platform->driver()) + QStringLiteral("\n"));
            if (!platform->isMesaDriver()) {
                support.append(QStringLiteral("Driver version: ") + GLPlatform::versionToString(platform->driverVersion()) + QStringLiteral("\n"));
            }

            support.append(QStringLiteral("GPU class: ") + GLPlatform::chipClassToString(platform->chipClass()) + QStringLiteral("\n"));

            support.append(QStringLiteral("OpenGL version: ") + GLPlatform::versionToString(platform->glVersion()) + QStringLiteral("\n"));

            if (platform->supports(LimitedGLSL) || platform->supports(GLSL)) {
                support.append(QStringLiteral("GLSL version: ") + GLPlatform::versionToString(platform->glslVersion()) + QStringLiteral("\n"));
            }

            if (platform->isMesaDriver()) {
                support.append(QStringLiteral("Mesa version: ") + GLPlatform::versionToString(platform->mesaVersion()) + QStringLiteral("\n"));
            }
            if (platform->serverVersion() > 0) {
                support.append(QStringLiteral("X server version: ") + GLPlatform::versionToString(platform->serverVersion()) + QStringLiteral("\n"));
            }
            if (platform->kernelVersion() > 0) {
                support.append(QStringLiteral("Linux kernel version: ") + GLPlatform::versionToString(platform->kernelVersion()) + QStringLiteral("\n"));
            }

            support.append(QStringLiteral("Direct rendering: "));
            support.append(QStringLiteral("Requires strict binding: "));
            if (!platform->isLooseBinding()) {
                support.append(QStringLiteral("yes\n"));
            } else {
                support.append(QStringLiteral("no\n"));
            }
            support.append(QStringLiteral("GLSL shaders: "));
            if (platform->supports(GLSL)) {
                if (platform->supports(LimitedGLSL)) {
                    support.append(QStringLiteral(" limited\n"));
                } else {
                    support.append(QStringLiteral(" yes\n"));
                }
            } else {
                support.append(QStringLiteral(" no\n"));
            }
            support.append(QStringLiteral("Texture NPOT support: "));
            if (platform->supports(TextureNPOT)) {
                if (platform->supports(LimitedNPOT)) {
                    support.append(QStringLiteral(" limited\n"));
                } else {
                    support.append(QStringLiteral(" yes\n"));
                }
            } else {
                support.append(QStringLiteral(" no\n"));
            }
            support.append(QStringLiteral("Virtual Machine: "));
            if (platform->isVirtualMachine()) {
                support.append(QStringLiteral(" yes\n"));
            } else {
                support.append(QStringLiteral(" no\n"));
            }

            support.append(QStringLiteral("OpenGL 2 Shaders are used\n"));
            break;
        }
        case XRenderCompositing:
            support.append(QStringLiteral("Compositing Type: XRender\n"));
            break;
        case QPainterCompositing:
            support.append("Compositing Type: QPainter\n");
            break;
        case NoCompositing:
        default:
            support.append(QStringLiteral("Something is really broken, neither OpenGL nor QPainter is used"));
        }
        support.append(QStringLiteral("\nLoaded Effects:\n"));
        support.append(QStringLiteral("---------------\n"));
        const auto loadedEffects = static_cast<EffectsHandlerImpl *>(effects)->loadedEffects();
        for (const QString &effect : loadedEffects) {
            support.append(effect + QStringLiteral("\n"));
        }
        support.append(QStringLiteral("\nCurrently Active Effects:\n"));
        support.append(QStringLiteral("-------------------------\n"));
        const auto activeEffects = static_cast<EffectsHandlerImpl *>(effects)->activeEffects();
        for (const QString &effect : activeEffects) {
            support.append(effect + QStringLiteral("\n"));
        }
        support.append(QStringLiteral("\nEffect Settings:\n"));
        support.append(QStringLiteral("----------------\n"));
        for (const QString &effect : loadedEffects) {
            support.append(static_cast<EffectsHandlerImpl *>(effects)->supportInformation(effect));
            support.append(QStringLiteral("\n"));
        }
        support.append(QLatin1String("\nLoaded Plugins:\n"));
        support.append(QLatin1String("---------------\n"));
        QStringList loadedPlugins = kwinApp()->pluginManager()->loadedPlugins();
        loadedPlugins.sort();
        for (const QString &plugin : std::as_const(loadedPlugins)) {
            support.append(plugin + QLatin1Char('\n'));
        }
        support.append(QLatin1String("\nAvailable Plugins:\n"));
        support.append(QLatin1String("------------------\n"));
        QStringList availablePlugins = kwinApp()->pluginManager()->availablePlugins();
        availablePlugins.sort();
        for (const QString &plugin : std::as_const(availablePlugins)) {
            support.append(plugin + QLatin1Char('\n'));
        }
    } else {
        support.append(QStringLiteral("Compositing is not active\n"));
    }
    return support;
}

X11Window *Workspace::findClient(std::function<bool(const X11Window *)> func) const
{
    if (X11Window *ret = Window::findInList(m_x11Clients, func)) {
        return ret;
    }
    return nullptr;
}

Window *Workspace::findAbstractClient(std::function<bool(const Window *)> func) const
{
    if (Window *ret = Window::findInList(m_allClients, func)) {
        return ret;
    }
    if (InternalWindow *ret = Window::findInList(m_internalWindows, func)) {
        return ret;
    }
    return nullptr;
}

Unmanaged *Workspace::findUnmanaged(std::function<bool(const Unmanaged *)> func) const
{
    return Window::findInList(m_unmanaged, func);
}

Unmanaged *Workspace::findUnmanaged(xcb_window_t w) const
{
    return findUnmanaged([w](const Unmanaged *u) {
        return u->window() == w;
    });
}

X11Window *Workspace::findClient(Predicate predicate, xcb_window_t w) const
{
    switch (predicate) {
    case Predicate::WindowMatch:
        return findClient([w](const X11Window *c) {
            return c->window() == w;
        });
    case Predicate::WrapperIdMatch:
        return findClient([w](const X11Window *c) {
            return c->wrapperId() == w;
        });
    case Predicate::FrameIdMatch:
        return findClient([w](const X11Window *c) {
            return c->frameId() == w;
        });
    case Predicate::InputIdMatch:
        return findClient([w](const X11Window *c) {
            return c->inputId() == w;
        });
    }
    return nullptr;
}

Window* Workspace::findWaylandWindow(quint32 window) const
{
    if (waylandServer())
        return waylandServer()->findWindow(window);
    return nullptr;
}

Window *Workspace::findToplevel(std::function<bool(const Window *)> func) const
{
    if (auto *ret = Window::findInList(m_allClients, func)) {
        return ret;
    }
    if (Unmanaged *ret = Window::findInList(m_unmanaged, func)) {
        return ret;
    }
    if (InternalWindow *ret = Window::findInList(m_internalWindows, func)) {
        return ret;
    }
    return nullptr;
}

Window *Workspace::findToplevel(const QUuid &internalId) const
{
    return findToplevel([internalId](const KWin::Window *l) -> bool {
        return internalId == l->internalId();
    });
}

void Workspace::forEachToplevel(std::function<void(Window *)> func)
{
    std::for_each(m_allClients.constBegin(), m_allClients.constEnd(), func);
    std::for_each(deleted.constBegin(), deleted.constEnd(), func);
    std::for_each(m_unmanaged.constBegin(), m_unmanaged.constEnd(), func);
    std::for_each(m_internalWindows.constBegin(), m_internalWindows.constEnd(), func);
}

bool Workspace::hasWindow(const Window *c)
{
    return findAbstractClient([&c](const Window *test) {
               return test == c;
           })
        != nullptr;
}

void Workspace::forEachAbstractClient(std::function<void(Window *)> func)
{
    std::for_each(m_allClients.constBegin(), m_allClients.constEnd(), func);
    std::for_each(m_internalWindows.constBegin(), m_internalWindows.constEnd(), func);
}

Window *Workspace::findInternal(QWindow *w) const
{
    if (!w) {
        return nullptr;
    }
    if (kwinApp()->operationMode() == Application::OperationModeX11) {
        return findUnmanaged(w->winId());
    }
    for (InternalWindow *window : m_internalWindows) {
        if (window->handle() == w) {
            return window;
        }
    }
    return nullptr;
}

void Workspace::setWasUserInteraction()
{
    if (was_user_interaction) {
        return;
    }
    was_user_interaction = true;
    // might be called from within the filter, so delay till we now the filter returned
    QTimer::singleShot(0, this,
                       [this] {
                           m_wasUserInteractionFilter.reset();
                       });
}

QString Workspace::ActiveColor()
{
    if (m_activeColor.isEmpty()) {
#ifdef BUILD_ON_V25
        m_activeColor = m_colorConfigReader.get()->getProperty().isValid() ? m_colorConfigReader.get()->getProperty().toString() : "";
#else
        m_activeColor = QDBusInterface(KWinDBusService, KWinDBusPath, KWinDBusInterface).property("QtActiveColor").toString();
#endif
        outline()->setActiveColor(m_activeColor);
    }
    return m_activeColor;
}

void Workspace::setActiveColor(QString color)
{
    if (m_activeColor == color) {
        return;
    }

    m_activeColor = color;
    outline()->setActiveColor(m_activeColor);

    Q_EMIT activeColorChanged(color);
}

#ifdef BUILD_ON_V25
void Workspace::slotActiveColorChanged(QVariant property)
{
    setActiveColor(property.toString());
}

void Workspace::slotIconThemeChanged(QVariant property)
{
    QIcon::setThemeName(property.toString());

    Q_EMIT iconThemeChanged();
}
#else
void Workspace::qtActiveColorChanged()
{
    QString clr = QDBusInterface(KWinDBusService, KWinDBusPath, KWinDBusInterface).property("QtActiveColor").toString();
    setActiveColor(clr);
}
void Workspace::slotIconThemeChanged(const QString &property, const QString &theme)
{
    if (property == "icon")
        QIcon::setThemeName(theme);
    Q_EMIT iconThemeChanged();
}
#endif

#ifdef BUILD_ON_V25
void Workspace::tileActiveWindow(int side)
#else
void Workspace::tileActiveWindow(uint side)
#endif
{
    quickTileWindow((QuickTileMode)side);
}

void Workspace::showSplitMenu(const QRect &rect, uint32_t client_id)
{
    SplitMenu::instance()->Show(rect, client_id);
}

bool Workspace::isSplitMenuVisible() const
{
    return SplitMenu::instance()->isVisible();
}

void Workspace::hideSplitMenu(bool delay)
{
    SplitMenu::instance()->Hide(delay);
}

void Workspace::setSplitMenuKeepShowing(bool keep)
{
    SplitMenu::instance()->setKeepShowing(keep);
}

Workspace::DelayedRaisingClientMode Workspace::delayedRaisingClientMode()
{
    return _delayedRaisingClientMode;
}

bool Workspace::setDelayedRaisingClientMode(const Workspace::DelayedRaisingClientMode &mode)
{
    // XInputDrive > XRecordDrive > None
    // Initial mode is None, do not support setting to None now
    // cause DelayRaise function is enabled default when XInput
    // or XRecord is available.(We can't unload extension now anyway)
    if (mode == _delayedRaisingClientMode || _delayedRaisingClientMode == DRCM_XInputDriven || mode == DRCM_None)
        return false;
    _delayedRaisingClientMode = mode;
    return true;
}

void Workspace::handleReleaseMouseCommand()
{
    auto hitShape = [] (const Window *w, const QPointF &p)->bool {
        if (!w)
            return false;
        const QVector<QRectF> shape = w->shapeRegion();
        const QPointF rpos = p - w->pos();
        for (const QRectF &r : shape) {
            if (r.contains(rpos))
                return true;
        }
        return false;
    };

    const QPointF pos = Cursors::self()->mouse()->pos();

    if (m_clientIDHandlingMouseCommand) {
        Window *release_on = nullptr;
        for (auto it = stacking_order.crbegin(), end = stacking_order.crend(); it != end; ++it) {
            if ((*it)->isOnCurrentDesktop() && !(*it)->isMinimized() && (*it)->wantsInput()
                    && (*it)->frameGeometry().contains(pos) && hitShape(*it, pos)) {
                release_on = *it;
                break;
            }
        }
        if (release_on) {
            qCDebug(KWIN_CORE) << "[Workspace]Mouse release on:" << release_on->resourceName();
            if (Window *press_on = findClient(Predicate::WindowMatch, m_clientIDHandlingMouseCommand)) {
                Window *target = nullptr;
                if (press_on->window() == release_on->window()
                        || (fabs(m_posHandlingMouseCommand.y() - pos.y()) < 10 && fabs(m_posHandlingMouseCommand.x() - pos.x()) < 10)) {
                    target = press_on;
                } else {
                    target = release_on;
                }
                if (target) {
                    takeActivity(target, Workspace::ActivityFocus | Workspace::ActivityRaise);
                    qCDebug(KWIN_CORE) << "[Workspace]Raise window at release:" << target->resourceName() << "; id:" << target->window();
                }
            }
        }
        setClientIDHandleMouseCommand(0);
    }
}

void Workspace::updateTabbox()
{
#if KWIN_BUILD_TABBOX
    if (m_tabbox->isDisplayed()) {
        m_tabbox->reset(true);
    }
#endif
}

void Workspace::addInternalWindow(InternalWindow *window)
{
    FUNC_DEBUG_LOG(Q_FUNC_INFO, window->window());
    m_internalWindows.append(window);
    addToStack(window);

    setupWindowConnections(window);
    window->updateLayer();

    if (window->isPlaceable()) {
        const QRectF area = clientArea(PlacementArea, window, workspace()->activeOutput());
        m_placement->place(window, area);
    }

    updateStackingOrder(true);
    updateClientArea();

    Q_EMIT internalWindowAdded(window);
}

void Workspace::removeInternalWindow(InternalWindow *window)
{
    m_internalWindows.removeOne(window);

    updateStackingOrder();
    updateClientArea();

    Q_EMIT internalWindowRemoved(window);
}

void Workspace::setInitialDesktop(int desktop)
{
    m_initialDesktop = desktop;
}

KWaylandServer::DDEShellSurfaceInterface* Workspace::getDDEShellSurface(Window* c)
{
    if (!c) {
        return nullptr;
    }

    XdgSurfaceWindow *sc = dynamic_cast<XdgSurfaceWindow *>(c);
    if (sc) {
        return sc->ddeShellSurface();
    }

    return nullptr;
}

Group *Workspace::findGroup(xcb_window_t leader) const
{
    Q_ASSERT(leader != XCB_WINDOW_NONE);
    for (auto it = groups.constBegin(); it != groups.constEnd(); ++it) {
        if ((*it)->leader() == leader) {
            return *it;
        }
    }
    return nullptr;
}

// Window is group transient, but has no group set. Try to find
// group with windows with the same client leader.
Group *Workspace::findClientLeaderGroup(const X11Window *window) const
{
    Group *ret = nullptr;
    for (auto it = m_x11Clients.constBegin(); it != m_x11Clients.constEnd(); ++it) {
        if (*it == window) {
            continue;
        }
        if ((*it)->wmClientLeader() == window->wmClientLeader()) {
            if (ret == nullptr || ret == (*it)->group()) {
                ret = (*it)->group();
            } else {
                // There are already two groups with the same client leader.
                // This most probably means the app uses group transients without
                // setting group for its windows. Merging the two groups is a bad
                // hack, but there's no really good solution for this case.
                QList<X11Window *> old_group = (*it)->group()->members();
                // old_group autodeletes when being empty
                for (int pos = 0; pos < old_group.count(); ++pos) {
                    X11Window *tmp = old_group[pos];
                    if (tmp != window) {
                        tmp->changeClientLeaderGroup(ret);
                    }
                }
            }
        }
    }
    return ret;
}

void Workspace::updateMinimizedOfTransients(Window *window)
{
    // if mainwindow is minimized or shaded, minimize transients too
    if (window->isMinimized()) {
        for (auto it = window->transients().constBegin(); it != window->transients().constEnd(); ++it) {
            if ((*it)->isModal()) {
                continue; // there's no reason to hide modal dialogs with the main window
            }
            // but to keep them to eg. watch progress or whatever
            if (!(*it)->isMinimized()) {
                (*it)->minimize();
                updateMinimizedOfTransients((*it));
            }
        }
        if (window->isModal()) { // if a modal dialog is minimized, minimize its mainwindow too
            const auto windows = window->mainWindows();
            for (Window *main : std::as_const(windows)) {
                main->minimize();
            }
        }
    } else {
        // else unmiminize the transients
        for (auto it = window->transients().constBegin(); it != window->transients().constEnd(); ++it) {
            if ((*it)->isMinimized()) {
                (*it)->unminimize();
                updateMinimizedOfTransients((*it));
            }
        }
        if (window->isModal()) {
            const auto windows = window->mainWindows();
            for (Window *main : std::as_const(windows)) {
                main->unminimize();
            }
        }
    }
}

/**
 * Sets the \a window's transient windows' on_all_desktops property to \a on_all_desktops.
 */
void Workspace::updateOnAllDesktopsOfTransients(Window *window)
{
    for (auto it = window->transients().constBegin(); it != window->transients().constEnd(); ++it) {
        if ((*it)->isOnAllDesktops() != window->isOnAllDesktops()) {
            (*it)->setOnAllDesktops(window->isOnAllDesktops());
        }
    }
}

// A new window has been mapped. Check if it's not a mainwindow for some already existing transient window.
void Workspace::checkTransients(xcb_window_t w)
{
    for (auto it = m_x11Clients.constBegin(); it != m_x11Clients.constEnd(); ++it) {
        (*it)->checkTransient(w);
    }
}

/**
 * Resizes the workspace after an XRANDR screen size change
 */
void Workspace::desktopResized()
{
    // The placement tracker remembers a geometry per output layout. A scale
    // change alters the layout hash even for windows whose own output did not
    // change, only its position in the layout: restoring a geometry remembered
    // for another scale would move them, typically to the output they were on
    // before that layout was first visited. A window on an output that was
    // rescaled still restores its remembered geometry at that scale — Wayland
    // windows in logical coordinates, X11 windows in native pixels, which is
    // exact because the global scale matches the layout the geometry was
    // saved for. A native layout change (output added or removed, mode or
    // transform change), a position-only change, and a native X11 session
    // keep the previous behaviour.
    const QString layoutHash = getPlacementTrackerHash();
    if (layoutHash != m_currentLayoutHash) {
        m_currentLayoutHash = layoutHash;
        ++m_layoutGeneration;
    }
    const bool scaleOnlyChange = kwinApp()->operationMode() == Application::OperationModeXwayland
        && isNativeLayoutUnchanged() && anyOutputScaleChanged();
    QSet<Window *> windowsOnRescaledOutputs;
    if (scaleOnlyChange) {
        const auto rememberRescaledOutput = [this, &windowsOnRescaledOutputs](Window *window) {
            if (hasOutputScaleChanged(window->output())) {
                windowsOnRescaledOutputs.insert(window);
            }
        };
        for (Window *window : std::as_const(m_allClients)) {
            rememberRescaledOutput(window);
        }
        if (waylandServer()) {
            for (Window *window : waylandServer()->windows()) {
                rememberRescaledOutput(window);
            }
        }
    }

    m_placementTracker->inhibit();

    const QRect oldGeometry = m_geometry;
    m_geometry = QRect();
    for (const Output *output : std::as_const(m_outputs)) {
        m_geometry = m_geometry.united(output->geometry());
    }

    if (rootInfo()) {
        NETSize desktop_geometry;
        desktop_geometry.width = Xcb::toXNative(m_geometry.width());
        desktop_geometry.height = Xcb::toXNative(m_geometry.height());
        rootInfo()->setDesktopGeometry(desktop_geometry);
    }

    updateClientArea();

    // A window whose geometry was remapped for a scale change stays on the
    // output it belongs to. A client that cannot shrink enough for its new area
    // can extend past that output, but it must not be re-attributed to the
    // neighbour just because its center crossed the border.
    const auto assignOutput = [this](Window *window) {
        if (const auto placement = m_scaleChangePlacements.constFind(window); placement != m_scaleChangePlacements.constEnd()) {
            window->setMoveResizeOutput(placement->output);
            window->setOutput(placement->output);
            return;
        }
        window->setMoveResizeOutput(outputAt(window->moveResizeGeometry().center()));
        window->setOutput(outputAt(window->frameGeometry().center()));
    };

    const auto stack = stackingOrder();
    for (Window *window : stack) {
        if (window && !window->isSplitBar()) {
            assignOutput(window);
        }
    }

    if (waylandServer()) {
        // TODO: Track uninitialized windows in the Workspace too.
        const auto windows = waylandServer()->windows();
        for (Window *window : windows) {
            assignOutput(window);
        }
    }

    // restore cursor position
    auto oldCursorOutput = m_oldScreenGeometries.cend();
    if (kwinApp()->operationMode() == Application::OperationModeX11) {
        oldCursorOutput = std::find_if(m_oldScreenGeometries.cbegin(), m_oldScreenGeometries.cend(), [](const auto &geometry) {
            return geometry.contains(Cursors::self()->mouse()->pos());
        });
    } else if (m_activeCursorOutput) {
        oldCursorOutput = m_oldScreenGeometries.constFind(m_activeCursorOutput);
    }
    if (oldCursorOutput != m_oldScreenGeometries.cend()) {
        const Output *cursorOutput = oldCursorOutput.key();
        if (!m_perferredCursorOutput.isEmpty()) {
            const auto o = std::find_if(m_outputs.cbegin(), m_outputs.cend(), [this](const auto output) {
                            return output->name().contains(m_perferredCursorOutput);
                        });
            if (o != m_outputs.cend()) {
                Cursors::self()->mouse()->setPos((*o)->geometry().center());
            }
        } else if (std::find(m_outputs.cbegin(), m_outputs.cend(), cursorOutput) != m_outputs.cend()) {
            const QRect oldGeometry = oldCursorOutput.value();
            const QRect newGeometry = cursorOutput->geometry();
            const QPoint relativePosition = Cursors::self()->mouse()->pos() - oldGeometry.topLeft();
            const QPoint newRelativePosition(newGeometry.width() * relativePosition.x() / float(oldGeometry.width()), newGeometry.height() * relativePosition.y() / float(oldGeometry.height()));
            Cursors::self()->mouse()->setPos(newGeometry.topLeft() + newRelativePosition);
        }
    }

    // The primary output may have changed (e.g. output hotplug), and the mode may
    // have been waiting for an output to enter on: re-apply, then refresh the set.
    applyMirrorMode();
    updateMirrorModeMirrors();

    saveOldScreenSizes(); // after updateClientArea(), so that one still uses the previous one

    // TODO: emit a signal instead and remove the deep function calls into edges and effects
    m_screenEdges->recreateEdges();

    m_placementTracker->uninhibit();
    m_placementTracker->restore(layoutHash, [scaleOnlyChange, &windowsOnRescaledOutputs](Window *window) {
        return !scaleOnlyChange || windowsOnRescaledOutputs.contains(window);
    });

    // The placement tracker may have restored the geometry the window had the
    // last time this output layout was used. A window that is larger than the
    // area at this scale must not come back oversized, but a geometry that fits
    // is where the user put it and is kept.
    for (auto it = m_scaleChangePlacements.constBegin(); it != m_scaleChangePlacements.constEnd(); ++it) {
        Window *window = it.key();
        const QRectF geometry = shrinkGeometryToArea(window, window->moveResizeGeometry(), it->area);
        if (geometry != window->moveResizeGeometry()) {
            window->moveResize(geometry, true);
        }
    }
    m_scaleChangePlacements.clear();

    if (m_geometry != oldGeometry) {
        Q_EMIT geometryChanged();
    }
}

void Workspace::saveOldScreenSizes()
{
    olddisplaysize = m_geometry.size();
    m_oldScreenGeometries.clear();
    m_oldOutputScales.clear();
    m_oldOutputPixelSizes.clear();

    for (const Output *output : std::as_const(m_outputs)) {
        m_oldScreenGeometries.insert(output, output->geometry());
        m_oldOutputScales.insert(output, output->scale());
        m_oldOutputPixelSizes.insert(output, output->pixelSize());
    }
}

bool Workspace::hasOutputScaleChanged(const Output *output) const
{
    if (!output) {
        return false;
    }
    const auto it = m_oldOutputScales.constFind(output);
    return it != m_oldOutputScales.constEnd() && !qFuzzyCompare(*it, output->scale());
}

quint64 Workspace::layoutGeneration() const
{
    return m_layoutGeneration;
}

bool Workspace::anyOutputScaleChanged() const
{
    for (const Output *output : std::as_const(m_outputs)) {
        if (hasOutputScaleChanged(output)) {
            return true;
        }
    }
    return false;
}

// Whether the outputs and their modes are the same as in the previous output
// layout. A scale change (and the logical positions derived from it) leaves
// this true: an X11 client keeps its pixels, so only a change here invalidates
// a native geometry.
bool Workspace::isNativeLayoutUnchanged() const
{
    if (m_oldScreenGeometries.isEmpty() || m_outputs.size() != m_oldScreenGeometries.size()) {
        return false;
    }
    for (const Output *output : std::as_const(m_outputs)) {
        if (!m_oldScreenGeometries.contains(output)
            || m_oldOutputPixelSizes.value(output) != output->pixelSize()) {
            return false;
        }
    }
    return true;
}

// Keeps an X11 window on the output it was on when the X screen layout changed
// without changing the native output modes. Xwayland has a single global scale
// (the maximum of all outputs), so the X region of an output is its logical
// geometry multiplied by that global scale. When another output's scale changes,
// the region of this window's output moves in the shared X screen; the client
// itself keeps its pixel position, so without this the window would end up on
// the neighbour. Move it by the same delta as its output's X origin.
bool Workspace::keepX11WindowOnOutput(X11Window *window)
{
    if (kwinApp()->operationMode() != Application::OperationModeXwayland
        || !isNativeLayoutUnchanged() || !anyOutputScaleChanged()) {
        return false;
    }

    // A strut change calls updateClientArea() without touching the outputs; the
    // regular checkWorkspacePosition() path has to keep handling those.
    bool layoutChanged = false;
    for (const Output *output : std::as_const(m_outputs)) {
        const auto it = m_oldScreenGeometries.constFind(output);
        if (it == m_oldScreenGeometries.constEnd() || *it != output->geometry()) {
            layoutChanged = true;
            break;
        }
    }
    if (!layoutChanged) {
        return false;
    }

    qreal oldGlobalScale = 0.0;
    for (const qreal scale : std::as_const(m_oldOutputScales)) {
        oldGlobalScale = std::max(oldGlobalScale, scale);
    }
    const qreal newGlobalScale = kwinApp()->xwaylandScale();
    if (oldGlobalScale <= 0.0 || newGlobalScale <= 0.0) {
        return false;
    }

    Xcb::WindowGeometry frameReply(window->frameId());
    if (frameReply.isNull()) {
        return false;
    }

    // Find the output that held the window before the change. The native child
    // position is relative to the root window, so this does not depend on the
    // logical geometry that notifyNativeGeometryChanged() may already have
    // re-derived.
    const QRect oldNativeFrame(QPoint(frameReply->x, frameReply->y),
                               QSize(frameReply->width, frameReply->height));
    const auto oldRegionFor = [this, oldGlobalScale](const Output *output) {
        const QRect geometry = m_oldScreenGeometries.value(output);
        return QRect(QPoint(qRound(geometry.x() * oldGlobalScale), qRound(geometry.y() * oldGlobalScale)),
                     QSize(qRound(geometry.width() * oldGlobalScale), qRound(geometry.height() * oldGlobalScale)));
    };
    const Output *homeOutput = nullptr;
    QRect oldHomeGeometry;
    // Prefer the output containing the top-left corner: a window can overflow
    // the right/bottom edge (it is larger than the output's logical area), and
    // its centre would then fall outside every output.
    for (const Output *output : std::as_const(m_outputs)) {
        if (!m_oldScreenGeometries.contains(output)) {
            continue;
        }
        if (oldRegionFor(output).contains(oldNativeFrame.topLeft())) {
            homeOutput = output;
            oldHomeGeometry = m_oldScreenGeometries.value(output);
            break;
        }
    }
    if (!homeOutput) {
        // The top-left is outside every output (a client may have moved the
        // window partly off-screen): use the nearest output instead.
        qreal bestDistance = -1.0;
        const QPointF point = oldNativeFrame.topLeft();
        for (const Output *output : std::as_const(m_outputs)) {
            if (!m_oldScreenGeometries.contains(output)) {
                continue;
            }
            const QRect oldRegion = oldRegionFor(output);
            const QPointF closest(std::clamp(point.x(), qreal(oldRegion.left()), qreal(oldRegion.right())),
                                  std::clamp(point.y(), qreal(oldRegion.top()), qreal(oldRegion.bottom())));
            const QPointF diff = closest - point;
            const qreal distance = diff.x() * diff.x() + diff.y() * diff.y();
            if (bestDistance < 0.0 || distance < bestDistance) {
                bestDistance = distance;
                homeOutput = output;
                oldHomeGeometry = m_oldScreenGeometries.value(output);
            }
        }
    }
    if (!homeOutput) {
        return false;
    }

    const QPoint oldOrigin(qRound(oldHomeGeometry.x() * oldGlobalScale), qRound(oldHomeGeometry.y() * oldGlobalScale));
    const QPoint newOrigin(qRound(homeOutput->geometry().x() * newGlobalScale), qRound(homeOutput->geometry().y() * newGlobalScale));
    const QPoint delta = newOrigin - oldOrigin;
    if (!delta.isNull()) {
        QRectF geometry = window->moveResizeGeometry();
        const QPointF newFramePos(Xcb::fromXNative(frameReply->x + delta.x()), Xcb::fromXNative(frameReply->y + delta.y()));
        geometry.moveTopLeft(newFramePos);
        window->moveResize(geometry, true);
    }
    // Mark the window for the first client event that follows this scale
    // change; keepOnOutputIfTooLarge() consumes this generation and then
    // returns to the normal behaviour for later resizes.
    window->setScaleChangeLayoutGeneration(layoutGeneration());
    // The window already has the right native geometry (the client keeps its
    // pixels); checkWorkspacePosition() must not translate its logical geometry
    // by the output origin delta a second time.
    return true;
}

// Moves and resizes @p geometry so it fits into @p area. A window that is too
// large is resized to the area, which is what sends a configure event to a
// Wayland client. When the minimum size of the client prevents the resize, the
// window is anchored at the origin of the area instead, so at least its top-left
// corner stays visible.
QRectF Workspace::fitGeometryToArea(Window *window, const QRectF &geometry, const QRectF &area) const
{
    // The area has to hold the frame including the decoration.
    const QSizeF areaSize(qFloor(area.width()), qFloor(area.height()));
    QRectF result = geometry;

    if (result.width() > areaSize.width() || result.height() > areaSize.height()) {
        result.setSize(window->constrainFrameSize(result.size().boundedTo(areaSize)));
    }
    if (result.width() <= areaSize.width()) {
        result.moveLeft(qBound(area.left(), result.left(), area.left() + area.width() - result.width()));
    } else {
        result.moveLeft(area.left());
    }
    if (result.height() <= areaSize.height()) {
        result.moveTop(qBound(area.top(), result.top(), area.top() + area.height() - result.height()));
    } else {
        result.moveTop(area.top());
    }
    return result;
}

// Only shrinks a geometry that is too large for @p area and anchors it at the
// origin when its minimum size keeps it too large. The position is otherwise
// kept: a geometry that fits was chosen at this scale, possibly outside of the
// screen on purpose.
QRectF Workspace::shrinkGeometryToArea(Window *window, const QRectF &geometry, const QRectF &area) const
{
    const QSizeF areaSize(qFloor(area.width()), qFloor(area.height()));
    QRectF result = geometry;

    if (result.width() <= areaSize.width() && result.height() <= areaSize.height()) {
        return result;
    }
    result.setSize(window->constrainFrameSize(result.size().boundedTo(areaSize)));
    if (result.width() > areaSize.width()) {
        result.moveLeft(area.left());
    }
    if (result.height() > areaSize.height()) {
        result.moveTop(area.top());
    }
    return result;
}

// Keeps a Wayland window on the output it belongs to when the scale of that
// output changed. A Wayland client lives in logical pixels, so changing the
// scale changes the logical size of the desktop and a window that used to fit
// can end up partly or entirely outside of it. The window keeps its offset to
// the origin of its output and is moved back in; a window that is larger than
// the area is resized (one configure event). A window that spans outputs keeps
// the output it belongs to and may only keep covering the outputs it covered
// before the change.
void Workspace::constrainWindowOnScaleChange(Window *window)
{
    Output *homeOutput = window->output();
    // Popups and panels are positioned by their own code. Windows with a fixed
    // position are not moved either.
    if (!homeOutput || !window->isClient() || window->isPopupWindow() || window->isSpecialWindow() || !window->isMovable()) {
        window->checkWorkspacePosition();
        return;
    }
    // A scale change is applied to all windows in one updateClientArea() pass;
    // a re-entrant call must not remap a window that was already handled.
    if (m_scaleChangePlacements.contains(window)) {
        return;
    }
    const auto oldHomeArea = m_oldScreenGeometries.constFind(homeOutput);
    if (oldHomeArea == m_oldScreenGeometries.constEnd() || !m_outputs.contains(homeOutput)) {
        window->checkWorkspacePosition();
        return;
    }

    const QRectF oldGeometry = window->moveResizeGeometry();
    const QRect oldGeometryRect = oldGeometry.toAlignedRect();

    // The outputs the window covered before the change are the outputs it may
    // keep covering, so it cannot move to an output it was not on.
    QRectF area;
    for (const Output *output : std::as_const(m_outputs)) {
        const QRect oldArea = m_oldScreenGeometries.value(output, output->geometry());
        if (!oldArea.intersects(oldGeometryRect)) {
            continue;
        }
        area = area.united(clientArea(MaximizeArea, window, output));
    }
    if (area.isEmpty()) {
        area = clientArea(MaximizeArea, window, homeOutput);
    }

    m_scaleChangePlacements.insert(window, {homeOutput, area});

    const QPointF offset = oldGeometry.topLeft() - QPointF(oldHomeArea->topLeft());
    const QRectF geometry = fitGeometryToArea(window, QRectF(homeOutput->fractionalGeometry().topLeft() + offset, oldGeometry.size()), area);
    window->moveResize(geometry, true);
}

/**
 * Whether or not the window has a strut that expands through the invisible area of
 * an xinerama setup where the monitors are not the same resolution.
 */
static bool hasOffscreenXineramaStrut(Window *window)
{
    // Get strut as a QRegion
    QRegion region;
    region += window->strutRect(StrutAreaTop);
    region += window->strutRect(StrutAreaRight);
    region += window->strutRect(StrutAreaBottom);
    region += window->strutRect(StrutAreaLeft);

    // Remove all visible areas so that only the invisible remain
    const auto outputs = workspace()->outputs();
    for (const Output *output : outputs) {
        region -= output->geometry();
    }

    // If there's anything left then we have an offscreen strut
    return !region.isEmpty();
}

QRectF Workspace::adjustClientArea(Window *window, const QRectF &area) const
{
    QRectF adjustedArea = area;

    QRectF strutLeft = window->strutRect(StrutAreaLeft);
    QRectF strutRight = window->strutRect(StrutAreaRight);
    QRectF strutTop = window->strutRect(StrutAreaTop);
    QRectF strutBottom = window->strutRect(StrutAreaBottom);

    QRectF screenArea = clientArea(ScreenArea, window);
    // HACK: workarea handling is not xinerama aware, so if this strut
    // reserves place at a xinerama edge that's inside the virtual screen,
    // ignore the strut for workspace setting.
    if (area == QRect(QPoint(0, 0), m_geometry.size())) {
        if (strutLeft.left() < screenArea.left()) {
            strutLeft = QRect();
        }
        if (strutRight.right() > screenArea.right()) {
            strutRight = QRect();
        }
        if (strutTop.top() < screenArea.top()) {
            strutTop = QRect();
        }
        if (strutBottom.bottom() > screenArea.bottom()) {
            strutBottom = QRect();
        }
    }

    // Handle struts at xinerama edges that are inside the virtual screen.
    // They're given in virtual screen coordinates, make them affect only
    // their xinerama screen.
    strutLeft.setLeft(qMax(strutLeft.left(), screenArea.left()));
    strutRight.setRight(qMin(strutRight.right(), screenArea.right()));
    strutTop.setTop(qMax(strutTop.top(), screenArea.top()));
    strutBottom.setBottom(qMin(strutBottom.bottom(), screenArea.bottom()));

    if (strutLeft.intersects(area)) {
        adjustedArea.setLeft(strutLeft.right());
    }
    if (strutRight.intersects(area)) {
        adjustedArea.setRight(strutRight.left());
    }
    if (strutTop.intersects(area)) {
        adjustedArea.setTop(strutTop.bottom());
    }
    if (strutBottom.intersects(area)) {
        adjustedArea.setBottom(strutBottom.top());
    }

    return adjustedArea;
}

/**
 * Updates the current client areas according to the current windows.
 *
 * The client area is the area that is available for windows (that
 * which is not taken by windows like panels, the top-of-screen menu
 * etc).
 *
 * @see clientArea()
 */
void Workspace::updateClientArea()
{
    const QVector<VirtualDesktop *> desktops = VirtualDesktopManager::self()->desktops();

    QHash<const VirtualDesktop *, QRectF> workAreas;
    QHash<const VirtualDesktop *, StrutRects> restrictedAreas;
    QHash<const VirtualDesktop *, QHash<const Output *, QRectF>> screenAreas;

    for (const VirtualDesktop *desktop : desktops) {
        workAreas[desktop] = m_geometry;

        for (const Output *output : std::as_const(m_outputs)) {
            screenAreas[desktop][output] = output->fractionalGeometry();
        }
    }

    for (Window *window : std::as_const(m_allClients)) {
        if (!window->hasStrut()) {
            continue;
        }
        QRectF r = adjustClientArea(window, m_geometry);

        // This happens sometimes when the workspace size changes and the
        // struted windows haven't repositioned yet
        if (!r.isValid()) {
            continue;
        }
        // sanity check that a strut doesn't exclude a complete screen geometry
        // this is a violation to EWMH, as KWin just ignores the strut
        for (const Output *output : std::as_const(m_outputs)) {
            if (!r.intersects(output->geometry())) {
                qCDebug(KWIN_CORE) << "[Workspace]Adjusted client area would exclude a complete screen, ignore";
                r = m_geometry;
                break;
            }
        }
        StrutRects strutRegion = window->strutRects();
        const QRect clientsScreenRect = window->output()->geometry();
        for (int i = strutRegion.size() - 1; i >= 0; --i) {
            const StrutRect clipped = StrutRect(strutRegion[i].intersected(clientsScreenRect), strutRegion[i].area());
            if (clipped.isEmpty()) {
                strutRegion.removeAt(i);
            } else {
                strutRegion[i] = clipped;
            }
        }

        // Ignore offscreen xinerama struts. These interfere with the larger monitors on the setup
        // and should be ignored so that applications that use the work area to work out where
        // windows can go can use the entire visible area of the larger monitors.
        // This goes against the EWMH description of the work area but it is a toss up between
        // having unusable sections of the screen (Which can be quite large with newer monitors)
        // or having some content appear offscreen (Relatively rare compared to other).
        bool hasOffscreenStrut = hasOffscreenXineramaStrut(window);

        const auto vds = window->isOnAllDesktops() ? desktops : window->desktops();
        for (VirtualDesktop *vd : vds) {
            if (!hasOffscreenStrut) {
                workAreas[vd] &= r;
            }
            restrictedAreas[vd] += strutRegion;
            for (Output *output : std::as_const(m_outputs)) {
                const auto geo = screenAreas[vd][output].intersected(adjustClientArea(window, output->fractionalGeometry()));
                // ignore the geometry if it results in the screen getting removed completely
                if (!geo.isEmpty()) {
                    screenAreas[vd][output] = geo;
                }
            }
        }
    }

    if (m_workAreas != workAreas || m_restrictedAreas != restrictedAreas || m_screenAreas != screenAreas) {
        m_workAreas = workAreas;
        m_screenAreas = screenAreas;

        m_inUpdateClientArea = true;
        m_oldRestrictedAreas = m_restrictedAreas;
        m_restrictedAreas = restrictedAreas;

        if (rootInfo()) {
            for (VirtualDesktop *desktop : desktops) {
                const QRectF &workArea = m_workAreas[desktop];
                NETRect r(Xcb::toXNative(workArea));
                rootInfo()->setWorkArea(desktop->x11DesktopNumber(), r);
            }
        }

        for (auto it = m_allClients.constBegin(); it != m_allClients.constEnd(); ++it) {
            if (X11Window *x11Window = qobject_cast<X11Window *>(*it)) {
                // An X11 window only knows pixels and keeps them; its logical
                // geometry is derived. Refitting it here would re-apply the
                // geometry in whole logical pixels, i.e. resize the client by a
                // sub-pixel amount plus, when the compositor scale changed, by the
                // mapping of the previous scale. Special states still follow the
                // new client area.

                //
                // This native geometry path is only correct while an Xwayland
                // server rescales the X11 pixel space. In a native X11 session,
                // and for changes that do not affect the scale of this window's
                // output (a resolution change or a panel strut change), the
                // window has to be refitted into the new work area like before.
                //
                // A scale change of another output still moves the X region of
                // this window's output in the shared X screen, because Xwayland
                // has one global scale (= the maximum). The window has to follow
                // that border in pixels, otherwise it ends up on the neighbour
                // even though it never moved.
                const bool specialState = x11Window->isMaximized() || x11Window->isFullScreen()
                    || x11Window->quickTileMode() != QuickTileMode(QuickTileFlag::None)
                    || x11Window->isSpecialWindow() || x11Window->isShade();
                if (!specialState && keepX11WindowOnOutput(x11Window)) {
                    // The window was moved together with the X region of its output.
                } else {
                    const bool xwaylandScaleChanged = kwinApp()->operationMode() == Application::OperationModeXwayland
                        && hasOutputScaleChanged(x11Window->output());
                    if (xwaylandScaleChanged && !specialState) {
                        x11Window->notifyNativeGeometryChanged();
                    } else {
                        (*it)->checkWorkspacePosition();
                    }
                }
            } else {
                Window *window = *it;
                const bool specialState = window->isRequestedFullScreen()
                    || window->requestedMaximizeMode() != MaximizeRestore
                    || window->quickTileMode() != QuickTileMode(QuickTileFlag::None);
                if (!specialState && hasOutputScaleChanged(window->output())) {
                    constrainWindowOnScaleChange(window);
                } else {
                    window->checkWorkspacePosition();
                }
            }
            sendWorkArea(*it);
        }

        m_oldRestrictedAreas.clear(); // reset, no longer valid or needed
        m_inUpdateClientArea = false;
    }
}

void Workspace::sendWorkArea(Window *window)
{
    auto ddeShellSurface = getDDEShellSurface(window);
    if (!ddeShellSurface) {
        return;
    }
    for (auto output : m_outputs) {
        ddeShellSurface->sendWorkArea(waylandServer()->findWaylandOutput(output), clientArea(MaximizeArea, window, output).toRect());
    }
}

/**
 * Returns the area available for windows. This is the desktop
 * geometry minus windows on the dock. Placement algorithms should
 * refer to this rather than Screens::geometry.
 */
QRectF Workspace::clientArea(clientAreaOption opt, const Output *output, const VirtualDesktop *desktop) const
{
    switch (opt) {
    case MaximizeArea:
    case PlacementArea:
        if (auto desktopIt = m_screenAreas.constFind(desktop); desktopIt != m_screenAreas.constEnd()) {
            if (auto outputIt = desktopIt->constFind(output); outputIt != desktopIt->constEnd()) {
                return *outputIt;
            }
        }
        return output->fractionalGeometry();
    case MaximizeFullArea:
    case FullScreenArea:
    case MovementArea:
    case ScreenArea:
        return output->fractionalGeometry();
    case WorkArea:
        return m_workAreas.value(desktop, m_geometry);
    case FullArea:
        return m_geometry;
    default:
        Q_UNREACHABLE();
    }
}

QRectF Workspace::clientArea(clientAreaOption opt, const Window *window) const
{
    return clientArea(opt, window, window->output());
}

QRectF Workspace::clientArea(clientAreaOption opt, const Window *window, const Output *output) const
{
    // Mirror mode: window placement always resolves to the primary screen.
    if (m_mirrorMode && m_mirrorModePrimary) {
        output = m_mirrorModePrimary;
    }
    const VirtualDesktop *desktop;
    if (window->isOnCurrentDesktop()) {
        desktop = VirtualDesktopManager::self()->currentDesktop();
    } else {
        desktop = window->desktops().constLast();
    }
    return clientArea(opt, output, desktop);
}

QRectF Workspace::clientArea(clientAreaOption opt, const Window *window, const QPointF &pos) const
{
    return clientArea(opt, window, outputAt(pos));
}

QList<QRectF> Workspace::clientPlacementRects(const Window *window) const
{
    // Mirror mode: windows can only be placed on the primary screen.
    if (m_mirrorMode && m_mirrorModePrimary) {
        return {clientArea(PlacementArea, window, m_mirrorModePrimary)};
    }
    QList<QRectF> ret;
    for (const Output *output : std::as_const(m_outputs)) {
        ret.append(clientArea(PlacementArea, window, output));
    }
    return ret;
}

QRect Workspace::geometry() const
{
    return m_geometry;
}

StrutRects Workspace::restrictedMoveArea(const VirtualDesktop *desktop, StrutAreas areas) const
{
    const StrutRects strut = m_restrictedAreas.value(desktop);
    if (areas == StrutAreaAll) {
        return strut;
    }

    StrutRects ret;
    ret.reserve(strut.size());
    for (const StrutRect &rect : strut) {
        if (rect.area() & areas) {
            ret.append(rect);
        }
    }
    return ret;
}

bool Workspace::inUpdateClientArea() const
{
    return m_inUpdateClientArea;
}

StrutRects Workspace::previousRestrictedMoveArea(const VirtualDesktop *desktop, StrutAreas areas) const
{
    const StrutRects strut = m_oldRestrictedAreas.value(desktop);
    if (areas == StrutAreaAll) {
        return strut;
    }

    StrutRects ret;
    ret.reserve(strut.size());
    for (const StrutRect &rect : strut) {
        if (rect.area() & areas) {
            ret.append(rect);
        }
    }
    return ret;
}

QHash<const Output *, QRect> Workspace::previousScreenSizes() const
{
    return m_oldScreenGeometries;
}

int Workspace::oldDisplayWidth() const
{
    return olddisplaysize.width();
}

int Workspace::oldDisplayHeight() const
{
    return olddisplaysize.height();
}

Output *Workspace::xineramaIndexToOutput(int index) const
{
    xcb_connection_t *connection = kwinApp()->x11Connection();
    if (!connection) {
        return nullptr;
    }

    const UniqueCPtr<xcb_xinerama_is_active_reply_t> active{xcb_xinerama_is_active_reply(connection, xcb_xinerama_is_active(connection), nullptr)};
    if (!active || !active->state) {
        return nullptr;
    }

    const UniqueCPtr<xcb_xinerama_query_screens_reply_t> screens(xcb_xinerama_query_screens_reply(connection, xcb_xinerama_query_screens(connection), nullptr));
    if (!screens) {
        return nullptr;
    }

    const int infoCount = xcb_xinerama_query_screens_screen_info_length(screens.get());
    if (index >= infoCount) {
        return nullptr;
    }

    const xcb_xinerama_screen_info_t *infos = xcb_xinerama_query_screens_screen_info(screens.get());
    const QRect needle(infos[index].x_org, infos[index].y_org, infos[index].width, infos[index].height);

    for (Output *output : std::as_const(m_outputs)) {
        if (Xcb::toXNative(output->geometry()) == needle) {
            return output;
        }
    }

    return nullptr;
}

void Workspace::setOutputOrder(const QVector<Output *> &order)
{
    if (m_outputOrder != order) {
        m_outputOrder = order;
        Q_EMIT outputOrderChanged();
    }
}

QVector<Output *> Workspace::outputOrder() const
{
    return m_outputOrder;
}

Output *Workspace::preferredOutput() const
{
    if (m_primaryOutput && m_outputs.contains(m_primaryOutput)) {
        return m_primaryOutput;
    }
    return m_outputs.isEmpty() ? nullptr : m_outputs.first();
}

bool Workspace::isMirrorMode() const
{
    return m_mirrorMode;
}

Output *Workspace::mirrorModePrimaryOutput() const
{
    return m_mirrorModePrimary;
}

const QVector<Output *> &Workspace::mirrorModeMirrors() const
{
    return m_mirrorModeMirrors;
}

Workspace::MirrorModePolicy Workspace::mirrorModePolicyFromString(const QString &policy)
{
    if (policy == QLatin1String("whitelist")) {
        return MirrorModePolicy::Whitelist;
    }
    if (policy == QLatin1String("blacklist")) {
        return MirrorModePolicy::Blacklist;
    }
    if (policy == QLatin1String("passthrough")) {
        return MirrorModePolicy::Passthrough;
    }
    return MirrorModePolicy::Whitelist;
}

Workspace::MirrorModePolicy Workspace::mirrorModePolicy() const
{
    return m_mirrorModePolicy;
}


bool Workspace::mirrorModeShouldMirror(MirrorModePolicy policy, bool listed)
{
    switch (policy) {
    case MirrorModePolicy::Passthrough:
        return true;
    case MirrorModePolicy::Whitelist:
        return listed;
    case MirrorModePolicy::Blacklist:
        return !listed;
    }
    return false;
}

// FIXME: dde-lock does not report its state yet, so the window it maps stands in for it.
static bool isLockScreenWindow(const Window *window)
{
    const bool lockWindow = window->isLockScreen()
        || window->resourceName().compare(QLatin1String("dde-lock"), Qt::CaseInsensitive) == 0;
    if (!lockWindow) {
        return false;
    }
    // dde-lock unmaps rather than destroys, so being listed is not the same as being shown.
    if (qobject_cast<const Unmanaged *>(window)) {
        return true;
    }
    return window->isShown();
}

bool Workspace::isMirrorModeListable(const Window *window)
{
    // The list is addressed by X11 window id, so a window without one (internal windows
    // all report XCB_WINDOW_NONE) cannot be listed: listing it would make every internal
    // window share the entry and publish a bogus "0" to the clients.
    return window && window->window() != XCB_WINDOW_NONE
        && !window->isDeleted() && !window->isDesktop() && !window->isDock() && !isLockScreenWindow(window);
}

bool Workspace::shouldMirrorWindow(const Window *window) const
{
    if (!window) {
        return false;
    }
    return mirrorModeShouldMirror(m_mirrorModePolicy, window->isMirrorModeListed());
}

bool Workspace::isMirrorModeListed(quintptr windowId) const
{
    return m_mirrorModeListed.contains(windowId);
}

bool Workspace::setMirrorModeListed(quintptr windowId, bool listed)
{
    if (listed) {
        const Window *window = nullptr;
        const auto windows = stackingOrder();
        for (const Window *candidate : windows) {
            if (candidate->window() == windowId) {
                window = candidate;
                break;
            }
        }
        if (!window || !isMirrorModeListable(window)) {
            return false;
        }
    }

    const bool changed = listed ? !m_mirrorModeListed.contains(windowId) : m_mirrorModeListed.remove(windowId);
    if (!changed) {
        return false;
    }
    if (listed) {
        m_mirrorModeListed.insert(windowId);
    }
    Q_EMIT mirrorModeListChanged();
    damageMirrorOutputs();
    return true;
}

MirrorModeCursor *Workspace::mirrorModeCursor() const
{
    return m_mirrorModeCursor.get();
}

QRectF Workspace::mirrorModeMirrorRect(const QRectF &rect, const QRectF &primaryGeometry, const QRectF &mirrorGeometry)
{
    if (primaryGeometry.isEmpty() || mirrorGeometry.isEmpty()) {
        return QRectF();
    }
    // Keep the primary screen aspect ratio and center the result in the mirror output.
    const qreal scale = std::min(mirrorGeometry.width() / primaryGeometry.width(),
                                 mirrorGeometry.height() / primaryGeometry.height());
    const QSizeF targetSize(primaryGeometry.width() * scale, primaryGeometry.height() * scale);
    const QPointF targetTopLeft = mirrorGeometry.center() - QPointF(targetSize.width() / 2, targetSize.height() / 2);
    return QRectF(targetTopLeft + (rect.topLeft() - primaryGeometry.topLeft()) * scale,
                  rect.size() * scale);
}

QPointF Workspace::mirrorModeMirrorOffset(const QPointF &itemPosition, const QRectF &primaryGeometry, const QRectF &mirrorGeometry)
{
    const QRectF target = mirrorModeMirrorRect(primaryGeometry, primaryGeometry, mirrorGeometry);
    if (target.isEmpty()) {
        return QPointF();
    }
    // createRenderNode() applies the item position before the paint transform, so the
    // position itself is not scaled by WindowPaintData. Compensate for that here.
    const qreal scale = target.width() / primaryGeometry.width();
    return target.topLeft() - primaryGeometry.topLeft() * scale + itemPosition * (scale - 1);
}

QRegion Workspace::mirrorModeMirrorRegion(const QRegion &region) const
{
    QRegion ret;
    if (!m_mirrorMode || !m_mirrorModePrimary || region.isEmpty()) {
        return ret;
    }
    const QRectF primaryGeometry = m_mirrorModePrimary->fractionalGeometry();
    const QRegion primaryDamage = region & primaryGeometry.toAlignedRect();
    if (primaryDamage.isEmpty()) {
        return ret;
    }
    for (const Output *mirror : m_mirrorModeMirrors) {
        const QRectF mirrorGeometry = mirror->fractionalGeometry();
        for (const QRect &rect : primaryDamage) {
            ret += mirrorModeMirrorRect(rect, primaryGeometry, mirrorGeometry).toAlignedRect();
        }
    }
    return ret;
}

void Workspace::initMirrorMode()
{
    // Mirror mode is implemented for the X11 session only.
    if (kwinApp()->operationMode() != Application::OperationModeX11) {
        return;
    }

    // A run that ended while the mode was on left the real layout where the mode put
    // it: put it back before anything reads the outputs.
    kwinApp()->outputBackend()->restoreMirrorModeLayout();
    if (!m_mirrorModeDBus) {
        m_mirrorModeDBus = new MirrorModeDBus(this);
    }

    QDBusInterface interfaceRequire(CONFIGMANAGER_SERVICE, QStringLiteral("/"), CONFIGMANAGER_INTERFACE, QDBusConnection::systemBus());
    interfaceRequire.setTimeout(DBUS_TIMEOUT);
    const QDBusReply<QDBusObjectPath> reply = interfaceRequire.call(QStringLiteral("acquireManager"),
                                                                  QStringLiteral("org.kde.kwin"),
                                                                  QStringLiteral("org.kde.kwin.mirrormode"),
                                                                  QString());
    if (!reply.isValid()) {
        qCWarning(KWIN_CORE) << "Mirror mode: failed to acquire DConfig manager:" << reply.error();
    } else {
        QDBusConnection::systemBus().connect(CONFIGMANAGER_SERVICE, reply.value().path(),
                                             CONFIGMANAGER_MANAGER_INTERFACE, QStringLiteral("valueChanged"),
                                             this, SLOT(updateMirrorMode()));
    }
    // The cursor side of the mode lives in its own class: it keeps the pointer on the
    // primary output and provides the cursor image the mirror outputs draw.
    m_mirrorModeCursor = std::make_unique<MirrorModeCursor>(this);

    updateMirrorMode();
    updateMirrorModeProperty();
}

void Workspace::updateMirrorMode()
{
    // Mirror mode is implemented for the X11 session only.
    if (kwinApp()->operationMode() != Application::OperationModeX11) {
        return;
    }

    bool enabled = false;
    const DconfigReaderRetCode ret = DconfigRead<bool>(QStringLiteral("org.kde.kwin.mirrormode"), QStringLiteral("enabled"), enabled);
    if (ret != DconfigReaderRetCode::DCONF_SUCCESS) {
        // The switch is unreachable, so the mode stays off rather than being kept
        // on by a stale value.
        qCDebug(KWIN_CORE) << "Mirror mode: failed to read the DConfig switch" << static_cast<int>(ret);
        enabled = false;
    }

    QString policy = QStringLiteral("whitelist");
    DconfigRead<QString>(QStringLiteral("org.kde.kwin.mirrormode"), QStringLiteral("policy"), policy);
    const MirrorModePolicy parsedPolicy = mirrorModePolicyFromString(policy);
    const bool policyChanged = parsedPolicy != m_mirrorModePolicy;
    m_mirrorModePolicy = parsedPolicy;

    m_mirrorModeEnabled = enabled;
    applyMirrorMode();
    if (policyChanged && m_mirrorMode && Compositor::compositing() && Compositor::self()->scene()) {
        // The set of mirrored windows changed, so every output has to be redrawn.
        Compositor::self()->scene()->addRepaintFull();
    }
}

void Workspace::applyMirrorMode()
{
    if (m_mirrorModeEnabled && !m_mirrorMode) {
        // Entering needs a primary output; it can be missing at startup or while
        // the outputs are being reconfigured, so this is retried on every output
        // change instead of only when the switch changes.
        enterMirrorMode();
    } else if (!m_mirrorModeEnabled && m_mirrorMode) {
        exitMirrorMode();
    }
    updateMirrorModeProperty();
}

void Workspace::updateMirrorModeProperty()
{
    xcb_connection_t *connection = kwinApp()->x11Connection();
    if (!connection || !atoms->deepin_net_mirror_mode.isValid()) {
        return;
    }
    // Single CARDINAL: 0 while the mode is off, otherwise the policy
    // (1 blacklist, 2 whitelist, 3 passthrough).
    uint32_t value = 0;
    if (m_mirrorMode) {
        switch (m_mirrorModePolicy) {
        case MirrorModePolicy::Blacklist:
            value = 1;
            break;
        case MirrorModePolicy::Whitelist:
            value = 2;
            break;
        case MirrorModePolicy::Passthrough:
            value = 3;
            break;
        }
    }
    xcb_change_property(connection, XCB_PROP_MODE_REPLACE, kwinApp()->x11RootWindow(),
                        atoms->deepin_net_mirror_mode, XCB_ATOM_CARDINAL, 32, 1, &value);
}

void Workspace::initMirrorModeLockWatch()
{
    if (m_mirrorModeLockWatched) {
        return;
    }
    m_mirrorModeLockWatched = true;

    // FIXME: until dde-lock publishes its own state, the window it maps blanks the mirrors.
    connect(this, &Workspace::windowAdded, this, &Workspace::syncMirrorModeLocked);
    connect(this, &Workspace::windowRemoved, this, &Workspace::syncMirrorModeLocked);
    connect(this, &Workspace::unmanagedAdded, this, &Workspace::syncMirrorModeLocked);
    connect(this, &Workspace::unmanagedRemoved, this, &Workspace::syncMirrorModeLocked);
    syncMirrorModeLocked();
}

void Workspace::updateMirrorModeLocked(bool locked)
{
    if (m_mirrorModeLocked == locked) {
        return;
    }
    m_mirrorModeLocked = locked;
    if (!locked) {
        // Windows mapped while the lock screen was up were never clamped to the primary.
        updateMirrorModeMirrors();
    }
    damageMirrorOutputs();
}


void Workspace::damageMirrorOutputs()
{
    if (!Compositor::compositing() || !Compositor::self() || !Compositor::self()->scene()) {
        return;
    }
    Compositor::self()->scene()->addRepaintFull();
    Compositor::self()->scheduleRepaint();
}


bool Workspace::hasLockScreenWindow() const
{
    const auto windows = stackingOrder(); // clients, unmanaged and internal windows
    return std::any_of(windows.cbegin(), windows.cend(), isLockScreenWindow);
}

void Workspace::syncMirrorModeLocked()
{
    const bool locked = hasLockScreenWindow();
    updateMirrorModeLocked(locked);
}


void Workspace::enterMirrorMode()
{
    Output *primary = preferredOutput();
    if (m_mirrorMode || !primary) {
        return;
    }

    initMirrorModeLockWatch();
    // Clients are shown the primary screen anchored at the origin, so the real anchor
    // has to sit there too: the panel places itself against the screen it is told
    // about, and a primary that keeps its position would put the panel on an area no
    // output scans out.
    if (!kwinApp()->outputBackend()->applyMirrorModeLayout()) {
        qCWarning(KWIN_CORE) << "Mirror mode: the output layout cannot be normalized, keeping the mode off";
        return;
    }


    m_mirrorMode = true;
    m_mirrorModePrimary = primary;
    m_mirrorModeMirrors.clear();
    for (Output *output : std::as_const(m_outputs)) {
        if (output != primary && output->isEnabled()) {
            m_mirrorModeMirrors.append(output);
        }
    }

    if (Compositor::self() && Compositor::self()->backend()
        && Compositor::self()->backend()->compositingType() != OpenGLCompositing) {
        qCWarning(KWIN_CORE) << "Mirror mode: mirroring requires OpenGL compositing, secondary screens stay black";
    }

    const QRectF primaryArea = primary->fractionalGeometry();
    const QList<Window *> windows = stackingOrder();
    for (Window *window : windows) {
        if (!window || window->isDeleted()) {
            continue;
        }
        window->beginMirrorMode(primaryArea);
    }

    // Panel struts moved to the primary screen: refresh the work areas and let the
    // special-state windows (maximized / fullscreen / tiled) settle on the new areas.
    updateClientArea();
    for (Window *window : windows) {
        if (!window || window->isDeleted() || window->isUnmanaged()) {
            continue;
        }
        window->checkWorkspacePosition();
    }

    setActiveOutput(primary);
    setActiveCursorOutput(primary);
    if (!primaryArea.contains(Cursors::self()->mouse()->pos())) {
        Cursors::self()->mouse()->setPos(primaryArea.center());
    }

    if (Compositor::compositing() && Compositor::self()->scene()) {
        Compositor::self()->scene()->addRepaintFull();
    }
    Q_EMIT mirrorModeChanged(true);
}

void Workspace::exitMirrorMode()
{
    if (!m_mirrorMode) {
        return;
    }

    // Clear the mode first: the restore must not be clamped back onto the primary screen.
    m_mirrorMode = false;
    m_mirrorModePrimary = nullptr;
    m_mirrorModeMirrors.clear();

    // Tell clients the real layout is back before restoring it: while the property is
    // still set they are shown the primary screen anchored at the origin, and moving
    // the outputs first would drag the panel across screens.
    updateMirrorModeProperty();
    kwinApp()->outputBackend()->restoreMirrorModeLayout();

    const QList<Window *> windows = stackingOrder();
    for (Window *window : windows) {
        if (!window || window->isDeleted()) {
            continue;
        }
        window->endMirrorMode();
    }

    updateClientArea();
    for (Window *window : windows) {
        if (!window || window->isDeleted() || window->isUnmanaged()) {
            continue;
        }
        window->checkWorkspacePosition();
    }

    if (Compositor::compositing() && Compositor::self()->scene()) {
        Compositor::self()->scene()->addRepaintFull();
    }
    Q_EMIT mirrorModeChanged(false);
}

void Workspace::updateMirrorModeMirrors()
{
    if (!m_mirrorMode) {
        return;
    }
    Output *primary = preferredOutput();
    if (!primary) {
        return;
    }

    m_mirrorModePrimary = primary;
    m_mirrorModeMirrors.clear();
    for (Output *output : std::as_const(m_outputs)) {
        if (output != primary && output->isEnabled()) {
            m_mirrorModeMirrors.append(output);
        }
    }

    const QRectF primaryArea = primary->fractionalGeometry();
    const QList<Window *> windows = stackingOrder();
    const bool mirrorLocked = m_mirrorModeLocked;
    for (Window *window : windows) {
        if (!window || window->isDeleted()) {
            continue;
        }
        // The desktop and the docks must not be moved; see Window::beginMirrorMode().
        if (window->isDesktop() || window->isDock()) {
            continue;
        }
        // The lock screen covers every output, so nothing is clamped onto the primary area.
        if (mirrorLocked) {
            continue;
        }
        window->keepInArea(primaryArea, true);
    }

    if (!primaryArea.contains(Cursors::self()->mouse()->pos())) {
        Cursors::self()->mouse()->setPos(primaryArea.center());
    }

    if (Compositor::compositing() && Compositor::self()->scene()) {
        Compositor::self()->scene()->addRepaintFull();
    }
}

Output *Workspace::activeOutput() const
{
    // Mirror mode: the active output is locked to the primary screen.
    if (m_mirrorMode && m_mirrorModePrimary) {
        return m_mirrorModePrimary;
    }
    if (options->activeMouseScreen()) {
        if (m_activeCursorOutput) {
            return m_activeCursorOutput;
        } else {
            return outputAt(Cursors::self()->mouse()->pos());
        }
    }

    if (m_activeWindow && !m_activeWindow->isOnOutput(m_activeOutput)) {
        return m_activeWindow->output();
    }

    return m_activeOutput;
}

void Workspace::setActiveOutput(Output *output)
{
    m_activeOutput = output;
}

void Workspace::setActiveOutput(const QPointF &pos)
{
    setActiveOutput(outputAt(pos));
}

void Workspace::setActiveCursorOutput(Output *output)
{
    m_activeCursorOutput = output;
}

void Workspace::setActiveCursorOutput(const QPointF &pos)
{
    setActiveCursorOutput(outputAt(pos));
}

/**
 * \a window is moved around to position \a pos. This gives the
 * workspace the opportunity to interveniate and to implement
 * snap-to-windows functionality.
 *
 * The parameter \a snapAdjust is a multiplier used to calculate the
 * effective snap zones. When 1.0, it means that the snap zones will be
 * used without change.
 */
QPointF Workspace::adjustWindowPosition(Window *window, QPointF pos, bool unrestricted, double snapAdjust)
{
    QSizeF borderSnapZone(options->borderSnapZone(), options->borderSnapZone());
    QRectF maxRect;
    int guideMaximized = MaximizeRestore;
    if (window->maximizeMode() != MaximizeRestore) {
        maxRect = clientArea(MaximizeArea, window, pos + window->rect().center());
        QRectF geo = window->frameGeometry();
        if (window->maximizeMode() & MaximizeHorizontal && (geo.x() == maxRect.left() || geo.right() == maxRect.right())) {
            guideMaximized |= MaximizeHorizontal;
            borderSnapZone.setWidth(std::max(borderSnapZone.width() + 2, maxRect.width() / 16));
        }
        if (window->maximizeMode() & MaximizeVertical && (geo.y() == maxRect.top() || geo.bottom() == maxRect.bottom())) {
            guideMaximized |= MaximizeVertical;
            borderSnapZone.setHeight(std::max(borderSnapZone.height() + 2, maxRect.height() / 16));
        }
    }

    if (options->windowSnapZone() || !borderSnapZone.isNull() || options->centerSnapZone()) {

        const bool sOWO = options->isSnapOnlyWhenOverlapping();
        const Output *output = outputAt(pos + window->rect().center());
        if (maxRect.isNull()) {
            maxRect = clientArea(MaximizeArea, window, output);
        }
        const qreal xmin = maxRect.left();
        const qreal xmax = maxRect.right(); // desk size
        const qreal ymin = maxRect.top();
        const qreal ymax = maxRect.bottom();

        const qreal cx(pos.x());
        const qreal cy(pos.y());
        const int cw(window->width());
        const int ch(window->height());
        const qreal rx(cx + cw);
        const qreal ry(cy + ch); // these don't change

        qreal nx(cx), ny(cy); // buffers
        qreal deltaX(xmax);
        qreal deltaY(ymax); // minimum distance to other windows

        qreal lx, ly, lrx, lry; // coords and size for the comparison window, l

        // border snap
        const int borderXSnapZone = borderSnapZone.width() * snapAdjust; // snap trigger
        const int borderYSnapZone = borderSnapZone.height() * snapAdjust;
        if (borderXSnapZone > 0 || borderYSnapZone > 0) {
            if ((sOWO ? (cx < xmin) : true) && (std::abs(xmin - cx) < borderXSnapZone)) {
                deltaX = xmin - cx;
                nx = xmin;
            }
            if ((sOWO ? (rx > xmax) : true) && (std::abs(rx - xmax) < borderXSnapZone) && (std::abs(xmax - rx) < deltaX)) {
                deltaX = rx - xmax;
                nx = xmax - cw;
            }

            if ((sOWO ? (cy < ymin) : true) && (std::abs(ymin - cy) < borderYSnapZone)) {
                deltaY = ymin - cy;
                ny = ymin;
            }
            if ((sOWO ? (ry > ymax) : true) && (std::abs(ry - ymax) < borderYSnapZone) && (std::abs(ymax - ry) < deltaY)) {
                deltaY = ry - ymax;
                ny = ymax - ch;
            }
        }

        // windows snap
        const int windowSnapZone = options->windowSnapZone() * snapAdjust;
        if (windowSnapZone > 0) {
            for (auto l = m_allClients.constBegin(); l != m_allClients.constEnd(); ++l) {
                if ((*l) == window) {
                    continue;
                }
                if ((*l)->isMinimized()) {
                    continue;
                }
                if (!(*l)->isShown()) {
                    continue;
                }
                if (!(*l)->isOnCurrentDesktop()) {
                    continue; // wrong virtual desktop
                }
                if (!(*l)->isOnCurrentActivity()) {
                    continue; // wrong activity
                }
                if ((*l)->isDesktop() || (*l)->isSplash() || (*l)->isNotification() || (*l)->isCriticalNotification() || (*l)->isOnScreenDisplay() || (*l)->isAppletPopup()) {
                    continue;
                }

                lx = (*l)->x();
                ly = (*l)->y();
                lrx = lx + (*l)->width();
                lry = ly + (*l)->height();

                if (!(guideMaximized & MaximizeHorizontal) && (((cy <= lry) && (cy >= ly)) || ((ry >= ly) && (ry <= lry)) || ((cy <= ly) && (ry >= lry)))) {
                    if ((sOWO ? (cx < lrx) : true) && (std::abs(lrx - cx) < windowSnapZone) && (std::abs(lrx - cx) < deltaX)) {
                        deltaX = std::abs(lrx - cx);
                        nx = lrx;
                    }
                    if ((sOWO ? (rx > lx) : true) && (std::abs(rx - lx) < windowSnapZone) && (std::abs(rx - lx) < deltaX)) {
                        deltaX = std::abs(rx - lx);
                        nx = lx - cw;
                    }
                }

                if (!(guideMaximized & MaximizeVertical) && (((cx <= lrx) && (cx >= lx)) || ((rx >= lx) && (rx <= lrx)) || ((cx <= lx) && (rx >= lrx)))) {
                    if ((sOWO ? (cy < lry) : true) && (std::abs(lry - cy) < windowSnapZone) && (std::abs(lry - cy) < deltaY)) {
                        deltaY = std::abs(lry - cy);
                        ny = lry;
                    }
                    // if ( (std::abs( ry-ly ) < snap) && (std::abs( ry - ly ) < deltaY ))
                    if ((sOWO ? (ry > ly) : true) && (std::abs(ry - ly) < windowSnapZone) && (std::abs(ry - ly) < deltaY)) {
                        deltaY = std::abs(ry - ly);
                        ny = ly - ch;
                    }
                }

                // Corner snapping
                if (!(guideMaximized & MaximizeVertical) && (nx == lrx || nx + cw == lx)) {
                    if ((sOWO ? (ry > lry) : true) && (std::abs(lry - ry) < windowSnapZone) && (std::abs(lry - ry) < deltaY)) {
                        deltaY = std::abs(lry - ry);
                        ny = lry - ch;
                    }
                    if ((sOWO ? (cy < ly) : true) && (std::abs(cy - ly) < windowSnapZone) && (std::abs(cy - ly) < deltaY)) {
                        deltaY = std::abs(cy - ly);
                        ny = ly;
                    }
                }
                if (!(guideMaximized & MaximizeHorizontal) && (ny == lry || ny + ch == ly)) {
                    if ((sOWO ? (rx > lrx) : true) && (std::abs(lrx - rx) < windowSnapZone) && (std::abs(lrx - rx) < deltaX)) {
                        deltaX = std::abs(lrx - rx);
                        nx = lrx - cw;
                    }
                    if ((sOWO ? (cx < lx) : true) && (std::abs(cx - lx) < windowSnapZone) && (std::abs(cx - lx) < deltaX)) {
                        deltaX = std::abs(cx - lx);
                        nx = lx;
                    }
                }
            }
        }

        // center snap
        const int centerSnapZone = options->centerSnapZone() * snapAdjust;
        if (centerSnapZone > 0) {
            qreal diffX = std::abs((xmin + xmax) / 2 - (cx + cw / 2));
            qreal diffY = std::abs((ymin + ymax) / 2 - (cy + ch / 2));
            if (diffX < centerSnapZone && diffY < centerSnapZone && diffX < deltaX && diffY < deltaY) {
                // Snap to center of screen
                nx = (xmin + xmax) / 2 - cw / 2;
                ny = (ymin + ymax) / 2 - ch / 2;
            } else if (options->borderSnapZone() > 0) {
                // Enhance border snap
                if ((nx == xmin || nx == xmax - cw) && diffY < centerSnapZone && diffY < deltaY) {
                    // Snap to vertical center on screen edge
                    ny = (ymin + ymax) / 2 - ch / 2;
                } else if (((unrestricted ? ny == ymin : ny <= ymin) || ny == ymax - ch) && diffX < centerSnapZone && diffX < deltaX) {
                    // Snap to horizontal center on screen edge
                    nx = (xmin + xmax) / 2 - cw / 2;
                }
            }
        }

        pos = QPointF(nx, ny);
    }
    return pos;
}

QRectF Workspace::adjustWindowSize(Window *window, QRectF moveResizeGeom, Gravity gravity)
{
    // adapted from adjustWindowPosition on 29May2004
    // this function is called when resizing a window and will modify
    // the new dimensions to snap to other windows/borders if appropriate
    if (options->windowSnapZone() || options->borderSnapZone()) { // || options->centerSnapZone )
        const bool sOWO = options->isSnapOnlyWhenOverlapping();

        const QRectF maxRect = clientArea(MovementArea, window, window->rect().center());
        const qreal xmin = maxRect.left();
        const qreal xmax = maxRect.right(); // desk size
        const qreal ymin = maxRect.top();
        const qreal ymax = maxRect.bottom();

        const qreal cx(moveResizeGeom.left());
        const qreal cy(moveResizeGeom.top());
        const qreal rx(moveResizeGeom.right());
        const qreal ry(moveResizeGeom.bottom());

        qreal newcx(cx), newcy(cy); // buffers
        qreal newrx(rx), newry(ry);
        qreal deltaX(xmax);
        qreal deltaY(ymax); // minimum distance to other windows

        qreal lx, ly, lrx, lry; // coords and size for the comparison window, l

        // border snap
        int snap = options->borderSnapZone(); // snap trigger
        if (snap) {
            deltaX = int(snap);
            deltaY = int(snap);

#define SNAP_BORDER_TOP                                                        \
    if ((sOWO ? (newcy < ymin) : true) && (std::abs(ymin - newcy) < deltaY)) { \
        deltaY = std::abs(ymin - newcy);                                       \
        newcy = ymin;                                                          \
    }

#define SNAP_BORDER_BOTTOM                                                     \
    if ((sOWO ? (newry > ymax) : true) && (std::abs(ymax - newry) < deltaY)) { \
        deltaY = std::abs(ymax - newcy);                                       \
        newry = ymax;                                                          \
    }

#define SNAP_BORDER_LEFT                                                       \
    if ((sOWO ? (newcx < xmin) : true) && (std::abs(xmin - newcx) < deltaX)) { \
        deltaX = std::abs(xmin - newcx);                                       \
        newcx = xmin;                                                          \
    }

#define SNAP_BORDER_RIGHT                                                      \
    if ((sOWO ? (newrx > xmax) : true) && (std::abs(xmax - newrx) < deltaX)) { \
        deltaX = std::abs(xmax - newrx);                                       \
        newrx = xmax;                                                          \
    }
            switch (gravity) {
            case Gravity::BottomRight:
                SNAP_BORDER_BOTTOM
                SNAP_BORDER_RIGHT
                break;
            case Gravity::Right:
                SNAP_BORDER_RIGHT
                break;
            case Gravity::Bottom:
                SNAP_BORDER_BOTTOM
                break;
            case Gravity::TopLeft:
                SNAP_BORDER_TOP
                SNAP_BORDER_LEFT
                break;
            case Gravity::Left:
                SNAP_BORDER_LEFT
                break;
            case Gravity::Top:
                SNAP_BORDER_TOP
                break;
            case Gravity::TopRight:
                SNAP_BORDER_TOP
                SNAP_BORDER_RIGHT
                break;
            case Gravity::BottomLeft:
                SNAP_BORDER_BOTTOM
                SNAP_BORDER_LEFT
                break;
            default:
                Q_UNREACHABLE();
                break;
            }
        }

        // windows snap
        snap = options->windowSnapZone();
        if (snap) {
            deltaX = int(snap);
            deltaY = int(snap);
            for (auto l = m_allClients.constBegin(); l != m_allClients.constEnd(); ++l) {
                if ((*l)->isOnCurrentDesktop() && !(*l)->isMinimized()
                    && (*l) != window) {
                    lx = (*l)->x();
                    ly = (*l)->y();
                    lrx = (*l)->x() + (*l)->width();
                    lry = (*l)->y() + (*l)->height();

#define WITHIN_HEIGHT (((newcy <= lry) && (newcy >= ly)) || ((newry >= ly) && (newry <= lry)) || ((newcy <= ly) && (newry >= lry)))

#define WITHIN_WIDTH (((cx <= lrx) && (cx >= lx)) || ((rx >= lx) && (rx <= lrx)) || ((cx <= lx) && (rx >= lrx)))

#define SNAP_WINDOW_TOP                        \
    if ((sOWO ? (newcy < lry) : true)          \
        && WITHIN_WIDTH                        \
        && (std::abs(lry - newcy) < deltaY)) { \
        deltaY = std::abs(lry - newcy);        \
        newcy = lry;                           \
    }

#define SNAP_WINDOW_BOTTOM                    \
    if ((sOWO ? (newry > ly) : true)          \
        && WITHIN_WIDTH                       \
        && (std::abs(ly - newry) < deltaY)) { \
        deltaY = std::abs(ly - newry);        \
        newry = ly;                           \
    }

#define SNAP_WINDOW_LEFT                       \
    if ((sOWO ? (newcx < lrx) : true)          \
        && WITHIN_HEIGHT                       \
        && (std::abs(lrx - newcx) < deltaX)) { \
        deltaX = std::abs(lrx - newcx);        \
        newcx = lrx;                           \
    }

#define SNAP_WINDOW_RIGHT                     \
    if ((sOWO ? (newrx > lx) : true)          \
        && WITHIN_HEIGHT                      \
        && (std::abs(lx - newrx) < deltaX)) { \
        deltaX = std::abs(lx - newrx);        \
        newrx = lx;                           \
    }

#define SNAP_WINDOW_C_TOP                   \
    if ((sOWO ? (newcy < ly) : true)        \
        && (newcx == lrx || newrx == lx)    \
        && std::abs(ly - newcy) < deltaY) { \
        deltaY = std::abs(ly - newcy);      \
        newcy = ly;                         \
    }

#define SNAP_WINDOW_C_BOTTOM                 \
    if ((sOWO ? (newry > lry) : true)        \
        && (newcx == lrx || newrx == lx)     \
        && std::abs(lry - newry) < deltaY) { \
        deltaY = std::abs(lry - newry);      \
        newry = lry;                         \
    }

#define SNAP_WINDOW_C_LEFT                  \
    if ((sOWO ? (newcx < lx) : true)        \
        && (newcy == lry || newry == ly)    \
        && std::abs(lx - newcx) < deltaX) { \
        deltaX = std::abs(lx - newcx);      \
        newcx = lx;                         \
    }

#define SNAP_WINDOW_C_RIGHT                  \
    if ((sOWO ? (newrx > lrx) : true)        \
        && (newcy == lry || newry == ly)     \
        && std::abs(lrx - newrx) < deltaX) { \
        deltaX = std::abs(lrx - newrx);      \
        newrx = lrx;                         \
    }

                    switch (gravity) {
                    case Gravity::BottomRight:
                        SNAP_WINDOW_BOTTOM
                        SNAP_WINDOW_RIGHT
                        SNAP_WINDOW_C_BOTTOM
                        SNAP_WINDOW_C_RIGHT
                        break;
                    case Gravity::Right:
                        SNAP_WINDOW_RIGHT
                        SNAP_WINDOW_C_RIGHT
                        break;
                    case Gravity::Bottom:
                        SNAP_WINDOW_BOTTOM
                        SNAP_WINDOW_C_BOTTOM
                        break;
                    case Gravity::TopLeft:
                        SNAP_WINDOW_TOP
                        SNAP_WINDOW_LEFT
                        SNAP_WINDOW_C_TOP
                        SNAP_WINDOW_C_LEFT
                        break;
                    case Gravity::Left:
                        SNAP_WINDOW_LEFT
                        SNAP_WINDOW_C_LEFT
                        break;
                    case Gravity::Top:
                        SNAP_WINDOW_TOP
                        SNAP_WINDOW_C_TOP
                        break;
                    case Gravity::TopRight:
                        SNAP_WINDOW_TOP
                        SNAP_WINDOW_RIGHT
                        SNAP_WINDOW_C_TOP
                        SNAP_WINDOW_C_RIGHT
                        break;
                    case Gravity::BottomLeft:
                        SNAP_WINDOW_BOTTOM
                        SNAP_WINDOW_LEFT
                        SNAP_WINDOW_C_BOTTOM
                        SNAP_WINDOW_C_LEFT
                        break;
                    default:
                        Q_UNREACHABLE();
                        break;
                    }
                }
            }
        }

        // center snap
        // snap = options->centerSnapZone;
        // if (snap)
        //    {
        //    // Don't resize snap to center as it interferes too much
        //    // There are two ways of implementing this if wanted:
        //    // 1) Snap only to the same points that the move snap does, and
        //    // 2) Snap to the horizontal and vertical center lines of the screen
        //    }

        moveResizeGeom = QRectF(QPointF(newcx, newcy), QPointF(newrx, newry));
    }
    return moveResizeGeom;
}

/**
 * Marks the window as being moved or resized by the user.
 */
void Workspace::setMoveResizeWindow(Window *window)
{
    Q_ASSERT(!window || !m_moveResizeWindow); // Catch attempts to move a second
    // window while still moving the first one.
    m_moveResizeWindow = window;
    if (m_moveResizeWindow) {
        ++block_focus;
    } else {
        --block_focus;
    }
}

// When kwin crashes, windows will not be gravitated back to their original position
// and will remain offset by the size of the decoration. So when restarting, fix this
// (the property with the size of the frame remains on the window after the crash).
void Workspace::fixPositionAfterCrash(xcb_window_t w, const xcb_get_geometry_reply_t *geometry)
{
    NETWinInfo i(kwinApp()->x11Connection(), w, kwinApp()->x11RootWindow(), NET::WMFrameExtents, NET::Properties2());
    NETStrut frame = i.frameExtents();

    if (frame.left != 0 || frame.top != 0) {
        // left and top needed due to narrowing conversations restrictions in C++11
        const uint32_t left = frame.left;
        const uint32_t top = frame.top;
        const uint32_t values[] = {Xcb::toXNative(geometry->x - left), Xcb::toXNative(geometry->y - top)};
        xcb_configure_window(kwinApp()->x11Connection(), w, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, values);
    }
}

void Workspace::updateWinTile(Output *output)
{
    tileManager(output)->swapTile();
    if (waylandServer()) {
        updateStackingOrder();
    }
}

FocusChain *Workspace::focusChain() const
{
    return m_focusChain.get();
}

ApplicationMenu *Workspace::applicationMenu() const
{
    return m_applicationMenu.get();
}

Decoration::DecorationBridge *Workspace::decorationBridge() const
{
    return m_decorationBridge.get();
}

Outline *Workspace::outline() const
{
    return m_outline.get();
}

Placement *Workspace::placement() const
{
    return m_placement.get();
}

RuleBook *Workspace::rulebook() const
{
    return m_rulebook.get();
}

ScreenEdges *Workspace::screenEdges() const
{
    return m_screenEdges.get();
}

TileManager *Workspace::tileManager(Output *output)
{
    return m_tileManagers.at(output).get();
}

#if KWIN_BUILD_TABBOX
TabBox::TabBox *Workspace::tabbox() const
{
    return m_tabbox.get();
}
#endif

#if KWIN_BUILD_ACTIVITIES
Activities *Workspace::activities() const
{
    return m_activities.get();
}
#endif

SplitManage *Workspace::getSplitManage() const
{
    return m_splitManage.get();
}

WindowStyleManager *Workspace::getWindowStyleMgr() const
{
    return m_windowStyleManager.get();
}

DebugPixmap *Workspace::getDebugPixmapPtr() const
{
    return m_debugPixmapManager.get();
}

QImage Workspace::getProhibitShotImage(QSize size)
{
    if(size.isEmpty()) {
        return QImage();
    }
    if (!m_prohibitShotImage.isNull() && m_prohibitShotImage.size() == size) {
        return m_prohibitShotImage;
    }
    m_prohibitShotImage = QImage(size, QImage::Format_ARGB32);
    m_prohibitShotImage.fill(QColor(0xD4, 0xD4, 0xD4));

    QPainter painter(&m_prohibitShotImage);
    QImage prohibitImage(":/resources/themes/icon-lock.svg");

    const qreal maxIconRatio = 0.5;
    QSize iconSize = prohibitImage.size();
    const qreal scale = qMin(size.width() / qreal(iconSize.width()),
                             size.height() / qreal(iconSize.height())) * maxIconRatio;
    iconSize *= qBound(0.1, scale, 1.0);

    QPoint position((size.width() - iconSize.width()) / 2,
                    (size.height() - iconSize.height()) / 2);
    painter.drawImage(QRect(position, iconSize), prohibitImage, prohibitImage.rect());

    return m_prohibitShotImage;
}

bool Workspace::isDarkTheme()
{
    return m_isDarkTheme;
}

void Workspace::setDarkTheme(bool isDark)
{
    m_isDarkTheme = isDark;
}

void Workspace::setWinSplitState(Window *w, bool isSplit)
{
    int32_t ldata = isSplit ? 1 : 0;
    if (w) {
        if (atoms->deepin_net_supported.isValid()) {
            xcb_change_property(connection(), XCB_PROP_MODE_REPLACE, w->window(), atoms->deepin_net_supported, XCB_ATOM_CARDINAL, 32, 1, &ldata);
        }
    }
}

float Workspace::getWindowRadius() const
{
    return m_windowStyleManager.get()->getOsRadius();
}

float Workspace::getOsScreenScale() const
{
    return m_windowStyleManager.get()->getOsScale();
}

double Workspace::getFontSizeScale() const
{
    return m_fontSizeConfigReader.get()->getProperty().isValid() ? m_fontSizeConfigReader.get()->getProperty().toDouble() / 10.5 : 1.0;
}

QString Workspace::getFontFamily() const
{
    return m_fontFamilyConfigReader.get()->getProperty().isValid() ? m_fontFamilyConfigReader.get()->getProperty().toString() : "Sans Serif";
}

bool Workspace::getDraggingWithContentStatus()
{
    if (waylandServer())
        return true;
    bool status = true;
    if (kwinApp()->config()->group("Workspace").hasKey("DraggingWithContent")) {
        if (kwinApp()->config()->group("Workspace").readEntry("DraggingWithContent") == "0" || kwinApp()->config()->group("Workspace").readEntry("DraggingWithContent") == "false") {
            status = false;
        }
    }
    QDBusInterface interfaceRequire("org.desktopspec.ConfigManager", "/", "org.desktopspec.ConfigManager", QDBusConnection::systemBus());
    interfaceRequire.setTimeout(100);
    QDBusPendingReply<QDBusObjectPath> reply = interfaceRequire.call("acquireManager", "org.kde.kwin", "org.kde.kwin.drag", "");
    reply.waitForFinished();
    if (!reply.isError()) {
        QDBusInterface interfaceValue("org.desktopspec.ConfigManager", reply.value().path(), "org.desktopspec.ConfigManager.Manager", QDBusConnection::systemBus());
        interfaceValue.setTimeout(100);
        QDBusReply<QVariant> replyValue = interfaceValue.call("value", "DraggingWithContent");
        status &= replyValue.value().toBool();
    } else {
        qCDebug(KWIN_CORE) << "[Workspace]dconfig reply.error: " << reply.error();
    }
    return status;
}

bool Workspace::isDraggingWithContent() const
{
    if (Compositor::self()->isOpenGLCompositing())
        return true;
    return m_clientDraggingWithContent;
}

void Workspace::setPreviewClientList(const QList<Window*> &list)
{
    const bool changed = previewClients != list;

    if (!changed)
        return;

    previewClients = list;

    { // for the blocker RAII
    StackingUpdatesBlocker blocker(this); // updateLayer & lowerClient would invalidate stacking_order
    for (int i = stacking_order.count() - 1; i > -1; --i) {
        Window *c = qobject_cast<Window*>(stacking_order.at(i));
        if (c && c->isOnCurrentDesktop()) {
            if (!c->isDock() && !c->isDesktop()) {
                if (list.contains(c)) {
                    if (c->isMinimized()) {
                        // 恢复最小化以便预览窗口
                        c->unminimize(true);
                        // 记录窗口的最小化状态
                        c->setProperty("__deepin_kwin_minimized", true);
                    }
                } else {
                    if (c->property("__deepin_kwin_minimized").toBool()) {
                        c->setProperty("__deepin_kwin_minimized", QVariant());
                        // 恢复窗口被预览之前的状态
                        c->minimize(true);
                    }
                }

                c->updateLayer();
            }
        }
    }
    } // ~StackingUpdatesBlocker
}

bool Workspace::previewingClientList() const
{
    return !previewClients.isEmpty();
}

bool Workspace::previewingClient(const Window *c) const
{
    return previewClients.contains(const_cast<Window*>(c));
}

#ifndef BUILD_ON_V25
void Workspace::slotDockPropertiesChanged(const QDBusMessage &msg)
{
    QList<QVariant> arguments = msg.arguments();
    if (3 != arguments.count())
        return;

    const QVariantMap changedProps = qdbus_cast<QVariantMap>(arguments.at(1).value<QDBusArgument>());

    if (changedProps.contains("FrontendWindowRect")) {
        slotDockGeometryChanged();
    }

    if (changedProps.contains("Position")) {
        slotDockPositionChanged();
    }
}

void Workspace::slotDockGeometryChanged()
{
    QFutureWatcher<QRect> *watcher = new QFutureWatcher<QRect>(this);

    connect(watcher, &QFutureWatcher<QRect>::finished, this, [watcher, this] {
        QRect rect = watcher->result();
        m_lastDockGeometry = rect;
        watcher->deleteLater();
    });

    QFuture<QRect> future = QtConcurrent::run([this]() -> QRect {
        qRegisterMetaType<DockRect>("DockRect");
        qDBusRegisterMetaType<DockRect>();
        DBusDock dockInter(DOCK_SERVICE_NAME, DOCK_OBJECT_NAME, QDBusConnection::sessionBus());
        return dockInter.frontendWindowRect();
    });

    watcher->setFuture(future);
}
#endif

void Workspace::slotDockPositionChanged()
{
    QFutureWatcher<int> *watcher = new QFutureWatcher<int>(this);

    connect(watcher, &QFutureWatcher<int>::finished, this, [watcher, this] {
        int pos = watcher->result();
        m_dockDirection = pos;
        watcher->deleteLater();
    });

    QFuture<int> future = QtConcurrent::run([this]() -> int {
        DBusDock dockInter(DOCK_SERVICE_NAME, DOCK_OBJECT_NAME, QDBusConnection::sessionBus());
        return dockInter.position();
    });

    watcher->setFuture(future);
}

void Workspace::slotDockServiceRegistered(const QString &serviceName)
{
    Q_UNUSED(serviceName);

#ifndef BUILD_ON_V25
    QDBusConnection::sessionBus().connect(
        DOCK_SERVICE_NAME,
        DOCK_OBJECT_NAME,
        QStringLiteral("org.freedesktop.DBus.Properties"),
        QStringLiteral("PropertiesChanged"),
        this,
        SLOT(slotDockPropertiesChanged(const QDBusMessage&))
    );

    slotDockGeometryChanged();
    slotDockPositionChanged();
#else
    QDBusConnection::sessionBus().connect(
        DOCK_SERVICE_NAME,
        DOCK_OBJECT_NAME,
        DOCK_INTERFACE_NAME,
        QStringLiteral("PositionChanged"),
        this,
        SLOT(slotDockPositionChanged())
    );

    slotDockPositionChanged();
#endif
}

void Workspace::slotDockServiceUnregistered(const QString &serviceName)
{
    Q_UNUSED(serviceName);

#ifndef BUILD_ON_V25
    QDBusConnection::sessionBus().disconnect(
        DOCK_SERVICE_NAME,
        DOCK_OBJECT_NAME,
        QStringLiteral("org.freedesktop.DBus.Properties"),
        QStringLiteral("PropertiesChanged"),
        this,
        SLOT(slotDockPropertiesChanged(const QDBusMessage &)));
#else
    QDBusConnection::sessionBus().disconnect(
        DOCK_SERVICE_NAME,
        DOCK_OBJECT_NAME,
        DOCK_INTERFACE_NAME,
        QStringLiteral("PositionChanged"),
        this,
        SLOT(slotDockPositionChanged())
    );
#endif
}

void Workspace::checkIfFirstWindowOfProcess(Window *client)
{
    const auto process = m_reportedWindowClasses.find(client->pid());
    if (process != m_reportedWindowClasses.end()
        && (!qobject_cast<X11Window *>(client)
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
            || process->second.find({client->resourceName(), client->resourceClass()}) != process->second.end()
#else
            || process->second.contains({client->resourceName(), client->resourceClass()})
#endif
            )) {
        client->setFirstComposite(EventTrackingState::Down);
    }
}

void Workspace::markFirstPaint(const Window *window)
{
    auto &classes = m_reportedWindowClasses[window->pid()];
    if (qobject_cast<const X11Window *>(window)) {
        classes.emplace(window->resourceName(), window->resourceClass());
    }
}

void Workspace::reportTimeToSpanEventTracking(struct timeval createTimeval, Window *client)
{
    if (!Compositor::compositing() && client->firstComposite() == EventTrackingState::Ready) {
        client->setFirstComposite(EventTrackingState::SendAddRepaintFull);
        QDBusMessage message = QDBusMessage::createSignal("/KWin", "org.kde.KWin", "timeToDisplay");
        QVariant timespanDBusMessage = client->createTimespanDBusMessage(createTimeval, 1000300007, "begin-paint");
        if (!timespanDBusMessage.isNull()) {
            message << timespanDBusMessage;
            QDBusConnection::sessionBus().send(message);
        }
    }
}

#ifndef BUILD_ON_V25
QRectF Workspace::getDockLastGeometry() const
{
    return m_lastDockGeometry;
}
#endif

int Workspace::getDockDirection() const
{
    return m_dockDirection;
}

bool Workspace::getBlurStatus()
{
    if (waylandServer() || Compositor::self()->effectType() == EffectType::XRenderComplete || Compositor::self()->effectType() == EffectType::NoneCompositor)
        return false;
    return true;
}

void Workspace::slotProhibitScreenShot(int pid, bool bProhibited)
{
    QDBusMessage message = QDBusMessage::createSignal("/KWin", "org.kde.KWin", "ProhibitScreenShotChanged");
    message << int(pid) << bool(bProhibited);
    QDBusConnection::sessionBus().send(message);
}

void Workspace::saveDebugPixmap(xcb_window_t winid)
{
    Window *window = nullptr;
    if (X11Window *w = findClient(Predicate::WindowMatch, winid)) {
        window = w;
    }
    if (Unmanaged *u = findUnmanaged(winid)) {
        window = u;
    }
    // wayland
    if (!window) {
        QList<Window *> list = stackingOrder();
        for (Window *t : list) {
            if (t->frameId() == winid) {
                window = t;
            }
        }
    } else {
        m_debugPixmapManager.get()->saveImageFromXorg(winid);
    }

    if (window) {
        m_debugPixmapManager.get()->saveImageFromTexture(winid, window);
        m_debugPixmapManager.get()->saveImageFromPixmap(winid, window);
    }

    setDebugPixmaState(0xff);
    if (effects && Compositor::self() && Compositor::self()->hasX11Capture()) {
        effects->addRepaintFull();
    }
}

} // namespace
