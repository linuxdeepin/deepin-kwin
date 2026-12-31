/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "data/workspacebarmetrics.h"
#include "data/workspacemodel.h"
#include "data/workspacesync.h"
#include "helpers.h"
#include "model/bardraglayout.h"
#include "model/barpredicates.h"
#include "model/imagepath.h"
#include "model/keynav.h"
#include "model/locksurface.h"
#include "model/pointerrouting.h"
#include "model/screenlayout.h"
#include "model/slideplan.h"
#include "model/wallpaperdata.h"
#include "model/windowgrid.h"
#include "model/windowgrouping.h"
#include "multitaskviewex.h"
#include "view/backgroundcontrol.h"
#include "view/dragghostcontrol.h"
#include "view/glpaintrenderer.h"
#include "view/hintcontrol.h"
#include "view/imageprovider.h"
#include "view/layers.h"
#include "view/textutils.h"
#include "view/windowcellcontrol.h"
#include "view/windowiconcontrol.h"
#include "view/windowoverlaycontrol.h"
#include "view/workspacebarcontrol.h"
#include "workspacemanager.h"

#include "effects.h"
#include "input.h"
#include "virtualdesktops.h"
#include "window.h"
#include "workspace.h"

#include <KGlobalAccel>
#include <KLocalizedString>

#include <QColor>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusInterface>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusReply>
#include <QDebug>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLoggingCategory>
#include <QMouseEvent>
#include <QRegion>
#include <QScreen>
#include <QStringList>
#include <QTimer>
#include <QUuid>
#include <QVariantMap>

#include <algorithm>

namespace KWin
{
namespace
{
constexpr qreal kWindowInfoCanvasMargin = 8.0;
constexpr int kKeyboardGrabRetryMs = 100;

QColor parseActiveColor(const QString &color)
{
    const QColor parsed(color);
    return parsed.isValid() ? parsed : WindowOverlayControl::defaultHoverOutlineColor();
}

QColor activeOutlineColor()
{
    return parseActiveColor(effectsEx ? effectsEx->getActiveColor() : QString());
}
}

void MultitaskViewExEffect::wireGlobalTimers()
{
    if (auto *primary = QGuiApplication::primaryScreen()) {
        connect(primary, &QScreen::logicalDotsPerInchChanged, this, [this]() {
            refreshOsScale();
        });
    }
    if (Workspace *ws = workspace()) {
        connect(ws, &Workspace::activeColorChanged, this, [this](const QString &color) {
            const QColor active = parseActiveColor(color);
            for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
                owned->scene->windowOverlay()->setHoverOutlineColor(active);
            }
            effects->addRepaintFull();
        });
        connect(ws, &Workspace::osRadiusChanged, this, [this]() {
            refreshWindowRadius();
            m_roles.refreshOriginalRoles();
            if (!m_running) {
                return;
            }
            bool hasRadius = false;
            qreal radius = 0.0;
            for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
                const qreal viewRadius = owned->model.cornerRadius();
                if (!hasRadius) {
                    radius = viewRadius;
                    hasRadius = true;
                }
                m_roles.apply(*owned);
                owned->scene->outgoingLayer().setCornerRadius(viewRadius);
            }
            if (hasRadius) {
                m_roles.applyRadius(radius);
            }
            effects->addRepaintFull();
        });
    }
    m_hoverSwitchTimer.setSingleShot(true);
    m_keyboardGrabRetryTimer.setInterval(kKeyboardGrabRetryMs);
    connect(&m_keyboardGrabRetryTimer, &QTimer::timeout, this, &MultitaskViewExEffect::tryGrabKeyboard);
    connect(&m_hoverSwitchTimer, &QTimer::timeout, this, [this]() {
        const int slot = m_hoverSwitchSlot;
        m_hoverSwitchSlot = -1;
        ScreenView *view = nullptr;
        for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
            if (owned->model.dragActive()) {
                view = owned.get();
                break;
            }
        }
        if (!m_running || !view) {
            return;
        }
        if (view->scene->workspaceBar()->slotAt(view->model.dragPos()) != slot) {
            return;
        }
        const int num = slot >= 0 ? workspaces()->numAt(slot) : 0;
        if (shouldSwitchDesktop(slot, workspaces()->currentNumber(), num)) {
            slideToDesktop(num);
        }
    });
}

void MultitaskViewExEffect::clearAddPresets()
{
    m_addWallpapers.clear();
}

void MultitaskViewExEffect::fillMissingAddPresets()
{
    if (!m_config || !m_wallpapers || !m_candidateWallpaper || !workspaces()) {
        return;
    }
    const auto screens = effects->screens();
    const QStringList names = m_addWallpapers.keys();
    for (const QString &name : names) {
        bool present = false;
        for (EffectScreen *screen : screens) {
            if (screen->name() == name) {
                present = true;
                break;
            }
        }
        if (!present) {
            m_addWallpapers.remove(name);
        }
    }
    const bool fixed = m_config->wallpaperPolicy() == WallpaperPolicy::Fixed;
    const int currentDesktop = workspaces()->currentNumber();
    for (EffectScreen *screen : screens) {
        if (fixed || !m_addWallpapers.contains(screen->name())) {
            m_addWallpapers.insert(screen->name(), m_candidateWallpaper->candidateFor(screen, currentDesktop));
        }
    }
}

void MultitaskViewExEffect::updateAddPreview(ScreenView &view, bool activate)
{
    EffectScreen *screen = view.model.screen();
    if (!screen || !m_config || !m_wallpapers || !m_candidateWallpaper || !workspaces()
        || !showAddButton(workspaces()->count(), m_config->maxWorkspaces())) {
        view.model.setBarPreview(false, QString());
        clearAddPresets();
        return;
    }
    m_addWallpapers.insert(screen->name(), m_candidateWallpaper->candidateFor(screen, workspaces()->currentNumber()));
    const QString uri = addPreviewFor(screen);
    if (uri.isEmpty()) {
        m_addWallpapers.remove(screen->name());
        view.model.setBarPreview(false, QString());
        return;
    }
    if (m_imgProvider) {
        m_imgProvider->predecode({uri}, barThumbSizeFor(view.model.layout().fullRect.size()));
    }
    if (activate) {
        view.model.setBarPreview(true, uri);
    }
}

