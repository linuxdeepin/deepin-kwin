/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2012 Filip Wieladek <wattos@gmail.com>
    SPDX-FileCopyrightText: 2016 Martin Gräßlin <mgraesslin@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include <kwineffects.h>
#include "core/renderviewport.h"
#include "core/rendertarget.h"

namespace KWin
{

class TouchEchoEffect
    : public Effect
{
    Q_OBJECT
public:
    TouchEchoEffect();
    ~TouchEchoEffect() override;
    void prePaintScreen(ScreenPrePaintData &data, std::chrono::milliseconds presentTime) override;
    void paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const QRegion &region, Output *screen) override;
    void postPaintScreen() override;
    bool isActive() const override;
    void touchDownNotify(qint32 id, const QPointF &pos, std::chrono::microseconds time) override;
    void touchMotionNotify(qint32 id, const QPointF &pos, std::chrono::microseconds time) override;
    void touchUpNotify(qint32 id, std::chrono::microseconds time) override;

private:
    inline void drawCircle(float alpha, float cx, float cy, float r);
    inline void paintScreenSetup(const RenderViewport &viewport, int mask, const QRegion &region);
    inline void paintScreenFinish();
    static inline qreal effectScaleFactor();

    void repaint();
    QPointF mapToDisplay(const QPointF &logicalPos) const;

    void drawCircleGl(float alpha, float cx, float cy, float r);
    void drawCircleQPainter(float alpha, float cx, float cy, float r);
    void paintScreenSetupGl(const RenderViewport &viewport);
    void paintScreenFinishGl();
    std::chrono::milliseconds currentTime() const;
    static constexpr float PointSize = 12.0;
    static constexpr float LineWidth = 1.0;
    static constexpr float PointAlpha = 0.2;
    static constexpr float OuterBorderAlpha = 0.08;
    static constexpr float InnerBorderAlpha = 0.30;
    static constexpr std::chrono::milliseconds PointLife = std::chrono::milliseconds(300);
    static inline const QColor CircleFillColor = QColor(232, 232, 232);
    static inline const QColor OuterBorderColor = QColor(0, 0, 0);
    static inline const QColor InnerBorderColor = QColor(255, 255, 255);

    struct TouchPoint
    {
        qint32 id;
        QPointF pos;
    };

    struct DyingTouchPoint
    {
        QPointF pos;
        std::chrono::milliseconds expiration;
    };

    QVector<TouchPoint> m_points;
    QVector<DyingTouchPoint> m_dyingPoints;
};

} // namespace
