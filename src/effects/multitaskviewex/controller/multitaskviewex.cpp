/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "multitaskviewex.h"
#include "data/workspacemodel.h"
#include "effectconfig.h"
#include "fixedcandidatewallpaper.h"
#include "helpers.h"
#include "model/bardraglayout.h"
#include "model/barpredicates.h"
#include "model/hintvisibility.h"
#include "model/keynav.h"
#include "model/scenemodel.h"
#include "randomcandidatewallpaper.h"
#include "view/backgroundcontrol.h"
#include "view/dragghostcontrol.h"
#include "view/ghostlayer.h"
#include "view/glpaintrenderer.h"
#include "view/imageprovider.h"
#include "view/layers.h"
#include "view/pointerrouter.h"
#include "view/textutils.h"
#include "view/windowcellcontrol.h"
#include "view/windowiconcontrol.h"
#include "view/windowpainttransform.h"
#include "view/workspacebarcontrol.h"
#include "wallpapermanager.h"
#include "workspacemanager.h"

#include "effects.h"
#include "eventlog.h"
#include "virtualdesktops.h"
#include "window.h"
#include "workspace.h"

#include <KGlobalAccel>
#include <KLocalizedString>

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusReply>
#include <QDebug>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLoggingCategory>
#include <QMouseEvent>
#include <QScreen>
#include <QUuid>
#include <QVariantMap>
#include <QWheelEvent>

#include <algorithm>

static void ensureResources()
{
    Q_INIT_RESOURCE(multitaskviewex);
}

namespace KWin
{

Q_LOGGING_CATEGORY(KWIN_MTVEX, "kwin_effects.multitaskviewex", QtInfoMsg)

namespace
{
constexpr qint64 kAddDesktopCooldownMs = 200;
constexpr int kKeyboardGrabMaxRetries = 10;

bool hasRetiringItems(const QVector<WindowItem> &items)
{
    for (const WindowItem &item : items) {
        if (item.retiring) {
            return true;
        }
    }
    return false;
}
}

MultitaskViewExEffect::MultitaskViewExEffect()
{
    ensureResources();
    m_toggleAction = new QAction(this);
    m_toggleAction->setObjectName(QStringLiteral("ShowMultitasking"));
    m_toggleAction->setText(i18n("Show Multitasking View"));
    m_toggleShortcut = QList<QKeySequence>()
        << (Qt::META + Qt::Key_S)
        << (Qt::META | Qt::SHIFT | Qt::Key_S);
    const auto defaultShortcuts = m_toggleShortcut;
    KGlobalAccel::self()->setDefaultShortcut(m_toggleAction, defaultShortcuts);
    KGlobalAccel::self()->setShortcut(m_toggleAction, defaultShortcuts);
    m_toggleShortcut = KGlobalAccel::self()->shortcut(m_toggleAction);
    const QList<QKeySequence> legacyShortcuts = QList<QKeySequence>() << (Qt::META + Qt::Key_S);
    if (m_toggleShortcut == legacyShortcuts) {
        KGlobalAccel::self()->setShortcut(m_toggleAction, defaultShortcuts, KGlobalAccel::NoAutoloading);
        m_toggleShortcut = KGlobalAccel::self()->shortcut(m_toggleAction);
    }
    connect(m_toggleAction, &QAction::triggered, this, &MultitaskViewExEffect::toggle);
    m_borderActivate = QList<ElectricBorder>{ElectricTop};
    m_config = new EffectConfig(this);
    m_config->init();
    m_config->reload();
    m_lastWallpaperPolicy = m_config->wallpaperPolicy();
    connect(m_config, &EffectConfig::changed, this, &MultitaskViewExEffect::applyConfigToViews);

    m_wallpapers = new WallpaperManager(this);
    connect(m_wallpapers, &WallpaperManager::refreshed, this, &MultitaskViewExEffect::onWallpapersRefreshed);

    m_workspaces = new WorkspaceManager(m_wallpapers, this);
    rebuildCandidateWallpaper();
    m_imgProvider = new ImageProvider(this);
    connect(m_imgProvider, &ImageProvider::predecoded, this, [this](const QString &) {
        if (m_running) {
            effects->addRepaintFull();
        }
    });
    syncViews();
    wireGlobalTimers();

    connect(effects, &EffectsHandler::windowClosed, this, &MultitaskViewExEffect::onWindowClosed);
    connect(effects, &EffectsHandler::windowDeleted, this, &MultitaskViewExEffect::onWindowDeleted);
    connect(effects, &EffectsHandler::windowAdded, this, &MultitaskViewExEffect::onWindowAdded);
    connect(effects, &EffectsHandler::windowShown, this, &MultitaskViewExEffect::onWindowShown);
    connect(effects, &EffectsHandler::windowHidden, this, &MultitaskViewExEffect::onWindowHidden);

    QDBusConnection::sessionBus().connect(DBUS_DEEPIN_WM_SERVICE, DBUS_DEEPIN_WM_OBJ, DBUS_DEEPIN_WM_INTF,
                                          "ShowWorkspaceChanged", this, SLOT(toggle()));

    const auto resyncViews = [this] {
        if (m_running) {
            setRunning(false);
        } else {
            syncViews();
            prewarmTextures();
            effects->addRepaintFull();
        }
    };
    connect(effects, &EffectsHandler::screenAdded, this, resyncViews);
    connect(effects, &EffectsHandler::screenRemoved, this, resyncViews);

    if (auto *vds = VirtualDesktopManager::self()) {
        connect(vds, &VirtualDesktopManager::desktopCreated, this,
                [this](VirtualDesktop *) {
                    onVirtualDesktopsChanged();
                });
        connect(vds, &VirtualDesktopManager::desktopRemoved, this,
                [this](VirtualDesktop *) {
                    onVirtualDesktopsChanged();
                });
        connect(vds, &VirtualDesktopManager::currentChanged, this,
                [this](uint from, uint to) {
                    if (m_running && !m_inSlideTransition && !m_workspaces->ownsDesktopMutation()) {
                        slideToDesktop(int(to), int(from));
                    } else {
                        onVirtualDesktopsChanged();
                    }
                });
        connect(vds, &VirtualDesktopManager::countChanged, this,
                [this](uint, uint) {
                    onVirtualDesktopsChanged();
                });
    }

    QDBusConnection::sessionBus().registerObject("/MultitaskViewEx", this,
                                                 QDBusConnection::ExportScriptableContents);
    QTimer::singleShot(0, this, [this]() {
        warmWallpapers();
    });

    // One repaint request per frame, driven from the event loop: the compositor is otherwise only
    // woken by damage, and the overview produces none of its own.
    m_frameClock.setTimerType(Qt::PreciseTimer);
    m_frameClock.setInterval(1000 / 60);
    connect(&m_frameClock, &QTimer::timeout, this, [this]() {
        effects->addRepaintFull();
    });
}

MultitaskViewExEffect::~MultitaskViewExEffect()
{
    if (m_running) {
        restoreWindowRoles();
        if (effects->activeFullScreenEffect() == this) {
            effects->setActiveFullScreenEffect(nullptr);
        }
        effects->stopMouseInterception(this);
    }
    m_hasKeyboardGrab = false;

    if (m_imgProvider) {
        effects->makeOpenGLContextCurrent();
        m_imgProvider->invalidate();
    }
}

void MultitaskViewExEffect::activate()
{
    setRunning(true);
}

void MultitaskViewExEffect::requestExit()
{
    if (m_exitRequested) {
        return;
    }
    if (m_selectedWindow && effects->stackingOrder().contains(m_selectedWindow)) {
        effects->activateWindow(m_selectedWindow);
    }
    m_exitRequested = true;
    publishMultitaskState(false);
    m_dockPressButton = Qt::NoButton;
    m_dockPressView = nullptr;
    elevateForExit();
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        owned->scene->setEntered(false);
    }
    effects->addRepaintFull();
}

