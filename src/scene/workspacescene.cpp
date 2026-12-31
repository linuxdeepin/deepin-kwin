/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2006 Lubos Lunak <l.lunak@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

/*
 Design:

 When compositing is turned on, XComposite extension is used to redirect
 drawing of windows to pixmaps and XDamage extension is used to get informed
 about damage (changes) to window contents. This code is mostly in composite.cpp .

 Compositor::performCompositing() starts one painting pass. Painting is done
 by painting the screen, which in turn paints every window. Painting can be affected
 using effects, which are chained. E.g. painting a screen means that actually
 paintScreen() of the first effect is called, which possibly does modifications
 and calls next effect's paintScreen() and so on, until Scene::finalPaintScreen()
 is called.

 There are 3 phases of every paint (not necessarily done together):
 The pre-paint phase, the paint phase and the post-paint phase.

 The pre-paint phase is used to find out about how the painting will be actually
 done (i.e. what the effects will do). For example when only a part of the screen
 needs to be updated and no effect will do any transformation it is possible to use
 an optimized paint function. How the painting will be done is controlled
 by the mask argument, see PAINT_WINDOW_* and PAINT_SCREEN_* flags in scene.h .
 For example an effect that decides to paint a normal windows as translucent
 will need to modify the mask in its prePaintWindow() to include
 the PAINT_WINDOW_TRANSLUCENT flag. The paintWindow() function will then get
 the mask with this flag turned on and will also paint using transparency.

 The paint pass does the actual painting, based on the information collected
 using the pre-paint pass. After running through the effects' paintScreen()
 either paintGenericScreen() or optimized paintSimpleScreen() are called.
 Those call paintWindow() on windows (not necessarily all), possibly using
 clipping to optimize performance and calling paintWindow() first with only
 PAINT_WINDOW_OPAQUE to paint the opaque parts and then later
 with PAINT_WINDOW_TRANSLUCENT to paint the transparent parts. Function
 paintWindow() again goes through effects' paintWindow() until
 finalPaintWindow() is called, which calls the window's performPaint() to
 do the actual painting.

 The post-paint can be used for cleanups and is also used for scheduling
 repaints during the next painting pass for animations. Effects wanting to
 repaint certain parts can manually damage them during post-paint and repaint
 of these parts will be done during the next paint pass.

*/

#include "scene/workspacescene.h"
#include "composite.h"
#include "effects.h"
#include "core/output.h"
#include "core/renderbackend.h"
#include "core/renderlayer.h"
#include "core/renderloop.h"
#include "core/renderviewport.h"
#include "kwineffects.h"
#include "internalwindow.h"
#include "scene/decorationitem.h"
#include "scene/dndiconitem.h"
#include "scene/itemrenderer.h"
#include "scene/imageitem.h"
#include "scene/rootitem.h"
#include "scene/shadowitem.h"
#include "scene/surfaceitem.h"
#include "scene/windowitem.h"
#include "shadow.h"
#include "wayland/seat_interface.h"
#include "wayland/subcompositor_interface.h"
#include "wayland/surface_interface.h"
#include "wayland_server.h"
#include "waylandwindow.h"
#include "window.h"
#include "workspace.h"
#if KWIN_BUILD_X11
#include "x11window.h"
#endif

#include <QtMath>
#include <QDBusConnection>
#include <QDBusMessage>
#include <ranges>
#include <sys/time.h>
#include "mirrormodecursor.h"