void MultitaskViewExEffect::wireScreenView(ScreenView &view)
{
    GLScene *s = view.scene.get();
    s->background()->setImageProvider(m_imgProvider);
    s->workspaceBar()->setImageProvider(m_imgProvider);
    s->workspaceBar()->setDragTipText(i18n("Drag upwards to remove"));
    s->windowOverlay()->setImageProvider(m_imgProvider);
    s->windowOverlay()->setAlwaysShowTitles(m_config->windowTitleHintAlwaysVisible());
    s->windowOverlay()->setWindowTitleProvider([](EffectWindow *w) {
        return w ? TextUtils::effectiveText(w->caption(), w->windowClass()) : QString();
    });
    s->windowOverlay()->setHoverOutlineColor(activeOutlineColor());
    s->windowOverlay()->setWindowIconEnabled(m_config->showWindowIcon());
    s->windowIcons()->setImageProvider(m_imgProvider);
    s->windowIcons()->setEnabled(m_config->showWindowIcon());
    s->windowIcons()->setAlwaysShowTitles(m_config->windowTitleHintAlwaysVisible());
    s->windowIcons()->setExitRequested(m_exitRequested);
    s->windowOverlay()->setExitRequested(m_exitRequested);
    s->dragGhost()->setImageProvider(m_imgProvider);
    s->dragGhost()->setEnabled(m_config->showWindowIcon());
    s->dragGhost()->setAlwaysShowTitles(m_config->windowTitleHintAlwaysVisible());
    s->dragGhost()->setExitRequested(m_exitRequested);
    s->windowInfo()->setImageProvider(m_imgProvider);
    s->emptyHint()->setImageProvider(m_imgProvider);

    connect(view.scene->workspaceBar(), &WorkspaceBarControl::slotHoverChanged, view.scene.get(),
            [this](int slot) {
                effects->addRepaintFull();
                effects->defineCursor(slot >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
            });
    connect(view.scene->workspaceBar(), &WorkspaceBarControl::slotClicked, view.scene.get(), [this, &view](int slot) {
        const int num = workspaces()->numAt(slot);
        if (shouldExitDesktopOnClick(num, workspaces()->currentNumber(), view.scene->slideAnimating())) {
            requestExit();
            return;
        }
        slideToDesktop(num);
    });
    connect(view.scene->workspaceBar(), &WorkspaceBarControl::addClicked, view.scene.get(), [this, &view]() {
        m_pendingCommitPreview = true;
        addDesktop();
        updateAddPreview(view, false);
        effects->addRepaintFull();
    });
    connect(view.scene->workspaceBar(), &WorkspaceBarControl::deleteClicked, view.scene.get(), [this, &view](int slot) {
        if (workspaces()->count() <= 1) {
            return;
        }

        removeDesktop(workspaces()->numAt(slot));

        effects->addRepaintFull();
    });
    connect(view.scene->workspaceBar(), &WorkspaceBarControl::addHoverChanged, view.scene.get(), [this, &view](bool hovered) {
        if (hovered) {
            updateAddPreview(view, true);
        } else {
            view.model.setBarPreview(false, QString());
        }
        effects->addRepaintFull();
    });
    connect(view.scene->workspaceBar(), &WorkspaceBarControl::slotDragStarted, view.scene.get(), [this, &view](int slot, const QPointF &pressPos) {
        QVector<int> order;
        for (int i = 0; i < workspaces()->count(); ++i) {
            order << workspaces()->numAt(i);
        }
        const int id = order.value(slot, -1);
        if (id < 0) {
            return;
        }
        view.model.barDragModel().begin(order, id, slot, pressPos.x(), pressPos.y());
        m_dragView = &view;
        effects->defineCursor(Qt::ClosedHandCursor);
        effects->addRepaintFull();
    });
    connect(view.scene->workspaceBar(), &WorkspaceBarControl::slotDragMoved, view.scene.get(), [this, &view](const QPointF &pos) {
        if (!view.model.barDragModel().isActive()) {
            return;
        }
        view.model.barDragModel().movePointer(pos.x(), pos.y());
        effects->addRepaintFull();
    });
    connect(view.scene->workspaceBar(), &WorkspaceBarControl::slotDragFinished, view.scene.get(), [this, &view](const QPointF &pos) {
        Q_UNUSED(pos);
        finishBarDrag();
    });
    connect(view.scene->windowCells(), &WindowCellControl::cellClicked, view.scene.get(), [this, &view](int index) {
        if (index >= 0 && index < view.model.windows().size()) {
            if (EffectWindow *w = view.model.windows().value(index)) {
                m_selectedWindow = w;
                requestExit();
            }
        }
    });
    connect(view.scene->windowOverlay(), &WindowOverlayControl::closeClicked, view.scene.get(), [this, &view](int index) {
        if (EffectWindow *w = overlayWindowAt(view, index)) {
            w->closeWindow();
        }
    });
    connect(view.scene->windowOverlay(), &WindowOverlayControl::topClicked, view.scene.get(), [this, &view](int index) {
        if (EffectWindow *w = overlayWindowAt(view, index)) {
            if (auto *impl = static_cast<EffectWindowImpl *>(w)) {
                if (Window *win = impl->window()) {
                    win->setKeepAbove(!w->keepAbove());
                }
            }
            effects->activateWindow(w);
            effects->addRepaintFull();
        }
    });
    connect(view.scene->windowCells(), &WindowCellControl::cellDragStarted, view.scene.get(), [this, &view](int index) {
        WindowItem *dragItem = (index >= 0 && index < view.model.windows().size())
            ? view.model.windowItemFor(view.model.windows().value(index))
            : nullptr;
        if (dragItem) {
            view.model.setDraggedWindow(view.model.windows().value(index));
            view.model.beginDrag(view.model.baseCells().value(index));
            m_hoverSwitchTimer.stop();
            m_hoverSwitchSlot = -1;
            if (m_ghostView && m_ghostView != &view) {
                m_ghostView->scene->ghostLayer().clear();
            }
            view.model.setGhostReturning(false);
            const QRectF src = dragItem->source;
            view.scene->ghostLayer().setSource(view.model.draggedWindow(), src);
            const QRectF cell = view.model.baseCells().value(index);
            view.scene->ghostLayer().snap(cell, 0.6);
            m_ghostView = &view;
            view.model.setDragPlaceholder(index, true);
            if (m_views.clearHoverCells()) {
                effects->addRepaintFull();
            }
        }
    });
    connect(view.scene->windowCells(), &WindowCellControl::cellDragMoved, view.scene.get(), [this, &view](const QPointF &pos) {
        if (!view.model.draggedWindow()) {
            return;
        }
        const int srcIndex = m_views.index(&view);
        const int at = pointerScreen(m_views.screenRects(), -1, pos + view.model.origin());
        if (at < 0) {
            m_hoverSwitchTimer.stop();
            m_hoverSwitchSlot = -1;
            view.model.dragTo(pos);
            return;
        }
        view.model.dragTo(pos);
        const int hoverSlot = view.scene->workspaceBar()->slotAt(pos);
        if (hoverSlot != m_hoverSwitchSlot) {
            m_hoverSwitchSlot = hoverSlot;
            const int hoverNum = hoverSlot >= 0 ? workspaces()->numAt(hoverSlot) : 0;
            if (shouldSwitchDesktop(hoverSlot, workspaces()->currentNumber(), hoverNum)) {
                m_hoverSwitchTimer.start(kDragHoverSwitchMs);
            } else {
                m_hoverSwitchTimer.stop();
            }
        }
        const QRectF cell = view.model.dragCell();
        const qreal barBottom = view.model.layout().gridArea.y();
        const qreal itemW = view.model.metrics().workspaceWidth();
        const qreal itemH = view.model.metrics().workspaceHeight();
        QRectF target;
        const int ghostDur = resolveMs(m_config->motion(), kGhostSnapMs);
        int dur = ghostDur;
        const bool overEdge = pos.y() <= barBottom;
        if (overEdge) {
            const qreal k = dragGhostFitScale(cell, itemW * 0.5, itemH * 0.5);
            target = dragGhostRect(cell, pos, qMax<qreal>(0.02, k));
            dur = ghostDur;
        } else {
            const qreal k = dragGhostScale(pos.y(), barBottom);
            target = dragGhostRect(cell, pos, k);
        }
        ScreenView *ghostOwner = (at == srcIndex) ? &view : m_views.at(at);
        const QPointF shift = view.model.origin() - ghostOwner->model.origin();
        if (ghostOwner != m_ghostView) {
            QRectF prevGlobal;
            qreal prevOpacity = 0.0;
            if (m_ghostView) {
                prevGlobal = m_ghostView->scene->ghostLayer().rect().translated(m_ghostView->model.origin());
                prevOpacity = m_ghostView->scene->ghostLayer().opacity();
                m_ghostView->scene->ghostLayer().clear();
            }
            m_ghostView = ghostOwner;
            ghostOwner->model.setGhostReturning(false);
            const WindowItem *item = view.model.windowItemFor(view.model.draggedWindow());
            ghostOwner->scene->ghostLayer().setSource(view.model.draggedWindow(),
                                                      item ? item->source.translated(shift) : QRectF());
            if (!prevGlobal.isEmpty()) {
                ghostOwner->scene->ghostLayer().snap(prevGlobal.translated(-ghostOwner->model.origin()), prevOpacity);
            }
        }
        ghostOwner->scene->ghostLayer().setTarget(target.translated(shift), 0.6, dur, Easing::OutCubic);
        effects->addRepaintFull();
    });
    connect(view.scene->windowCells(), &WindowCellControl::cellDragFinished, view.scene.get(), [this, &view](const QPointF &pos) {
        if (!view.model.draggedWindow()) {
            m_hoverSwitchTimer.stop();
            m_hoverSwitchSlot = -1;
            view.model.endDrag();
            return;
        }
        m_hoverSwitchTimer.stop();
        m_hoverSwitchSlot = -1;
        const QPointF globalPos = pos + view.model.origin();
        const int slot = view.scene->workspaceBar()->slotAt(pos);
        const bool onAddArea = view.scene->workspaceBar()->buttonRect().contains(pos)
            || view.scene->workspaceBar()->addDropRect().contains(pos);
        const DropTarget target = dropTargetFor(slot, onAddArea,
                                                showAddButton(workspaces()->count(), m_config->maxWorkspaces()));
        bool movedAway = false;
        bool crossedScreen = false;
        if (target == DropTarget::DesktopItem) {
            const int num = workspaces()->numAt(slot);
            if (num > 0) {
                if (auto *impl = static_cast<EffectWindowImpl *>(view.model.draggedWindow())) {
                    if (Window *win = impl->window()) {
                        win->setDesktop(num);
                        movedAway = true;
                    }
                }
            }
        } else if (target == DropTarget::AddButton) {
            EffectWindow *moved = view.model.draggedWindow();
            addDesktop();
            if (moved) {
                const int newNum = int(VirtualDesktopManager::self()->count());
                if (auto *impl = static_cast<EffectWindowImpl *>(moved)) {
                    if (Window *win = impl->window()) {
                        win->setDesktop(newNum);
                        movedAway = true;
                    }
                }
            }
        } else if (const int screen = dropScreenTarget(m_views.screenRects(), m_views.index(&view), globalPos);
                   screen >= 0) {
            ScreenView *dropView = m_views.at(screen);
            EffectScreen *droppedOn = dropView->model.screen();
            const QPointF dropPos = globalPos - dropView->model.origin();
            const int dropSlot = dropView->scene->workspaceBar()->slotAt(dropPos);
            const bool dropOnAddArea = dropView->scene->workspaceBar()->buttonRect().contains(dropPos)
                || dropView->scene->workspaceBar()->addDropRect().contains(dropPos);
            const QRectF dropBar(0, dropView->model.layout().offY, dropView->model.layout().fullRect.width(),
                                 dropView->model.metrics().managerHeight());
            const DropTarget dropTarget = dropTargetFor(dropSlot, dropOnAddArea,
                                                        showAddButton(workspaces()->count(), m_config->maxWorkspaces()));
            EffectWindow *moved = view.model.draggedWindow();
            if (dropTarget == DropTarget::DesktopItem) {
                const int num = workspaces()->numAt(dropSlot);
                if (num > 0 && droppedOn && moved) {
                    if (auto *impl = static_cast<EffectWindowImpl *>(moved)) {
                        if (Window *win = impl->window()) {
                            effects->windowToScreen(moved, droppedOn);
                            win->setDesktop(num);
                            movedAway = true;
                            crossedScreen = true;
                        }
                    }
                }
            } else if (dropTarget == DropTarget::AddButton) {
                addDesktop();
                if (moved) {
                    const int newNum = int(VirtualDesktopManager::self()->count());
                    if (auto *impl = static_cast<EffectWindowImpl *>(moved)) {
                        if (Window *win = impl->window()) {
                            if (droppedOn) {
                                effects->windowToScreen(moved, droppedOn);
                            }
                            win->setDesktop(newNum);
                            movedAway = true;
                            crossedScreen = true;
                        }
                    }
                }
            } else if (!dropOnAddArea && !dropBar.contains(dropPos) && droppedOn) {
                effects->windowToScreen(moved, droppedOn);
                movedAway = true;
                crossedScreen = true;
            }
        }
        if (movedAway && view.model.draggedWindow()) {
            view.model.dropWindow(view.model.draggedWindow());
        }
        syncSessionItems();
        if (crossedScreen && m_ghostView && m_ghostView != &view) {
            view.scene->ghostLayer().clear();
            const GhostDrop drop = ghostDropBehavior(true, m_ghostView->scene->ghostLayer().rect(), QRectF());
            m_ghostView->scene->ghostLayer().setTarget(drop.rect, drop.opacity,
                                                       resolveMs(m_config->motion(), drop.durationMs),
                                                       Easing::OutCubic);
        } else {
            if (m_ghostView && m_ghostView != &view) {
                const QRectF prevGlobal = m_ghostView->scene->ghostLayer().rect().translated(m_ghostView->model.origin());
                const qreal prevOpacity = m_ghostView->scene->ghostLayer().opacity();
                m_ghostView->scene->ghostLayer().clear();
                m_ghostView = &view;
                const WindowItem *item = view.model.windowItemFor(view.model.draggedWindow());
                view.scene->ghostLayer().setSource(view.model.draggedWindow(), item ? item->source : QRectF());
                view.scene->ghostLayer().snap(prevGlobal.translated(-view.model.origin()), prevOpacity);
            } else if (!m_ghostView) {
                m_ghostView = &view;
            }
            const QRectF ghostNow = view.scene->ghostLayer().rect();
            const WindowNode *dragNode = view.scene->windowItemLayer().nodeFor(view.model.draggedWindow());
            const QRectF cell = dragNode && !dragNode->retiring ? dragNode->targetRect() : view.model.dragCell();
            const GhostDrop drop = ghostDropBehavior(movedAway, ghostNow, cell);
            view.scene->ghostLayer().setTarget(drop.rect, drop.opacity, resolveMs(m_config->motion(), drop.durationMs), Easing::OutCubic);
        }
        view.model.setGhostReturning(true);
        view.model.setDraggedWindow(nullptr);
        view.model.endDrag();
        effects->addRepaintFull();
    });
    connect(view.scene.get(), &GLScene::blankClicked, view.scene.get(), [this, &view]() {
        requestExit();
    });
}

ScreenView *MultitaskViewExEffect::ensureScreenView(EffectScreen *screen)
{
    ScreenView *view = m_views.ensure(screen);
    if (view) {
        view->model.setMaxWorkspaces(m_config->maxWorkspaces());
        view->model.setMotionOptions(m_config->motion());
        wireScreenView(*view);
    }
    return view;
}

void MultitaskViewExEffect::syncViews()
{
    const QList<EffectScreen *> screens = effects->screens();
    for (int i = m_views.count() - 1; i >= 0; --i) {
        ScreenView *view = m_views.at(i);
        if (!view || screens.contains(view->model.screen())) {
            continue;
        }
        if (m_dragView == view) {
            m_dragView = nullptr;
            if (m_running) {
                effects->defineCursor(Qt::ArrowCursor);
            }
        }
        if (m_ghostView == view) {
            m_ghostView = nullptr;
        }
        restoreWindowRoles();
        releaseBackground(*view);
        m_views.remove(view->model.screen());
    }
    for (EffectScreen *screen : screens) {
        if (screen && !m_views.find(screen)) {
            ensureScreenView(screen);
        }
    }
    if (m_running) {
        syncThumbPins();
    }
}

QVector<ScreenView *> MultitaskViewExEffect::paintTargetViews(const QRectF &renderTargetRect) const
{
    QVector<QRectF> rects;
    const auto &all = m_views.all();
    rects.reserve(int(all.size()));
    for (const std::unique_ptr<ScreenView> &owned : all) {
        rects.append(owned->model.layout().fullRect.translated(owned->model.origin()));
    }
    QVector<ScreenView *> out;
    for (int index : paintTargets(rects, renderTargetRect)) {
        out.append(all.at(size_t(index)).get());
    }
    return out;
}

void MultitaskViewExEffect::applyViewGeometry(ScreenView &view)
{
    const QRectF canvas(0, 0, view.model.layout().fullRect.width(), view.model.layout().fullRect.height());
    view.scene->background()->setGeometry(canvas);
    view.scene->workspaceBar()->setGeometry(canvas);
    view.scene->windowCells()->setGeometry(canvas);
    view.scene->windowCells()->setClipRect(view.model.layout().gridArea);
    view.scene->emptyHint()->setGeometry(view.model.layout().gridArea);
    view.scene->emptyHint()->setAnchor(view.model.layout().gridArea.center());
    const qreal margin = kWindowInfoCanvasMargin * view.model.osScale();
    view.scene->windowInfo()->setGeometry(canvas.adjusted(margin, margin, -margin, -margin));
}

ScreenView *MultitaskViewExEffect::viewAtGlobal(const QPointF &globalPos) const
{
    EffectScreen *screen = effects->screenAt(globalPos.toPoint());
    return screen ? m_views.find(screen) : nullptr;
}

bool MultitaskViewExEffect::inDockArea(const QPointF &pos) const
{
    ScreenView *view = viewAtGlobal(pos);
    return view && pointerBelongsToDock(view->model.dockAreas(), pos - view->model.origin());
}

void MultitaskViewExEffect::acquireBackground(const QString &uri)
{
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        acquireBackground(*owned, uri);
    }
}

