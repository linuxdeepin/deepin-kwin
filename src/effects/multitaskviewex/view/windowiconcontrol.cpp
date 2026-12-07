/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "windowiconcontrol.h"
#include "glpaintrenderer.h"
#include "imageprovider.h"
#include "model/scenemodel.h"
#include "model/windowitem.h"
#include "outgoinglayer.h"
#include "windowitemlayer.h"

#include <QSize>
#include <QUuid>

namespace KWin
{

void drawWindowIcon(GLPaintContext &ctx, ImageProvider *provider, EffectWindow *window,
                    const QRectF &thumbnail, qreal opacity, qreal osScale)
{
    if (!provider || !window || thumbnail.isEmpty() || opacity <= 0.01) {
        return;
    }
    const QSize iconSize(qRound(kWindowIconSize * osScale), qRound(kWindowIconSize * osScale));
    if (iconSize.isEmpty()) {
        return;
    }
    const QUuid windowId = ctx.internalId(window);
    if (windowId.isNull()) {
        return;
    }
    const auto icon = provider->iconTexture(windowId.toString(), ctx.icon(window), iconSize,
                                            ctx.isDeleted(window));
    if (!icon.texture) {
        return;
    }
    GLPaintRenderer::instance().drawTexture(icon.texture, windowIconRect(thumbnail, osScale), 0.0,
                                            opacity, ctx.projection());
}

WindowIconControl::WindowIconControl(QObject *parent)
    : GLControl(SceneLayer::WindowIcons, parent)
{
}

void WindowIconControl::setImageProvider(ImageProvider *provider)
{
    m_provider = provider;
}

void WindowIconControl::setWindowItemLayer(WindowItemLayer *layer)
{
    m_layer = layer;
}

void WindowIconControl::setOutgoingLayer(OutgoingLayer *layer)
{
    m_outgoing = layer;
}

void WindowIconControl::setExitRequested(bool requested)
{
    m_exitRequested = requested;
}

void WindowIconControl::setEnabled(bool enabled)
{
    m_enabled = enabled;
}

void WindowIconControl::setAlwaysShowTitles(bool enabled)
{
    m_alwaysShowTitles = enabled;
}

void WindowIconControl::setHoveredWindow(EffectWindow *window)
{
    m_hoveredWindow = window;
}

void WindowIconControl::attachModel(SceneModel &model)
{
    m_model = &model;
}

bool WindowIconControl::hitTest(const QPointF &pos) const
{
    Q_UNUSED(pos)
    return false;
}

QVector<WindowIconTarget> WindowIconControl::iconTargets() const
{
    QVector<WindowIconTarget> targets;
    if (!m_enabled || !m_model || !m_layer || m_exitRequested || m_alwaysShowTitles) {
        return targets;
    }
    const int placeholder = m_model->dragPlaceholder();
    for (const WindowNode &node : m_layer->nodes()) {
        if (!node.window || node.retiring) {
            continue;
        }
        if (placeholder >= 0 && node.cellIndex == placeholder) {
            continue;
        }
        if (node.window == m_hoveredWindow) {
            continue;
        }
        targets.append(WindowIconTarget{node.window, m_layer->paintedRect(node), node.opacity()});
    }
    if (!m_outgoing) {
        return targets;
    }
    for (const OutgoingGrid &grid : m_outgoing->grids()) {
        for (const OutgoingWindow &window : grid.windows) {
            if (!window.window || window.window == m_hoveredWindow) {
                continue;
            }
            const WindowNode *node = m_layer->nodeFor(window.window);
            if (node && !node->retiring) {
                continue;
            }
            targets.append(WindowIconTarget{window.window, window.interp.rect(),
                                            window.interp.cur.opacity});
        }
    }
    return targets;
}

void WindowIconControl::paint(GLPaintContext &ctx, const SceneFrame &frame)
{
    Q_UNUSED(frame)
    if (!m_provider || !m_model) {
        return;
    }
    const qreal scale = m_model->osScale();
    const QVector<WindowIconTarget> targets = iconTargets();
    for (const WindowIconTarget &target : targets) {
        drawWindowIcon(ctx, m_provider, target.window, target.rect, target.opacity, scale);
    }
}

} // namespace KWin