namespace KWin
{

//****************************************
// Scene
//****************************************

WorkspaceScene::WorkspaceScene(std::unique_ptr<ItemRenderer> renderer)
    : Scene(std::move(renderer))
    , m_containerItem(std::make_unique<RootItem>(this))
    , m_overlayItem(std::make_unique<RootItem>(this))
{
    setGeometry(workspace()->geometry());
    connect(workspace(), &Workspace::geometryChanged, this, [this]() {
        setGeometry(workspace()->geometry());
    });

    if (waylandServer()) {
        connect(waylandServer()->seat(), &KWaylandServer::SeatInterface::dragStarted, this, &WorkspaceScene::createDndIconItem);
        connect(waylandServer()->seat(), &KWaylandServer::SeatInterface::dragEnded, this, &WorkspaceScene::destroyDndIconItem);
    }

    connect(m_containerItem.get(), &Item::childAdded, this, [this](Item *item) {
        connect(item, &Item::destroyed, this, [this]() {
            if (m_painting) {
                qFatal("Destroyed an item while painting");
            }
        });
    });
}

WorkspaceScene::~WorkspaceScene()
{
    // The scene owns the presentation items of offscreen quick views, so they must be gone before
    // the overlay item is destroyed even when the corresponding view is deleted later.
    const QList<QPointer<Item>> items = m_quickViewItems;
    m_quickViewItems.clear();
    for (const QPointer<Item> &item : items) {
        delete item.data();
    }
}

void WorkspaceScene::createDndIconItem()
{
    KWaylandServer::DragAndDropIcon *dragIcon = waylandServer()->seat()->dragIcon();
    if (!dragIcon) {
        return;
    }
    m_dndIcon = std::make_unique<DragAndDropIconItem>(dragIcon, m_overlayItem.get());
    if (waylandServer()->seat()->isDragPointer()) {
        auto updatePosition = [this]() {
            const auto pointerPos = waylandServer()->seat()->pointerPos();
            m_dndIcon->setPosition(pointerPos);
            m_dndIcon->setOutput(workspace()->outputAt(pointerPos));
        };

        updatePosition();
        connect(waylandServer()->seat(), &KWaylandServer::SeatInterface::pointerPosChanged, m_dndIcon.get(), updatePosition);
    } else if (waylandServer()->seat()->isDragTouch()) {
        auto updatePosition = [this]() {
            const auto touchPos = waylandServer()->seat()->firstTouchPointPosition();
            m_dndIcon->setPosition(touchPos);
            m_dndIcon->setOutput(workspace()->outputAt(touchPos));
        };

        updatePosition();
        connect(waylandServer()->seat(), &KWaylandServer::SeatInterface::touchMoved, m_dndIcon.get(), updatePosition);
    }
}

void WorkspaceScene::destroyDndIconItem()
{
    m_dndIcon.reset();
}

Item *WorkspaceScene::containerItem() const
{
    return m_containerItem.get();
}

Item *WorkspaceScene::overlayItem() const
{
    return m_overlayItem.get();
}

void WorkspaceScene::registerQuickViewItem(Item *item)
{
    m_quickViewItems.append(item);
}

void WorkspaceScene::unregisterQuickViewItem(Item *item)
{
    m_quickViewItems.removeAll(QPointer<Item>(item));
}

void WorkspaceScene::frameCallbacks(Output *output)
{
    if (!waylandServer() || !output) {
        return;
    }
    const quint32 msec = quint32(std::chrono::duration_cast<std::chrono::milliseconds>(output->renderLoop()->lastPresentationTimestamp()).count());

    // SurfaceInterface::frameRendered() already forwards to the sub-surfaces, recursing here
    // would deliver the callback 2^depth times.
    const auto sendTo = [msec](KWaylandServer::SurfaceInterface *surface) {
        surface->frameRendered(msec);
    };

    const QList<Item *> items = m_containerItem->sortedChildItems();
    for (Item *item : items) {
        if (!item->isVisible()) {
            continue;
        }
        auto *windowItem = dynamic_cast<WindowItem *>(item);
        if (!windowItem) {
            continue;
        }
        Window *window = windowItem->window();
        if (!window || !window->isOnOutput(output)) {
            continue;
        }
        if (KWaylandServer::SurfaceInterface *surface = window->surface()) {
            sendTo(surface);
        }
    }

    if (m_dndIcon) {
        if (KWaylandServer::SurfaceInterface *surface = m_dndIcon->surface()) {
            sendTo(surface);
        }
    }
}

QRegion WorkspaceScene::damage() const
{
    return m_paintContext.damage;
}

static SurfaceItem *findTopMostSurface(SurfaceItem *item)
{
    if (!item->isVisible()) {
        return nullptr;
    }
    const QList<Item *> children = item->sortedChildItems();
    for (const auto &child : children | std::views::reverse) {
        if (child->z() >= 0) {
            if (auto item = findTopMostSurface(static_cast<SurfaceItem *>(child))) {
                return item;
            }
        }
    }
    return item;
}

SurfaceItem *WorkspaceScene::scanoutCandidate() const
{
    if (!waylandServer()) {
        return nullptr;
    }
    SurfaceItem *candidate = nullptr;
    if (!static_cast<EffectsHandlerImpl *>(effects)->blocksDirectScanout()) {
        for (int i = stacking_order.count() - 1; i >= 0; i--) {
            WindowItem *windowItem = stacking_order[i];
            Window *window = windowItem->window();
            if (window->isOnOutput(painted_screen) && window->opacity() > 0 && windowItem->isVisible()) {
                if (!window->isClient() || !window->isFullScreen() || window->opacity() != 1.0) {
                    break;
                }
                if (!windowItem->surfaceItem()) {
                    break;
                }
                SurfaceItem *topMost = findTopMostSurface(windowItem->surfaceItem());
                if (!topMost) {
                    break;
                }
                // the subsurface has to be able to cover the whole window
                if (topMost->position() != QPoint(0, 0)) {
                    break;
                }
                // and it has to be completely opaque
                if (!topMost->opaque().contains(QRect(0, 0, window->width(), window->height()))) {
                    break;
                }
                candidate = topMost;
                break;
            }
        }
    }
    return candidate;
}

QRegion WorkspaceScene::prePaint(SceneDelegate *delegate)
{
    printFPS(delegate);
    m_painting = true;
    createStackingOrder();

    painted_delegate = delegate;
    if (kwinApp()->operationMode() == Application::OperationModeX11) {
        painted_screen = workspace()->outputs().constFirst();
    } else {
        painted_screen = painted_delegate->output();
    }

    if (workspace()) {
        workspace()->setCurrentPaintingScreen(painted_screen);
    }

    const RenderLoop *renderLoop = painted_screen->renderLoop();
    const std::chrono::milliseconds presentTime =
        std::chrono::duration_cast<std::chrono::milliseconds>(renderLoop->nextPresentationTimestamp());

    if (presentTime > m_expectedPresentTimestamp) {
        m_expectedPresentTimestamp = presentTime;
    }

    // preparation step
    static_cast<EffectsHandlerImpl *>(effects)->startPaint();

    ScreenPrePaintData prePaintData;
    prePaintData.mask = 0;
    prePaintData.screen = static_cast<EffectsHandlerImpl *>(effects)->findScreen(painted_screen);

    effects->makeOpenGLContextCurrent();
    Q_EMIT preFrameRender();

    effects->prePaintScreen(prePaintData, m_expectedPresentTimestamp);
    m_paintContext.damage = prePaintData.paint;
    m_paintContext.mask = prePaintData.mask;
    m_paintContext.phase2Data.clear();

    if (m_paintContext.mask & (PAINT_SCREEN_TRANSFORMED | PAINT_SCREEN_WITH_TRANSFORMED_WINDOWS)) {
        preparePaintGenericScreen();
    } else {
        preparePaintSimpleScreen();
    }

    return m_paintContext.damage.translated(-delegate->viewport().topLeft());
}

static void resetRepaintsHelper(Item *item, SceneDelegate *delegate)
{
    item->resetRepaints(delegate);

    const auto childItems = item->childItems();
    for (Item *childItem : childItems) {
        resetRepaintsHelper(childItem, delegate);
    }
}

static void accumulateRepaints(Item *item, SceneDelegate *delegate, QRegion *repaints)
{
    *repaints += item->repaints(delegate);
    item->resetRepaints(delegate);

    const auto childItems = item->childItems();
    for (Item *childItem : childItems) {
        accumulateRepaints(childItem, delegate, repaints);
    }
}

void WorkspaceScene::preparePaintGenericScreen()
{
    for (WindowItem *windowItem : std::as_const(stacking_order)) {
        resetRepaintsHelper(windowItem, painted_delegate);

        WindowPrePaintData data;
        data.mask = m_paintContext.mask;
        data.paint = infiniteRegion(); // no clipping, so doesn't really matter

        effects->prePaintWindow(windowItem->effectWindow(), data, m_expectedPresentTimestamp);
        m_paintContext.phase2Data.append(Phase2Data{
            .item = windowItem,
            .region = infiniteRegion(),
            .opaque = data.opaque,
            .mask = data.mask,
        });
    }

    resetRepaintsHelper(m_overlayItem.get(), painted_delegate);
    m_paintContext.damage = infiniteRegion();
}

void WorkspaceScene::preparePaintSimpleScreen()
{
    for (WindowItem *windowItem : std::as_const(stacking_order)) {
        Window *window = windowItem->window();
        WindowPrePaintData data;
        data.mask = m_paintContext.mask;
        accumulateRepaints(windowItem, painted_delegate, &data.paint);

        // Clip out the decoration for opaque windows; the decoration is drawn in the second pass.
        if (window->opacity() == 1.0) {
            const SurfaceItem *surfaceItem = windowItem->surfaceItem();
            if (Q_LIKELY(surfaceItem)) {
                data.opaque = surfaceItem->mapToScene(surfaceItem->opaque());
            }

            const DecorationItem *decorationItem = windowItem->decorationItem();
            if (decorationItem) {
                data.opaque += decorationItem->mapToScene(decorationItem->opaque());
            }
        }

        effects->prePaintWindow(windowItem->effectWindow(), data, m_expectedPresentTimestamp);
        m_paintContext.phase2Data.append(Phase2Data{
            .item = windowItem,
            .region = data.paint,
            .opaque = data.opaque,
            .mask = data.mask,
        });
    }

    // Perform an occlusion cull pass, remove surface damage occluded by opaque windows.
    QRegion opaque;
    for (int i = m_paintContext.phase2Data.size() - 1; i >= 0; --i) {
        const auto &paintData = m_paintContext.phase2Data.at(i);
        m_paintContext.damage += paintData.region - opaque;
        if (!(paintData.mask & (PAINT_WINDOW_TRANSLUCENT | PAINT_WINDOW_TRANSFORMED))) {
            opaque += paintData.opaque;
        }
    }

    accumulateRepaints(m_overlayItem.get(), painted_delegate, &m_paintContext.damage);
}

void WorkspaceScene::postPaint()
{
    m_painting = false;

    for (WindowItem *w : std::as_const(stacking_order)) {
        effects->postPaintWindow(w->effectWindow());
    }

    effects->postPaintScreen();

    clearStackingOrder();
}

void WorkspaceScene::paint(const RenderTarget &renderTarget, const QRegion &region)
{
    Output *output = kwinApp()->operationMode() == Application::OperationMode::OperationModeX11 ? nullptr : painted_screen;
    RenderViewport viewport(output ? output->fractionalGeometry() : QRectF(workspace()->geometry()), output ? output->scale() : 1, renderTarget);

    m_renderer->beginFrame(renderTarget, viewport);

    effects->paintScreen(renderTarget, viewport, m_paintContext.mask, region, painted_screen);
    paintMirrorModeMirrors(renderTarget, viewport);
    m_paintScreenCount = 0;

    if (m_overlayItem) {
        const QRegion repaint = region & m_overlayItem->mapToScene(m_overlayItem->boundingRect()).toRect();
        if (!repaint.isEmpty()) {
            m_renderer->renderItem(renderTarget, viewport, m_overlayItem.get(), PAINT_SCREEN_TRANSFORMED, repaint, WindowPaintData{});
        }
    }

    if (!effects->captureFrameGeneration()) {
        Q_EMIT frameRendered();
    }
    m_renderer->endFrame();
}

// the function that'll be eventually called by paintScreen() above
void WorkspaceScene::finalPaintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const QRegion &region, Output *screen)
{
    m_paintScreenCount++;
    if (mask & (PAINT_SCREEN_TRANSFORMED | PAINT_SCREEN_WITH_TRANSFORMED_WINDOWS)) {
        paintGenericScreen(renderTarget, viewport, mask, screen);
    } else {
        paintSimpleScreen(renderTarget, viewport, mask, region);
    }
}