void MultitaskViewExEffect::acquireBackground(ScreenView &view, const QString &uri)
{
    if (uri.isEmpty()) {
        releaseBackground(view);
        return;
    }
    const QSize bgSize = view.scene->background()->geometry().size().toSize();
    if (uri == view.acquiredBgUri && bgSize == view.acquiredBgSize) {
        return;
    }
    releaseBackground(view);
    if (m_imgProvider) {
        m_imgProvider->acquireTexture(uri, bgSize);
    }
    view.acquiredBgUri = uri;
    view.acquiredBgSize = bgSize;
}

void MultitaskViewExEffect::releaseBackground(ScreenView &view)
{
    if (view.acquiredBgUri.isEmpty()) {
        return;
    }
    if (m_imgProvider) {
        m_imgProvider->releaseTexture(view.acquiredBgUri, view.acquiredBgSize);
    }
    view.acquiredBgUri.clear();
    view.acquiredBgSize = QSize();
}

void MultitaskViewExEffect::syncSessionItems()
{
    auto *vds = VirtualDesktopManager::self();
    const int currentNum = vds && vds->currentDesktop() ? int(vds->currentDesktop()->x11DesktopNumber()) : 1;
    m_sessionDesktop = sessionBaseDesktop(m_sessionDesktop, currentNum);

    const QList<EffectScreen *> screens = effects->screens();
    QHash<EffectWindow *, int> openOrder;
    if (m_config->windowOrderByFirstOpened()) {
        const QList<Window *> clients = workspace()->allClientList();
        openOrder.reserve(clients.size());
        for (int i = 0; i < clients.size(); ++i) {
            if (EffectWindow *w = clients.at(i)->effectWindow()) {
                openOrder.insert(w, i);
            }
        }
    }
    QVector<EffectWindow *> candidates;
    QVector<int> candidateScreen;
    QHash<EffectScreen *, QVector<QRectF>> docks;
    for (EffectWindow *w : effects->stackingOrder()) {
        if (windowLayerOf(w->isDesktop(), w->isDock(), w->isNotification(), w->isOutline()) == WindowLayer::Dock) {
            docks[w->screen()].append(w->frameGeometry());
        }
        if (w->isDock() || w->isDesktop() || w->isNotification() || w->isOutline()
            || w->isSplash() || w->isSpecialWindow()
            || isDockPreviewWindowProperties(w->isManaged(), w->isTooltip()) || isScreenCaptureWindow(w)) {
            continue;
        }
        if (!w->isOnCurrentActivity()) {
            continue;
        }
        if (m_closing.contains(w)) {
            continue;
        }
        if (w->desktop() != currentNum) {
            continue;
        }
        const int si = screens.indexOf(w->screen());
        if (si < 0) {
            continue;
        }
        candidates.append(w);
        candidateScreen.append(si);
    }
    const QVector<QVector<int>> perScreen = groupIndicesByScreen(screens.size(), candidateScreen);

    QVector<EffectWindow *> sessionWins;
    sessionWins.reserve(candidates.size());
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        const int si = screens.indexOf(owned->model.screen());
        const QVector<int> &group = (si >= 0 && si < perScreen.size()) ? perScreen.at(si) : QVector<int>();
        QVector<EffectWindow *> wins;
        wins.reserve(group.size());
        for (int index : group) {
            wins.append(candidates.at(index));
        }
        wins = orderWindowsForGrid(wins, openOrder, m_config->windowOrderByFirstOpened());
        sessionWins += wins;
        syncScreenItems(*owned, wins, docks.value(owned->model.screen()));
    }
    for (auto it = m_gridMinimizeRefs.begin(); it != m_gridMinimizeRefs.end();) {
        if (!sessionWins.contains(it.key())) {
            it = m_gridMinimizeRefs.erase(it);
        } else {
            ++it;
        }
    }
    reconcileCaptureWindows();
}

