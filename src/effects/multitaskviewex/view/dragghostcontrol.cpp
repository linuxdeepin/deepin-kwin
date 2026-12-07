/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "dragghostcontrol.h"
#include "model/scenemodel.h"
#include "windowiconcontrol.h"

namespace KWin
{

DragGhostControl::DragGhostControl(QObject *parent)
    : GLControl(SceneLayer::Ghost, parent)
{
}

void DragGhostControl::attachModel(SceneModel &model)
{
    m_model = &model;
}

void DragGhostControl::setImageProvider(ImageProvider *provider)
{
    m_provider = provider;
}

void DragGhostControl::setEnabled(bool enabled)
{
    m_enabled = enabled;
}

void DragGhostControl::paint(GLPaintContext &ctx, const SceneFrame &frame)
{
    Q_UNUSED(frame)
    if (!m_layer || !m_layer->active() || m_layer->rect().isEmpty()) {
        return;
    }
    ctx.drawEffectWindow(m_layer->window(), m_layer->sourceGeometry(), m_layer->rect(),
                         m_layer->opacity());
    if (!m_enabled || m_exitRequested || m_alwaysShowTitles || !m_provider || !m_model) {
        return;
    }
    drawWindowIcon(ctx, m_provider, m_layer->window(), m_layer->rect(), m_layer->opacity(),
                   m_model->osScale());
}

} // namespace KWin
