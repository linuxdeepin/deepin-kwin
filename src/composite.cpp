/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2006 Lubos Lunak <l.lunak@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/
#include "composite.h"

#include <config-kwin.h>

#include "core/output.h"
#include "core/outputbackend.h"
#include "core/outputlayer.h"
#include "core/overlaywindow.h"
#include "core/renderlayer.h"
#include "core/renderloop.h"
#include "cursordelegate_opengl.h"
#include "cursordelegate_qpainter.h"
#include "dbusinterface.h"
#include "debugpixmap.h"
#include "decorations/decoratedclient.h"
#include "deleted.h"
#include "effects.h"
#include "ftrace.h"
#include "internalwindow.h"
#include "openglbackend.h"
#include "qpainterbackend.h"
#include "scene/cursorscene.h"
#include "scene/itemrenderer.h"
#include "scene/itemrenderer_opengl.h"
#include "scene/itemrenderer_qpainter.h"
#include "scene/itemrenderer_xrender.h"
#include "scene/surfaceitem_x11.h"
#include "scene/workspacescene_opengl.h"
#include "scene/workspacescene_qpainter.h"
#include "scene/workspacescene_xrender.h"
#include "shadow.h"
#include "unmanaged.h"
#include "useractions.h"
#include "utils/common.h"
#include "utils/dconfig_reader.h"
#include "utils/xcbutils.h"
#include "wayland/dderestrict_interface.h"
#include "wayland/surface_interface.h"
#include "wayland_server.h"
#include "workspace.h"
#include "x11capture.h"
#include "x11syncmanager.h"
#include "x11window.h"
#include "xrenderbackend.h"

#include <kwinglplatform.h>
#include <kwingltexture.h>
#include <kwinglutils.h>

#include <KGlobalAccel>
#include <KLocalizedString>
#if KWIN_BUILD_NOTIFICATIONS
#include <KNotification>
#endif
#include <KSelectionOwner>

#if (QT_VERSION > QT_VERSION_CHECK(5, 11, 3))
#include <QScopeGuard>
#else
#include "utils/qscopeguard.h"
#endif

#include <QDateTime>
#include <QFutureWatcher>
#include <QGSettings>
#include <QMenu>
#include <QOpenGLContext>
#include <QQuickWindow>
#include <QTextStream>
#include <QTimerEvent>
#include <QtConcurrentRun>

#include <xcb/composite.h>
#include <xcb/damage.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <dlfcn.h>
#include <optional>
#include <unistd.h>

Q_DECLARE_METATYPE(KWin::X11Compositor::SuspendReason)

#define GSETTINGS_DDE_APPEARANCE "com.deepin.dde.appearance"

#define CONFIGMANAGER_SERVICE   "org.desktopspec.ConfigManager"
#define CONFIGMANAGER_INTERFACE "org.desktopspec.ConfigManager"
#define CONFIGMANAGER_MANAGER_INTERFACE "org.desktopspec.ConfigManager.Manager"
#define EDGE_SOFTCURSOR_MARGIN 16

#define SCREENSHOT_SERVICE "com.deepin.ScreenRecorder.time"
#define SCREENSHOT_OBJECT "/com/deepin/ScreenRecorder/time"
#define SCREENSHOT_INTERFACE "com.deepin.ScreenRecorder.time"