void MultitaskViewExEffect::syncScreenItems(ScreenView &view, const QVector<EffectWindow *> &wins,
                                            const QVector<QRectF> &absDocks)
{
    const QRectF fullRect = effects->clientArea(MaximizeFullArea, view.model.screen(), m_sessionDesktop);
    const QRectF screenGeo = effects->clientArea(MaximizeArea, view.model.screen(), m_sessionDesktop);
    const QPointF origin = fullRect.topLeft();
    view.model.syncScreen(origin, screenGeo.size(), fullRect, screenGeo, absDocks);

    for (EffectWindow *w : wins) {
        if (w && !m_gridMinimizeRefs.contains(w)) {
            m_gridMinimizeRefs.insert(w, EffectWindowVisibleRef(w, EffectWindow::PAINT_DISABLED_BY_MINIMIZE));
        }
    }

    const QRectF gridArea = view.model.layout().gridArea;
    QVector<QSize> naturals;
    naturals.reserve(wins.size());
    for (EffectWindow *w : wins) {
        naturals.append(QSize(w->width(), w->height()));
    }
    qreal scaleH = 0;
    const QVector<QRectF> cells = layoutWindowGrid(naturals, gridArea, view.model.layout().fullRect.height(),
                                                   view.model.metrics().rowSpacingHeight(), view.model.metrics().spacingWidth(),
                                                   &scaleH);
    view.model.windows().clear();
    QVector<QRectF> sources;
    sources.reserve(wins.size());
    for (int i = 0; i < wins.size(); ++i) {
        EffectWindow *w = wins[i];
        sources.append(QRectF(w->x(), w->y(), w->width(), w->height()).translated(-origin));
        view.model.windows().append(w);
    }
    view.model.syncCellItems(cells, scaleH);
    m_roles.apply(view);
    view.model.syncWindows(view.model.windows(), sources);
    view.scene->syncWindowLayer();
    applyViewGeometry(view);
}

