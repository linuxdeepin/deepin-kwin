/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "windowoverlaycontrol.h"
#include "assetpaths.h"
#include "glpaintrenderer.h"
#include "hintcontrol.h"
#include "imageprovider.h"
#include "model/scenemodel.h"
#include "model/windowmetrics.h"
#include "outgoinglayer.h"
#include "windowiconcontrol.h"

namespace KWin
{

namespace
{
constexpr qreal kAlwaysTitleWidthRatio = 0.9;
}

WindowOverlayControl::WindowOverlayControl(QObject *parent)
    : GLControl(SceneLayer::Overlay, parent)
{
}

void WindowOverlayControl::setHoverOutlineColor(const QColor &color)
{
    if (!color.isValid()) {
        return;
    }
    m_hoverOutlineColor = color;
}

QColor WindowOverlayControl::defaultHoverOutlineColor()
{
    return QColor(0x00, 0x81, 0xff);
}

int WindowOverlayControl::buttonAt(const QPointF &pos, int &topIndex, int &closeIndex) const
{
    topIndex = closeIndex = -1;
    if (!m_layer) {
        return -1;
    }
    const qreal s = m_model ? m_model->osScale() : 1.0;
    const auto &nodes = m_layer->nodes();
    for (int i = 0; i < nodes.size(); ++i) {
        const WindowNode &n = nodes.at(i);
        if (n.retiring) {
            continue;
        }
        if (n.overlayOpacity() <= 0.5) {
            continue;
        }
        if (n.topButtonRect(s).contains(pos))
            topIndex = i;
        if (n.closeButtonRect(s).contains(pos))
            closeIndex = i;
    }
    return (topIndex >= 0 || closeIndex >= 0) ? qMax(topIndex, closeIndex) : -1;
}

bool WindowOverlayControl::hitTest(const QPointF &pos) const
{
    int t, c;
    return buttonAt(pos, t, c) >= 0;
}

void WindowOverlayControl::press(const QPointF &pos)
{
    buttonAt(pos, m_pressTop, m_pressClose);
}

void WindowOverlayControl::release(const QPointF &pos)
{
    int t, c;
    buttonAt(pos, t, c);
    if (m_pressTop >= 0 && t == m_pressTop) {
        Q_EMIT topClicked(m_pressTop);
    } else if (m_pressClose >= 0 && c == m_pressClose) {
        Q_EMIT closeClicked(m_pressClose);
    }
    m_pressTop = m_pressClose = -1;
}

void WindowOverlayControl::cancel()
{
    GLControl::cancel();
    m_pressTop = m_pressClose = -1;
}

QRectF WindowOverlayControl::retiringRect(const WindowNode &n) const
{
    return m_layer ? m_layer->paintedRect(n) : n.rect();
}

void WindowOverlayControl::paint(GLPaintContext &ctx, const SceneFrame &frame)
{
    const qreal fade = frame.enterProgress;
    if (!m_layer) {
        return;
    }
    auto &r = GLPaintRenderer::instance();
    const qreal s = m_model ? m_model->osScale() : 1.0;
    const QSize iconSize(qRound(kButtonIcon * s), qRound(kButtonIcon * s));
    const auto &nodes = m_layer->nodes();
    for (const WindowNode &n : nodes) {
        if (n.retiring && n.window && n.opacity() > 0.01
            && (!m_outgoing || !outgoingContainsWindow(*m_outgoing, n.window))) {
            ctx.drawEffectWindow(n.window, n.source, retiringRect(n), n.opacity() * fade);
        }
    }

    if (m_windowIconEnabled && !m_exitRequested && !m_alwaysShowTitles && m_provider && m_model) {
        const qreal scale = m_model->osScale();
        for (const WindowNode &n : nodes) {
            if (n.retiring && n.window
                && (!m_outgoing || !outgoingContainsWindow(*m_outgoing, n.window))) {
                drawWindowIcon(ctx, m_provider, n.window, retiringRect(n), n.opacity() * fade,
                               scale);
            }
        }
    }

    const int hoverCell = m_model ? m_model->hoverCell() : -1;
    if (hoverCell >= 0) {
        for (const WindowNode &n : nodes) {
            if (n.retiring || n.cellIndex != hoverCell) {
                continue;
            }
            const qreal alpha = n.overlayOpacity() * fade;
            if (alpha <= 0.01) {
                continue;
            }
            const QRectF painted = m_layer->paintedRect(n);
            const QRectF outline = n.overlayRect(s).translated(painted.topLeft() - n.rect().topLeft());
            const qreal radius = scaledCornerRadius(m_model ? cellCornerRadius(m_model->baseCells(), n.cellIndex, s) : 10.0 * s,
                                                   n.source.width(), n.rect().width())
                + kHoverOutlineExpand * s;
            r.drawColor(m_hoverOutlineColor, outline, radius, alpha, ctx.projection(), kHoverOutlineWidth * s);
        }
    }

    if (!m_provider) {
        return;
    }
    for (const WindowNode &n : nodes) {
        if (n.retiring) {
            continue;
        }
        const qreal alpha = n.overlayOpacity() * fade;
        if (alpha <= 0.01) {
            continue;
        }
        const bool pinned = ctx.isKeepAbove(n.window);
        const auto top = m_provider->textureFor(topIconPath(pinned), iconSize);
        const auto close = m_provider->textureFor(deleteIconPath(), iconSize);
        const QRectF topBtn = n.topButtonRect(s);
        const QRectF closeBtn = n.closeButtonRect(s);
        const QRectF topIcon = buttonIconRect(topBtn, s);
        const QRectF closeIcon = buttonIconRect(closeBtn, s);
        if (top.texture) {
            r.drawTexture(top.texture, topIcon, 0, alpha, ctx.projection());
        }
        if (close.texture) {
            r.drawTexture(close.texture, closeIcon, 0, alpha, ctx.projection());
        }
    }
    if (m_alwaysShowTitles && m_provider && m_model && !frame.bgSliding) {
        const QRectF titleBounds = m_model->layout().gridArea;
        GLPaintRenderer::ScissorScope scissor(ctx.globalRect(titleBounds), ctx.viewportSize.height());
        for (const WindowNode &n : m_layer->nodes()) {
            if (!n.window) {
                continue;
            }
            const qreal opacity = n.opacity() * fade;
            if (opacity <= 0.01) {
                continue;
            }
            const QRectF painted = m_layer->paintedRect(n);
            const QPointF anchor(painted.center().x(), painted.bottom() - kWindowInfoBottomCenterOffset * s);
            if (!painted.intersects(titleBounds) || !titleBounds.contains(anchor)) {
                continue;
            }
            const QString text = m_titleProvider ? m_titleProvider(n.window) : QString();
            HintControl::paintCapsule(ctx, *m_provider, text, anchor,
                                      qMin(painted.width() * kAlwaysTitleWidthRatio, titleBounds.width()),
                                      QRectF(), opacity);
        }
    }
}

}
