/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "glpaintrenderer.h"
#include "glscene.h"
#include "model/windowmetrics.h"
#include "windowcellcontrol.h"

#include <algorithm>
#include <limits>

namespace KWin
{

WindowCellControl::WindowCellControl(QObject *parent)
    : GLControl(SceneLayer::Cells, parent)
{
}

QRectF WindowCellControl::cellRect(int i) const
{
    if (!m_cellBase || i < 0 || i >= m_cellBase->size()) {
        return QRectF();
    }
    const qreal scroll = m_scene ? m_scene->gridScrollTarget() : 0.0;
    const qreal slideDx = m_scene ? m_scene->slideOffsetX() : 0.0;
    return m_cellBase->at(i).translated(slideDx, scroll);
}

QRectF WindowCellControl::nodeRect(int i) const
{
    if (!m_cellBase || i < 0 || i >= m_cellBase->size()) {
        return QRectF();
    }
    const int placeholder = m_model ? m_model->dragPlaceholder() : -1;
    if (m_windowLayer && i != placeholder) {
        const qreal slideDx = m_scene ? m_scene->slideOffsetX() : 0.0;
        for (const WindowNode &n : m_windowLayer->nodes()) {
            if (n.cellIndex == i && !n.retiring) {
                return n.rect().translated(slideDx, 0.0);
            }
        }
    }
    return cellRect(i);
}

QRectF WindowCellControl::coverRect(int i) const
{
    if (!m_cellBase || i < 0 || i >= m_cellBase->size()) {
        return QRectF();
    }
    return coverFor(nodeRect(i), m_model ? m_model->rowHeight() : 0.0);
}

qreal WindowCellControl::cellRadius(int i) const
{
    if (!m_cellBase || i < 0 || i >= m_cellBase->size()) {
        return 0.0;
    }
    return cellCornerRadius(*m_cellBase, i, m_model ? m_model->osScale() : 1.0);
}

int WindowCellControl::cellAt(const QPointF &pos) const
{
    const qreal s = m_model ? m_model->osScale() : 1.0;
    const auto containsButton = [this, s, &pos](int cell) {
        const QRectF anchor = nodeRect(cell);
        return windowTopButtonRect(anchor, s).contains(pos)
            || windowCloseButtonRect(anchor, s).contains(pos);
    };
    const int preferred = m_model ? m_model->hoverCell() : -1;
    if (preferred >= 0 && preferred < cellCount()
        && (cellRect(preferred).contains(pos) || containsButton(preferred))) {
        return preferred;
    }

    int bestCell = -1;
    qreal bestDistance = std::numeric_limits<qreal>::max();
    for (int i = 0; i < cellCount(); ++i) {
        const QRectF anchor = nodeRect(i);
        const QRectF buttons[] = {windowTopButtonRect(anchor, s),
                                  windowCloseButtonRect(anchor, s)};
        for (const QRectF &button : buttons) {
            if (!button.contains(pos)) {
                continue;
            }
            const QPointF delta = button.center() - pos;
            const qreal distance = delta.x() * delta.x() + delta.y() * delta.y();
            if (distance < bestDistance) {
                bestDistance = distance;
                bestCell = i;
            }
        }
    }
    if (bestCell >= 0) {
        return bestCell;
    }
    for (int i = 0; i < cellCount(); ++i) {
        if (cellRect(i).contains(pos)) {
            return i;
        }
    }
    return -1;
}

void WindowCellControl::paint(GLPaintContext &ctx, const SceneFrame &frame)
{
    const qreal fade = frame.enterProgress;
    auto &r = GLPaintRenderer::instance();
    const qreal s = m_model ? m_model->osScale() : 1.0;
    GLPaintRenderer::ScissorScope scissor(ctx.globalRect(m_clipRect), ctx.viewportSize.height());
    for (int i = 0; i < cellCount(); ++i) {
        if (!coverVisibleAt(i)) {
            continue;
        }
        const CoverVisual cv = coverVisual();
        r.drawColor(QColor(cv.r, cv.g, cv.b), coverRect(i), cellRadius(i), cv.opacity * fade, ctx.projection());
    }
    if (m_outgoing) {
        const CoverVisual cv = coverVisual();
        for (const OutgoingGrid &snap : m_outgoing->grids()) {
            for (int c = 0; c < snap.cells.size(); ++c) {
                const qreal radius = c < snap.cellRadii.size() ? snap.cellRadii[c] : 10.0 * s;
                r.drawColor(QColor(cv.r, cv.g, cv.b), snap.cells[c].rect(), radius, cv.opacity * fade, ctx.projection());
            }
        }
    }
}

void WindowCellControl::press(const QPointF &pos)
{
    m_pressed = true;
    m_dragging = false;
    m_pressCell = cellAt(pos);
    m_pressPos = pos;
}

void WindowCellControl::move(const QPointF &pos)
{
    if (dragExceeded(pos) && m_pressCell >= 0) {
        m_dragging = true;
        Q_EMIT cellDragStarted(m_pressCell);
    }
    if (m_dragging) {
        Q_EMIT cellDragMoved(pos);
    }
}

void WindowCellControl::release(const QPointF &pos)
{
    if (m_dragging) {
        Q_EMIT cellDragFinished(pos);
    } else if (m_pressCell >= 0) {
        Q_EMIT cellClicked(m_pressCell);
    }
    clearInputState();
    m_pressCell = -1;
}

void WindowCellControl::cancel()
{
    GLControl::cancel();
    m_pressCell = -1;
}

}