void MultitaskViewExEffect::toggle()
{
    if (!m_running) {
        const bool fromToggleAction = sender() == m_toggleAction;
        setRunning(true);
        if (fromToggleAction && m_running) {
            EventLog::reportMultitaskView();
        }
        return;
    }
    if (m_exitRequested) {
        m_exitRequested = false;
        m_selectedWindow = nullptr;
        clearElevatedWindow();
        for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
            owned->scene->setEntered(true);
        }
        reconcileCaptureWindows();
    } else {
        m_exitRequested = true;
        publishMultitaskState(false);
        elevateForExit();
        for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
            owned->scene->setEntered(false);
        }
    }
    effects->addRepaintFull();
}

void MultitaskViewExEffect::elevateForExit()
{
    clearElevatedWindow();
    EffectWindow *selected = m_selectedWindow;
    EffectWindow *active = effects->activeWindow();
    const auto inAnyView = [this](EffectWindow *w) {
        if (!w) {
            return false;
        }
        for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
            if (owned->model.windows().contains(w)) {
                return true;
            }
        }
        return false;
    };
    m_elevation.request(selected, inAnyView(selected), active, inAnyView(active));
    if (EffectWindow *w = m_elevation.elevated()) {
        effects->setElevatedWindow(w, true);
    }
}

void MultitaskViewExEffect::clearElevatedWindow()
{
    if (EffectWindow *w = m_elevation.elevated()) {
        effects->setElevatedWindow(w, false);
    }
    m_elevation.finish();
}

bool MultitaskViewExEffect::viewActive() const
{
    return m_running;
}

void MultitaskViewExEffect::stop()
{
    setRunning(false);
}

void MultitaskViewExEffect::publishMultitaskState(bool active)
{
    if (m_multitaskStatePublished == active) {
        return;
    }
    m_multitaskStatePublished = active;

    // The contract the classic multitaskview effect has always published: session-bus observers
    // (dde-dock, dde-shell) rely on it to know whether the overview currently owns the screen.
    QDBusMessage message = QDBusMessage::createSignal(QStringLiteral("/KWin"),
                                                      QStringLiteral("org.kde.KWin"),
                                                      QStringLiteral("MultitaskStateChanged"));
    message << active;
    QDBusConnection::sessionBus().send(message);
}