// The generic painting code that can handle even transformations.
// It simply paints bottom-to-top.
void WorkspaceScene::paintGenericScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int, Output *screen)
{
    const bool skipBackground = m_paintContext.mask & Effect::PAINT_SCREEN_NO_BACKGROUND;
    if (!skipBackground && (m_paintContext.mask & PAINT_SCREEN_BACKGROUND_FIRST)) {
        if (m_paintScreenCount == 1) {
            m_renderer->renderBackground(renderTarget, viewport, infiniteRegion());
        }
    } else if (!skipBackground) {
        m_renderer->renderBackground(renderTarget, viewport, infiniteRegion());
    }

    for (const Phase2Data &paintData : std::as_const(m_paintContext.phase2Data)) {
        paintWindow(renderTarget, viewport, paintData.item, paintData.mask, paintData.region);
    }
}

// The optimized case without any transformations at all.
// It can paint only the requested region and can use clipping
// to reduce painting and improve performance.
void WorkspaceScene::paintSimpleScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int, const QRegion &region)
{
    // This is the occlusion culling pass
    QRegion visible = region;
    for (int i = m_paintContext.phase2Data.size() - 1; i >= 0; --i) {
        Phase2Data *data = &m_paintContext.phase2Data[i];
        data->region = visible;

        if (!(data->mask & PAINT_WINDOW_TRANSFORMED)) {
            data->region &= data->item->mapToScene(data->item->boundingRect()).toAlignedRect();

            if (!(data->mask & PAINT_WINDOW_TRANSLUCENT)) {
                visible -= data->opaque;
            }
        }
    }

    if (!(m_paintContext.mask & Effect::PAINT_SCREEN_NO_BACKGROUND) && !visible.isEmpty()) {
        m_renderer->renderBackground(renderTarget, viewport, visible);
    }

    for (const Phase2Data &paintData : std::as_const(m_paintContext.phase2Data)) {
        paintWindow(renderTarget, viewport, paintData.item, paintData.mask, paintData.region);
    }
}