void MultitaskViewExEffect::refreshOsScale()
{
    const qreal s = effectsEx ? qreal(effectsEx->getOsScale()) : 1.0;
    if (qFuzzyCompare(s, m_osScale)) {
        return;
    }
    m_osScale = s;
    if (m_imgProvider) {
        effects->makeOpenGLContextCurrent();
        m_imgProvider->clearWindowIcons();
    }
    qCDebug(KWIN_MTVEX) << "osScale changed:" << s;
    effects->addRepaintFull();
}

void MultitaskViewExEffect::refreshWindowRadius()
{
    const qreal radius = effectsEx ? qreal(effectsEx->getOsRadius()) : 0.0;
    if (qFuzzyCompare(radius + 1.0, m_osRadius + 1.0)) {
        return;
    }
    m_osRadius = radius;
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        owned->model.setWindowRadius(radius);
    }
}

void MultitaskViewExEffect::setupSession()
{
    if (m_imgProvider) {
        effects->makeOpenGLContextCurrent();
        m_imgProvider->clearWindowIcons();
    }
    refreshOsScale();
    refreshWindowRadius();
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        owned->model.setOsScale(m_osScale);
        owned->model.setWindowRadius(m_osRadius);
    }
    syncSessionItems();
    syncBarModel();
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        applyViewGeometry(*owned);
    }
    if (m_imgProvider) {
        const QStringList allUris = m_wallpapers->allUris();
        const int currentNum = workspaces() ? workspaces()->currentNumber() : 1;
        for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
            const QSize bgSize = owned->scene->background()->geometry().size().toSize();
            const QSize thumbSize = barThumbSizeFor(owned->scene->background()->geometry().size());
            for (const QString &uri : allUris) {
                m_imgProvider->pin(uri, bgSize);
            }
            // The wallpaper on screen is needed right now; the rest only when the user slides to
            // it, so it warms up behind the current one instead of competing with the first frame.
            m_imgProvider->predecode({m_wallpapers->backgroundFor(currentNum, owned->model.screen())}, bgSize);
            m_imgProvider->predecode(allUris, bgSize);
            // The bar asks for the same thumbnails the warm-up decodes; a resolution change
            // produces a new size here, and this is the only place that produces it.
            m_imgProvider->predecode(allUris, thumbSize);
        }
    }
    const int currentNum = workspaces() ? workspaces()->currentNumber() : 1;
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        const QString wp = m_wallpapers->backgroundFor(currentNum, owned->model.screen());
        acquireBackground(*owned, wp);
        owned->model.backgroundItem().setWallpaper(wp);
    }
}