void MultitaskViewExEffect::setRunning(bool run)
{
    clearElevatedWindow();
    m_dockPressButton = Qt::NoButton;
    m_dockPressView = nullptr;
    m_hoverSwitchTimer.stop();
    m_hoverSwitchSlot = -1;
    m_selectedWindow = nullptr;
    if (m_running == run) {
        return;
    }
    if (run && sessionLocked()) {
        return;
    }
    m_running = run;
    m_ghostView = nullptr;
    m_opaqueBackground = false;
    // Start the repaint clock here rather than in prePaintScreen: on an idle desktop no frame is
    // being painted at all, so a request made from inside the paint pass would never be reached.
    if (run) {
        m_frameClock.start();
    } else {
        m_frameClock.stop();
    }
    publishMultitaskState(run);
    if (run) {
        // The views belong to this session from here on, so a release the previous session deferred
        // must not run against them.
        m_session.sessionStarted();
        m_captureWindows.clear();
        m_captureInputSuspended = false;
        syncViews();
        m_exitRequested = false;
        clearAddPresets();
        for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
            owned->scene->resetSession();
        }
        refreshModel();
        setupSession();
        warmWallpapers();
        for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
            owned->scene->setEntered(true);
            owned->frameClock.reset();
        }
        effects->setActiveFullScreenEffect(this);
        reconcileCaptureWindows();
        if (!m_captureInputSuspended) {
            effects->startMouseInterception(this, Qt::PointingHandCursor);
            tryGrabKeyboard();
        }
    } else {
        m_exitRequested = false;
        m_keyboardGrabRetryTimer.stop();
        m_keyboardGrabRetries = 0;
        m_captureWindows.clear();
        m_captureInputSuspended = false;
        for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
            owned->scene->resetSession();
        }
        if (m_hasKeyboardGrab) {
            effects->ungrabKeyboard();
            m_hasKeyboardGrab = false;
        }
        if (effects->activeFullScreenEffect() == this) {
            effects->setActiveFullScreenEffect(nullptr);
        }
        effects->stopMouseInterception(this);
        endSessionVisibility();
        m_session.requestTeardown();
        syncViews();
    }
    Q_EMIT stateChanged();
    effects->addRepaintFull();
}

void MultitaskViewExEffect::tryGrabKeyboard()
{
    if (m_hasKeyboardGrab || !m_running || m_captureInputSuspended || sessionLocked()) {
        m_keyboardGrabRetryTimer.stop();
        m_keyboardGrabRetries = 0;
        return;
    }

    const bool retrying = m_keyboardGrabRetryTimer.isActive();
    if (retrying) {
        ++m_keyboardGrabRetries;
    }

    m_hasKeyboardGrab = effects->grabKeyboard(this);
    if (m_hasKeyboardGrab) {
        if (retrying) {
            qCInfo(KWIN_MTVEX) << "Keyboard grab recovered";
        }
        m_keyboardGrabRetryTimer.stop();
        m_keyboardGrabRetries = 0;
        return;
    }

    if (m_keyboardGrabRetries >= kKeyboardGrabMaxRetries) {
        m_keyboardGrabRetryTimer.stop();
        m_keyboardGrabRetries = 0;
        qCWarning(KWIN_MTVEX) << "Giving up keyboard grab after" << kKeyboardGrabMaxRetries << "retries";
        return;
    }

    if (!retrying) {
        qCWarning(KWIN_MTVEX) << "Failed to grab keyboard; retrying";
        m_keyboardGrabRetryTimer.start();
    }
}

void MultitaskViewExEffect::prePaintScreen(ScreenPrePaintData &data, std::chrono::milliseconds presentTime)
{
    if (!m_running) {
        effects->prePaintScreen(data, presentTime);
        return;
    }
    {
        const auto now = presentTime;
        for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
            ScreenView &v = *owned;
            const int delta = v.frameClock.advance(now);
            v.scene->syncBarLayer(barOrder(), workspaces()->currentNumber(),
                                  v.scene->workspaceBar()->hoveredSlot());
            v.scene->syncWindowLayer();
            v.scene->windowIcons()->setExitRequested(m_exitRequested);
            v.scene->windowOverlay()->setExitRequested(m_exitRequested);
            v.scene->dragGhost()->setExitRequested(m_exitRequested);
            v.scene->advance(delta);
            updateEmptyHint(v);
            updateWindowInfoHint(v);
            for (const WindowNode &n : v.scene->windowItemLayer().nodes()) {
                if (n.retiring && !n.animating() && n.opacity() <= 0.01) {
                    v.model.finishRetiringWindow(n.window);
                }
            }
            for (EffectWindow *w : v.model.takeFinishedRetiringWindows()) {
                m_closing.remove(w);
            }
            for (EffectWindow *w : v.scene->outgoingLayer().takeFinished()) {
                m_visibleRefs.remove(w);
                m_roles.restore(*w);
            }
        }
    }
    // The view paints the whole screen itself, so every content change has to widen the frame to
    // the full screen: the damaged region of a client now holds a scaled thumbnail somewhere else,
    // and repainting only that region leaves every thumbnail stale. Asking here keeps the frames
    // coming once one is in flight; m_frameClock covers the idle case, where nothing calls
    // prePaintScreen at all.
    effects->addRepaintFull();
    data.mask |= Effect::PAINT_SCREEN_WITH_TRANSFORMED_WINDOWS;
    data.mask |= Effect::PAINT_SCREEN_BACKGROUND_FIRST;
    const auto &views = m_views.all();
    m_opaqueBackground = !views.empty() && !m_exitRequested;
    for (const std::unique_ptr<ScreenView> &owned : views) {
        if (!owned->scene->entered() || owned->scene->enterAnimRunning()) {
            m_opaqueBackground = false;
            break;
        }
    }
    if (m_opaqueBackground) {
        data.mask |= Effect::PAINT_SCREEN_NO_BACKGROUND;
    }
    const EffectWindowList stacking = effects->stackingOrder();
    if (m_config->useBlurEffect()) {
        for (EffectWindow *w : stacking) {
            w->setData(WindowForceBlurRole, QVariant(true));
        }
    }
    effects->prePaintScreen(data, presentTime);
}

void MultitaskViewExEffect::updateEmptyHint(ScreenView &view)
{
    HintControl *hint = view.scene->emptyHint();
    if (!shouldShowEmptyHint(!view.model.windows().isEmpty(),
                             hasRetiringItems(view.model.windowItems()),
                             view.model.dragActive(),
                             view.model.ghostReturning())) {
        hint->setText(QString());
        return;
    }
    hint->setText(i18n("No windows"));
}