void WorkspaceScene::createStackingOrder()
{
    QList<Item *> items = m_containerItem->sortedChildItems();
    for (Item *item : std::as_const(items)) {
        WindowItem *windowItem = static_cast<WindowItem *>(item);
        if (windowItem->isVisible()) {
            stacking_order.append(windowItem);
        }
    }
}

void WorkspaceScene::clearStackingOrder()
{
    stacking_order.clear();
}

void WorkspaceScene::paintWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, WindowItem *item, int mask, const QRegion &region)
{
    if (region.isEmpty()) { // completely clipped
        return;
    }

    if (!effects->captureFrameGeneration() && item->window() && !item->window()->isDeleted() && item->window()->firstComposite() == EventTrackingState::Ready) {
        qCDebug(KWIN_CORE) << "BeginDrawWindow" << item->window()->resourceName() << item->window()->window();
        item->window()->setFirstComposite(EventTrackingState::SendAddRepaintFull);
        QDBusMessage message = QDBusMessage::createSignal("/KWin", "org.kde.KWin", "timeToDisplay");
        QVariant timespanDBusMessage = item->window()->createTimespanDBusMessage(item->window()->constructTimeval(), 1000300007, "begin-paint");
        if (!timespanDBusMessage.isNull()) {
            message << timespanDBusMessage;
            QDBusConnection::sessionBus().send(message);
        }
    }

    WindowPaintData data;
    effects->paintWindow(renderTarget, viewport, item->effectWindow(), mask, region, data);
}

