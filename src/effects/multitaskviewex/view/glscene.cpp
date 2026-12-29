/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "backgroundcontrol.h"
#include "data/workspacebarmetrics.h"
#include "dragghostcontrol.h"
#include "glscene.h"
#include "model/bardraglayout.h"
#include "model/bardragmodel.h"
#include "windowcellcontrol.h"
#include "windowiconcontrol.h"
#include "workspacebarcontrol.h"

#include <algorithm>
#include <cmath>

namespace KWin
{

static MotionOptions motionOf(const SceneModel *model)
{
    return model ? model->motion() : MotionOptions{};
}

GLScene::GLScene(QObject *parent)
    : QObject(parent)
    , m_background(new BackgroundControl)
    , m_cells(new WindowCellControl)
    , m_emptyHint(new HintControl)
    , m_bar(new WorkspaceBarControl)
    , m_windowIcons(new WindowIconControl)
    , m_ghost(new DragGhostControl)
    , m_overlay(new WindowOverlayControl)
    , m_windowInfo(new HintControl)
{
    m_background->setParent(this);
    m_cells->setParent(this);
    m_emptyHint->setParent(this);
    m_overlay->setParent(this);
    m_windowInfo->setParent(this);
    m_bar->setParent(this);
    m_windowIcons->setParent(this);
    m_ghost->setParent(this);
}

void GLScene::setModel(SceneModel *model)
{
    m_model = model;
    if (!model) {
        return;
    }
    for (GLControl *c : renderQueue()) {
        c->attachModel(*model);
    }
    m_bar->setBarLayer(&m_barLayer);
    m_ghost->setGhostLayer(&m_ghostLayer);
    m_overlay->setWindowItemLayer(&m_windowItemLayer);
    m_overlay->setOutgoingLayer(&m_outgoingLayer);
    m_windowIcons->setWindowItemLayer(&m_windowItemLayer);
    m_windowIcons->setOutgoingLayer(&m_outgoingLayer);
    m_cells->setWindowItemLayer(&m_windowItemLayer);
    m_cells->setOutgoingLayer(&m_outgoingLayer);
    m_cells->setScene(this);
}

GLScene::~GLScene() = default;

std::vector<GLControl *> GLScene::renderQueue() const
{
    std::vector<GLControl *> queue = {m_background.get(), m_cells.get(), m_emptyHint.get(), m_windowInfo.get(), m_bar.get(), m_windowIcons.get(), m_overlay.get(), m_ghost.get()};
    std::sort(queue.begin(), queue.end(), [](GLControl *a, GLControl *b) {
        return a->z() < b->z();
    });
    return queue;
}

void GLScene::resetSession()
{
    if (m_model) {
        m_model->resetItems();
    }
    m_barLayer.clear();
    m_ghostLayer.clear();
    resetSlide();
    resetEnter();
    m_windowItemLayer.clear();
    m_outgoingLayer.clear();
    m_bar->resetInput();
    m_cells->resetInput();
    m_overlay->resetInput();
    m_pressedControl = nullptr;
    m_hoveredControl = nullptr;
}

void GLScene::paintLayer(GLPaintContext &ctx, SceneLayer layer)
{
    const SceneFrame frame = currentFrame();
    for (GLControl *c : renderQueue()) {
        if (c->layer() == layer) {
            c->paint(ctx, frame);
        }
    }
}

SceneFrame GLScene::currentFrame() const
{
    SceneFrame frame;
    frame.enterProgress = m_enterValue;
    frame.barOpacity = m_barOpacity;
    frame.barShiftY = m_model ? -m_model->metrics().workspaceHeight() * (1.0 - frame.enterProgress) : 0.0;
    frame.bgSliding = m_sliding;
    frame.bgSlideProgress = m_slide;
    frame.bgSlideFromUri = m_slideFromUri;
    frame.bgSlideToUri = m_slideToUri;
    frame.bgSlideDir = m_slideDir;
    return frame;
}

GLControl *GLScene::hitTest(const QPointF &pos) const
{
    auto queue = renderQueue();
    for (auto it = queue.rbegin(); it != queue.rend(); ++it) {
        GLControl *c = *it;
        if (c->hitTest(pos)) {
            return c;
        }
    }
    return nullptr;
}

void GLScene::dispatchPress(const QPointF &pos)
{
    GLControl *c = hitTest(pos);
    m_pressPos = pos;
    m_pressedControl = c;
    if (c) {
        c->press(pos);
    }
}

void GLScene::dispatchMove(const QPointF &pos)
{
    if (m_pressedControl) {
        m_pressedControl->move(pos);
        return;
    }
    GLControl *c = hitTest(pos);
    if (c != m_hoveredControl) {
        if (m_hoveredControl) {
            m_hoveredControl->move(pos);
        }
        m_hoveredControl = c;
    }
    if (c) {
        c->move(pos);
    }
}

void GLScene::dispatchRelease(const QPointF &pos)
{
    if (m_pressedControl) {
        m_pressedControl->release(pos);
        m_pressedControl = nullptr;
        return;
    }
    if (!hitTest(pos)) {
        Q_EMIT blankClicked();
    }
}

bool GLScene::advance(int dtMs)
{
    if (m_enterAnim.running()) {
        m_enterAnim.advance(dtMs);
        m_enterValue = m_enterFrom + (m_enterTo - m_enterFrom) * m_enterAnim.value();
        if (m_enterAnim.done()) {
            m_enterValue = m_enterTo;
        }
    }
    if (m_barEnterAnim.running()) {
        m_barEnterAnim.advance(dtMs);
        m_barOpacity = m_barEnterFrom + (m_barEnterTo - m_barEnterFrom) * m_barEnterAnim.value();
        if (m_barEnterAnim.done()) {
            m_barOpacity = m_barEnterTo;
        }
    }
    if (m_model) {
        m_barLayer.advance(dtMs);
        m_ghostLayer.advance(dtMs);
        m_windowItemLayer.advance(dtMs);
        if (m_slideAnim.running()) {
            m_slideAnim.advance(dtMs);
            m_slide = m_slideFrom + (1.0 - m_slideFrom) * m_slideAnim.value();
            if (m_slideAnim.done()) {
                m_slide = 1.0;
                m_sliding = false;
            }
        }
        m_outgoingLayer.advance(dtMs);
        syncSlideOffset();
    }
    return animating();
}

void GLScene::startSlide(const QString &fromUri, const QString &toUri, int dir)
{
    m_sliding = true;
    m_slideFromUri = fromUri;
    m_slideToUri = toUri;
    m_slideDir = dir;
    m_slideFrom = 0.0;
    m_slide = 0.0;
    const MotionOptions motion = motionOf(m_model);
    // The whole slide - the grid that enters and the grid that leaves - is one motion, so its
    // duration is published once and every participant reads it instead of repeating the value.
    m_slideDurationMs = resolveMs(motion, motion.workspaceMoveDurationMs);
    if (m_slideDurationMs <= 0) {
        m_slideAnim.reset();
        m_slide = 1.0;
        m_sliding = false;
        syncSlideOffset();
        return;
    }
    m_slideAnim.configure(m_slideDurationMs, Easing::OutCubic);
    m_slideAnim.start();
    syncSlideOffset();
}

void GLScene::resetSlide()
{
    m_slideAnim.reset();
    m_sliding = false;
    m_slideFrom = 1.0;
    m_slide = 1.0;
    syncSlideOffset();
}

qreal GLScene::slideOffsetX() const
{
    return m_windowItemLayer.slideOffsets().incoming;
}

qreal GLScene::slideOutgoingDx() const
{
    return m_windowItemLayer.slideOffsets().outgoing;
}

int GLScene::slideDurationMs() const
{
    return m_slideDurationMs;
}

void GLScene::snapshotOutgoing(const QVector<OutgoingWindowInput> &wins)
{
    if (!m_model) {
        return;
    }
    // The snapshot starts one canvas width away from the incoming grid, on the side the slide
    // pushes it to, and travels for exactly as long as the slide lasts: one motion, one clock.
    const qreal canvasWidth = m_model->layout().fullRect.width();
    m_outgoingLayer.snapshot(m_slideDir * canvasWidth, wins, m_model->cellBase(), m_model->rowHeight(),
                             m_model->osScale(), m_slideDurationMs);
}

void GLScene::syncSlideOffset()
{
    m_windowItemLayer.setSlideOffsets({gridSlideDx(), gridOutgoingDx()});
}

qreal GLScene::gridSlideDx() const
{
    if (!m_sliding || !m_model) {
        return 0.0;
    }
    const qreal progress = qBound(qreal(0.0), m_slide, qreal(1.0));
    return std::round(m_slideDir * m_model->layout().fullRect.width() * (1.0 - progress));
}

qreal GLScene::gridOutgoingDx() const
{
    // The outgoing grid is the mirror of the incoming one: over the whole slide both travel one
    // canvas width, in opposite directions, so they stay exactly one canvas apart in every frame.
    if (!m_sliding || !m_model) {
        return 0.0;
    }
    return gridSlideDx() - m_slideDir * m_model->layout().fullRect.width();
}

GLScene::WindowPaintGeometry GLScene::windowPaintGeometry(EffectWindow *w) const
{
    WindowPaintGeometry geometry;
    if (!w) {
        return geometry;
    }
    if (const WindowNode *node = m_windowItemLayer.nodeFor(w)) {
        if (!node->retiring) {
            if (node->opacity() <= 0.01) {
                return geometry;
            }
            geometry.visible = true;
            geometry.source = node->source;
            geometry.painted = m_windowItemLayer.paintedRect(*node);
            geometry.opacity = node->opacity();
            return geometry;
        }
        // A retiring node belongs to the workspace that is leaving, and the snapshot below
        // owns that grid's geometry: falling through keeps the window travelling with its
        // grid instead of dropping it for the frames it is still on screen.
    }
    // A window of the workspace that is leaving has no node any more: it is painted from the
    // snapshot taken when the slide started, so it keeps travelling with that grid.
    for (const OutgoingGrid &grid : m_outgoingLayer.grids()) {
        for (const OutgoingWindow &window : grid.windows) {
            if (window.window != w || window.interp.cur.opacity <= 0.01) {
                continue;
            }
            geometry.visible = true;
            geometry.source = window.source;
            geometry.painted = window.interp.rect();
            geometry.opacity = window.interp.cur.opacity;
            return geometry;
        }
    }
    return geometry;
}

void GLScene::setEntered(bool entered)
{
    m_entered = entered;
    if (!entered && m_model) {
        cancelPress();
        m_model->cancelDrag();
        m_ghostLayer.clear();
    }
    const qreal to = entered ? 1.0 : 0.0;
    if (qFuzzyCompare(m_enterValue, to)) {
        m_barEnterAnim.reset();
        m_barOpacity = to;
        return;
    }
    m_enterFrom = m_enterValue;
    m_enterTo = to;
    const MotionOptions motion = motionOf(m_model);
    const int enterMs = int(resolveMs(motion, motion.viewEnterDurationMs) * qAbs(to - m_enterValue));
    if (enterMs <= 0) {
        m_enterFrom = to;
        m_enterValue = to;
        m_enterAnim.reset();
        m_barEnterFrom = to;
        m_barEnterTo = to;
        m_barOpacity = to;
        m_barEnterAnim.reset();
        return;
    }
    m_enterAnim.configure(enterMs, Easing::OutQuint);
    m_enterAnim.start();

    const qreal barDistance = entered ? qAbs(to - m_barOpacity) : qAbs(to - m_enterValue);
    const int barDurationMs = entered ? kBarEnterFadeMs : motion.viewEnterDurationMs;
    const int barTimelineMs = int(resolveMs(motion, barDurationMs) * barDistance);
    m_barEnterFrom = m_barOpacity;
    m_barEnterTo = to;
    if (barTimelineMs > 0) {
        m_barEnterAnim.configure(barTimelineMs, Easing::OutQuint);
        m_barEnterAnim.start();
    } else {
        m_barEnterAnim.reset();
        m_barOpacity = to;
    }
}

void GLScene::resetEnter()
{
    m_enterAnim.reset();
    m_enterValue = 0.0;
    m_entered = false;
    m_barEnterAnim.reset();
    m_barOpacity = 0.0;
}

int GLScene::windowAnimDuration() const
{
    const MotionOptions motion = motionOf(m_model);
    if (m_enterAnim.running()) {
        return resolveMs(motion, motion.windowChangeDurationMs);
    }
    if (m_model && m_model->dragPlaceholder() >= 0) {
        return resolveMs(motion, motion.windowChangeDurationMs);
    }
    return resolveMs(motion, kWindowQuickMs);
}

bool GLScene::scrollBarBy(qreal delta, qreal viewportWidth)
{
    if (!m_model) {
        return false;
    }
    const qreal content = m_model->metrics().contentWidth(m_model->barItems().size());
    const qreal maxScroll = barMaxScroll(content, viewportWidth);
    const qreal next = qBound<qreal>(0.0, m_barScrollOffset + delta, maxScroll);
    if (qFuzzyCompare(next, m_barScrollOffset)) {
        return false;
    }
    m_barScrollOffset = next;
    return true;
}

void GLScene::syncBarLayer(const QVector<int> &order, int currentNum, int hoveredSlot)
{
    if (!m_model) {
        return;
    }
    const auto &items = m_model->barItems();
    const BarItem *preview = m_model->barPreviewItem();
    const bool dragActive = m_model->barDragModel().isActive();
    const MotionOptions motion = motionOf(m_model);
    const int dur = dragActive ? resolveMs(motion, kBarReorderDragMs)
                               : resolveMs(motion, motion.workspaceMoveDurationMs);
    const Easing ease = Easing::InOutCubic;
    BarLayer::LayoutInput in;
    in.drag = &m_model->barDragModel();
    in.metrics = &m_model->metrics();
    in.order = &order;
    in.currentNum = currentNum;
    in.hoveredSlot = hoveredSlot;
    in.origin = QPointF(m_model->layout().offX, m_model->layout().offY);
    in.canvasWidth = m_model->layout().fullRect.width();
    in.scrollOffset = m_barScrollOffset;
    in.previewActive = m_model->barPreviewActive();
    in.dropRaiseKey = m_model->barDropRaiseKey();
    in.ghostFadeMs = resolveMs(motion, kBarReorderDragMs);
    m_barLayer.apply(items, preview, dur, ease, dragActive, in);
}

void GLScene::syncWindowLayer()
{
    if (!m_model) {
        return;
    }
    const Easing ease = entered() ? Easing::OutCubic : Easing::OutQuint;
    WindowItemLayer::AlignInput in;
    in.cellBase = &m_model->cellBase();
    in.scrollOffset = m_gridScrollTarget;
    in.hoveredIndex = m_model->dragActive() ? -1 : m_model->hoverCell();
    in.entered = entered();
    in.placeholderCell = m_model->dragPlaceholder();
    const MotionOptions motion = motionOf(m_model);
    in.retireMs = resolveMs(motion, motion.windowChangeDurationMs);
    in.overlayMs = resolveMs(motion, kOverlayFadeMs);
    m_windowItemLayer.apply(m_model->windowItems(), windowAnimDuration(), ease, in);
}

void GLScene::finishAnimations()
{
    if (m_enterAnim.running()) {
        m_enterValue = m_enterTo;
        m_enterAnim.reset();
    }
    if (m_barEnterAnim.running()) {
        m_barOpacity = m_barEnterTo;
        m_barEnterAnim.reset();
    }
    if (m_slideAnim.running()) {
        m_slide = 1.0;
        m_sliding = false;
        m_slideAnim.reset();
        syncSlideOffset();
    }
    m_barLayer.finish();
    m_ghostLayer.finish();
    m_windowItemLayer.finish();
    m_outgoingLayer.clear();
}

bool GLScene::animating() const
{
    return m_barLayer.animating()
        || m_ghostLayer.animating()
        || m_outgoingLayer.animating()
        || m_windowItemLayer.animating()
        || m_slideAnim.running()
        || m_enterAnim.running()
        || m_barEnterAnim.running();
}

bool GLScene::hasPressedControl() const
{
    return m_pressedControl != nullptr;
}

void GLScene::cancelPress()
{
    if (!m_pressedControl) {
        return;
    }
    m_pressedControl->cancel();
    m_pressedControl = nullptr;
}

void GLScene::finishGhostReturn()
{
    const int cell = m_model ? m_model->dragPlaceholder() : -1;
    m_ghostLayer.clear();
    if (m_model) {
        m_model->finishGhostReturn();
    }
    m_windowItemLayer.snapCellVisible(cell);
}

}