void MultitaskViewExEffect::updateWindowInfoHint(ScreenView &view)
{
    HintControl *hint = view.scene->windowInfo();
    view.scene->windowIcons()->setHoveredWindow(nullptr);
    if (m_config->windowTitleHintAlwaysVisible()) {
        hint->setText(QString());
        return;
    }
    const SceneFrame frame = view.scene->currentFrame();
    const qreal s = view.model.osScale();
    const int hoverCell = view.model.hoverCell();
    const WindowNode *hovered = nullptr;
    if (hoverCell >= 0) {
        for (const WindowNode &node : view.scene->windowItemLayer().nodes()) {
            if (node.cellIndex == hoverCell && !node.retiring) {
                hovered = &node;
                break;
            }
        }
    }
    if (!hovered || !hovered->window) {
        hint->setText(QString());
        return;
    }
    if (!shouldShowWindowInfoHint(frame.enterProgress, frame.bgSliding,
                                  view.model.dragActive(), view.model.barDragModel().isActive(),
                                  view.model.ghostReturning(), true,
                                  hovered->overlayOpacity())) {
        hint->setText(QString());
        return;
    }
    const QString text = TextUtils::effectiveText(
        hovered->window->caption(), hovered->window->windowClass());
    if (text.isEmpty()) {
        hint->setText(QString());
        return;
    }
    hint->setText(text);
    hint->setAnchor(QPointF(hovered->rect().center().x(),
                            hovered->rect().bottom() - kWindowInfoBottomCenterOffset * s));
    view.scene->windowIcons()->setHoveredWindow(hovered->window);
}

namespace
{
class KWinWindowPainter : public WindowPainter
{
public:
    KWinWindowPainter(int mask, const QRegion &region, const ScreenPaintData &data)
        : m_mask(mask)
        , m_region(region)
        , m_data(data)
    {
    }

    void paintWindow(EffectWindow *w, const QRectF &from, const QRectF &to, qreal opacity) const override
    {
        draw(w, from, to, opacity, m_data.projectionMatrix(), QPointF());
    }

    void paintWindowInCanvas(EffectWindow *w, const QRectF &from, const QRectF &to, qreal opacity,
                             const WindowCanvas &canvas) const override
    {
        draw(w, from, to, opacity, canvas.projection, canvas.origin);
    }

    bool isKeepAbove(EffectWindow *w) const override
    {
        return w && w->keepAbove();
    }

    QIcon icon(EffectWindow *w) const override
    {
        return w ? w->icon() : QIcon();
    }

    bool isDeleted(EffectWindow *w) const override
    {
        return w && w->isDeleted();
    }

    QUuid internalId(EffectWindow *w) const override
    {
        return w ? w->internalId() : QUuid();
    }

private:
    void draw(EffectWindow *w, const QRectF &from, const QRectF &to, qreal opacity,
              const QMatrix4x4 &projection, const QPointF &canvasOrigin) const
    {
        const WindowPaintPlacement placement = windowPaintPlacement(from, to, canvasOrigin);
        WindowPaintData d(projection);
        d.setOpacity(opacity);
        d *= placement.scale;
        d += QPoint(qRound(placement.translation.x()), qRound(placement.translation.y()));
        effects->drawWindow(w, m_mask | Effect::PAINT_WINDOW_TRANSFORMED,
                            QRegion(QRect(-1, -1, 0x7FFFFFFF, 0x7FFFFFFF)), d);
    }

    int m_mask;
    QRegion m_region;
    ScreenPaintData m_data;
};
}