void MultitaskViewExEffect::endSessionVisibility()
{
    m_visibleRefs.clear();
    m_gridMinimizeRefs.clear();
}

void MultitaskViewExEffect::teardownSession()
{
    if (m_imgProvider) {
        const int currentNum = workspaces() ? workspaces()->currentNumber() : -1;
        for (const QString &uri : m_wallpapers->allUris(currentNum)) {
            for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
                m_imgProvider->unpin(uri, owned->scene->background()->geometry().size().toSize());
            }
        }
        m_trimPending = true;
    }
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        releaseBackground(*owned);
    }
    m_closing.clear();
    m_visibleRefs.clear();
    m_gridMinimizeRefs.clear();
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        // Tearing the session down returns the model to its initial state. Windows, the drag
        // session, the placeholder and the ghost all belong to the session that is ending, so
        // leaking any of them into the next one would hide a window behind its cell cover.
        owned->model.resetItems();
        owned->model.setHoverCell(-1);
    }
}

void MultitaskViewExEffect::slideToDesktop(int num, int fromOverride)
{
    const int from = (fromOverride > 0) ? fromOverride : workspaces()->currentNumber();
    if (num <= 0 || num == from) {
        return;
    }
    slideTo(num, from, num > from ? 1 : -1);
}

void MultitaskViewExEffect::slideTo(int num, int fromNum, int dir, const QString &outgoingWallpaper)
{
    if (num <= 0) {
        return;
    }
    const int slideDir = dir < 0 ? -1 : 1;
    m_views.clearHoverCells();
    m_inSlideTransition = true;
    QVector<SlideScreenInput> screens;
    screens.reserve(m_views.count());
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        screens.append(SlideScreenInput{owned->model.screen()->name(),
                                        owned->model.metrics().size().width()});
    }
    QVector<ScreenSlide> slides = composeSlide(screens, slideDir, m_wallpapers->wallpapers(), fromNum, num,
                                              toRealPath(QLatin1String(fallback_background_name)));
    if (!outgoingWallpaper.isEmpty()) {
        // 被删除的工作区已不在壁纸缓存里，离场壁纸由调用方在删除前捕获。
        for (ScreenSlide &slide : slides) {
            slide.fromWallpaper = outgoingWallpaper;
        }
    }
    for (int i = 0; i < slides.size(); ++i) {
        ScreenView *view = m_views.at(i);
        view->scene->startSlide(slides.at(i).fromWallpaper, slides.at(i).toWallpaper, slideDir);
        qCDebug(KWIN_MTVEX) << "slide to workspace" << num << "on screen" << screens.at(i).monitor
                            << "from" << slides.at(i).fromWallpaper << "to" << slides.at(i).toWallpaper
                            << "outgoing offset" << slides.at(i).outgoingOffset;
    }
    auto *vds = VirtualDesktopManager::self();
    if (vds) {
        if (VirtualDesktop *d = vds->desktopForX11Id(num)) {
            for (int i = 0; i < m_views.count(); ++i) {
                ScreenView *owned = m_views.at(i);
                if (!owned->scene->slideAnimating()) {
                    for (EffectWindow *w : owned->model.windows()) {
                        if (w) {
                            m_roles.restore(*w);
                        }
                    }
                    continue;
                }
                QVector<OutgoingWindowInput> wins;
                wins.reserve(owned->model.windowItems().size());
                for (const WindowItem &it : owned->model.windowItems()) {
                    if (it.retiring || !it.window) {
                        continue;
                    }
                    const WindowNode *n = owned->scene->windowItemLayer().nodeFor(it.window);
                    OutgoingWindowInput wi;
                    wi.window = it.window;
                    wi.source = it.source;
                    wi.cur = n ? n->rect() : it.source;
                    wi.op = n ? n->opacity() : 1.0;
                    wins.append(wi);
                }
                owned->scene->snapshotOutgoing(wins);
                for (const OutgoingGrid &snap : owned->scene->outgoingLayer().grids()) {
                    for (const OutgoingWindow &gw : snap.windows) {
                        EffectWindow *w = gw.window;
                        if (w && !m_visibleRefs.contains(w)) {
                            m_visibleRefs.insert(w, EffectWindowVisibleRef(w, EffectWindow::PAINT_DISABLED_BY_MINIMIZE | EffectWindow::PAINT_DISABLED_BY_DESKTOP));
                        }
                    }
                }
            }
            m_workspaces->switchToDesktop(d->id());
            for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
                if (owned->model.dragActive()) {
                    owned->model.setDragPlaceholder(-1, false);
                }
            }
            syncSessionItems();
            syncBarModel();
            for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
                const QString wp = m_wallpapers->backgroundFor(num, owned->model.screen());
                acquireBackground(*owned, wp);
                owned->model.backgroundItem().setWallpaper(wp);
            }
        } else {
        }
    }
    m_inSlideTransition = false;
    effects->addRepaintFull();
}