namespace KWin
{

template <typename T> using ScopedCPointer = QScopedPointer<T, QScopedPointerPodDeleter>;
static QByteArray PROP_COMPOSITE_TOGGLING("_NET_KDE_COMPOSITE_TOGGLING");
static xcb_atom_t ATOM_COMPOSITE_TOGGLING = 0;

static void reportCompositeIsAboutToChange(int value)
{
    auto c = kwinApp()->x11Connection();
    if (!c) {
        return;
    }

    if (!ATOM_COMPOSITE_TOGGLING) {
        // get the atom for the propertyName
        ScopedCPointer<xcb_intern_atom_reply_t> atomReply(xcb_intern_atom_reply(c,
                    xcb_intern_atom_unchecked(c, false, PROP_COMPOSITE_TOGGLING.size(),
                        PROP_COMPOSITE_TOGGLING.constData()), NULL));
        if (atomReply.isNull()) {
            return;
        }

        ATOM_COMPOSITE_TOGGLING = atomReply->atom;
    }

    // announce property on root window
    xcb_change_property(c, XCB_PROP_MODE_REPLACE, kwinApp()->x11RootWindow(),
            ATOM_COMPOSITE_TOGGLING, ATOM_COMPOSITE_TOGGLING, 8, 4, &value);
}

static QString DConfigCompositingReplyPath()
{
    static QString path;
    if (!path.isEmpty())
        return path;

    QDBusInterface interfaceRequire(CONFIGMANAGER_SERVICE, "/", CONFIGMANAGER_INTERFACE, QDBusConnection::systemBus());
    QDBusReply<QDBusObjectPath> reply = interfaceRequire.call("acquireManager", "org.kde.kwin", "org.kde.kwin.compositing", "");
    if (!reply.isValid()) {
        qCWarning(KWIN_CORE) << "Error in DConfig reply:" << reply.error();
        return "";
    }
    path = reply.value().path();
    return path;
}

static void setDConfigUserEffectType(EffectType type)
{
    QString path = DConfigCompositingReplyPath();
    if (path.isEmpty()) {
        qWarning(KWIN_CORE) << "Fail to set DConfig user type";
        return;
    }

    QDBusInterface interfaceValue(CONFIGMANAGER_SERVICE, path, CONFIGMANAGER_MANAGER_INTERFACE, QDBusConnection::systemBus());
    interfaceValue.asyncCall("setValue", "user_type", QVariant::fromValue(QDBusVariant(static_cast<int>(type))));
}

static int devicePerformanceLevel()
{
    static int level = -1;
    if (level != -1) {
        return level;
    }

    level = 0;
    std::unique_ptr<void, int(*)(void*)> file_handle(dlopen("libdtkwmjack.so", RTLD_LAZY), &dlclose);
    if (!file_handle) {
        qCWarning(KWIN_CORE) << "Errors in function dlopen:" << dlerror();
        return 0;
    }

    void *function_handle = dlsym(file_handle.get(), "InitDtkWmDisplay");
    if (!function_handle) {
        qCWarning(KWIN_CORE) << "Fail to find function 'InitDtkWmDisplay':" << dlerror();
        return 0;
    }
    int (*InitDtkWmDisplay)() = reinterpret_cast<int(*)()>(function_handle);

    function_handle = dlsym(file_handle.get(), "GetDevicePerformanceLevel");
    if (!function_handle) {
        qCWarning(KWIN_CORE) << "Fail to find function 'GetDevicePerformanceLevel':" << dlerror();
        return 0;
    }
    int (*GetDevicePerformanceLevle)() = reinterpret_cast<int(*)()>(function_handle);

    function_handle = dlsym(file_handle.get(), "DestoryDtkWmDisplay");
    if (!function_handle) {
        qCWarning(KWIN_CORE) << "Fail to find function 'DestoryDtkWmDisplay':" << dlerror();
        return 0;
    }
    void (*DestoryDtkWmDisplay)() = reinterpret_cast<void(*)()>(function_handle);

    if (InitDtkWmDisplay() != 0) {
        return 0;
    }
    level = GetDevicePerformanceLevle();
    DestoryDtkWmDisplay();

    qCDebug(KWIN_CORE) << "Device performance level:" << level;
    return level;
}

Compositor *Compositor::s_compositor = nullptr;
Compositor *Compositor::self()
{
    return s_compositor;
}

WaylandCompositor *WaylandCompositor::create(QObject *parent)
{
    Q_ASSERT(!s_compositor);
    auto *compositor = new WaylandCompositor(parent);
    s_compositor = compositor;
    return compositor;
}
X11Compositor *X11Compositor::create(QObject *parent)
{
    Q_ASSERT(!s_compositor);
    auto *compositor = new X11Compositor(parent);
    s_compositor = compositor;
    return compositor;
}

class CompositorSelectionOwner : public KSelectionOwner
{
    Q_OBJECT
public:
    CompositorSelectionOwner(const char *selection)
        : KSelectionOwner(selection, kwinApp()->x11Connection(), kwinApp()->x11RootWindow())
        , m_owning(false)
    {
        connect(this, &CompositorSelectionOwner::lostOwnership,
                this, [this]() {
                    m_owning = false;
                });
    }
    bool owning() const
    {
        return m_owning;
    }
    void setOwning(bool own)
    {
        m_owning = own;
    }

private:
    bool m_owning;
};

Compositor::Compositor(QObject *workspace)
    : QObject(workspace)
{
    // 2 sec which should be enough to restart the compositor.
    static const int compositorLostMessageDelay = 100;

    m_releaseSelectionTimer.setSingleShot(true);
    m_releaseSelectionTimer.setInterval(compositorLostMessageDelay);
    connect(&m_releaseSelectionTimer, &QTimer::timeout,
            this, &Compositor::releaseCompositorSelection);

    m_unusedSupportPropertyTimer.setInterval(compositorLostMessageDelay);
    m_unusedSupportPropertyTimer.setSingleShot(true);
    connect(&m_unusedSupportPropertyTimer, &QTimer::timeout,
            this, &Compositor::deleteUnusedSupportProperties);

    // Delay the call to start by one event cycle.
    // The ctor of this class is invoked from the Workspace ctor, that means before
    // Workspace is completely constructed, so calling Workspace::self() would result
    // in undefined behavior. This is fixed by using a delayed invocation.
    QTimer::singleShot(0, this, &Compositor::start);

    connect(kwinApp(), &Application::x11ConnectionChanged, this, &Compositor::initializeX11);
    connect(kwinApp(), &Application::x11ConnectionAboutToBeDestroyed, this, &Compositor::cleanupX11);

    if (!waylandServer()) {
        QString path = DConfigCompositingReplyPath();
        if (!path.isEmpty()) {
            QDBusConnection::systemBus().connect(CONFIGMANAGER_SERVICE, path, CONFIGMANAGER_MANAGER_INTERFACE,
                    "valueChanged", this, SLOT(handleDConfigUserTypeChanged(QString)));
            handleDConfigUserTypeChanged("user_type_range");
        } else {
            qCWarning(KWIN_CORE) << "Fail to connect to DConfig valueChanged";
        }
    }

    if (waylandServer()) {
        connect(waylandServer()->ddeRestrict(), &KWaylandServer::DDERestrictInterface::protectionChanged,
                this, &Compositor::invalidateCaptureFrames);
        if (!QDBusConnection::sessionBus().connect(SCREENSHOT_SERVICE, SCREENSHOT_OBJECT, SCREENSHOT_INTERFACE,
                "start", this, SLOT(handleScreenShotStart()))) {
            qCWarning(KWIN_CORE) << "Failed to connect screen shot signal start";
        }
        if (!QDBusConnection::sessionBus().connect(SCREENSHOT_SERVICE, SCREENSHOT_OBJECT, SCREENSHOT_INTERFACE,
                "stop", this, SLOT(handleScreenShotStop()))) {
            qCWarning(KWIN_CORE) << "Failed to connect screen shot signal stop";
        }
    }

    // register DBus
    new CompositorDBusInterface(this);
    FTraceLogger::create();
}

Compositor::~Compositor()
{
    deleteUnusedSupportProperties();
    destroyCompositorSelection();
    s_compositor = nullptr;
}

bool Compositor::attemptOpenGLCompositing()
{
    // Some broken drivers crash on glXQuery() so to prevent constant KWin crashes:
    if (openGLCompositingIsBroken()) {
        qCWarning(KWIN_CORE) << "KWin has detected that your OpenGL library is unsafe to use";
        return false;
    }

    createOpenGLSafePoint(OpenGLSafePoint::PreInit);
    auto safePointScope = qScopeGuard([this]() {
        createOpenGLSafePoint(OpenGLSafePoint::PostInit);
    });

    std::unique_ptr<OpenGLBackend> backend = kwinApp()->outputBackend()->createOpenGLBackend();
    if (!backend) {
        return false;
    }
    if (!backend->isFailed()) {
        backend->init();
    }
    if (backend->isFailed()) {
        return false;
    }

    const QByteArray forceEnv = qgetenv("KWIN_COMPOSE");
    if (!forceEnv.isEmpty()) {
        if (qstrcmp(forceEnv, "O2") == 0 || qstrcmp(forceEnv, "O2ES") == 0) {
            qCDebug(KWIN_CORE) << "OpenGL 2 compositing enforced by environment variable";
        } else {
            // OpenGL 2 disabled by environment variable
            return false;
        }
    } else {
        if (!backend->isDirectRendering()) {
            return false;
        }
        if (GLPlatform::instance()->recommendedCompositor() < OpenGLCompositing) {
            qCDebug(KWIN_CORE) << "Driver does not recommend OpenGL compositing";
            return false;
        }
    }

    // We only support the OpenGL 2+ shader API, not GL_ARB_shader_objects
    if (!hasGLVersion(2, 0)) {
        qCDebug(KWIN_CORE) << "OpenGL 2.0 is not supported";
        return false;
    }

    m_scene = std::make_unique<WorkspaceSceneOpenGL>(backend.get());
    m_cursorScene = std::make_unique<CursorScene>(std::make_unique<ItemRendererOpenGL>());
    m_backend = std::move(backend);

    // set strict binding
    if (options->isGlStrictBindingFollowsDriver()) {
        options->setGlStrictBinding(!GLPlatform::instance()->supports(LooseBinding));
    }

    qCDebug(KWIN_CORE) << "OpenGL compositing has been successfully initialized";
    return true;
}

bool Compositor::attemptQPainterCompositing()
{
    std::unique_ptr<QPainterBackend> backend(kwinApp()->outputBackend()->createQPainterBackend());
    if (!backend || backend->isFailed()) {
        return false;
    }

    m_scene = std::make_unique<WorkspaceSceneQPainter>(backend.get());
    m_cursorScene = std::make_unique<CursorScene>(std::make_unique<ItemRendererQPainter>());
    m_backend = std::move(backend);

    qCDebug(KWIN_CORE) << "QPainter compositing has been successfully initialized";
    return true;
}

bool Compositor::attemptXRenderCompositing()
{
    std::unique_ptr<XRenderBackend> backend(kwinApp()->outputBackend()->createXRenderBackend());
    if (!backend || backend->isFailed()) {
        return false;
    }

    m_scene = std::make_unique<WorkspaceSceneXRender>(backend.get());
    m_cursorScene = std::make_unique<CursorScene>(std::make_unique<ItemRendererXRender>());
    m_backend = std::move(backend);

    qCDebug(KWIN_CORE) << "XRender compositing has been successfully initialized";
    return true;
}

bool Compositor::setupStart()
{
    if (kwinApp()->isTerminating()) {
        // Don't start while KWin is terminating. An event to restart might be lingering
        // in the event queue due to graphics reset.
        return false;
    }
    if (m_state != State::Off) {
        return false;
    }
    m_state = State::Starting;

    options->reloadCompositingSettings(true);

    initializeX11();

    // There might still be a deleted around, needs to be cleared before
    // creating the scene (BUG 333275).
    if (Workspace::self()) {
        while (!Workspace::self()->deletedList().isEmpty()) {
            Workspace::self()->deletedList().first()->discard();
        }
    }

    Q_EMIT aboutToToggleCompositing();

    const QVector<CompositingType> availableCompositors = kwinApp()->outputBackend()->supportedCompositors();
    QVector<CompositingType> candidateCompositors;

    CompositingType configSelected = options->compositingMode();
    if (!waylandServer()) {
        configSelected = m_effectType == EffectType::XRenderComplete ? XRenderCompositing : OpenGLCompositing;
    }

    // If compositing has been restarted, try to use the last used compositing type.
    if (m_selectedCompositor != NoCompositing) {
        candidateCompositors.append(m_selectedCompositor);
    } else {
        candidateCompositors = availableCompositors;
        if (!waylandServer()) {
            const auto userConfigIt = std::find(candidateCompositors.begin(), candidateCompositors.end(), configSelected);
            if (userConfigIt != candidateCompositors.end()) {
                candidateCompositors.erase(userConfigIt);
                candidateCompositors.prepend(configSelected);
            } else {
                qCWarning(KWIN_CORE) << "Configured compositor not supported by Platform. Falling back to defaults";
            }
        }
    }

    for (auto type : std::as_const(candidateCompositors)) {
        bool stop = false;
        switch (type) {
        case XRenderCompositing:
            qCDebug(KWIN_CORE) << "Attempting to load the XRender scene";
            stop = attemptXRenderCompositing();
            break;
        case OpenGLCompositing:
            qCDebug(KWIN_CORE) << "Attempting to load the OpenGL scene";
            stop = attemptOpenGLCompositing();
            break;
        case QPainterCompositing:
            qCDebug(KWIN_CORE) << "Attempting to load the QPainter scene";
            stop = attemptQPainterCompositing();
            break;
        case NoCompositing:
            qCDebug(KWIN_CORE) << "Starting without compositing...";
            stop = true;
            break;
        }

        if (stop) {
            break;
        }
    }

    if (!m_backend) {
        m_state = State::Off;

        if (m_selectionOwner) {
            m_selectionOwner->setOwning(false);
            m_selectionOwner->release();
        }
        if (!availableCompositors.contains(NoCompositing)) {
            qCCritical(KWIN_CORE) << "The used windowing system requires compositing";
            qCCritical(KWIN_CORE) << "We are going to quit KWin now as it is broken";
            qApp->quit();
        }
        return false;
    }

    if (waylandServer()) {
        m_selectedCompositor = m_backend->compositingType();
    }

    if (!Workspace::self() && m_backend && m_backend->compositingType() == QPainterCompositing) {
        // Force Software QtQuick on first startup with QPainter.
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
        QQuickWindow::setSceneGraphBackend(QSGRendererInterface::Software);
#else
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
#endif
    }

    if (!waylandServer() && m_backend && QGSettings::isSchemaInstalled(GSETTINGS_DDE_APPEARANCE)) {
        // When change compositor to other type, set the opacity to the recorded opacity.
        if (m_backend->compositingType() == XRenderCompositing) {
            QGSettings(GSETTINGS_DDE_APPEARANCE).set("opacity", 1);
        } else {
            KConfigGroup config(KSharedConfig::openConfig("kwinrc"), "Compositing");
            float opacity = config.readEntry("OpacityRecord", QVariant(-1.0f)).toFloat();
            if (opacity != -1.0f) {
                QGSettings(GSETTINGS_DDE_APPEARANCE).set("opacity", opacity);
            }
        }
    }

    Q_EMIT sceneCreated();

    return true;
}

void Compositor::initializeX11()
{
    xcb_connection_t *connection = kwinApp()->x11Connection();
    if (!connection) {
        return;
    }

    if (!m_selectionOwner) {
        m_selectionOwner = std::make_unique<CompositorSelectionOwner>("_NET_WM_CM_S0");
        connect(m_selectionOwner.get(), &CompositorSelectionOwner::lostOwnership, this, &Compositor::stop);
    }
    if (!m_selectionOwner->owning()) {
        // Force claim ownership.
        m_selectionOwner->claim(true);
        m_selectionOwner->setOwning(true);
    }

    if (waylandServer()) {
        xcb_composite_redirect_subwindows(connection, kwinApp()->x11RootWindow(),
                                          XCB_COMPOSITE_REDIRECT_MANUAL);
    }
    reportCompositeIsAboutToChange(1);
}

void Compositor::cleanupX11()
{
    m_selectionOwner.reset();
}

void Compositor::startupWithWorkspace()
{
    Q_ASSERT(m_scene);
    m_scene->initialize();
    m_cursorScene->initialize();

    const QList<Output *> outputs = workspace()->outputs();
    if (kwinApp()->operationMode() == Application::OperationModeX11) {
        auto workspaceLayer = new RenderLayer(outputs.constFirst()->renderLoop());
        workspaceLayer->setDelegate(std::make_unique<SceneDelegate>(m_scene.get()));
        workspaceLayer->setGeometry(workspace()->geometry());
        connect(workspace(), &Workspace::geometryChanged, workspaceLayer, [workspaceLayer]() {
            workspaceLayer->setGeometry(workspace()->geometry());
        });
        addSuperLayer(workspaceLayer);
        if (isOpenGLCompositing()) {
            static_cast<OpenGLBackend *>(m_backend.get())->makeCurrent();
            m_x11Capture = std::make_unique<X11Capture>();
            if (!m_x11Capture->isEnabled()) {
                qCWarning(KWIN_CORE) << "X11 capture protection initialization failed. UACE capture requests and a GLX pixmap-capable backend are required.";
                m_x11Capture.reset();
            }
        }
    } else {
        QPoint pos(0, 0);
        for (Output *output : outputs) {
            output->setPosition(pos);
            pos.setX(pos.x() + output->geometry().width());
            addOutput(output);
        }
        connect(workspace(), &Workspace::outputAdded, this, &Compositor::addOutput);
        connect(workspace(), &Workspace::outputRemoved, this, &Compositor::removeOutput);
    }

    m_state = State::On;

    for (X11Window *window : Workspace::self()->clientList()) {
        window->setupCompositing();
    }
    for (Unmanaged *window : Workspace::self()->unmanagedList()) {
        window->setupCompositing();
    }
    for (InternalWindow *window : workspace()->internalWindows()) {
        window->setupCompositing();
    }

    if (auto *server = waylandServer()) {
        const auto windows = server->windows();
        for (Window *window : windows) {
            window->setupCompositing();
        }
    }

    // Sets also the 'effects' pointer.
    kwinApp()->createEffectsHandler(this, m_scene.get());

    Q_EMIT compositingToggled(true);

    static int lastCompositingType = -1;
    int currentCompositingType = m_backend ? m_backend->compositingType() : CompositingType::NoCompositing;
    if (currentCompositingType != lastCompositingType && lastCompositingType != -1) {
        Q_EMIT effectsEnabledChanged(currentCompositingType == CompositingType::OpenGLCompositing);
    }
    lastCompositingType = currentCompositingType;

    if (m_releaseSelectionTimer.isActive()) {
        m_releaseSelectionTimer.stop();
    }

    xcb_connection_t *connection = kwinApp()->x11Connection();
    if (connection) {
        xcb_composite_redirect_subwindows(connection, kwinApp()->x11RootWindow(),
                                          XCB_COMPOSITE_REDIRECT_MANUAL);
    }

    DconfigRead<bool>("org.kde.kwin.cursor", "edgeSoftCursor", m_edgeSoftCursor);
}

Output *Compositor::findOutput(RenderLoop *loop) const
{
    const auto outputs = workspace()->outputs();
    for (Output *output : outputs) {
        if (output->renderLoop() == loop) {
            return output;
        }
    }
    return nullptr;
}

void Compositor::handleScreenShotStart()
{
    if (!m_screenShotRunning) {
        m_screenShotRunning = true;
        Q_EMIT screenShotRunningChanged();
    }
}

void Compositor::handleScreenShotStop()
{
    if (m_screenShotRunning) {
        m_screenShotRunning = false;
        Q_EMIT screenShotRunningChanged();
    }
}

void Compositor::addOutput(Output *output)
{
    Q_ASSERT(kwinApp()->operationMode() != Application::OperationModeX11);

    auto workspaceLayer = new RenderLayer(output->renderLoop());
    workspaceLayer->setDelegate(std::make_unique<SceneDelegate>(m_scene.get(), output));
    workspaceLayer->setGeometry(output->rect());
    connect(output, &Output::geometryChanged, workspaceLayer, [output, workspaceLayer]() {
        workspaceLayer->setGeometry(output->rect());
    });

    auto cursorLayer = new RenderLayer(output->renderLoop());
    cursorLayer->setVisible(false);
    if (m_backend->compositingType() == OpenGLCompositing) {
        cursorLayer->setDelegate(std::make_unique<CursorDelegateOpenGL>());
    } else {
        cursorLayer->setDelegate(std::make_unique<CursorDelegateQPainter>());
    }
    cursorLayer->setParent(workspaceLayer);
    cursorLayer->setSuperlayer(workspaceLayer);
    m_cursorLayers.insert(output->renderLoop(), cursorLayer);

    struct CursorLayerState
    {
        bool hardwareCursorSuspended = false;
    };
    auto cursorState = std::make_shared<CursorLayerState>();
    auto isNearCursorEdge = [this, output](const QRect &layerRect) {
        // The edge fallback works around hardware cursor clipping on the internal
        // panel (hisi DPU). evdi/DisplayLink cursor planes clip like a normal plane,
        // so keep the hardware cursor there to avoid repainting the whole screen on
        // every pointer move near a screen edge.
        return m_edgeSoftCursor && !output->isDlink()
            && (layerRect.x() <= EDGE_SOFTCURSOR_MARGIN
                || layerRect.y() <= EDGE_SOFTCURSOR_MARGIN
                || layerRect.x() >= output->geometry().width() - EDGE_SOFTCURSOR_MARGIN
                || layerRect.y() >= output->geometry().height() - EDGE_SOFTCURSOR_MARGIN);
    };
    auto setSoftwareCursor = [cursorLayer, output](bool visible, const QRect &layerRect) {
        if (visible) {
            cursorLayer->setGeometry(layerRect);
            cursorLayer->setVisible(true);
            cursorLayer->addRepaintFull();
        } else if (cursorLayer->isVisible()) {
            cursorLayer->setVisible(false);
            // Hiding the layer damages its old position, but the host cursor can move without a frame.
            output->renderLoop()->scheduleRepaint();
        }
    };
    auto updateCursorLayer = [output, cursorState, isNearCursorEdge, setSoftwareCursor, this]() {
        const Cursor *cursor = Cursors::self()->currentCursor();
        const QRect layerRect = output->mapFromGlobal(cursor->geometry());
        const bool cursorHidden = Cursors::self()->isCursorHidden();
        const bool isOnCurrentOutput = !cursorHidden && cursor->isOnOutput(output);
        const bool forceSoftwareCursor = cursorHidden || m_screenShotRunning
            || (isOnCurrentOutput && isNearCursorEdge(layerRect));
        bool usesHardwareCursor = false;
        if (forceSoftwareCursor) {
            if (!cursorState->hardwareCursorSuspended) {
                output->setCursor(nullptr);
            }
            cursorState->hardwareCursorSuspended = true;
        } else {
            usesHardwareCursor = output->setCursor(cursor->source()) && output->moveCursor(layerRect.topLeft());
            cursorState->hardwareCursorSuspended = false;
        }
        if (isOnCurrentOutput && m_usesHardwareCursor != usesHardwareCursor) {
            m_usesHardwareCursor = usesHardwareCursor;
            qCDebug(KWIN_CORE) << "HardWareCursor changed, now status is" << m_usesHardwareCursor;
        }
        setSoftwareCursor(isOnCurrentOutput && !usesHardwareCursor, layerRect);
    };
    auto moveCursorLayer = [output, cursorState, isNearCursorEdge, setSoftwareCursor, this]() {
        const Cursor *cursor = Cursors::self()->currentCursor();
        const QRect layerRect = output->mapFromGlobal(cursor->geometry());
        const bool cursorHidden = Cursors::self()->isCursorHidden();
        const bool isOnCurrentOutput = !cursorHidden && cursor->isOnOutput(output);
        const bool forceSoftwareCursor = cursorHidden || m_screenShotRunning
            || (isOnCurrentOutput && isNearCursorEdge(layerRect));
        bool usesHardwareCursor = false;
        if (forceSoftwareCursor) {
            if (!cursorState->hardwareCursorSuspended) {
                output->setCursor(nullptr);
            }
            cursorState->hardwareCursorSuspended = true;
        } else {
            if (isOnCurrentOutput && cursorState->hardwareCursorSuspended && cursor->source()) {
                output->setCursor(cursor->source());
                cursorState->hardwareCursorSuspended = false;
            }
            if (!cursorState->hardwareCursorSuspended) {
                usesHardwareCursor = output->moveCursor(layerRect.topLeft());
            }
        }
        if (isOnCurrentOutput && m_usesHardwareCursor != usesHardwareCursor) {
            m_usesHardwareCursor = usesHardwareCursor;
            qCDebug(KWIN_CORE) << "HardWareCursor changed, now status is" << m_usesHardwareCursor;
        }
        setSoftwareCursor(isOnCurrentOutput && !usesHardwareCursor, layerRect);
    };
    updateCursorLayer();
    connect(this, &Compositor::screenShotRunningChanged, cursorLayer, updateCursorLayer);
    connect(output, &Output::geometryChanged, cursorLayer, updateCursorLayer);
    connect(output, &Output::transformChanged, cursorLayer, updateCursorLayer);
    connect(Cursors::self(), &Cursors::currentCursorChanged, cursorLayer, updateCursorLayer);
    connect(Cursors::self(), &Cursors::hiddenChanged, cursorLayer, updateCursorLayer);
    connect(Cursors::self(), &Cursors::positionChanged, cursorLayer, moveCursorLayer);

    addSuperLayer(workspaceLayer);
}

void Compositor::removeOutput(Output *output)
{
    removeSuperLayer(m_superlayers[output->renderLoop()]);
    m_cursorLayers.remove(output->renderLoop());
    m_captureCounts.remove(output);
    m_captureFrames.remove(output);
}

void Compositor::addSuperLayer(RenderLayer *layer)
{
    m_superlayers.insert(layer->loop(), layer);
    connect(layer->loop(), &RenderLoop::frameRequested, this, &Compositor::handleFrameRequested);
}

void Compositor::removeSuperLayer(RenderLayer *layer)
{
    m_superlayers.remove(layer->loop());
    disconnect(layer->loop(), &RenderLoop::frameRequested, this, &Compositor::handleFrameRequested);
    delete layer;
}

void Compositor::scheduleRepaint()
{
    for (auto it = m_superlayers.constBegin(); it != m_superlayers.constEnd(); ++it) {
        it.key()->scheduleRepaint();
    }
}

void Compositor::stop()
{
    if (m_state == State::Off || m_state == State::Stopping) {
        return;
    }
    reportCompositeIsAboutToChange(0);
    m_state = State::Stopping;
    Q_EMIT aboutToToggleCompositing();

    // Opacity is logged to restore when exit from OpenGL compositing.
    if (!waylandServer() && m_backend && m_backend->compositingType() & OpenGLCompositing
            && QGSettings::isSchemaInstalled(GSETTINGS_DDE_APPEARANCE)) {
        KConfigGroup config(KSharedConfig::openConfig("kwinrc"), "Compositing");
        float opacity = QGSettings(GSETTINGS_DDE_APPEARANCE).get("opacity").toFloat();
        config.writeEntry("OpacityRecord", opacity);
        config.sync();
    }

    m_releaseSelectionTimer.start();

    // Some effects might need access to effect windows when they are about to
    // be destroyed, for example to unreference deleted windows, so we have to
    // make sure that effect windows outlive effects.
    delete effects;
    effects = nullptr;

    if (Workspace::self()) {
        for (X11Window *window : Workspace::self()->clientList()) {
            window->finishCompositing();
        }
        for (Unmanaged *window : Workspace::self()->unmanagedList()) {
            window->finishCompositing();
        }
        for (InternalWindow *window : workspace()->internalWindows()) {
            window->finishCompositing();
        }
        if (auto *con = kwinApp()->x11Connection()) {
            xcb_composite_unredirect_subwindows(con, kwinApp()->x11RootWindow(),
                                                XCB_COMPOSITE_REDIRECT_MANUAL);
        }
        while (!workspace()->deletedList().isEmpty()) {
            workspace()->deletedList().first()->discard();
        }

        disconnect(workspace(), &Workspace::outputAdded, this, &Compositor::addOutput);
        disconnect(workspace(), &Workspace::outputRemoved, this, &Compositor::removeOutput);
    }

    if (waylandServer()) {
        const QList<Window *> toFinishCompositing = waylandServer()->windows();
        for (Window *window : toFinishCompositing) {
            window->finishCompositing();
        }
    }

    const auto superlayers = m_superlayers;
    for (auto it = superlayers.begin(); it != superlayers.end(); ++it) {
        removeSuperLayer(*it);
    }

    m_x11Capture.reset();
    m_captureFrames.clear();
    m_cursorLayers.clear();
    m_prohibitActive = false;

    m_scene.reset();
    m_cursorScene.reset();
    m_backend.reset();

    m_state = State::Off;
    Q_EMIT compositingToggled(false);
}

void Compositor::destroyCompositorSelection()
{
    m_selectionOwner.reset();
}

void Compositor::releaseCompositorSelection()
{
    switch (m_state) {
    case State::On:
        // We are compositing at the moment. Don't release.
        break;
    case State::Off:
        if (m_selectionOwner) {
            qCDebug(KWIN_CORE) << "Releasing compositor selection";
            m_selectionOwner->setOwning(false);
            m_selectionOwner->release();
        }
        break;
    case State::Starting:
    case State::Stopping:
        // Still starting or shutting down the compositor. Starting might fail
        // or after stopping a restart might follow. So test again later on.
        m_releaseSelectionTimer.start();
        break;
    }
}

void Compositor::keepSupportProperty(xcb_atom_t atom)
{
    m_unusedSupportProperties.removeAll(atom);
}

void Compositor::removeSupportProperty(xcb_atom_t atom)
{
    m_unusedSupportProperties << atom;
    m_unusedSupportPropertyTimer.start();
}

void Compositor::deleteUnusedSupportProperties()
{
    if (m_state == State::Starting || m_state == State::Stopping) {
        // Currently still maybe restarting the compositor.
        m_unusedSupportPropertyTimer.start();
        return;
    }
    if (auto *con = kwinApp()->x11Connection()) {
        for (const xcb_atom_t &atom : std::as_const(m_unusedSupportProperties)) {
            // remove property from root window
            xcb_delete_property(con, kwinApp()->x11RootWindow(), atom);
        }
        m_unusedSupportProperties.clear();
    }
}

void Compositor::reinitialize()
{
    // Reparse config. Config options will be reloaded by start()
    kwinApp()->config()->reparseConfiguration();

    // Restart compositing
    stop();
    start();

    if (effects) { // start() may fail
        effects->reconfigure();
    }
}

void Compositor::handleFrameRequested(RenderLoop *renderLoop, bool skip)
{
    static quint32 frame = 0;
    if (skip || (inBenchmark() && (frame++ & 1))) {
        return;
    }
    composite(renderLoop);
}

void Compositor::handleDConfigUserTypeChanged(const QString &type)
{
    QString path = DConfigCompositingReplyPath();
    if (path.isEmpty()) {
        qWarning(KWIN_CORE) << "Fail to get DConfig user type";
        return;
    }

    QDBusInterface interfaceValue(CONFIGMANAGER_SERVICE, path, CONFIGMANAGER_MANAGER_INTERFACE, QDBusConnection::systemBus());
    interfaceValue.setTimeout(5000);

    if (type == "user_type") {
        QDBusReply<QVariant> replyValue = interfaceValue.call("value", type);
        bool ok = false;
        EffectType effectType = static_cast<EffectType>(replyValue.value().toInt(&ok));

        if (!ok) {
            qCWarning(KWIN_CORE) << "Fail to convert DConfig user_type value to int: " << replyValue.value();
            return;
        }

        if (effectType == EffectType::AutoSelect) {
            qCInfo(KWIN_CORE) << "effectType" << effectType << "is AutoSelect, reinitialize";
            m_effectType = effectType;
            QMetaObject::invokeMethod(this, "reinitialize", Qt::QueuedConnection);
            return;
        }

        if (!m_effectTypeRange.contains(effectType)) {
            if (effectType < m_effectTypeRange.first()) {
                qCWarning(KWIN_CORE) << "effectType" << effectType << "is not in the range of supported effect types, using the first one";
                effectType = m_effectTypeRange.first();
            } else if (effectType > m_effectTypeRange.last()) {
                qCWarning(KWIN_CORE) << "effectType" << effectType << "is not in the range of supported effect types, using the last one";
                effectType = m_effectTypeRange.last();
            } else {
                qCWarning(KWIN_CORE) << "Uhhuh, effectType" << effectType << "is in the range of supported effect types, but not in the range of supported effect types";
                effectType = m_effectTypeRange.first();
            }
        }

        if (m_effectType == EffectType::AutoSelect && effectType != EffectType::AutoSelect) {
            qCInfo(KWIN_CORE) << "default effectType is AutoSelect, change to" << effectType;
            m_effectType = effectType;
            if (m_state == State::On) {
                QMetaObject::invokeMethod(this, "reinitialize", Qt::QueuedConnection);
            }
            return;
        }

        if (m_effectType == effectType) {
            qCWarning(KWIN_CORE) << "effectType" << effectType << "is the same as the current effect type, continue";
            return;
        }

        if ((m_effectType == EffectType::OpenGLComplete || m_effectType == EffectType::OpenGLNoMotion) &&
                (effectType == EffectType::OpenGLComplete || effectType == EffectType::OpenGLNoMotion)) {
            m_effectType = effectType;
            EffectsHandlerImpl *e = static_cast<EffectsHandlerImpl *>(effects);
            if (m_effectType == EffectType::OpenGLComplete) {
                KConfigGroup config(kwinApp()->config(), "Plugins");
                for (const QString &name : EffectsHandlerEx::motionEffectList) {
                    if (!e->isEffectLoaded(name) && config.readEntry(name + "Enabled", true))
                        e->loadEffect(name, false);
                }
            } else {
                for (const QString &name : EffectsHandlerEx::motionEffectList) {
                    if (e->isEffectLoaded(name))
                        e->unloadEffect(name, false);
                }
            }

            e->reconfigureEffect("multitaskviewex");
            e->reconfigureEffect("alttabthumbnaillist");
            return;
        }

        m_effectType = effectType;

        QMetaObject::invokeMethod(this, "reinitialize", Qt::QueuedConnection);
    }
    else if (type == "user_type_range") {
        QDBusReply<QVariant> reply = interfaceValue.call("value", type);
        if (!reply.isValid()) {
            qCWarning(KWIN_CORE) << "Fail to get DConfig user_type_range";
            return;
        }
        QVariantList resultList;
        QDBusArgument dbusArg = reply.value().value<QDBusArgument>();

        dbusArg.beginArray();
        while (!dbusArg.atEnd()) {
            QVariant value;
            dbusArg >> value;
            resultList.append(value);
        }
        dbusArg.endArray();

        QList<EffectType> result;
        for (auto i : resultList) {
            bool ok = true;
            int r = i.toInt(&ok);
            if (!ok) {
                qCWarning(KWIN_CORE) << "Fail to convert DConfig user_type_range value to int: " << i;
                continue;
            }
            if (r < EffectType::OpenGLComplete || r > EffectType::NoneCompositor) {
                qCWarning(KWIN_CORE) << "Unknown effect type from DConfig user_type_range: " << r;
                continue;
            }
            result.append(static_cast<EffectType>(r));
        }

        std::sort(result.begin(), result.end(), [](EffectType a, EffectType b) {
            return a < b;
        });

        if (result.isEmpty()) {
            qCWarning(KWIN_CORE) << "No valid effect type from DConfig user_type_range";
            return;
        }

        m_effectTypeRange = result;
        handleDConfigUserTypeChanged("user_type");
    }
}

void Compositor::composite(RenderLoop *renderLoop)
{
    if (m_backend->checkGraphicsReset()) {
        qCDebug(KWIN_CORE) << "Graphics reset occurred...";
        reinitialize();
        return;
    }

    Output *output = findOutput(renderLoop);
    OutputLayer *primaryLayer = m_backend->primaryLayer(output);
    fTraceDuration("Paint (", output->name(), ")");

    RenderLayer *superLayer = m_superlayers[renderLoop];
    prePaintPass(superLayer);
    superLayer->setOutputLayer(primaryLayer);

    auto ddeRestrict = waylandServer() ? waylandServer()->ddeRestrict() : nullptr;
    const bool prohibitActive = (waylandServer() || hasX11Capture())
        && ((ddeRestrict && ddeRestrict->prohibitScreencast())
            || (hasX11Capture() && m_x11Capture->hasProtection()) || workspace()->hasAnyProhibitWindow());
    if (m_prohibitActive != prohibitActive) {
        m_prohibitActive = prohibitActive;
        invalidateCaptureFrames();
    }

    SurfaceItem *scanoutCandidate = superLayer->delegate()->scanoutCandidate();
    renderLoop->setFullscreenSurface(scanoutCandidate);
    output->setContentType(scanoutCandidate ? scanoutCandidate->contentType() : ContentType::None);

    renderLoop->beginFrame();
    bool directScanout = false;
    QRegion captureDamage;
    if (scanoutCandidate && !needsCaptureFrame(output)) {
        const auto sublayers = superLayer->sublayers();
        const bool scanoutPossible = std::none_of(sublayers.begin(), sublayers.end(), [](RenderLayer *sublayer) {
            return sublayer->isVisible();
        });
        if (scanoutPossible && !output->directScanoutInhibited()) {
            directScanout = primaryLayer->scanout(scanoutCandidate);
        }
    }

    if (!directScanout) {
        QRegion surfaceDamage = primaryLayer->repaints();
        primaryLayer->resetRepaints();
        preparePaintPass(superLayer, &surfaceDamage);

        const bool skipPrimaryLayer = output->usesHardwareCursor()
            && surfaceDamage.isEmpty()
            && !primaryLayer->needsFullRepaint();

        if (skipPrimaryLayer) {
            primaryLayer->resetFrameDamage();
        }

        std::optional<OutputLayerBeginFrameInfo> beginInfo;
        if (!skipPrimaryLayer) {
            beginInfo = primaryLayer->beginFrame();
        }

        if (beginInfo) {
            auto &[renderTarget, repaint] = beginInfo.value();
            renderTarget.setDevicePixelRatio(output->scale());

            // The un-expanded damage only describes the pixels that change when the frame is
            // composited one to one: scaling bleeds outside of it, and rotation rewrites the whole
            // shadow buffer. Those outputs have to keep the conservative region, otherwise their
            // damage journal misses pixels and the residue becomes permanent.
            // Scaled normal-output damage has been validated with clone mode at
            // 1.25; keep the conservative path for rotated outputs only.
            const bool dlPartialDamage = output->isDlink()
                && output->transform() == Output::Transform::Normal;
            const QRegion copyDamage = surfaceDamage;
            captureDamage = prepareCaptureFrame(output, copyDamage);
            QRegion bufferDamage = surfaceDamage.united(repaint);
            if (hasX11Capture() && !m_prohibitActive) {
                // The first capture may need pixels the display back buffer has not retained.
                bufferDamage += captureDamage;
            }
            const bool x11 = kwinApp()->operationMode() == Application::OperationModeX11;
            bufferDamage &= x11 ? superLayer->geometry() : superLayer->rect();
            primaryLayer->aboutToStartPainting(bufferDamage);

            // TODO: fixme
            if (waylandServer() && workspace()->outputs().size() > 1) {
                surfaceDamage = bufferDamage;
            }

            paintPass(superLayer, &renderTarget, bufferDamage);
            primaryLayer->endFrame(bufferDamage, dlPartialDamage ? copyDamage : surfaceDamage);
        }
    } else {
        m_captureFrames.remove(output);
    }

    m_backend->present(output);
    if (!captureDamage.isEmpty()) {
        auto it = m_captureFrames.find(output);
        if (it != m_captureFrames.end()) {
            CaptureFrame &frame = it.value();
            if ((m_prohibitActive || hasX11Capture()) && frame.generation != m_captureGeneration) {
                RenderTarget target(frame.framebuffer.get());
                const quint64 previousGeneration = effects->captureFrameGeneration();
                const auto restoreGeneration = qScopeGuard([previousGeneration] {
                    EffectsHandler::setCaptureFrameGeneration(previousGeneration);
                });
                effects->setCaptureFrameGeneration(m_captureGeneration);
                m_scene->paint(&target, captureDamage);
                frame.generation = m_captureGeneration;
            }
            if (captureFrameForOutput(output)) {
                if (hasX11Capture()) {
                    m_x11Capture->publish(frame.framebuffer.get(), m_prohibitActive);
                }
                Q_EMIT captureFrameReady(output, captureDamage);
            }
        }
    }
    m_backend->presentCapture(output);

    postPaintPass(superLayer);

    if (workspace()->getDebugPixmapState() & 0x01) {
        workspace()->setDebugPixmaState(workspace()->getDebugPixmapState() ^ 0x01);
        workspace()->getDebugPixmapPtr()->saveCompositePixmap();
    }

    // Remote capture can swap another EGL surface; include that work in the next-frame estimate.
    renderLoop->endFrame();

    // TODO: Put it inside the cursor layer once the cursor layer can be backed by a real output layer.
    if (waylandServer()) {
        const std::chrono::milliseconds frameTime =
            std::chrono::duration_cast<std::chrono::milliseconds>(output->renderLoop()->lastPresentationTimestamp());

        if (!Cursors::self()->isCursorHidden()) {
            Cursor *cursor = Cursors::self()->currentCursor();
            if (cursor->geometry().intersects(output->geometry())) {
                cursor->markAsRendered(frameTime);
            }
        }
    }
}

void Compositor::prePaintPass(RenderLayer *layer)
{
    layer->delegate()->prePaint();
    const auto sublayers = layer->sublayers();
    for (RenderLayer *sublayer : sublayers) {
        prePaintPass(sublayer);
    }
}

void Compositor::postPaintPass(RenderLayer *layer)
{
    layer->delegate()->postPaint();
    const auto sublayers = layer->sublayers();
    for (RenderLayer *sublayer : sublayers) {
        postPaintPass(sublayer);
    }
}

void Compositor::preparePaintPass(RenderLayer *layer, QRegion *repaint)
{
    // TODO: Cull opaque region.
    *repaint += layer->mapToGlobal(layer->repaints() + layer->delegate()->repaints());
    layer->resetRepaints();
    const auto sublayers = layer->sublayers();
    for (RenderLayer *sublayer : sublayers) {
        if (sublayer->isVisible()) {
            preparePaintPass(sublayer, repaint);
        }
    }
}

void Compositor::paintPass(RenderLayer *layer, RenderTarget *target, const QRegion &region)
{
    const bool x11 = kwinApp()->operationMode() == Application::OperationModeX11;
    layer->delegate()->paint(target, x11 ? layer->mapFromGlobal(region) : region);

    const bool isSuperLayer = layer == m_superlayers.value(layer->loop());
    // Capture the frame before the cursor layer is composited, so the stream stays cursor-free.
    RenderLayer *cursorLayer = isSuperLayer ? m_cursorLayers.value(layer->loop()) : nullptr;

    const auto sublayers = layer->sublayers();
    for (RenderLayer *sublayer : sublayers) {
        if (sublayer->isVisible() && sublayer != cursorLayer) {
            paintPass(sublayer, target, region);
        }
    }

    if (isSuperLayer) {
        if (Output *output = findOutput(layer->loop())) {
            updateCaptureFrame(output, target, region);
        }
        if (cursorLayer && cursorLayer->isVisible()) {
            paintPass(cursorLayer, target, region);
        }
    }
}

bool Compositor::hasX11Capture() const
{
    return bool(m_x11Capture);
}

bool Compositor::isX11CaptureCurrent() const
{
    return !hasX11Capture() || m_x11Capture->isCurrent();
}

bool Compositor::isX11CaptureProtected(xcb_window_t window) const
{
    return hasX11Capture() && m_x11Capture->isProtected(window);
}

void Compositor::addCaptureClient(Output *output)
{
    m_captureCounts[output] += 1;
}

void Compositor::removeCaptureClient(Output *output)
{
    auto it = m_captureCounts.find(output);
    if (it != m_captureCounts.end() && --it.value() <= 0) {
        m_captureCounts.erase(it);
    }
}

std::shared_ptr<GLTexture> Compositor::captureFrameForOutput(Output *output) const
{
    if (!output && hasX11Capture() && !workspace()->outputs().isEmpty()) {
        output = workspace()->outputs().constFirst();
    }
    const auto it = m_captureFrames.constFind(output);
    if ((!waylandServer() && !hasX11Capture()) || !output || it == m_captureFrames.constEnd() || it->generation != m_captureGeneration
        || !it->texture || it->texture->size() != (hasX11Capture() ? workspace()->geometry().size() : output->pixelSize())) {
        return nullptr;
    }
    return it->texture;
}

void Compositor::paintCaptureCursor(Output *output, RenderTarget *target)
{
    RenderLayer *cursorLayer = m_cursorLayers.value(output->renderLoop());
    if (m_screenShotRunning && cursorLayer && !Cursors::self()->isCursorHidden()) {
        cursorLayer->delegate()->paint(target, output->rect());
    }
}

bool Compositor::needsCaptureFrame(Output *output) const
{
    const bool screenshot = effects && static_cast<EffectsHandlerImpl *>(effects)->isEffectActived(QStringLiteral("screenshot"));
    return (hasX11Capture() && (m_captureCounts.value(output, 0) > 0 || m_x11Capture->needsFrame(m_prohibitActive) || screenshot || (workspace()->getDebugPixmapState() & 1)))
        || (waylandServer() && (m_captureCounts.value(output, 0) > 0
                              || (m_prohibitActive && m_backend->needsCaptureFrame()) || screenshot));
}

void Compositor::invalidateCaptureFrames()
{
    ++m_captureGeneration;
    if (m_scene) {
        m_scene->addRepaintFull();
    }
}

QRegion Compositor::prepareCaptureFrame(Output *output, const QRegion &region)
{
    auto *server = waylandServer();
    if ((!server && !hasX11Capture()) || !isOpenGLCompositing() || !needsCaptureFrame(output)) {
        m_captureFrames.remove(output);
        return {};
    }

    CaptureFrame &frame = m_captureFrames[output];
    const QRect geometry = hasX11Capture() ? workspace()->geometry() : output->geometry();
    const QSize size = hasX11Capture() ? geometry.size() : output->pixelSize();
    if (!frame.texture || frame.texture->size() != size) {
        frame.generation = 0;
        frame.texture = std::make_shared<GLTexture>(GL_RGBA8, size);
        frame.texture->setYInverted(true);
        frame.framebuffer = std::make_shared<GLFramebuffer>(frame.texture.get());
    }
    if (!frame.framebuffer->valid()) {
        return {};
    }

    const QRegion paintRegion = frame.generation != m_captureGeneration
        ? QRegion(geometry) : (hasX11Capture() ? region : region.translated(geometry.topLeft())).intersected(geometry);
    if (!m_prohibitActive || paintRegion.isEmpty()) {
        return paintRegion;
    }

    auto *ddeRestrict = server ? server->ddeRestrict() : nullptr;
    const bool globalProhibit = (ddeRestrict && ddeRestrict->prohibitScreencast())
        || isX11CaptureProtected(kwinApp()->x11RootWindow());
    // A full security refresh must not retain pixels from an ordinary capture.
    if (frame.generation != m_captureGeneration) {
        GLFramebuffer::pushFramebuffer(frame.framebuffer.get());
        GLfloat clearColor[4];
        glGetFloatv(GL_COLOR_CLEAR_VALUE, clearColor);
        const GLboolean scissorEnabled = glIsEnabled(GL_SCISSOR_TEST);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0xD4 / 255.f, 0xD4 / 255.f, 0xD4 / 255.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
        if (globalProhibit) {
            if (auto *renderer = dynamic_cast<ItemRendererOpenGL *>(m_scene->renderer())) {
                QMatrix4x4 projection;
                projection.ortho(QRect(QPoint(), size));
                renderer->renderProhibitMask(size, projection);
            }
        }
        if (scissorEnabled) {
            glEnable(GL_SCISSOR_TEST);
        }
        GLFramebuffer::popFramebuffer();
    }
    frame.generation = globalProhibit ? m_captureGeneration : 0;
    return paintRegion;
}

// Copy after non-cursor layers and before the software cursor. Both capture modes
// keep native framebuffer pixels and expose their orientation through GLTexture.
void Compositor::updateCaptureFrame(Output *output, RenderTarget *target, const QRegion &region)
{
    auto it = m_captureFrames.find(output);
    if (m_prohibitActive || it == m_captureFrames.end() || !it->framebuffer->valid()) {
        return;
    }
    const auto nativeHandle = target->nativeHandle();
    const auto *source = std::get_if<GLFramebuffer *>(&nativeHandle);
    if (!source || !*source) {
        return;
    }

    CaptureFrame &frame = it.value();
    const QRect bounds(QPoint(), frame.texture->size());
    QRegion copyRegion;
    if (frame.generation != m_captureGeneration) {
        copyRegion = bounds;
    } else if (hasX11Capture()) {
        copyRegion = m_scene->renderer()->mapToRenderTarget(region) & bounds;
    } else {
        for (const QRect &rect : region) {
            copyRegion += scaledRect(rect, m_scene->renderer()->renderTargetScale()).toAlignedRect() & bounds;
        }
    }
    GLFramebuffer::pushFramebuffer(*source);
    for (const QRect &rect : copyRegion) {
        frame.framebuffer->blitFromFramebuffer(rect, rect);
    }
    GLFramebuffer::popFramebuffer();
    frame.generation = m_captureGeneration;
}

bool Compositor::isActive()
{
    return m_state == State::On;
}

void Compositor::incrementBenchWindow() {
        m_benchWindowNum++;
    }

void Compositor::decrementBenchWindow() {
    if (m_benchWindowNum > 0) {
        m_benchWindowNum--;
    }
}

bool Compositor::compositingPossible() const
{
    return true;
}

QString Compositor::compositingNotPossibleReason() const
{
    return QString();
}

bool Compositor::openGLCompositingIsBroken() const
{
    return false;
}

void Compositor::createOpenGLSafePoint(OpenGLSafePoint safePoint)
{
}

bool Compositor::isOpenGLCompositing()
{
    if (m_backend)
        return m_backend->compositingType() == OpenGLCompositing;
    return false;
}

bool Compositor::isXrenderCompositing()
{
    if (m_backend)
        return m_backend->compositingType() == XRenderCompositing;
    return false;
}

WaylandCompositor::WaylandCompositor(QObject *parent)
    : Compositor(parent)
{
    connect(kwinApp(), &Application::x11ConnectionAboutToBeDestroyed,
            this, &WaylandCompositor::destroyCompositorSelection);
}

WaylandCompositor::~WaylandCompositor()
{
    Q_EMIT aboutToDestroy();
    stop(); // this can't be called in the destructor of Compositor
}

void WaylandCompositor::toggleCompositing()
{
    // For the shortcut. Not possible on Wayland because we always composite.
}

void WaylandCompositor::start()
{
    if (!Compositor::setupStart()) {
        // Internal setup failed, abort.
        return;
    }

    if (Workspace::self()) {
        startupWithWorkspace();
    } else {
        connect(kwinApp(), &Application::workspaceCreated,
                this, &WaylandCompositor::startupWithWorkspace);
    }
}

X11Compositor::X11Compositor(QObject *parent)
    : Compositor(parent)
    , m_suspended(options->isUseCompositing() ? NoReasonSuspend : UserSuspend)
{
    if (qEnvironmentVariableIsSet("KWIN_MAX_FRAMES_TESTED")) {
        m_framesToTestForSafety = qEnvironmentVariableIntValue("KWIN_MAX_FRAMES_TESTED");
    }

    connect(options, &Options::configChanged, this, [this]() {
        if (m_suspended) {
            stop();
        } else {
            start();
            if (effects)   // setupCompositing() may fail
                effects->reconfigure();
            if (WorkspaceScene *s = scene())
                s->addRepaintFull();
        }
    });
}

X11Compositor::~X11Compositor()
{
    Q_EMIT aboutToDestroy();
    if (m_openGLFreezeProtectionThread) {
        m_openGLFreezeProtectionThread->quit();
        m_openGLFreezeProtectionThread->wait();
    }
    stop(); // this can't be called in the destructor of Compositor
}

X11SyncManager *X11Compositor::syncManager() const
{
    return m_syncManager.get();
}

void X11Compositor::toggleCompositing()
{
    if (m_suspended) {
        // Direct user call; clear all bits.
        resume(AllReasonSuspend);
    } else {
        // But only set the user one (sufficient to suspend).
        suspend(UserSuspend);
    }
}

void X11Compositor::reinitialize()
{
    // Resume compositing if suspended.
    m_suspended = NoReasonSuspend;
    Compositor::reinitialize();
}

void X11Compositor::suspend(X11Compositor::SuspendReason reason)
{
    Q_ASSERT(reason != NoReasonSuspend);
    m_suspended |= reason;

    if (reason & ScriptSuspend) {
        // When disabled show a shortcut how the user can get back compositing.
        const auto shortcuts = KGlobalAccel::self()->shortcut(
            workspace()->findChild<QAction *>(QStringLiteral("Suspend Compositing")));
        if (!shortcuts.isEmpty()) {
            // Display notification only if there is the shortcut.
            const QString message =
                i18n("Desktop effects have been suspended by another application.<br/>"
                     "You can resume using the '%1' shortcut.",
                     shortcuts.first().toString(QKeySequence::NativeText));
#if KWIN_BUILD_NOTIFICATIONS
            KNotification::event(QStringLiteral("compositingsuspendeddbus"), message);
#endif
        }
    }
    stop();
}

void X11Compositor::resume(X11Compositor::SuspendReason reason)
{
    Q_ASSERT(reason != NoReasonSuspend);
    m_suspended &= ~reason;
    start();
}

void X11Compositor::start()
{
    EffectType type = m_effectType;

    auto startScope = qScopeGuard([this, &type] () {
        if (!backend()) {
            type = EffectType::NoneCompositor;
        } else if (backend()->compositingType() == XRenderCompositing) {
            type = EffectType::XRenderComplete;
        }

        if (type != m_effectType) {
            setDConfigUserEffectType(type);
        }
    });

    if (m_suspended) {
        QStringList reasons;
        if (m_suspended & UserSuspend) {
            reasons << QStringLiteral("Disabled by User");
        }
        if (m_suspended & BlockRuleSuspend) {
            reasons << QStringLiteral("Disabled by Window");
        }
        if (m_suspended & ScriptSuspend) {
            reasons << QStringLiteral("Disabled by Script");
        }
        qCInfo(KWIN_CORE) << "Compositing is suspended, reason:" << reasons;
        return;
    } else if (!compositingPossible()) {
        qCWarning(KWIN_CORE) << "Compositing is not possible";
        return;
    }

    KConfigGroup config(kwinApp()->config(), "Compositing");
    if (config.hasKey("Enabled") && m_effectType == EffectType::AutoSelect) {
        type = config.readEntry("Enabled", true) ? EffectType::OpenGLComplete : EffectType::XRenderComplete;
        config.deleteEntry("Enabled");
        config.sync();
    }

    if (type == EffectType::AutoSelect) {
        int level = devicePerformanceLevel();
        if (level == 1) {
            type = EffectType::OpenGLComplete;
        } else if (level == 2) {
            type = EffectType::OpenGLNoMotion;
        } else {
            type = EffectType::XRenderComplete;
        }
        qCDebug(KWIN_CORE) << "Effect type is automatically set to" << m_effectType;
    }

    qCDebug(KWIN_CORE) << "Current effect type:" << type;

    if (type == EffectType::NoneCompositor) {
        qCDebug(KWIN_CORE) << "Compositing is disabled by DConfig";
        return;
    }

    if (!Compositor::setupStart()) {
        // Internal setup failed, abort.
        return;
    }
    startupWithWorkspace();
    m_syncManager.reset(X11SyncManager::create());
}

void X11Compositor::stop()
{
    m_syncManager.reset();
    Compositor::stop();
}

void X11Compositor::composite(RenderLoop *renderLoop)
{
    if (backend()->overlayWindow() && !isOverlayWindowVisible()) {
        // Return since nothing is visible.
        return;
    }

    QList<Window *> windows = workspace()->stackingOrder();
    QList<SurfaceItemX11 *> dirtyItems;

    // Reset the damage state of each window and fetch the damage region
    // without waiting for a reply
    for (Window *window : std::as_const(windows)) {
        SurfaceItemX11 *surfaceItem = static_cast<SurfaceItemX11 *>(window->surfaceItem());
        if (surfaceItem->fetchDamage()) {
            dirtyItems.append(surfaceItem);
        }
    }

    if (dirtyItems.count() > 0) {
        if (m_syncManager) {
            m_syncManager->triggerFence();
        }
        xcb_flush(kwinApp()->x11Connection());
    }

    // Get the replies
    for (SurfaceItemX11 *item : std::as_const(dirtyItems)) {
        item->waitForDamage();
    }

    if (m_framesToTestForSafety > 0 && (backend()->compositingType() & OpenGLCompositing)) {
        createOpenGLSafePoint(OpenGLSafePoint::PreFrame);
    }

    Compositor::composite(renderLoop);

    if (m_syncManager) {
        if (!m_syncManager->endFrame()) {
            qCDebug(KWIN_CORE) << "Aborting explicit synchronization with the X command stream.";
            qCDebug(KWIN_CORE) << "Future frames will be rendered unsynchronized.";
            m_syncManager.reset();
        }
    }

    if (m_framesToTestForSafety > 0) {
        if (backend()->compositingType() & OpenGLCompositing) {
            createOpenGLSafePoint(OpenGLSafePoint::PostFrame);
        }
        m_framesToTestForSafety--;
        if (m_framesToTestForSafety == 0 && (backend()->compositingType() & OpenGLCompositing)) {
            createOpenGLSafePoint(OpenGLSafePoint::PostLastGuardedFrame);
        }
    }
}

bool X11Compositor::checkForOverlayWindow(WId w) const
{
    if (!backend()) {
        // No backend, so it cannot be the overlay window.
        return false;
    }
    if (!backend()->overlayWindow()) {
        // No overlay window, it cannot be the overlay.
        return false;
    }
    // Compare the window ID's.
    return w == backend()->overlayWindow()->window();
}

bool X11Compositor::isOverlayWindowVisible() const
{
    if (!backend()) {
        return false;
    }
    if (!backend()->overlayWindow()) {
        return false;
    }
    return backend()->overlayWindow()->isVisible();
}

void X11Compositor::updateClientCompositeBlocking(X11Window *c)
{
    if (c) {
        if (c->isBlockingCompositing()) {
            // Do NOT attempt to call suspend(true) from within the eventchain!
            if (!(m_suspended & BlockRuleSuspend)) {
                QMetaObject::invokeMethod(
                    this, [this]() {
                        suspend(BlockRuleSuspend);
                    },
                    Qt::QueuedConnection);
            }
        }
    } else if (m_suspended & BlockRuleSuspend) {
        // If !c we just check if we can resume in case a blocking client was lost.
        bool shouldResume = true;

        for (auto it = Workspace::self()->clientList().constBegin();
             it != Workspace::self()->clientList().constEnd(); ++it) {
            if ((*it)->isBlockingCompositing()) {
                shouldResume = false;
                break;
            }
        }
        if (shouldResume) {
            // Do NOT attempt to call suspend(false) from within the eventchain!
            QMetaObject::invokeMethod(
                this, [this]() {
                    resume(BlockRuleSuspend);
                },
                Qt::QueuedConnection);
        }
    }
}

X11Compositor *X11Compositor::self()
{
    return qobject_cast<X11Compositor *>(Compositor::self());
}

bool X11Compositor::openGLCompositingIsBroken() const
{
    auto timestamp = KConfigGroup(kwinApp()->config(), "Compositing").readEntry(QLatin1String("LastFailureTimestamp"), 0);
    if (timestamp > 0) {
        if (QDateTime::currentSecsSinceEpoch() - timestamp < 60) {
            return true;
        }
    }

    return false;
}

QString X11Compositor::compositingNotPossibleReason() const
{
    // first off, check whether we figured that we'll crash on detection because of a buggy driver
    KConfigGroup gl_workaround_group(kwinApp()->config(), "Compositing");
    if (gl_workaround_group.readEntry("Backend", "OpenGL") == QLatin1String("OpenGL") && openGLCompositingIsBroken()) {
        return i18n("<b>OpenGL compositing (the default) has crashed KWin in the past.</b><br>"
                    "This was most likely due to a driver bug."
                    "<p>If you think that you have meanwhile upgraded to a stable driver,<br>"
                    "you can reset this protection but <b>be aware that this might result in an immediate crash!</b></p>");
    }

    if (!Xcb::Extensions::self()->isCompositeAvailable() || !Xcb::Extensions::self()->isDamageAvailable()) {
        return i18n("Required X extensions (XComposite and XDamage) are not available.");
    }
    if (!Xcb::Extensions::self()->hasGlx()) {
        return i18n("GLX/OpenGL is not available.");
    }
    return QString();
}

bool X11Compositor::compositingPossible() const
{
    // first off, check whether we figured that we'll crash on detection because of a buggy driver
    KConfigGroup gl_workaround_group(kwinApp()->config(), "Compositing");
    if (gl_workaround_group.readEntry("Backend", "OpenGL") == QLatin1String("OpenGL") && openGLCompositingIsBroken()) {
        qCWarning(KWIN_CORE) << "Compositing disabled: video driver seems unstable. If you think it's a false positive, please try again in a few minutes.";
        return false;
    }

    if (!Xcb::Extensions::self()->isCompositeAvailable()) {
        qCWarning(KWIN_CORE) << "Compositing disabled: no composite extension available";
        return false;
    }
    if (!Xcb::Extensions::self()->isDamageAvailable()) {
        qCWarning(KWIN_CORE) << "Compositing disabled: no damage extension available";
        return false;
    }
    if (Xcb::Extensions::self()->hasGlx()) {
        return true;
    }
    if (QOpenGLContext::openGLModuleType() == QOpenGLContext::LibGLES) {
        return true;
    } else if (qstrcmp(qgetenv("KWIN_COMPOSE"), "O2ES") == 0) {
        return true;
    }
    qCWarning(KWIN_CORE) << "Compositing disabled: no OpenGL support";
    return false;
}

void X11Compositor::createOpenGLSafePoint(OpenGLSafePoint safePoint)
{
    auto group = KConfigGroup(kwinApp()->config(), "Compositing");
    switch (safePoint) {
    case OpenGLSafePoint::PreInit:
        // Explicitly write the failure timestamp so that if we crash during
        // OpenGL init, we know we should not try again.
        group.writeEntry(QLatin1String("LastFailureTimestamp"), QDateTime::currentSecsSinceEpoch());
        group.sync();
        // Deliberately continue with PreFrame
        Q_FALLTHROUGH();
    case OpenGLSafePoint::PreFrame:
        if (m_openGLFreezeProtectionThread == nullptr) {
            Q_ASSERT(m_openGLFreezeProtection == nullptr);
            m_openGLFreezeProtectionThread = std::make_unique<QThread>();
            m_openGLFreezeProtectionThread->setObjectName("FreezeDetector");
            m_openGLFreezeProtectionThread->start();
            m_openGLFreezeProtection = std::make_unique<QTimer>();
            m_openGLFreezeProtection->setInterval(15000);
            m_openGLFreezeProtection->setSingleShot(true);
            m_openGLFreezeProtection->start();
            const QString configName = kwinApp()->config()->name();
            m_openGLFreezeProtection->moveToThread(m_openGLFreezeProtectionThread.get());
            connect(
                m_openGLFreezeProtection.get(), &QTimer::timeout, m_openGLFreezeProtection.get(),
                [configName] {
                    auto group = KConfigGroup(KSharedConfig::openConfig(configName), "Compositing");
                    group.writeEntry(QLatin1String("LastFailureTimestamp"), QDateTime::currentSecsSinceEpoch());
                    group.sync();
                    qFatal("Freeze in OpenGL initialization detected");
                },
                Qt::DirectConnection);
        } else {
            Q_ASSERT(m_openGLFreezeProtection);
            QMetaObject::invokeMethod(m_openGLFreezeProtection.get(), QOverload<>::of(&QTimer::start), Qt::QueuedConnection);
        }
        break;
    case OpenGLSafePoint::PostInit:
        group.deleteEntry(QLatin1String("LastFailureTimestamp"));
        group.sync();
        // Deliberately continue with PostFrame
        Q_FALLTHROUGH();
    case OpenGLSafePoint::PostFrame:
        QMetaObject::invokeMethod(m_openGLFreezeProtection.get(), &QTimer::stop, Qt::QueuedConnection);
        break;
    case OpenGLSafePoint::PostLastGuardedFrame:
        m_openGLFreezeProtectionThread->quit();
        m_openGLFreezeProtectionThread->wait();
        m_openGLFreezeProtectionThread.reset();
        m_openGLFreezeProtection.reset();
        break;
    }
}

}

// included for CompositorSelectionOwner
#include "composite.moc"
