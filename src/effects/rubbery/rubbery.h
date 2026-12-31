// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "libkwineffects/kwineffects.h"
#include "libkwineffects/kwinglutils.h"
#include "rubberygeometry.h"

#include <QRect>
#include <QRegion>
#include <QSize>

#include <array>
#include <chrono>
#include <memory>
#include <unordered_map>

namespace KWin
{

class EffectWindow;
class Item;
struct SkirtCompositePass
{
    std::unique_ptr<GLShader> shader;
    int mvpLocation = -1;
    int halfpixelLocation = -1;
    int offsetLocation = -1;
    int boxLocation = -1;
    int innerBoxLocation = -1;
    int radiusLocation = -1;
    int innerRadiusLocation = -1;
    int opacityLocation = -1;
};

struct SkirtPyramidPass
{
    std::unique_ptr<GLShader> shader;
    int mvpLocation = -1;
    int halfpixelLocation = -1;
    int offsetLocation = -1;
};

// Owns the blur pyramid of one window: one texture per Kawase level and the
// framebuffer to render into it. Level 0 holds the captured backdrop.
// Allocation and destruction require a current GL context.
class RubberyBlur
{
public:
    static constexpr int levelCount = rubberyBlurLevels + 1;

    // True when the pyramid is allocated for this capacity, render target
    // scale and texture format.
    bool matches(const QSize &capacity, qreal scale, GLenum format) const;

    // Allocates the pyramid for the capacity. A failure keeps the previous
    // allocation so the caller just skips this frame.
    bool allocate(const QSize &capacity, qreal scale, GLenum format);

    const QSize &capacity() const { return m_capacity; }
    GLTexture *texture(int level) const { return m_textures[level].get(); }
    GLFramebuffer *framebuffer(int level) const { return m_framebuffers[level].get(); }

private:
    // Framebuffers are declared after the textures they reference, so
    // destruction tears the framebuffers down first.
    std::array<std::unique_ptr<GLTexture>, levelCount> m_textures;
    std::array<std::unique_ptr<GLFramebuffer>, levelCount> m_framebuffers;
    QSize m_capacity;
    qreal m_scale = 0.0;
    GLenum m_format = 0;
};

struct RubberyWindow
{
    TimeLine timeLine{std::chrono::milliseconds(300), TimeLine::Forward};
    // Hidden child item extending the window item's bounding rect to the skirt.
    std::unique_ptr<Item> geometryItem;
    RubberyBlur blur;
    RubberyGeometry geometry;
    QRect fullOuter; // skirt outer rect at full progress, in screen logical px
    QRect captureRect;
    QRect lastOuter;
};

class RubberyEffect : public Effect
{
    Q_OBJECT

public:
    RubberyEffect();
    ~RubberyEffect() override;

    static bool supported();

    void prePaintScreen(ScreenPrePaintData &data, std::chrono::milliseconds presentTime) override;
    void prePaintWindow(EffectWindow *w, WindowPrePaintData &data, std::chrono::milliseconds presentTime) override;
    void postPaintScreen() override;
    void drawWindow(EffectWindow *w, int mask, const QRegion &region, WindowPaintData &data) override;

    void reconfigure(ReconfigureFlags flags) override;
    bool isActive() const override;
    bool blocksDirectScanout() const override;
    int requestedEffectChainPosition() const override;

private:
    void slotStartMove(EffectWindow *w);
    void slotFinishMove(EffectWindow *w);
    void slotWindowDeleted(EffectWindow *w);

    bool captureSkirt(RubberyWindow &entry);
    void drawSkirt(const RubberyGeometry &geometry, const RubberyWindow &entry, const QRegion &shape, const QMatrix4x4 &projection, qreal opacity);

    SkirtCompositePass m_compositePass;
    SkirtPyramidPass m_downsamplePass;
    SkirtPyramidPass m_upsamplePass;
    bool m_valid = false;
    EffectScreen *m_currentOutput = nullptr;
    std::unordered_map<EffectWindow *, RubberyWindow> m_windows;
};

} // namespace KWin