// the function that'll be eventually called by paintWindow() above
void WorkspaceScene::finalPaintWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const QRegion &region, WindowPaintData &data)
{
    effects->drawWindow(renderTarget, viewport, w, mask, region, data);
}

// will be eventually called from drawWindow()
void WorkspaceScene::finalDrawWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const QRegion &region, WindowPaintData &data)
{
    Window *window = static_cast<EffectWindowImpl *>(w)->window();
    if (window && !window->isDeleted() && window->firstComposite() == EventTrackingState::SendAddRepaintFull) {
        qCDebug(KWIN_CORE) << "FinalDrawWindow" << window->resourceName() << window->window();
        window->setFirstComposite(EventTrackingState::SendFinalDrawWindow);
        QDBusMessage message = QDBusMessage::createSignal("/KWin", "org.kde.KWin", "timeToDisplay");
        QVariant timespanDBusMessage = window->createTimespanDBusMessage(window->constructTimeval(), 1000300008, "perform-paint");
        if (!timespanDBusMessage.isNull()) {
            message << timespanDBusMessage;
            QDBusConnection::sessionBus().send(message);
        }
    }
    m_renderer->renderItem(renderTarget, viewport, static_cast<EffectWindowImpl *>(w)->windowItem(), mask, region, data);
}

void WorkspaceScene::printFPS(SceneDelegate *delegate)
{
    if (workspace() && workspace()->isPrintKwinFps()) {
        if (!m_frames.contains(delegate)) {
            m_frames[delegate] = 0;
            m_fps_time[delegate] = 0;
            m_fps[delegate] = 0;
        }
        struct timeval tv;
        gettimeofday(&tv, NULL);
        uint32_t time = tv.tv_sec * 1000 + tv.tv_usec / 1000;
        uint32_t benchmark_interval = 5;
        if (m_frames[delegate] == 0) {
            m_fps_time[delegate] = time;
        }
        if (time - m_fps_time[delegate] > (benchmark_interval * 1000)) {
            uint32_t fps = (float) m_frames[delegate] / benchmark_interval;
            qDebug() << "WorkspaceScene::printFPS SceneDelegate: " << delegate;
            qDebug("%d frames in %d seconds: %d fps", m_frames[delegate], benchmark_interval, fps);
            m_fps_time[delegate] = time;
            m_frames[delegate] = 0;
        }
        m_frames[delegate]++;
    }
}

