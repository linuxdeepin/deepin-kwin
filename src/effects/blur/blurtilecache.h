/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "libkwineffects/kwineffects.h"
#include "libkwineffects/kwinglutils.h"

#include <QLoggingCategory>
#include <QRect>
#include <QRegion>

#include <memory>
#include <unordered_map>
#include <vector>

Q_DECLARE_LOGGING_CATEGORY(KWIN_BLUR)

namespace KWin
{

struct BlurTileProfile
{
    int iterationCount = 0;
    int offset = 0;
    qreal scale = 1.0;
    int expandSize = 0;
    GLenum format = GL_RGBA8;

    bool operator==(const BlurTileProfile &other) const;
};

struct BlurTile
{
    QRect deviceRect;
    std::unique_ptr<GLTexture> texture;
    std::unique_ptr<GLFramebuffer> framebuffer;
    BlurTileProfile profile;
    qint64 lastUsedMs = 0;
    bool valid = false;
};

struct BlurTileSlot
{
    quint64 key = 0;
    QRect deviceRect;
    QRegion deviceRegion;
    BlurTile *tile = nullptr;
    bool computed = false;
    int vertexOffset = 0;
    int vertexCount = 0;
};

/**
 * Screen-space grid of blurred tiles for one window on one output.
 *
 * The grid splits the blurred shape into fixed-size device-pixel tiles and keeps
 * the level-1 blur result of every tile that is still valid. A tile is reused
 * until damage reaches it, its profile changes or it expires.
 */
class BlurTileCache
{
public:
    static constexpr int kTileSize = 256;

    BlurTileCache();
    ~BlurTileCache();
    BlurTileCache(const BlurTileCache &) = delete;
    BlurTileCache &operator=(const BlurTileCache &) = delete;
    BlurTileCache(BlurTileCache &&) = default;
    BlurTileCache &operator=(BlurTileCache &&) = default;

    /// Splits @p shape into tiles and allocates the render targets of the ones that have to be recomputed.
    /// Returns false when an allocation failed; nothing may be drawn then.
    bool plan(const QRegion &shape, const QRect &outputDeviceRect, const BlurTileProfile &profile, qint64 nowMs);
    /// Copies every tile that was planned as missing out of the finished blur chain.
    void storeComputed(GLFramebuffer *resultFramebuffer);
    /// Writes the on-screen geometry of every tile after @p map.
    void writeVertices(GLVertex2D *&map) const;

    void invalidate(const QRegion &logicalDamage, qreal scale, int expandSize);
    void invalidateAll();
    void evictExpired(qint64 nowMs, qint64 timeoutMs);
    void clear();

    const std::vector<BlurTileSlot> &slots() const
    {
        return m_slots;
    }
    const QRect &computeDeviceRect() const
    {
        return m_computeDeviceRect;
    }
    const QRect &backgroundRect() const
    {
        return m_backgroundRect;
    }
    int vertexCount() const
    {
        return m_vertexCount;
    }
    int computedCount() const
    {
        return m_computedCount;
    }

    static qint64 nowMs();
    static QRegion scaledRegion(const QRegion &region, qreal scale);
    static QSize textureSize(const QRect &deviceRect, qreal texelScale);

private:
    static int tileFloor(int value);
    static quint64 tileKey(int tx, int ty);
    void resetFrame();

    std::unordered_map<quint64, BlurTile> m_tiles;
    std::vector<BlurTileSlot> m_slots;
    QRect m_computeDeviceRect;
    QRect m_backgroundRect;
    int m_vertexCount = 0;
    int m_computedCount = 0;
    qreal m_texelScale = 1.0;
};

} // namespace KWin