void MultitaskViewExEffect::paintScreen(int mask, const QRegion &region, ScreenPaintData &data)
{
    if (m_session.takeTeardown(m_running)) {
        restoreWindowRoles();
        teardownSession();
    }
    if (m_trimPending) {
        m_trimPending = false;
        if (m_imgProvider) {
            m_imgProvider->trimUnused();
        }
    }
    if (!m_running) {
        effects->paintScreen(mask, region, data);
        return;
    }
    GLint savedViewport[4] = {0, 0, 0, 0};
    GLboolean savedDepth = GL_FALSE, savedCull = GL_FALSE, savedScissor = GL_FALSE, savedBlend = GL_FALSE;
    GLint savedFbo = 0;
    glGetIntegerv(GL_VIEWPORT, savedViewport);
    savedDepth = glIsEnabled(GL_DEPTH_TEST);
    savedCull = glIsEnabled(GL_CULL_FACE);
    savedScissor = glIsEnabled(GL_SCISSOR_TEST);
    savedBlend = glIsEnabled(GL_BLEND);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &savedFbo);

    m_consumeBackgroundPass = true;
    effects->paintScreen(mask, region, data);
    m_consumeBackgroundPass = false;
    glViewport(savedViewport[0], savedViewport[1], savedViewport[2], savedViewport[3]);
    if (savedDepth)
        glEnable(GL_DEPTH_TEST);
    else
        glDisable(GL_DEPTH_TEST);
    if (savedCull)
        glEnable(GL_CULL_FACE);
    else
        glDisable(GL_CULL_FACE);
    if (savedScissor)
        glEnable(GL_SCISSOR_TEST);
    else
        glDisable(GL_SCISSOR_TEST);
    if (savedBlend)
        glEnable(GL_BLEND);
    else
        glDisable(GL_BLEND);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, savedFbo);
    const QRectF renderTarget(effects->renderTargetRect());
    const QVector<ScreenView *> targets = paintTargetViews(renderTarget);

    const KWinWindowPainter painter(mask, region, data);
    GLPaintContext ctx(&painter);

    if (!m_opaqueBackground) {
        for (EffectWindow *w : effects->stackingOrder()) {
            if (windowLayerOf(w->isDesktop(), w->isDock(), w->isNotification(), w->isOutline()) == WindowLayer::Desktop) {
                painter.paintWindow(w, w->frameGeometry(), w->frameGeometry(), 1.0);
            }
        }
    }
    for (SceneLayer layer : sceneLayerOrder()) {
        if (m_exitRequested && layer == SceneLayer::Cells) {
            continue;
        }
        if (layer == SceneLayer::Windows) {
            glViewport(savedViewport[0], savedViewport[1], savedViewport[2], savedViewport[3]);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, savedFbo);
            effects->paintScreen(mask, region, data);
            continue;
        }
        const bool afterWindowLayer = layerZ(layer) > layerZ(SceneLayer::Windows);
        for (ScreenView *view : targets) {
            const QRectF canvas = view->scene->background()->geometry();
            ctx.setProjection(QRectF(0, 0, canvas.width(), canvas.height()));
            ctx.origin = view->model.origin();
            ctx.viewportSize = renderTarget.size().toSize();
            glViewport(int(ctx.origin.x()),
                       int(ctx.viewportSize.height() - (ctx.origin.y() + canvas.height())),
                       int(canvas.width()), int(canvas.height()));
            if (afterWindowLayer) {
                glDisable(GL_DEPTH_TEST);
                glDisable(GL_CULL_FACE);
                glDisable(GL_SCISSOR_TEST);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
            }
            view->scene->paintLayer(ctx, layer);
        }
    }
    glViewport(savedViewport[0], savedViewport[1], savedViewport[2], savedViewport[3]);
    if (savedDepth)
        glEnable(GL_DEPTH_TEST);
    else
        glDisable(GL_DEPTH_TEST);
    if (savedCull)
        glEnable(GL_CULL_FACE);
    else
        glDisable(GL_CULL_FACE);
    if (savedScissor)
        glEnable(GL_SCISSOR_TEST);
    else
        glDisable(GL_SCISSOR_TEST);
    if (savedBlend)
        glEnable(GL_BLEND);
    else
        glDisable(GL_BLEND);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, savedFbo);
    for (EffectWindow *w : effects->stackingOrder()) {
        if (!m_captureWindows.contains(w) || w->isDeleted() || !w->isVisible()) {
            continue;
        }
        painter.paintWindow(w, w->frameGeometry(), w->frameGeometry(), 1.0);
    }
}

void MultitaskViewExEffect::postPaintScreen()
{
    finishBarDragIfButtonReleased();
    if (m_running && m_config->useBlurEffect()) {
        const EffectWindowList stacking = effects->stackingOrder();
        for (EffectWindow *w : stacking) {
            w->setData(WindowForceBlurRole, QVariant());
        }
    }
    const ScreenView *cursorView = viewAtGlobal(effects->cursorPos());
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        if (m_running && owned->model.ghostReturning() && !owned->scene->ghostLayer().animating()) {
            owned->scene->finishGhostReturn();
            if (m_ghostView == owned.get()) {
                m_ghostView = nullptr;
            }
            effects->addRepaintFull();
        }
        if (m_running
            && shouldRestoreAddPreview(owned->scene->workspaceBar()->addHovered(), cursorView == owned.get(),
                                        owned->model.barPreviewActive(),
                                        showAddButton(owned->model.barItems().size(), owned->model.maxWorkspaces()),
                                        !owned->scene->barLayer().animating())) {
            const QString preview = addPreviewFor(owned->model.screen());
            if (!preview.isEmpty()) {
                owned->model.setBarPreview(true, preview);
                effects->addRepaintFull();
            }
        }
    }
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        const GhostLayer &ghost = owned->scene->ghostLayer();
        if (ghost.active() && !ghost.animating() && ghost.opacity() <= 0.01) {
            owned->scene->ghostLayer().clear();
            if (m_ghostView == owned.get()) {
                m_ghostView = nullptr;
            }
        }
    }
    const bool exitFinished = !m_views.isEmpty() && [this] {
        for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
            if (!owned->scene->exitFinished()) {
                return false;
            }
        }
        return true;
    }();
    if (m_running && m_exitRequested && exitFinished) {
        clearElevatedWindow();
        setRunning(false);
        relayDockClick();
        effects->postPaintScreen();
        return;
    }
    effects->postPaintScreen();
}

