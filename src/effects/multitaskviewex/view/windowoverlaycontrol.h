/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "glcontrol.h"
#include "windowitemlayer.h"

#include <QColor>
#include <QString>
#include <QVector>

#include <functional>
#include <utility>

namespace KWin
{

class EffectWindow;
class ImageProvider;
class OutgoingLayer;

class WindowOverlayControl : public GLControl
{
    Q_OBJECT
public:
    /**
     * @brief Constructs the window overlay control.
     * @param parent Parent object.
     */
    explicit WindowOverlayControl(QObject *parent = nullptr);

    /**
     * @brief Sets the image provider used for button icons.
     * @param p Image provider.
     */
    void setImageProvider(ImageProvider *p)
    {
        m_provider = p;
    }

    /**
     * @brief Sets whether every window thumbnail always shows its own title.
     * @param enabled True to draw a title capsule for every window.
     */
    void setAlwaysShowTitles(bool enabled)
    {
        m_alwaysShowTitles = enabled;
    }

    /**
     * @brief Sets the callback used to resolve a window title.
     * @param provider Title provider; an empty function draws no titles.
     */
    void setWindowTitleProvider(std::function<QString(EffectWindow *)> provider)
    {
        m_titleProvider = std::move(provider);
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
     * @brief Sets whether retiring window icons are painted.
     * @param enabled Whether retiring window icons are painted.
     */
    void setWindowIconEnabled(bool enabled)
    {
        m_windowIconEnabled = enabled;
    }

    /**
     * @brief Tests whether retiring window icons are painted.
     * @return True when retiring window icons are painted.
     */
    bool windowIconEnabled() const
    {
        return m_windowIconEnabled;
    }

    /**
     * @brief Sets the color of the outline drawn around the hovered window.
     * @param color Outline color.
     */
    void setHoverOutlineColor(const QColor &color);

    /**
     * @brief Returns the outline color used when the active color is unavailable.
     * @return The fallback outline color.
     */
    static QColor defaultHoverOutlineColor();

    /**
     * @brief Sets the window item layer used to locate windows and buttons.
     * @param layer Window item layer.
     */
    void setWindowItemLayer(WindowItemLayer *layer)
    {
        m_layer = layer;
    }

    /**
     * @brief Sets the outgoing layer used to keep retiring icons on one path.
     * @param layer Outgoing layer.
     */
    void setOutgoingLayer(OutgoingLayer *layer)
    {
        m_outgoing = layer;
    }

    /**
     * @brief Attaches the scene model.
     * @param model Scene model.
     */
    void attachModel(SceneModel &model) override
    {
        m_model = &model;
    }

    /**
     * @brief Resolves which overlay button is under a point.
     * @param pos Point in screen coordinates.
     * @param topIndex Output window index for the top button, or -1.
     * @param closeIndex Output window index for the close button, or -1.
     * @return The hit button code, or 0 when none.
     */
    /**
     * @brief Returns the rect where a retiring window is painted this frame.
     * @param n Window node.
     * @return Painted rect, including the grid slide offset.
     */
    QRectF retiringRect(const WindowNode &n) const;

    int buttonAt(const QPointF &pos, int &topIndex, int &closeIndex) const;

    /**
     * @brief Tests whether a point hits an overlay button.
     * @param pos Point in screen coordinates.
     * @return True when a button is hit.
     */
    bool hitTest(const QPointF &pos) const override;

    /**
     * @brief Clears the pressed button indices.
     */
    void resetInput()
    {
        m_pressTop = m_pressClose = -1;
    }

    /**
     * @brief Tests whether there are overlay nodes to draw.
     * @return True when the layer has nodes.
     */
    bool hasItems() const
    {
        return m_layer && !m_layer->nodes().isEmpty();
    }

    /**
     * @brief Returns the top button index captured at press time.
     * @return The pressed top index, or -1 when none.
     */
    int pressTop() const
    {
        return m_pressTop;
    }

    /**
     * @brief Returns the close button index captured at press time.
     * @return The pressed close index, or -1 when none.
     */
    int pressClose() const
    {
        return m_pressClose;
    }

    /**
     * @brief Paints the window hover outline and overlay buttons.
     * @param ctx Paint context.
     * @param frame Current scene frame.
     */
    void paint(GLPaintContext &ctx, const SceneFrame &frame) override;

    /**
     * @brief Handles a press on an overlay button.
     * @param pos Press position.
     */
    void press(const QPointF &pos) override;

    /**
     * @brief Handles a release, resolving button clicks.
     * @param pos Release position.
     */
    void release(const QPointF &pos) override;

    /**
     * @brief Cancels the pending press without clicking an overlay button.
     */
    void cancel() override;

Q_SIGNALS:
    /**
     * @brief Emitted when a window's top button is clicked.
     * @param index Window cell index.
     */
    void topClicked(int index);

    /**
     * @brief Emitted when a window's close button is clicked.
     * @param index Window cell index.
     */
    void closeClicked(int index);

private:
    ImageProvider *m_provider = nullptr;
    WindowItemLayer *m_layer = nullptr;
    OutgoingLayer *m_outgoing = nullptr;
    SceneModel *m_model = nullptr;
    std::function<QString(EffectWindow *)> m_titleProvider;
    bool m_alwaysShowTitles = false;
    QColor m_hoverOutlineColor = defaultHoverOutlineColor();
    bool m_windowIconEnabled = false;
    bool m_exitRequested = false;
    int m_pressTop = -1;
    int m_pressClose = -1;
};

}
