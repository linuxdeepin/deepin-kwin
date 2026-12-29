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
#include "core/output.h"
#include "core/renderbackend.h"
#include "core/renderlayer.h"
#include "core/renderloop.h"
#include "deleted.h"
#include "effects.h"
#include "internalwindow.h"
#include "main.h"
#include "mirrormodecursor.h"
#include "scene/backgroundeffectitem.h"
#include "scene/dndiconitem.h"
#include "scene/imageitem.h"
#include "scene/itemrenderer.h"
#include "scene/shadowitem.h"
#include "scene/surfaceitem.h"
#include "scene/windowitem.h"
#include "shadow.h"
#include "unmanaged.h"
#include "wayland/datadevice_interface.h"
#include "wayland/seat_interface.h"
#include "wayland/surface_interface.h"
#include "wayland_server.h"
#include "waylandwindow.h"
#include "workspace.h"
#include "x11window.h"

#include <QtMath>
#include <QDBusConnection>
#include <QDBusMessage>

#include <sys/time.h>

namespace KWin
{

namespace
{

// An X11 client picks its size in native pixels, so its logical geometry is
// fractional. The opaque claim is therefore carried as fractional device rects
// and never rounded on the way: rounding either claims pixels the client leaves
// untouched or drops pixels it paints. The claim only meets whole pixels at the
// culling, which intersects it with the integer repaint region.
QVector<QRectF> opaqueRectsToDevice(const QVector<QRectF> &rects, const Item *item, qreal dpr)
{
    // mapToGlobal() returns an empty rect for an empty input, so ask for a unit
    // rect to get the item's origin.
    const QPointF offset = item->mapToGlobal(QRectF(0, 0, 1, 1)).topLeft();
    QVector<QRectF> result;
    result.reserve(rects.size());
    for (const QRectF &rect : rects) {
        const QRectF global = rect.translated(offset);
        result += QRectF(global.x() * dpr, global.y() * dpr, global.width() * dpr, global.height() * dpr);
    }
    return result;
}

QVector<QRectF> opaqueRegionToDevice(const QRegion &region, const Item *item, qreal dpr)
{
    QVector<QRectF> rects;
    rects.reserve(region.rectCount());
    for (const QRect &rect : region) {
        rects += rect;
    }
    return opaqueRectsToDevice(rects, item, dpr);
}

// Scales device rects to logical coordinates without rounding, so the claim
// survives the round trip through the effects API.
QVector<QRectF> toLogicalRects(const QVector<QRectF> &rects, qreal dpr)
{
    if (qFuzzyCompare(dpr, 1.0)) {
        return rects;
    }
    QVector<QRectF> result;
    result.reserve(rects.size());
    for (const QRectF &rect : rects) {
        result += QRectF(rect.x() / dpr, rect.y() / dpr, rect.width() / dpr, rect.height() / dpr);
    }
    return result;
}

// Scales logical rects back to device pixels without rounding.
QVector<QRectF> toDeviceRects(const QVector<QRectF> &rects, qreal dpr)
{
    if (qFuzzyCompare(dpr, 1.0)) {
        return rects;
    }
    QVector<QRectF> result;
    result.reserve(rects.size());
    for (const QRectF &rect : rects) {
        result += QRectF(rect.x() * dpr, rect.y() * dpr, rect.width() * dpr, rect.height() * dpr);
    }
    return result;
}

// Resolves fractional device rects to the logical pixels they fully cover. A
// logical pixel is only reported as opaque when the whole of it is claimed, so
// the result never asserts more than the client paints. Used wherever the claim
// has to meet whole logical pixels: the effects API and the damage culling.
QRegion toLogicalRegionInward(const QVector<QRectF> &rects, qreal dpr)
{
    QRegion result;
    for (const QRectF &rect : rects) {
        const int x1 = qCeil(rect.left() / dpr);
        const int y1 = qCeil(rect.top() / dpr);
        const int x2 = qFloor(rect.right() / dpr);
        const int y2 = qFloor(rect.bottom() / dpr);
        if (x2 > x1 && y2 > y1) {
            result |= QRect(x1, y1, x2 - x1, y2 - y1);
        }
    }
    return result;
}

// Intersects fractional device rects with whole device pixels, claiming a pixel
// only when its whole area is covered.
QRegion toDeviceRegionInward(const QVector<QRectF> &rects)
{
    QRegion result;
    for (const QRectF &rect : rects) {
        const int x1 = qCeil(rect.left());
        const int y1 = qCeil(rect.top());
        const int x2 = qFloor(rect.right());
        const int y2 = qFloor(rect.bottom());
        if (x2 > x1 && y2 > y1) {
            result |= QRect(x1, y1, x2 - x1, y2 - y1);
        }
    }
    return result;
}

// Maps a device pixel region back to logical coordinates, rounding outwards.
QRegion mapToLogicalRegion(const QRegion &region, qreal dpr)
{
    if (qFuzzyCompare(dpr, 1.0)) {
        return region;
    }
    QRegion result;
    for (const QRect &rect : region) {
        const int left = qFloor(rect.left() / dpr);
        const int top = qFloor(rect.top() / dpr);
        const int right = qCeil((rect.x() + rect.width()) / dpr);
        const int bottom = qCeil((rect.y() + rect.height()) / dpr);
        result |= QRect(left, top, right - left, bottom - top);
    }
    return result;
}

// Maps a logical repaint region to device pixels, rounding outwards: painting
// one pixel too many only costs a little work, while missing one leaves stale
// content on screen.
QRegion mapToDeviceRegion(const QRegion &region, qreal dpr)
{
    if (qFuzzyCompare(dpr, 1.0)) {
        return region;
    }
    QRegion result;
    for (const QRect &rect : region) {
        const int left = qFloor(rect.left() * dpr);
        const int top = qFloor(rect.top() * dpr);
        const int right = qCeil((rect.x() + rect.width()) * dpr);
        const int bottom = qCeil((rect.y() + rect.height()) * dpr);
        result |= QRect(left, top, right - left, bottom - top);
    }
    return result;
}

} // namespace

//****************************************
// Scene
//****************************************

WorkspaceScene::WorkspaceScene(std::unique_ptr<ItemRenderer> renderer)
    : Scene(std::move(renderer))
{
}

WorkspaceScene::~WorkspaceScene()
{
}

void WorkspaceScene::initialize()
{
    connect(workspace(), &Workspace::stackingOrderChanged, this, &WorkspaceScene::addRepaintFull);
    // The expected presentation time is tracked per screen, so drop the entry together with the
    // output. Otherwise the map keeps growing on hotplug, and a recycled Output pointer would
    // inherit a stale timestamp.
    connect(workspace(), &Workspace::outputRemoved, this, [this](Output *output) {
        m_screenPresentTimestamps.remove(output);
    });

    setGeometry(workspace()->geometry());
    connect(workspace(), &Workspace::geometryChanged, this, [this]() {
        setGeometry(workspace()->geometry());
    });

    if (waylandServer()) {
        connect(waylandServer()->seat(), &KWaylandServer::SeatInterface::dragStarted, this, &WorkspaceScene::createDndIconItem);
        connect(waylandServer()->seat(), &KWaylandServer::SeatInterface::dragEnded, this, &WorkspaceScene::destroyDndIconItem);
    }
}

void WorkspaceScene::createDndIconItem()
{
    KWaylandServer::DragAndDropIcon *dragIcon = waylandServer()->seat()->dragIcon();
    if (!dragIcon) {
        return;
    }
    m_dndIcon = std::make_unique<DragAndDropIconItem>(dragIcon, this);
    if (waylandServer()->seat()->isDragPointer()) {
        // The drag icon surface is not a window, so WaylandWindow never sets its
        // fractional preferred scale. Without it the compositor advertises the
        // default 1.0, the client renders the icon buffer at 1x (blurry on a
        // fractional scale) and re-commits when it applies the scale, which also
        // accumulates the icon offset. Advertise the scale of the output under
        // the cursor instead.
        if (Output *output = workspace()->outputAt(waylandServer()->seat()->pointerPos())) {
            dragIcon->surface()->setPreferredScale(output->scale());
        }
    }
    if (waylandServer()->seat()->isDragPointer()) {
        m_dndIcon->setPosition(waylandServer()->seat()->pointerPos());
        connect(waylandServer()->seat(), &KWaylandServer::SeatInterface::pointerPosChanged, m_dndIcon.get(), [this]() {
            const QPointF pos = waylandServer()->seat()->pointerPos();
            m_dndIcon->setPosition(pos);
            // Keep in sync if the drag moves onto another output.
            if (KWaylandServer::DragAndDropIcon *dragIcon = waylandServer()->seat()->dragIcon()) {
                if (Output *output = workspace()->outputAt(pos)) {
                    dragIcon->surface()->setPreferredScale(output->scale());
                }
            }
        });
    } else if (waylandServer()->seat()->isDragTouch()) {
        m_dndIcon->setPosition(waylandServer()->seat()->firstTouchPointPosition());
        connect(waylandServer()->seat(), &KWaylandServer::SeatInterface::touchMoved, m_dndIcon.get(), [this]() {
            m_dndIcon->setPosition(waylandServer()->seat()->firstTouchPointPosition());
        });
    }
}

void WorkspaceScene::destroyDndIconItem()
{
    m_dndIcon.reset();
}

QRegion WorkspaceScene::damage() const
{
    return m_paintContext.damage;
}

static SurfaceItem *findTopMostSurface(SurfaceItem *item)
{
    const QList<Item *> children = item->childItems();
    if (children.isEmpty()) {
        return item;
    } else {
        return findTopMostSurface(static_cast<SurfaceItem *>(children.constLast()));
    }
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
            if (window->isOnOutput(painted_screen) && window->opacity() > 0) {
                if (!window->isClient() || !window->isFullScreen() || window->opacity() != 1.0) {
                    break;
                }
                if (!windowItem->surfaceItem()) {
                    break;
                }
                SurfaceItem *topMost = findTopMostSurface(windowItem->surfaceItem());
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

void WorkspaceScene::prePaint(SceneDelegate *delegate)
{
    printFPS(delegate);
    createStackingOrder();

    painted_delegate = delegate;
    if (kwinApp()->operationMode() == Application::OperationModeX11) {
        painted_screen = workspace()->outputs().constFirst();
        m_renderer->setRenderTargetRect(geometry());
        m_renderer->setRenderTargetScale(1);
    } else {
        painted_screen = painted_delegate->output();
        m_renderer->setRenderTargetRect(painted_screen->fractionalGeometry());
        m_renderer->setRenderTargetScale(painted_screen->scale());
    }
    if (workspace()) {
        workspace()->setCurrentPaintingScreen(painted_screen);
    }

    const RenderLoop *renderLoop = painted_screen->renderLoop();
    const std::chrono::milliseconds presentTime =
        std::chrono::duration_cast<std::chrono::milliseconds>(renderLoop->nextPresentationTimestamp());

    std::chrono::milliseconds &screenPresentTime = m_screenPresentTimestamps[painted_screen];
    if (Q_UNLIKELY(presentTime < screenPresentTime)) {
        qCDebug(KWIN_CORE,
                "Provided presentation timestamp is invalid: %lld (current: %lld)",
                static_cast<long long>(presentTime.count()),
                static_cast<long long>(screenPresentTime.count()));
    } else {
        screenPresentTime = presentTime;
    }
    // The effects get a timestamp that is monotonic across all screens, as they share their
    // animation state between screens and TimeLine::advance() aborts on a smaller value.
    if (presentTime > m_expectedPresentTimestamp) {
        m_expectedPresentTimestamp = presentTime;
    }

    // preparation step
    auto effectsImpl = static_cast<EffectsHandlerImpl *>(effects);
    effectsImpl->startPaint();

    ScreenPrePaintData prePaintData;
    prePaintData.mask = 0;
    prePaintData.screen = EffectScreenImpl::get(painted_screen);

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

    // After accumulating repaints from all children, check if any BackgroundEffectItem
    // child has an expanded region that intersects the accumulated damage. If so, extend
    // the damage to cover the full expanded sampling area. This breaks the pre-paint /
    // repaint dependency cycle where partial damage inside the blur region would not
    // trigger a repaint of the full sampling area.
    for (Item *childItem : childItems) {
        if (auto *bgItem = qobject_cast<BackgroundEffectItem *>(childItem)) {
            const QRegion expandedGlobal = bgItem->mapToGlobal(bgItem->expandedRegion());
            if (repaints->intersects(expandedGlobal)) {
                *repaints |= expandedGlobal;
            }
        }
    }
}

void WorkspaceScene::preparePaintGenericScreen()
{
    for (WindowItem *windowItem : std::as_const(stacking_order)) {
        resetRepaintsHelper(windowItem, painted_delegate);

        WindowPrePaintData data;
        data.mask = m_paintContext.mask;
        data.paint = infiniteRegion(); // no clipping, so doesn't really matter

        effects->prePaintWindow(windowItem->window()->effectWindow(), data, m_expectedPresentTimestamp);
        m_paintContext.phase2Data.append(Phase2Data{
            .item = windowItem,
            .region = infiniteRegion(),
            .deviceOpaqueRects = toDeviceRects(data.opaqueRects, m_renderer->renderTargetScale()),
            .mask = data.mask,
        });
    }

    m_paintContext.damage = m_renderer->renderTargetRect();
}

void WorkspaceScene::preparePaintSimpleScreen()
{
    for (WindowItem *windowItem : std::as_const(stacking_order)) {
        Window *window = windowItem->window();
        WindowPrePaintData data;
        data.mask = m_paintContext.mask;
        accumulateRepaints(windowItem, painted_delegate, &data.paint);

        // Clip out the decoration for opaque windows; the decoration is drawn in
        // the second pass. The claim is computed per output because the outputs
        // share the scene and may have different scales.
        const qreal dpr = m_renderer->renderTargetScale();
        QVector<QRectF> deviceOpaqueRects;
        if (window->opacity() == 1.0) {
            const SurfaceItem *surfaceItem = windowItem->surfaceItem();
            if (Q_LIKELY(surfaceItem)) {
                deviceOpaqueRects = opaqueRectsToDevice(surfaceItem->opaqueRects(), surfaceItem, dpr);
            }

            const DecorationItem *decorationItem = windowItem->decorationItem();
            if (decorationItem) {
                deviceOpaqueRects += opaqueRegionToDevice(decorationItem->opaque(), decorationItem, dpr);
            }
        }

        // The effects API also carries the claim without rounding, so an effect
        // that stops painting part of the window can narrow it exactly. The
        // rects are in logical coordinates, like opaque, but keep the fraction
        // that a whole-pixel region cannot express.
        data.opaqueRects = toLogicalRects(deviceOpaqueRects, dpr);
        data.opaque = toLogicalRegionInward(deviceOpaqueRects, dpr);
        effects->prePaintWindow(window->effectWindow(), data, m_expectedPresentTimestamp);

        // Take the claim back in the space the effects worked in, so no rounding
        // stands between what they dropped and what the culling uses.
        deviceOpaqueRects = toDeviceRects(data.opaqueRects, dpr);

        m_paintContext.phase2Data.append(Phase2Data{
            .item = windowItem,
            .region = data.paint,
            .deviceOpaqueRects = deviceOpaqueRects,
            .mask = data.mask,
        });
    }

    // The scene damage stays in logical coordinates, so the claim is resolved
    // here. Resolving it inward can only cause an extra repaint, never a stale
    // one.
    const qreal dpr = m_renderer->renderTargetScale();
    QRegion opaque;
    for (int i = m_paintContext.phase2Data.size() - 1; i >= 0; --i) {
        const auto &paintData = m_paintContext.phase2Data.at(i);
        m_paintContext.damage += paintData.region - opaque;
        if (!(paintData.mask & (PAINT_WINDOW_TRANSLUCENT | PAINT_WINDOW_TRANSFORMED))) {
            opaque += toLogicalRegionInward(paintData.deviceOpaqueRects, dpr);
        }
    }

    if (m_dndIcon) {
        accumulateRepaints(m_dndIcon.get(), painted_delegate, &m_paintContext.damage);
    }
}

void WorkspaceScene::postPaint()
{
    for (WindowItem *w : std::as_const(stacking_order)) {
        effects->postPaintWindow(w->window()->effectWindow());
    }

    effects->postPaintScreen();

    if (waylandServer()) {
        const std::chrono::milliseconds frameTime =
            std::chrono::duration_cast<std::chrono::milliseconds>(painted_screen->renderLoop()->lastPresentationTimestamp());

        for (WindowItem *windowItem : std::as_const(stacking_order)) {
            Window *window = windowItem->window();
            if (!window->isOnOutput(painted_screen)) {
                continue;
            }
            if (auto surface = window->surface()) {
                surface->frameRendered(frameTime.count());
            }
        }

        if (m_dndIcon) {
            m_dndIcon->frameRendered(frameTime.count());
        }
    }

    clearStackingOrder();
}

void WorkspaceScene::paint(RenderTarget *renderTarget, const QRegion &region)
{
    m_renderer->beginFrame(renderTarget);

    ScreenPaintData data(m_renderer->renderTargetProjectionMatrix(), EffectScreenImpl::get(painted_screen));
    effects->paintScreen(m_paintContext.mask, region, data);
    paintMirrorModeMirrors();
    m_paintScreenCount = 0;
    if (!effects->captureFrameGeneration()) {
        Q_EMIT frameRendered();
    }

    m_renderer->endFrame();
}

// the function that'll be eventually called by paintScreen() above
void WorkspaceScene::finalPaintScreen(int mask, const QRegion &region, ScreenPaintData &data)
{
    m_paintScreenCount++;
    if (mask & (PAINT_SCREEN_TRANSFORMED | PAINT_SCREEN_WITH_TRANSFORMED_WINDOWS)) {
        paintGenericScreen(mask, data);
    } else {
        paintSimpleScreen(mask, region);
    }
}

// The generic painting code that can handle even transformations.
// It simply paints bottom-to-top.
void WorkspaceScene::paintGenericScreen(int, const ScreenPaintData &)
{
    const bool skipBackground = m_paintContext.mask & PAINT_SCREEN_NO_BACKGROUND;
    if (!skipBackground && (m_paintContext.mask & PAINT_SCREEN_BACKGROUND_FIRST)) {
        if (m_paintScreenCount == 1) {
            m_renderer->renderBackground(infiniteRegion());
        }
    } else if (!skipBackground) {
        m_renderer->renderBackground(infiniteRegion());
    }

    for (const Phase2Data &paintData : std::as_const(m_paintContext.phase2Data)) {
        paintWindow(paintData.item, paintData.mask, paintData.region);
    }
}

// The optimized case without any transformations at all.
// It can paint only the requested region and can use clipping
// to reduce painting and improve performance.
void WorkspaceScene::paintSimpleScreen(int, const QRegion &logicalRegion)
{
    // The culling runs in device pixels because that is the space the opaque
    // claims are exact in; the result is mapped back to the logical coordinates
    // the renderer paints in.
    const qreal dpr = m_renderer->renderTargetScale();
    const QRegion region = mapToDeviceRegion(logicalRegion, dpr);

    // This is the occlusion culling pass. `visible` is the part of the repaint
    // that no window above the current one has covered yet.
    QRegion visible = region;
    for (int i = m_paintContext.phase2Data.size() - 1; i >= 0; --i) {
        Phase2Data *data = &m_paintContext.phase2Data[i];
        QRegion deviceRegion = visible;

        if (!(data->mask & PAINT_WINDOW_TRANSFORMED)) {
            deviceRegion &= mapToDeviceRegion(data->item->mapToGlobal(data->item->boundingRect()).toAlignedRect(), dpr);

            if (!(data->mask & PAINT_WINDOW_TRANSLUCENT)) {
                visible -= toDeviceRegionInward(data->deviceOpaqueRects);
            }
        }
        data->region = mapToLogicalRegion(deviceRegion, dpr);
    }

    if (!(m_paintContext.mask & PAINT_SCREEN_NO_BACKGROUND) && !visible.isEmpty()) {
        m_renderer->renderBackground(mapToLogicalRegion(visible, dpr));
    }

    for (const Phase2Data &paintData : std::as_const(m_paintContext.phase2Data)) {
        paintWindow(paintData.item, paintData.mask, paintData.region);
    }

    if (m_dndIcon) {
        const QRegion repaint = logicalRegion & m_dndIcon->mapToGlobal(m_dndIcon->boundingRect()).toRect();
        if (!repaint.isEmpty()) {
            m_renderer->renderItem(m_dndIcon.get(), 0, repaint, WindowPaintData(m_renderer->renderTargetProjectionMatrix()));
        }
    }
}

void WorkspaceScene::createStackingOrder()
{
    // Create a list of all windows in the stacking order
    QList<Window *> windows = workspace()->stackingOrder();

    // Move elevated windows to the top of the stacking order
    const QList<EffectWindow *> elevatedList = static_cast<EffectsHandlerImpl *>(effects)->elevatedWindows();
    for (EffectWindow *c : elevatedList) {
        Window *t = static_cast<EffectWindowImpl *>(c)->window();
        windows.removeAll(t);
        windows.append(t);
    }

    // Skip windows that are not yet ready for being painted and if screen is locked skip windows
    // that are neither lockscreen nor inputmethod windows.
    //
    // TODO? This cannot be used so carelessly - needs protections against broken clients, the
    // window should not get focus before it's displayed, handle unredirected windows properly and
    // so on.
    for (Window *window : std::as_const(windows)) {
        if (window->windowItem()->isVisible()) {
            stacking_order.append(window->windowItem());
        }
    }
}

void WorkspaceScene::clearStackingOrder()
{
    stacking_order.clear();
}

void WorkspaceScene::paintWindow(WindowItem *item, int mask, const QRegion &region)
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
    WindowPaintData data(m_renderer->renderTargetProjectionMatrix());
    effects->paintWindow(item->window()->effectWindow(), mask, region, data);
}

// the function that'll be eventually called by paintWindow() above
void WorkspaceScene::finalPaintWindow(EffectWindowImpl *w, int mask, const QRegion &region, WindowPaintData &data)
{
    effects->drawWindow(w, mask, region, data);
}

// will be eventually called from drawWindow()
void WorkspaceScene::finalDrawWindow(EffectWindowImpl *w, int mask, const QRegion &region, WindowPaintData &data)
{
    if (w->window() && !w->window()->isDeleted() && w->window()->firstComposite() == EventTrackingState::SendAddRepaintFull) {
        qCDebug(KWIN_CORE) << "FinalDrawWindow" << w->window()->resourceName() << w->window()->window();
        w->window()->setFirstComposite(EventTrackingState::SendFinalDrawWindow);
        QDBusMessage message = QDBusMessage::createSignal("/KWin", "org.kde.KWin", "timeToDisplay");
        QVariant timespanDBusMessage = w->window()->createTimespanDBusMessage(w->window()->constructTimeval(), 1000300008, "perform-paint");
        if (!timespanDBusMessage.isNull()) {
            message << timespanDBusMessage;
            QDBusConnection::sessionBus().send(message);
        }
    }
    m_renderer->renderItem(w->windowItem(), mask, region, data);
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

void WorkspaceScene::printFPS(SceneDelegate *delegate)
{
    if(workspace() && workspace()->isPrintKwinFps()) {
        bool contains = m_frames.contains(delegate);
        if (!contains) {
          m_frames[delegate] =0;
          m_fps_time[delegate] =0;
          m_fps[delegate] =0;
        }
        struct timeval tv;
        gettimeofday(&tv, NULL);
        uint32_t time = tv.tv_sec * 1000 + tv.tv_usec / 1000;
        uint32_t benchmark_interval = 5;
        if (m_frames[delegate] == 0)
            m_fps_time[delegate] = time;
        if (time - m_fps_time[delegate] > (benchmark_interval * 1000)) {
            uint32_t fps = (float) m_frames[delegate] / benchmark_interval;
            qDebug()<<"WorkspaceScene::printFPS SceneDelegate: " << delegate;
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

void WorkspaceScene::paintMirrorModeMirrors()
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
    const QMatrix4x4 projection = m_renderer->renderTargetProjectionMatrix();

    if (canMirror && !m_mirrorBackground) {
        QImage black(1, 1, QImage::Format_RGB32);
        black.fill(Qt::black);
        m_mirrorBackground = std::unique_ptr<ImageItem>(m_renderer->createImageItem(this));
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
            m_renderer->renderBackground(mirrorDamage);
            continue;
        }

        // Everything the policy leaves out stays black on the mirror output.
        m_mirrorBackground->setPosition(mirrorGeometry.topLeft());
        m_mirrorBackground->setSize(mirrorGeometry.size());
        m_renderer->renderItem(m_mirrorBackground.get(), PAINT_WINDOW_TRANSFORMED, mirrorDamage, WindowPaintData(projection));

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
            WindowPaintData data(projection);
            data.translate(offset.x(), offset.y());
            data.setScale(QVector3D(scale, scale, 1));
            // Same entry point as paintWindow(): effects (rounded corners, blur, dim,
            // animations) must also apply to the mirrored copy.
            if (EffectWindowImpl *w = item->window()->effectWindow()) {
                // BlurEffect refuses transformed windows unless this role is set, so
                // without it the mirrored window has no background blur at all.
                const QVariant forceBlur = w->data(WindowForceBlurRole);
                w->setData(WindowForceBlurRole, QVariant(true));
                effects->paintWindow(w, PAINT_WINDOW_TRANSFORMED, mirrorDamage, data);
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
            m_mirrorCursor = std::unique_ptr<ImageItem>(m_renderer->createImageItem(this));
        }
        m_mirrorCursor->setImage(image);
        // The mapped rect keeps the hotspot aligned with the primary pointer.
        const QRectF cursorRect = mirrorModeCursor->mirroredCursorRect(mirrorGeometry);
        m_mirrorCursor->setPosition(cursorRect.topLeft());
        m_mirrorCursor->setSize(cursorRect.size());
        const QRegion cursorRegion = QRegion(cursorRect.toAlignedRect()) & mirrorDamage;
        if (!cursorRegion.isEmpty()) {
            m_renderer->renderItem(m_mirrorCursor.get(), 0, cursorRegion, WindowPaintData(projection));
        }
    }
}

} // namespace
