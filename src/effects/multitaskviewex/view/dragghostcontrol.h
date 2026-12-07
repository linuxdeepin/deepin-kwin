/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "ghostlayer.h"
#include "glcontrol.h"

namespace KWin
{

class ImageProvider;

class DragGhostControl : public GLControl
{
    Q_OBJECT
public:
    /**
     * @brief Constructs the drag ghost control.
     * @param parent Parent object.
     */
    explicit DragGhostControl(QObject *parent = nullptr);

    /**
     * @brief Attaches the scene model.
     * @param model Scene model.
     */
    void attachModel(SceneModel &model) override;

    /**
     * @brief Sets the image provider used to rasterize application icons.
     * @param provider Image provider.
     */
    void setImageProvider(ImageProvider *provider);

    /**
     * @brief Enables or disables application icon painting on the ghost.
     * @param enabled Whether icons are painted.
     */
    void setEnabled(bool enabled);

    /**
     * @brief Sets whether titles are always visible and therefore take priority over icons.
     * @param enabled Whether titles are always visible.
     */
    void setAlwaysShowTitles(bool enabled)
    {
        m_alwaysShowTitles = enabled;
    }

    /**
     * @brief Sets whether the view is leaving.
     * @param requested Whether the exit animation has started.
     */
    void setExitRequested(bool requested)
    {
        m_exitRequested = requested;
    }

    /**
     * @brief Sets the ghost layer this control renders.
     * @param layer Ghost layer.
     */
    void setGhostLayer(GhostLayer *layer)
    {
        m_layer = layer;
    }

    /**
     * @brief Paints the drag ghost.
     * @param ctx Paint context.
     * @param frame Current scene frame.
     */
    void paint(GLPaintContext &ctx, const SceneFrame &frame) override;

private:
    ImageProvider *m_provider = nullptr;
    SceneModel *m_model = nullptr;
    GhostLayer *m_layer = nullptr;
    bool m_enabled = false;
    bool m_alwaysShowTitles = false;
    bool m_exitRequested = false;
};

}
