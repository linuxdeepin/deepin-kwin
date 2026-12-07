/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "glcontrol.h"
#include "windowicontarget.h"

#include <QPointF>
#include <QVector>

namespace KWin
{

class ImageProvider;
class OutgoingLayer;
class SceneModel;
class WindowItemLayer;
class EffectWindow;

/**
 * @brief Paints an application icon centered on a thumbnail's bottom edge.
 * @param ctx Paint context.
 * @param provider Image provider used to rasterize the icon.
 * @param window Window whose icon is painted.
 * @param thumbnail Thumbnail rectangle.
 * @param opacity Paint opacity.
 * @param osScale System scale factor.
 */
void drawWindowIcon(GLPaintContext &ctx, ImageProvider *provider, EffectWindow *window,
                    const QRectF &thumbnail, qreal opacity, qreal osScale);

/**
 * @brief Control that paints application icons centered on window thumbnail bottom edges.
 */
class WindowIconControl : public GLControl
{
    Q_OBJECT
public:
    /**
     * @brief Constructs the window icon control.
     * @param parent Parent object.
     */
    explicit WindowIconControl(QObject *parent = nullptr);

    /**
     * @brief Sets the image provider used to rasterize application icons.
     * @param provider Image provider.
     */
    void setImageProvider(ImageProvider *provider);

    /**
     * @brief Sets the window item layer used to locate thumbnails.
     * @param layer Window item layer.
     */
    void setWindowItemLayer(WindowItemLayer *layer);

    /**
     * @brief Sets the outgoing layer used to follow windows during a slide.
     * @param layer Outgoing layer.
     */
    void setOutgoingLayer(OutgoingLayer *layer);

    /**
     * @brief Sets whether the view is leaving.
     * @param requested Whether the exit animation has started.
     */
    void setExitRequested(bool requested);

    /**
     * @brief Enables or disables application icon painting.
     * @param enabled Whether icons are painted.
     */
    void setEnabled(bool enabled);

    /**
     * @brief Sets whether titles are always visible and therefore take priority over icons.
     * @param enabled Whether titles are always visible.
     */
    void setAlwaysShowTitles(bool enabled);

    /**
     * @brief Sets the window whose hover title is currently visible.
     * @param window Hovered window, or nullptr when no title is shown.
     */
    void setHoveredWindow(EffectWindow *window);

    /**
     * @brief Tests whether application icon painting is enabled.
     * @return True when icons are painted.
     */
    bool enabled() const
    {
        return m_enabled;
    }

    /**
     * @brief Attaches the scene model.
     * @param model Scene model.
     */
    void attachModel(SceneModel &model) override;

    /**
     * @brief Reports that icon controls never capture pointer input.
     * @param pos Point in screen coordinates.
     * @return Always false.
     */
    bool hitTest(const QPointF &pos) const override;

    /**
     * @brief Collects the windows whose application icon is painted this frame.
     * @return One target per window, in paint order; empty when no icon may be painted.
     */
    QVector<WindowIconTarget> iconTargets() const;

    /**
     * @brief Paints the application icons centered on their thumbnails.
     * @param ctx Paint context.
     * @param frame Current scene frame.
     */
    void paint(GLPaintContext &ctx, const SceneFrame &frame) override;

private:
    ImageProvider *m_provider = nullptr;
    WindowItemLayer *m_layer = nullptr;
    OutgoingLayer *m_outgoing = nullptr;
    SceneModel *m_model = nullptr;
    bool m_enabled = false;
    bool m_exitRequested = false;
    bool m_alwaysShowTitles = false;
    EffectWindow *m_hoveredWindow = nullptr;
};

} // namespace KWin
