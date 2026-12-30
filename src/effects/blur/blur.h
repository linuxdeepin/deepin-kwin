/*
    SPDX-FileCopyrightText: 2010 Fredrik Höglund <fredrik@kde.org>
    SPDX-FileCopyrightText: 2018 Alex Nemeth <alex.nemeth329@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "libkwineffects/kwineffects.h"
#include "libkwineffects/kwinglutils.h"

#include <QDBusObjectPath>
#include <QVector>

#include <array>
#include <unordered_map>

namespace KWaylandServer
{
class BlurManagerInterface;
}

namespace KWin
{

class BackgroundEffectItem;

struct BlurCacheState
{
    bool valid = false;
    QRegion blurShape;
    qreal scale = 1.0;
    // The capture holds the window itself while it is almost opaque.
    qreal opacity = 1.0;
    // X11 shares the render target between outputs.
    EffectScreen *output = nullptr;
};

struct BlurRenderData
{
    /// Temporary render targets needed for the Dual Kawase algorithm, the first texture
    /// contains not blurred background behind the window, it's cached.
    std::vector<std::unique_ptr<GLTexture>> textures;
    std::vector<std::unique_ptr<GLFramebuffer>> framebuffers;
    // The upsample pass overwrites its inputs, so it writes into these instead.
    std::vector<std::unique_ptr<GLTexture>> upTextures;
    std::vector<std::unique_ptr<GLFramebuffer>> upFramebuffers;
    BlurCacheState cache;
};

struct BlurEffectData
{
    /// The region that should be blurred behind the window
    QRegion region;

    /// Scene item tracking the blur region for damage expansion
    std::unique_ptr<BackgroundEffectItem> effectItem;

    QRegion ownDamage;
    QRegion belowDamage;
    bool transformed = false;

    /// Keep ordinary and protected background caches separate for each screen.
    std::unordered_map<EffectScreen *, std::array<BlurRenderData, 2>> render;
};

class BlurEffect : public KWin::Effect
{
    Q_OBJECT

public:
    BlurEffect();
    ~BlurEffect() override;

    static bool supported();
    static bool enabledByDefault();

    void reconfigure(ReconfigureFlags flags) override;
    void prePaintScreen(ScreenPrePaintData &data, std::chrono::milliseconds presentTime) override;
    void prePaintWindow(EffectWindow *w, WindowPrePaintData &data, std::chrono::milliseconds presentTime) override;
    void drawWindow(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const QRegion &region, WindowPaintData &data) override;

    bool provides(Feature feature) override;
    bool isActive() const override;

    int requestedEffectChainPosition() const override
    {
        return 20;
    }

    bool eventFilter(QObject *watched, QEvent *event) override;

    bool blocksDirectScanout() const override;

public Q_SLOTS:
    void slotWindowAdded(KWin::EffectWindow *w);
    void slotWindowDeleted(KWin::EffectWindow *w);
    void slotScreenRemoved(KWin::EffectScreen *screen);
    void slotPropertyNotify(KWin::EffectWindow *w, long atom);
    void setupDecorationConnections(EffectWindow *w);
    void slotWindowGeometryShapeChanged(KWin::EffectWindow *w, const QRectF &old);

private Q_SLOTS:
    void onDConfigChanged(const QString &key);

private:
    void initBlurStrengthValues();
    QRegion blurRegion(EffectWindow *w) const;
    QRegion decorationBlurRegion(const EffectWindow *w) const;
    bool decorationSupportsBlurBehind(const EffectWindow *w) const;
    bool hasBlur(const EffectWindow *w) const;
    bool shouldBlur(const EffectWindow *w, int mask, const WindowPaintData &data) const;
    void updateBlurRegion(EffectWindow *w);
    void blur(const RenderTarget &renderTarget, const RenderViewport &viewport, EffectWindow *w, int mask, const QRegion &region, WindowPaintData &data);
    GLTexture *ensureNoiseTexture();
    void updateBackgroundEffectItem(EffectWindow *w, const QRegion &region, bool valid);
    void initDConfig();
    template <typename T>
    T readDConfig(const QString &key, const T &defaultValue);

private:
    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        int offsetLocation;
        int halfpixelLocation;
    } m_downsamplePass;

    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        int offsetLocation;
        int halfpixelLocation;
    } m_upsamplePass;

    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        int noiseTextureSizeLocation;
        int texStartPosLocation;

        std::unique_ptr<GLTexture> noiseTexture;
        qreal noiseTextureScale = 1.0;
        int noiseTextureStength = 0;
    } m_noisePass;

    struct
    {
        std::unique_ptr<GLShader> shader;
        int mvpMatrixLocation;
        int colorMatrixLocation;
        int offsetLocation;
        int halfpixelLocation;
        int boxLocation;
        int cornerRadiusLocation;
        int opacityLocation;
    } m_roundedOnscreenPass;

    bool m_valid = false;
    long net_wm_blur_region = 0;
    QRegion m_currentBlur; // keeps track of the currently blured area of the windows(from bottom to top)
    EffectScreen *m_currentScreen = nullptr;
    EffectScreen *m_currentOutput = nullptr;
    QRegion m_frameDamage;
    EffectWindowList m_stackingOrder;

    int m_downsampleStartLevel; // level where the downsample pyramid starts
    int m_offset;
    int m_expandSize;
    int m_noiseStrength;
    bool m_disableNormalWindowBlur = false;
    QDBusObjectPath m_dconfigPath;

    struct OffsetStruct
    {
        float minOffset;
        float maxOffset;
        int expandSize;
    };

    QVector<OffsetStruct> blurOffsets;

    struct BlurValuesStruct
    {
        int iteration;
        float offset;
    };

    QVector<BlurValuesStruct> blurStrengthValues;

    QMap<EffectWindow *, QMetaObject::Connection> windowBlurChangedConnections;
    std::unordered_map<EffectWindow *, BlurEffectData> m_windows;

    static KWaylandServer::BlurManagerInterface *s_blurManager;
    static QTimer *s_blurManagerRemoveTimer;
};

inline bool BlurEffect::provides(Effect::Feature feature)
{
    if (feature == Blur) {
        return true;
    }
    return KWin::Effect::provides(feature);
}

} // namespace KWin