void WorkspaceScene::addRepaint(const QRegion &region)
{
    Scene::addRepaint(region);
    // Damage reported outside Item::scheduleRepaintInternal() (e.g. window geometry
    // changes or effect repaints) must also dirty the mirrored copy.
    Workspace *ws = workspace();
    if (ws && ws->isMirrorMode()) {
        const QRegion mirrors = ws->mirrorModeMirrorRegion(region);
        if (!mirrors.isEmpty()) {
            Scene::addRepaint(mirrors);
        }
    }
}

void WorkspaceScene::paintMirrorModeMirrors(const RenderTarget &renderTarget, const RenderViewport &viewport)
{
    if (kwinApp()->operationMode() != Application::OperationModeX11) {
        return;
    }
    Workspace *ws = workspace();
    if (!ws || !ws->isMirrorMode() || !Compositor::compositing()) {
        return;
    }
    Output *primary = ws->mirrorModePrimaryOutput();
    const QVector<Output *> mirrors = ws->mirrorModeMirrors();
    if (!primary || mirrors.isEmpty() || !Compositor::self()->backend()) {
        return;
    }

    // The XRender renderer ignores the WindowPaintData transform, so it can only
    // provide the black backfill there. The constraints still hold.
    const bool canMirror = Compositor::self()->backend()->compositingType() == OpenGLCompositing;
    const QRectF primaryGeometry = primary->fractionalGeometry();

    if (canMirror && !m_mirrorBackground) {
        QImage black(1, 1, QImage::Format_RGB32);
        black.fill(Qt::black);
        m_mirrorBackground = m_renderer->createImageItem();
        m_mirrorBackground->setImage(black);
    }

    for (Output *mirror : mirrors) {
        const QRectF mirrorGeometry = mirror->fractionalGeometry();
        // The region this paint was given is clipped to the primary output viewport, so
        // it never reaches a mirror output; the mirror outputs are refreshed in full.
        const QRegion mirrorDamage = mirrorGeometry.toAlignedRect();
        if (mirrorDamage.isEmpty()) {
            continue;
        }

        if (!canMirror) {
            m_renderer->renderBackground(renderTarget, viewport, mirrorDamage);
            continue;
        }

        // Everything the policy leaves out stays black on the mirror output.
        m_mirrorBackground->setPosition(mirrorGeometry.topLeft());
        m_mirrorBackground->setSize(mirrorGeometry.size());
        m_renderer->renderItem(renderTarget, viewport, m_mirrorBackground.get(), PAINT_WINDOW_TRANSFORMED, mirrorDamage, WindowPaintData{});

        if (ws->isMirrorModeLocked()) {
            continue;
        }

        const QRectF target = Workspace::mirrorModeMirrorRect(primaryGeometry, primaryGeometry, mirrorGeometry);
        if (target.isEmpty()) {
            continue;
        }
        const qreal scale = target.width() / primaryGeometry.width();

        for (WindowItem *item : std::as_const(stacking_order)) {
            if (!ws->shouldMirrorWindow(item->window())) {
                continue;
            }
            const QPointF offset = Workspace::mirrorModeMirrorOffset(item->position(), primaryGeometry, mirrorGeometry);
            WindowPaintData data(viewport.projectionMatrix());
            data.translate(offset.x(), offset.y());
            data.setScale(QVector3D(scale, scale, 1));
            // Same entry point as paintWindow(): effects (rounded corners, blur, dim,
            // animations) must also apply to the mirrored copy.
            if (EffectWindowImpl *w = item->window()->effectWindow()) {
                // BlurEffect refuses transformed windows unless this role is set, so
                // without it the mirrored window has no background blur at all.
                const QVariant forceBlur = w->data(WindowForceBlurRole);
                w->setData(WindowForceBlurRole, QVariant(true));
                effects->paintWindow(renderTarget, viewport, w, PAINT_WINDOW_TRANSFORMED, mirrorDamage, data);
                w->setData(WindowForceBlurRole, forceBlur);
            }
        }

        MirrorModeCursor *mirrorModeCursor = ws->mirrorModeCursor();
        if (!mirrorModeCursor) {
            continue;
        }
        const QImage image = mirrorModeCursor->image();
        if (image.isNull()) {
            continue;
        }
        if (!m_mirrorCursor) {
            m_mirrorCursor = m_renderer->createImageItem();
        }
        m_mirrorCursor->setImage(image);
        // The mapped rect keeps the hotspot aligned with the primary pointer.
        const QRectF cursorRect = mirrorModeCursor->mirroredCursorRect(mirrorGeometry);
        m_mirrorCursor->setPosition(cursorRect.topLeft());
        m_mirrorCursor->setSize(cursorRect.size());
        const QRegion cursorRegion = QRegion(cursorRect.toAlignedRect()) & mirrorDamage;
        if (!cursorRegion.isEmpty()) {
            m_renderer->renderItem(renderTarget, viewport, m_mirrorCursor.get(), 0, cursorRegion, WindowPaintData(viewport.projectionMatrix()));
        }
    }
}

xcb_render_picture_t WorkspaceScene::xrenderBufferPicture() const
{
    return XCB_RENDER_PICTURE_NONE;
}

bool WorkspaceScene::makeOpenGLContextCurrent()
{
    return false;
}

void WorkspaceScene::doneOpenGLContextCurrent()
{
}

bool WorkspaceScene::supportsNativeFence() const
{
    return false;
}

OpenGlContext *WorkspaceScene::openglContext() const
{
    return nullptr;
}

} // namespace

#include "moc_workspacescene.cpp"