void MultitaskViewExEffect::paintWindow(EffectWindow *w, int mask, QRegion region, WindowPaintData &data)
{
    if (!m_running) {
        effects->paintWindow(w, mask, region, data);
        return;
    }
    if (m_consumeBackgroundPass) {
        return;
    }
    if (m_captureWindows.contains(w)) {
        return;
    }
    switch (windowLayerOf(w->isDesktop(), w->isDock(), w->isNotification(), w->isOutline())) {
    case WindowLayer::Skip:
    case WindowLayer::Desktop:
        return;
    case WindowLayer::Dock:
        effects->paintWindow(w, mask, region, data);
        return;
    case WindowLayer::Normal:
        break;
    }
    if (m_exitRequested && (w->isMinimized() || workspace()->showingDesktop())) {
        return;
    }
    // 窗口归属由场景决定：谁的 model 或离场快照里有这个窗口，就画在谁的画布上。
    // 按 w->screen() 找视图会在 screen() 为空（最小化、跨屏移动中）或指向没有视图的屏幕时
    // 静默丢掉整次绘制，格子里就只剩下 cover。
    ScreenView *owner = nullptr;
    GLScene::WindowPaintGeometry geometry;
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        const GLScene::WindowPaintGeometry candidate = owned->scene->windowPaintGeometry(w);
        if (candidate.visible) {
            owner = owned.get();
            geometry = candidate;
            break;
        }
    }
    if (!owner || geometry.source.width() <= 0 || geometry.source.height() <= 0) {
        return;
    }
    const QRectF src = geometry.source;
    const QRectF cur = geometry.painted;
    // Same placement math as the canvas path, so a window lands on the same pixel whether the
    // screen projection or a sub-viewport canvas paints it.
    const WindowPaintPlacement placement = windowPaintPlacement(src, cur, QPointF());
    WindowPaintData d(data);
    d.multiplyOpacity(geometry.opacity);
    d *= placement.scale;
    d += QPoint(qRound(placement.translation.x()), qRound(placement.translation.y()));
    const QRectF canvas = owner->scene->background()->geometry();
    const QRectF frameGeo = w->frameGeometry();
    const QRectF expandedGeo = w->expandedGeometry();
    const qreal sx = placement.scale.x();
    const qreal sy = placement.scale.y();
    const qreal padL = qMax<qreal>(0.0, (frameGeo.left() - expandedGeo.left()) * sx);
    const qreal padT = qMax<qreal>(0.0, (frameGeo.top() - expandedGeo.top()) * sy);
    const qreal padR = qMax<qreal>(0.0, (expandedGeo.right() - frameGeo.right()) * sx);
    const qreal padB = qMax<qreal>(0.0, (expandedGeo.bottom() - frameGeo.bottom()) * sy);
    const QRectF shadowRect = cur.adjusted(-padL, -padT, padR, padB);
    const QRegion clip = (QRegion(shadowRect.toRect()) & QRegion(canvas.toRect())).translated(owner->model.origin().toPoint());
    if (!clip.isEmpty()) {
        effects->paintWindow(w, mask | Effect::PAINT_WINDOW_TRANSFORMED, clip, d);
    }
}

void MultitaskViewExEffect::drawWindow(EffectWindow *w, int mask, const QRegion &region, WindowPaintData &data)
{
    effects->drawWindow(w, mask, region, data);
}

void MultitaskViewExEffect::windowInputMouseEvent(QEvent *event)
{
    finishBarDragIfButtonReleased();
    if (!acceptsInput(m_running, m_exitRequested)) {
        event->accept();
        return;
    }
    const QPointF globalPos = static_cast<QMouseEvent *>(event)->pos();
    ScreenView *view = viewAtGlobal(globalPos);
    PointerRouter router(m_views);
    if (!view) {
        if (m_views.clearHoverCells()) {
            effects->addRepaintFull();
        }
        // A stroke stays owned by the screen it started on, so it has to survive the pointer
        // leaving every screen instead of being dropped here.
        switch (event->type()) {
        case QEvent::MouseMove:
            router.move(globalPos);
            break;
        case QEvent::MouseButtonRelease:
            router.release(globalPos);
            break;
        default:
            break;
        }
        event->accept();
        return;
    }
    const QPointF pos = globalPos - view->model.origin();
    if (event->type() == QEvent::MouseButtonRelease && m_dockPressButton != Qt::NoButton) {
        const Qt::MouseButton button = static_cast<QMouseEvent *>(event)->button();
        const bool releaseInDock = pointerBelongsToDock(view->model.dockAreas(), pos);
        const bool sameView = (view == m_dockPressView);
        const bool clicked = isDockClickRelease(m_dockPressButton, button, sameView, releaseInDock);
        m_dockPressButton = Qt::NoButton;
        m_dockPressView = nullptr;
        if (clicked) {
            m_dockRelay.remember(globalPos, button);
            requestExit();
        }
        event->accept();
        return;
    }
    if (pointerBelongsToDock(view->model.dockAreas(), pos)) {
        if (m_views.clearHoverCells()) {
            effects->addRepaintFull();
        }
        if (event->type() == QEvent::MouseMove) {
            if (ScreenView *pressView = m_views.pressedView()) {
                const QPointF pressPos = globalPos - pressView->model.origin();
                pressView->scene->dispatchMove(pressPos);
            }
            event->accept();
            return;
        }
        if (event->type() == QEvent::MouseButtonPress && !view->model.dragActive()) {
            const Qt::MouseButton button = static_cast<QMouseEvent *>(event)->button();
            m_dockPressButton = button;
            m_dockPressView = view;
        } else if (event->type() == QEvent::MouseButtonRelease) {
            if (ScreenView *pressView = m_views.pressedView()) {
                const QPointF pressPos = globalPos - pressView->model.origin();
                if (pressView->model.dragActive()) {
                    pressView->scene->dispatchRelease(pressPos);
                } else if (pressView->model.barDragModel().isActive()) {
                    cancelBarDrag(*pressView);
                } else {
                    pressView->scene->cancelPress();
                }
            }
        }
        event->accept();
        return;
    }

    switch (event->type()) {
    case QEvent::MouseButtonPress:
        m_dockPressButton = Qt::NoButton;
        m_dockPressView = nullptr;
        finishBarDrag();
        router.press(globalPos);
        event->accept();
        break;
    case QEvent::MouseMove: {
        router.move(globalPos);
        bool hoverChanged = false;
        if (m_views.anyWindowDragActive()) {
            hoverChanged = m_views.clearHoverCells();
        } else {
            hoverChanged = m_views.clearHoverCells(view);
            const int cell = view->scene->windowCells()->cellAt(pos);
            if (cell != view->model.hoverCell()) {
                view->model.setHoverCell(cell);
                hoverChanged = true;
            }
        }
        if (hoverChanged) {
            effects->addRepaintFull();
        }
        event->accept();
        break;
    }
    case QEvent::MouseButtonRelease:
        router.release(globalPos);
        event->accept();
        break;
    case QEvent::Wheel: {
        QWheelEvent *we = static_cast<QWheelEvent *>(event);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        const QPointF wheelGlobal = we->position();
#else
        const QPointF wheelGlobal = we->posF();
#endif
        ScreenView *wv = viewAtGlobal(wheelGlobal);
        if (!wv) {
            break;
        }
        const QPointF wpos = wheelGlobal - wv->model.origin();
        const qreal dy = we->angleDelta().y();
        if (qFuzzyIsNull(dy)) {
            break;
        }
        if (wv->model.layout().gridArea.contains(wpos)) {
            slideByWheel(int(dy));
        } else if (wpos.y() < wv->model.layout().gridArea.y()) {
            const qreal content = wv->model.metrics().contentWidth(wv->model.barItems().size());
            const qreal viewportWidth = wv->model.metrics().size().width();
            if (barMaxScroll(content, viewportWidth) > 0.0) {
                if (wv->scene->scrollBarBy(-dy, viewportWidth)) {
                    effects->addRepaintFull();
                }
            } else {
                slideByWheel(int(dy));
            }
        } else {
        }
        event->accept();
        break;
    }
    default:
        break;
    }
}