void MultitaskViewExEffect::slideByWheel(int wheelY)
{
    if (wheelY == 0) {
        return;
    }
    static QElapsedTimer wheelTimer;
    static bool wheelStarted = false;
    if (wheelStarted && wheelTimer.elapsed() < 400) {
        return;
    }
    if (!wheelStarted) {
        wheelTimer.start();
        wheelStarted = true;
    }
    const int count = workspaces()->count();
    const int cur = workspaces()->currentNumber();
    int target = (wheelY < 0) ? cur + 1 : cur - 1;
    if (target < 1) {
        target = count;
    }
    if (target > count) {
        target = 1;
    }
    slideToDesktop(target);
    wheelTimer.restart();
}

bool MultitaskViewExEffect::isLockScreenWindow(EffectWindow *w)
{
    if (!w) {
        return false;
    }
    LockSurfaceState state;
    state.kwinLockScreen = w->isLockScreen();
    state.ddeLockWindow = ddeLockWindowCaption(w->captionNormal()) || ddeLockWindowClass(w->windowClass());
    state.shown = w->isVisible();
    return lockSurfaceLocksSession(state);
}

bool MultitaskViewExEffect::sessionLocked() const
{
    const EffectWindowList stacking = effects->stackingOrder();
    for (EffectWindow *w : stacking) {
        if (isLockScreenWindow(w)) {
            return true;
        }
    }
    return false;
}

bool MultitaskViewExEffect::isScreenCaptureWindow(EffectWindow *w)
{
    if (!w) {
        return false;
    }
    const QString windowClass = w->windowClass();
    return windowClass == QLatin1String("deepin-screen-recorder deepin-screen-recorder")
        || windowClass == QLatin1String("deepin-screen-recorder");
}

bool MultitaskViewExEffect::isSystemNotificationWindow(EffectWindow *w)
{
    return w && (w->isNotification()
                 || w->windowClass() == QLatin1String("dde-osd dde-osd"));
}

bool MultitaskViewExEffect::isVisibleNotificationWindow(EffectWindow *w) const
{
    if (!isSystemNotificationWindow(w)) {
        return false;
    }
    auto *impl = static_cast<EffectWindowImpl *>(w);
    Window *window = impl ? impl->window() : nullptr;
    return window && !window->isDeleted() && !window->isHiddenInternal();
}

void MultitaskViewExEffect::resetOverlayState()
{
    m_captureWindowsHidden.clear();
    m_notificationHoverButtons = Qt::NoButton;
    m_notificationHoverPassthrough = false;
}

bool MultitaskViewExEffect::isCaptureWindowInputTransparent(EffectWindow *w)
{
    if (!w) {
        return false;
    }
    auto *impl = static_cast<EffectWindowImpl *>(w);
    Window *window = impl ? impl->window() : nullptr;
    if (!window) {
        return false;
    }
    const QRegion input = window->inputShape();
    if (input.isEmpty()) {
        return true;
    }
    const QRect bounds = input.boundingRect();
    return bounds.width() <= 1 && bounds.height() <= 1;
}

bool MultitaskViewExEffect::captureWindowsInputTransparent() const
{
    if (m_captureWindows.isEmpty()) {
        return false;
    }
    for (EffectWindow *w : m_captureWindows) {
        if (!isCaptureWindowInputTransparent(w)) {
            return false;
        }
    }
    return true;
}

void MultitaskViewExEffect::reconcileCaptureWindows()
{
    if (!m_running) {
        m_captureWindows.clear();
        resetOverlayState();
        m_captureInputSuspended = false;
        return;
    }
    const EffectWindowList stacking = effects->stackingOrder();
    QVector<EffectWindow *> windows;
    for (EffectWindow *w : stacking) {
        if (!isScreenCaptureWindow(w) || m_captureWindowsHidden.contains(w) || w->isDeleted()
            || w->isMinimized() || !w->isVisible() || !w->isOnCurrentDesktop() || !w->isOnCurrentActivity()) {
            continue;
        }
        windows.append(w);
    }
    m_captureWindows = windows;
    if (!m_captureWindows.isEmpty()) {
        if (captureWindowsInputTransparent()) {
            if (m_captureInputSuspended && !m_exitRequested) {
                resumeViewInputAfterCapture();
            }
        } else if (!m_captureInputSuspended) {
            suspendViewInputForCapture();
        }
    } else if (m_captureInputSuspended && !m_exitRequested) {
        resumeViewInputAfterCapture();
    }
    effects->addRepaintFull();
}

