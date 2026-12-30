// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <kwineffects.h>

#include <QColor>
#include <QHash>
#include <QRegion>

namespace KWin
{

class ShowDamageEffect : public Effect
{
    Q_OBJECT

public:
    ShowDamageEffect();

    void paintWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const QRegion &region, WindowPaintData &data) override;
    void paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const QRegion &region, Output *screen) override;
    void postPaintScreen() override;

    bool isActive() const override;

private Q_SLOTS:
    void toggle();

private:
    using RecordMap = QHash<EffectWindow *, QRegion>;

    void collectWindowDamage(EffectWindow *w, const QRegion &paintRegion);
    QRegion paintedRegion(const RecordMap &records, qreal scale) const;
    QRegion coveredRegion(EffectWindow *w, qreal scale, const EffectWindowList &order) const;
    static QRegion mapThroughTransform(const QRegion &region, const QPointF &origin, const QMatrix4x4 &matrix, qreal scale);
    void paintGL(const QMatrix4x4 &projection, qreal scale, const QRegion &region, const QColor &color);
    void paintQPainter(const QRegion &region, const QColor &color);

    bool m_active = false;
    // The overlay shows the damage of the current frame only: paintScreen() asks for one repaint
    // of exactly the area it covered right after drawing it, so that repaint runs without a record
    // and leaves nothing behind once the client stops painting.
    RecordMap m_clientRecords;
    RecordMap m_decoRecords;
    QColor m_clientColor;
    QColor m_decoColor;
};

} // namespace KWin