void MultitaskViewExEffect::relayDockClick()
{
    if (!m_dockRelay.pending()) {
        return;
    }
    const QPointF pos = m_dockRelay.pos();
    const Qt::MouseButton button = m_dockRelay.button();
    m_dockRelay.clear();
    if (onX11Platform()) {
        xcb_connection_t *connection = x11Connection();
        if (!connection || !isDockClickButton(button)) {
            return;
        }
        EffectWindow *dock = nullptr;
        for (EffectWindow *window : effects->stackingOrder()) {
            if (window->isDock() && window->frameGeometry().contains(pos)) {
                dock = window;
                break;
            }
        }
        if (!dock) {
            return;
        }
        auto *impl = static_cast<EffectWindowImpl *>(dock);
        Window *window = impl->window();
        if (!window) {
            return;
        }
        const uint8_t detail = button == Qt::RightButton ? 3 : 1;
        const QPointF localPos = pos - dock->frameGeometry().topLeft();
        xcb_button_press_event_t press{};
        press.response_type = XCB_BUTTON_PRESS;
        press.event = window->window();
        press.root = effects->x11RootWindow();
        press.event_x = static_cast<int16_t>(qRound(localPos.x()));
        press.event_y = static_cast<int16_t>(qRound(localPos.y()));
        press.root_x = static_cast<int16_t>(qRound(pos.x()));
        press.root_y = static_cast<int16_t>(qRound(pos.y()));
        press.detail = detail;
        press.same_screen = 1;
        xcb_send_event(connection, false, press.event, XCB_EVENT_MASK_BUTTON_PRESS, reinterpret_cast<const char *>(&press));

        xcb_button_release_event_t release{};
        release.response_type = XCB_BUTTON_RELEASE;
        release.event = window->window();
        release.root = effects->x11RootWindow();
        release.event_x = static_cast<int16_t>(qRound(localPos.x()));
        release.event_y = static_cast<int16_t>(qRound(localPos.y()));
        release.root_x = static_cast<int16_t>(qRound(pos.x()));
        release.root_y = static_cast<int16_t>(qRound(pos.y()));
        release.detail = detail;
        release.same_screen = 1;
        xcb_send_event(connection, false, release.event, XCB_EVENT_MASK_BUTTON_RELEASE, reinterpret_cast<const char *>(&release));
        xcb_flush(connection);
        return;
    }
    if (effectsEx) {
        effectsEx->sendPointer(pos, button);
    }

}

