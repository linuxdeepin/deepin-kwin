// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "halogeometry.h"

#include "libkwineffects/kwineffects.h"
#include "libkwineffects/kwinglutils.h"

#include <QRegion>

#include <chrono>
#include <memory>
#include <unordered_map>

namespace KWin
{

class Item;

struct CompositePass
{
    std::unique_ptr<GLShader> shader;
    int mvpLocation = -1;
    int boxLocation = -1;
    int radiusLocation = -1;
    int maxDistanceLocation = -1;
    int opacityLocation = -1;
};

struct GaussPass
{
    std::unique_ptr<GLShader> shader;
    int mvpLocation = -1;
    int kernelStepLocation = -1;
};

struct HaloWindow
{
    // Screen coordinates: haloRect / outerRing / ring.
    HaloGeometry geometry;
    // Hidden child item extending the window item's bounding rect to the halo.
    std::unique_ptr<Item> geometryItem;
    // Final blurred halo image; intermediateTexture holds the horizontal pass.
    std::unique_ptr<GLTexture> texture;
    std::unique_ptr<GLFramebuffer> framebuffer;
    std::unique_ptr<GLTexture> intermediateTexture;
    std::unique_ptr<GLFramebuffer> intermediateFramebuffer;
    QSize textureSize;
    GLenum textureFormat = 0;
    EffectScreen *output = nullptr;
    qreal scale = 1.0;
    bool cacheValid = false;
};

class HaloEffect : public Effect
{
    Q_OBJECT
public:
    HaloEffect();
    ~HaloEffect() override;

    static bool supported();

    void prePaintScreen(ScreenPrePaintData &data, std::chrono::milliseconds presentTime) override;
    void prePaintWindow(EffectWindow *w, WindowPrePaintData &data, std::chrono::milliseconds presentTime) override;
    void drawWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const QRegion &region, WindowPaintData &data) override;

    bool isActive() const override;
    bool blocksDirectScanout() const override;
    int requestedEffectChainPosition() const override;

private Q_SLOTS:
    void slotWindowDeleted(EffectWindow *w);
    void slotScreenRemoved(EffectScreen *screen);

private:
    void prePaintHalo(EffectWindow *w, WindowPrePaintData &data);
    void drawHalo(const RenderViewport &viewport, EffectWindow *w, int mask, const QRegion &region, WindowPaintData &data);

    CompositePass m_compositePass;
    GaussPass m_gaussPass;
    bool m_valid = false;
    EffectScreen *m_currentOutput = nullptr;
    QRegion m_frameDamage;
    std::unordered_map<EffectWindow *, HaloWindow> m_halos;
};

} // namespace KWin