void MultitaskViewExEffect::suspendViewInputForCapture()
{
    m_captureInputSuspended = true;
    m_notificationHoverPassthrough = false;
    m_keyboardGrabRetryTimer.stop();
    m_keyboardGrabRetries = 0;
    if (m_hasKeyboardGrab) {
        effects->ungrabKeyboard();
        m_hasKeyboardGrab = false;
    }
    effects->stopMouseInterception(this);
    m_hoverSwitchTimer.stop();
    m_hoverSwitchSlot = -1;
    m_pointerHandoff = false;
    m_handoffLeaveScheduled = false;
    m_dockPressButton = Qt::NoButton;
    m_dockPressScreen = nullptr;
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        owned->model.setHoverCell(-1);
    }
    effects->addRepaintFull();
}

void MultitaskViewExEffect::resumeViewInputAfterCapture()
{
    m_captureInputSuspended = false;
    m_notificationHoverPassthrough = false;
    effects->startMouseInterception(this, Qt::PointingHandCursor);
    tryGrabKeyboard();
    m_pointerButtons = input()->qtButtonStates();
    updatePointerHandoff(effects->cursorPos(), m_pointerButtons);
    effects->addRepaintFull();
}

void MultitaskViewExEffect::onWindowAdded(EffectWindow *w)
{
    updatePointerHandoff(effects->cursorPos(), m_pointerButtons);
    if (isSystemNotificationWindow(w)) {
        if (m_running) {
            effects->addRepaintFull();
        }
        return;
    }
    if (isScreenCaptureWindow(w)) {
        m_captureWindowsHidden.remove(w);
        if (m_running) {
            reconcileCaptureWindows();
        }
        return;
    }
    if (!m_running) {
        return;
    }
    if (!isLockScreenWindow(w)) {
        return;
    }
    setRunning(false);
}

void MultitaskViewExEffect::onWindowShown(EffectWindow *w)
{
    updatePointerHandoff(effects->cursorPos(), m_pointerButtons);
    if (isSystemNotificationWindow(w)) {
        if (m_running) {
            effects->addRepaintFull();
        }
        return;
    }
    if (!isScreenCaptureWindow(w)) {
        return;
    }
    m_captureWindowsHidden.remove(w);
    if (m_running) {
        reconcileCaptureWindows();
    }
}

void MultitaskViewExEffect::onWindowHidden(EffectWindow *w)
{
    updatePointerHandoff(effects->cursorPos(), m_pointerButtons);
    if (isSystemNotificationWindow(w)) {
        if (m_running) {
            updateNotificationHover(effects->cursorPos());
            effects->addRepaintFull();
        }
        return;
    }
    if (!isScreenCaptureWindow(w)) {
        return;
    }
    m_captureWindowsHidden.insert(w);
    if (m_running) {
        reconcileCaptureWindows();
    }
}

void MultitaskViewExEffect::onWindowGeometryShapeChanged(EffectWindow *w, const QRectF &oldGeometry)
{
    Q_UNUSED(oldGeometry);
    if (!m_running || m_exitRequested || !isScreenCaptureWindow(w)) {
        return;
    }
    QTimer::singleShot(0, this, [this]() {
        if (m_running && !m_exitRequested) {
            reconcileCaptureWindows();
        }
    });
}

void MultitaskViewExEffect::clearGhostFor(EffectWindow *w)
{
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        if (owned->scene->ghostLayer().window() == w) {
            owned->scene->ghostLayer().clear();
            if (m_ghostView == owned.get()) {
                m_ghostView = nullptr;
            }
        }
    }
}

void MultitaskViewExEffect::onWindowClosed(EffectWindow *w)
{
    if (!w) {
        return;
    }
    updatePointerHandoff(effects->cursorPos(), m_pointerButtons);
    if (isSystemNotificationWindow(w)) {
        if (m_running) {
            updateNotificationHover(effects->cursorPos());
            effects->addRepaintFull();
        }
        return;
    }
    if (isScreenCaptureWindow(w)) {
        m_captureWindowsHidden.insert(w);
        if (m_running) {
            reconcileCaptureWindows();
        }
        return;
    }
    if (!m_running) {
        return;
    }
    if (m_closing.contains(w)) {
        return;
    }
    ScreenView *view = nullptr;
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        if (owned->model.windowItemFor(w)) {
            view = owned.get();
            break;
        }
    }
    if (!view) {
        return;
    }
    w->setData(WindowClosedGrabRole, QVariant::fromValue(static_cast<void *>(this)));
    ClosingWindow closing;
    closing.window = w;
    closing.deletedRef = EffectWindowDeletedRef(w);
    closing.visibleRef = EffectWindowVisibleRef(w, EffectWindow::PAINT_DISABLED_BY_DELETE);
    m_closing.insert(w, closing);
    EffectWindow *hovered = view->model.windows().value(view->model.hoverCell(), nullptr);
    view->model.windows().removeAll(w);
    if (view->model.draggedWindow() == w) {
        view->model.setDraggedWindow(nullptr);
    }
    if (m_selectedWindow == w) {
        m_selectedWindow = nullptr;
    }
    clearGhostFor(w);
    syncSessionItems();
    view->model.setHoverCell(view->model.windows().indexOf(hovered));
    view->scene->syncWindowLayer();
    effects->addRepaintFull();
}

void MultitaskViewExEffect::onWindowDeleted(EffectWindow *w)
{
    m_captureWindowsHidden.remove(w);
    clearGhostFor(w);
    reconcileCaptureWindows();
    updatePointerHandoff(effects->cursorPos(), m_pointerButtons);
    updateNotificationHover(effects->cursorPos());
    for (const std::unique_ptr<ScreenView> &owned : m_views.all()) {
        owned->model.dropWindow(w);
        owned->scene->outgoingLayer().removeWindow(w);
        EffectWindow *hovered = owned->model.windows().value(owned->model.hoverCell(), nullptr);
        if (owned->model.windows().removeAll(w) > 0) {
            if (owned->model.draggedWindow() == w) {
                owned->model.setDraggedWindow(nullptr);
            }
            owned->model.setHoverCell(owned->model.windows().indexOf(hovered));
            owned->scene->syncWindowLayer();
        }
    }
    m_closing.remove(w);
    if (w) {
        m_roles.forget(*w);
    }
}

}