void MultitaskViewExEffect::grabbedKeyboardEvent(QKeyEvent *keyEvent)
{
    if (keyEvent->type() != QEvent::KeyPress) {
        return;
    }
    const int key = keyEvent->key() | keyEvent->modifiers();
    for (const QKeySequence &seq : m_toggleShortcut) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        if (seq[0].toCombined() == key) {
#else
        if (seq[0] == key) {
#endif
            toggle();
            return;
        }
    }

    ScreenView *kv = viewAtGlobal(effects->cursorPos());
    if (!kv) {
        return;
    }

    const NavAction action = navActionFor(keyEvent->key(), keyEvent->modifiers());
    switch (action.type) {
    case NavActionType::None:
        if (m_hasKeyboardGrab && !onX11Platform() && effectsEx->isShortcuts(keyEvent)) {
            QTimer::singleShot(20, this, [this]() {
                if (m_hasKeyboardGrab) {
                    effects->ungrabKeyboard();
                    m_hasKeyboardGrab = false;
                }
            });
        }
        break;
    case NavActionType::Consume:
        break;
    case NavActionType::Exit:
        requestExit();
        break;
    case NavActionType::SwitchDesktop:
        if (workspaces()->count() >= action.arg) {
            if (workspaces()->currentNumber() != action.arg) {
                setHoverWindow(*kv, nullptr);
                slideToDesktop(action.arg);
            } else {
                requestExit();
            }
        }
        break;
    case NavActionType::SwitchDesktopStep: {
        int index = workspaces()->currentNumber() + action.arg;
        if (index > workspaces()->count()) {
            index = 1;
        } else if (index <= 0) {
            index = workspaces()->count();
        }
        setHoverWindow(*kv, nullptr);
        slideToDesktop(index);
        break;
    }
    case NavActionType::MoveHoverToDesktop:
        moveHoverToDesktopIfAvailable(*kv, action.arg);
        break;
    case NavActionType::HoverFirst:
        setHoverWindow(*kv, firstOrLastWindow(*kv, true));
        break;
    case NavActionType::HoverLast:
        setHoverWindow(*kv, firstOrLastWindow(*kv, false));
        break;
    case NavActionType::CycleHover:
        cycleHoverWindow(*kv, action.arg);
        break;
    case NavActionType::CycleHoverOrFirst:
        if (!cycleHoverWindow(*kv, action.arg)) {
            setHoverWindow(*kv, firstOrLastWindow(*kv, true));
        }
        break;
    case NavActionType::CycleSameType:
        if (EffectWindow *w = hoverWindow(*kv)) {
            setHoverWindow(*kv, sameTypeWindow(*kv, w, action.arg));
        }
        break;
    case NavActionType::AddDesktop:
        if (!m_addDesktopCooldown.isValid()
            || m_addDesktopCooldown.elapsed() >= kAddDesktopCooldownMs) {
            m_addDesktopCooldown.restart();
            addDesktop();
        }
        break;
    case NavActionType::RemoveDesktop:
        removeDesktop(workspaces()->currentNumber());
        break;
    case NavActionType::ActivateHover:
        if (EffectWindow *w = hoverWindow(*kv)) {
            effects->defineCursor(Qt::PointingHandCursor);
            effects->setElevatedWindow(w, false);
            m_selectedWindow = w;
            requestExit();
        }
        break;
    case NavActionType::CloseHover:
        if (EffectWindow *w = hoverWindow(*kv)) {
            w->closeWindow();
            setHoverWindow(*kv, nullptr);
            requestExit();
        }
        break;
    case NavActionType::Lock:
        setRunning(false);
        {
            const QString sessionPath = workspace()->getProcessSessionPath();
            if (!sessionPath.isEmpty()) {
                QDBusMessage message = QDBusMessage::createMethodCall(DBUS_LOGIN_SERVICE, sessionPath,
                                                                      DBUS_SESSION_INTF, "Lock");
                QDBusConnection::systemBus().asyncCall(message);
            }
        }
        break;
    }
}

void MultitaskViewExEffect::reconfigure(ReconfigureFlags flags)
{
    Q_UNUSED(flags);
    m_config->reload();
}

void MultitaskViewExEffect::rebuildCandidateWallpaper()
{
    if (!m_config || !m_wallpapers) {
        m_candidateWallpaper.reset();
        return;
    }
    if (m_config->wallpaperPolicy() == WallpaperPolicy::Fixed) {
        m_candidateWallpaper = std::make_unique<FixedCandidateWallpaper>(m_wallpapers);
    } else {
        m_candidateWallpaper = std::make_unique<RandomCandidateWallpaper>(m_wallpapers);
    }
}

void MultitaskViewExEffect::applyConfigToViews()
{
    const WallpaperPolicy policy = m_config->wallpaperPolicy();
    const bool wallpaperPolicyChanged = policy != m_lastWallpaperPolicy;
    if (wallpaperPolicyChanged) {
        m_lastWallpaperPolicy = policy;
        rebuildCandidateWallpaper();
        clearAddPresets();
        for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
            owned->model.setBarPreview(false, QString());
        }
    }
    QHash<ScreenView *, EffectWindow *> hoveredWindows;
    if (m_running) {
        for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
            hoveredWindows.insert(owned.get(), hoverWindow(*owned));
        }
    }
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        owned->model.setMaxWorkspaces(m_config->maxWorkspaces());
        owned->model.setMotionOptions(m_config->motion());
        owned->scene->windowOverlay()->setAlwaysShowTitles(m_config->windowTitleHintAlwaysVisible());
        owned->scene->windowOverlay()->setWindowIconEnabled(m_config->showWindowIcon());
        owned->scene->windowIcons()->setEnabled(m_config->showWindowIcon());
        owned->scene->windowIcons()->setAlwaysShowTitles(m_config->windowTitleHintAlwaysVisible());
        owned->scene->dragGhost()->setEnabled(m_config->showWindowIcon());
        owned->scene->dragGhost()->setAlwaysShowTitles(m_config->windowTitleHintAlwaysVisible());
    }
    if (m_running) {
        syncSessionItems();
        for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
            setHoverWindow(*owned, hoveredWindows.value(owned.get()));
            owned->scene->syncWindowLayer();
        }
        if (wallpaperPolicyChanged) {
            for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
                if (owned->scene->workspaceBar()->addHovered()) {
                    updateAddPreview(*owned, true);
                }
            }
        }
        effects->addRepaintFull();
    }
}

WorkspaceModel *MultitaskViewExEffect::workspaces() const
{
    return m_workspaces ? m_workspaces->model() : nullptr;
}

void MultitaskViewExEffect::restoreWindowRoles()
{
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        for (EffectWindow *w : owned->model.windows()) {
            if (w) {
                m_roles.restore(*w);
            }
        }
    }
    m_roles.clear();
}

int MultitaskViewExEffect::requestedEffectChainPosition() const
{
    return 60;
}

bool MultitaskViewExEffect::borderActivated(ElectricBorder border)
{
    if (!m_borderActivate.contains(border)) {
        return false;
    }
    toggle();
    return true;
}

}

#include "multitaskviewex.moc"
