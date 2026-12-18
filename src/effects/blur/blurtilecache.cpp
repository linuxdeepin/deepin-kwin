/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "blurtilecache.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace KWin
{

// A tile stores the level-1 blur result, i.e. the background at half its logical resolution.
static constexpr int kTileTexelDownscale = 2;

bool BlurTileProfile::operator==(const BlurTileProfile &other) const
{
    return iterationCount == other.iterationCount
        && offset == other.offset
        && qFuzzyCompare(scale, other.scale)
        && expandSize == other.expandSize
        && format == other.format;
}

BlurTileCache::BlurTileCache() = default;
BlurTileCache::~BlurTileCache() = default;

qint64 BlurTileCache::nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int BlurTileCache::tileFloor(int value)
{
    int quotient = value / kTileSize;
    if (value < 0 && value % kTileSize) {
        --quotient;
    }
    return quotient;
}

quint64 BlurTileCache::tileKey(int tx, int ty)
{
    return (quint64(quint32(tx)) << 32) | quint32(ty);
}

QSize BlurTileCache::textureSize(const QRect &deviceRect, qreal texelScale)
{
    return QSize(std::max(1, int(std::lround(deviceRect.width() / texelScale))),
                 std::max(1, int(std::lround(deviceRect.height() / texelScale))));
}

QRegion BlurTileCache::scaledRegion(const QRegion &region, qreal scale)
{
    QRegion result;
    for (const QRect &rect : region) {
        result |= scaledRect(QRectF(rect), scale).toAlignedRect();
    }
    return result;
}

void BlurTileCache::resetFrame()
{
    m_slots.clear();
    m_computeDeviceRect = QRect();
    m_backgroundRect = QRect();
    m_vertexCount = 0;
    m_computedCount = 0;
}

bool BlurTileCache::plan(const QRegion &shape, const QRect &outputDeviceRect, const BlurTileProfile &profile, qint64 nowMs)
{
    resetFrame();
    const qreal texelScale = profile.scale * kTileTexelDownscale;
    m_texelScale = texelScale;

    std::unordered_map<quint64, size_t> slotIndex;
    for (const QRect &rect : shape) {
        const QRect deviceRect = scaledRect(QRectF(rect), profile.scale).toAlignedRect();
        const int tx0 = tileFloor(deviceRect.left());
        const int tx1 = tileFloor(deviceRect.right());
        const int ty0 = tileFloor(deviceRect.top());
        const int ty1 = tileFloor(deviceRect.bottom());
        for (int ty = ty0; ty <= ty1; ++ty) {
            for (int tx = tx0; tx <= tx1; ++tx) {
                const quint64 key = tileKey(tx, ty);
                size_t index;
                if (auto found = slotIndex.find(key); found != slotIndex.end()) {
                    index = found->second;
                } else {
                    QRect tileDevice(tx * kTileSize, ty * kTileSize, kTileSize, kTileSize);
                    tileDevice &= outputDeviceRect;
                    if (tileDevice.isEmpty()) {
                        continue;
                    }
                    index = m_slots.size();
                    slotIndex.emplace(key, index);
                    BlurTileSlot slot;
                    slot.key = key;
                    slot.deviceRect = tileDevice;
                    m_slots.push_back(slot);
                }
                const QRect part = deviceRect & m_slots[index].deviceRect;
                if (!part.isEmpty()) {
                    m_slots[index].deviceRegion |= part;
                }
            }
        }
    }

    std::vector<BlurTileSlot *> misses;
    for (BlurTileSlot &slot : m_slots) {
        auto found = m_tiles.find(slot.key);
        BlurTile *tile = found != m_tiles.end() ? &found->second : nullptr;
        const bool usable = tile && tile->valid
            && tile->profile == profile
            && tile->texture && tile->texture->size() == textureSize(slot.deviceRect, texelScale)
            && tile->framebuffer && tile->framebuffer->valid();
        if (usable) {
            tile->lastUsedMs = nowMs;
            slot.tile = tile;
        } else {
            misses.push_back(&slot);
        }
    }

    for (BlurTileSlot *slot : misses) {
        BlurTile &tile = m_tiles[slot->key];
        const QSize tileTextureSize = textureSize(slot->deviceRect, texelScale);
        if (!tile.texture || tile.texture->size() != tileTextureSize || tile.texture->internalFormat() != profile.format
            || !tile.framebuffer || !tile.framebuffer->valid()) {
            tile.framebuffer.reset();
            tile.texture = std::make_unique<GLTexture>(profile.format, tileTextureSize);
            tile.texture->setFilter(GL_LINEAR);
            tile.texture->setWrapMode(GL_CLAMP_TO_EDGE);
            tile.framebuffer = std::make_unique<GLFramebuffer>(tile.texture.get());
            if (!tile.framebuffer->valid()) {
                qCWarning(KWIN_BLUR) << "Failed to create a blur tile framebuffer";
                resetFrame();
                return false;
            }
        }
        tile.deviceRect = slot->deviceRect;
        tile.valid = false;
        tile.profile = profile;
        tile.lastUsedMs = nowMs;
        slot->tile = &tile;
        slot->computed = true;
    }

    m_computedCount = int(misses.size());
    if (!misses.empty()) {
        for (const BlurTileSlot *slot : misses) {
            m_computeDeviceRect |= slot->deviceRect;
        }
        const int guardAligned = int(std::ceil(profile.expandSize * profile.scale / texelScale) * texelScale);
        m_computeDeviceRect = m_computeDeviceRect.adjusted(-guardAligned, -guardAligned, guardAligned, guardAligned) & outputDeviceRect;
        m_backgroundRect = scaledRect(QRectF(m_computeDeviceRect), 1.0 / profile.scale).toAlignedRect();
    }

    int vertexOffset = 0;
    for (BlurTileSlot &slot : m_slots) {
        slot.vertexOffset = vertexOffset;
        slot.vertexCount = slot.deviceRegion.rectCount() * 6;
        vertexOffset += slot.vertexCount;
    }
    m_vertexCount = vertexOffset;

    return true;
}

void BlurTileCache::storeComputed(GLFramebuffer *resultFramebuffer)
{
    if (m_computedCount == 0) {
        return;
    }
    const QRect resultBounds(QPoint(0, 0), resultFramebuffer->colorAttachment()->size());
    GLFramebuffer::pushFramebuffer(resultFramebuffer);
    for (const BlurTileSlot &slot : m_slots) {
        if (!slot.computed) {
            continue;
        }
        BlurTile &tile = *slot.tile;
        const QRectF srcRect((slot.deviceRect.left() - m_computeDeviceRect.left()) / m_texelScale,
                             (slot.deviceRect.top() - m_computeDeviceRect.top()) / m_texelScale,
                             slot.deviceRect.width() / m_texelScale,
                             slot.deviceRect.height() / m_texelScale);
        const QRect source = srcRect.toAlignedRect() & resultBounds;
        if (source.isEmpty()) {
            tile.valid = false;
            continue;
        }
        tile.framebuffer->blitFromFramebuffer(source, QRect(QPoint(0, 0), tile.texture->size()));
        tile.valid = true;
    }
    GLFramebuffer::popFramebuffer();
}

void BlurTileCache::writeVertices(GLVertex2D *&map) const
{
    for (const BlurTileSlot &slot : m_slots) {
        const float tileWidth = slot.deviceRect.width();
        const float tileHeight = slot.deviceRect.height();
        for (const QRect &rect : slot.deviceRegion) {
            const QRectF localRect = QRectF(rect.translated(-slot.deviceRect.topLeft()));

            const float x0 = std::round(localRect.left());
            const float y0 = std::round(localRect.top());
            const float x1 = std::round(localRect.right());
            const float y1 = std::round(localRect.bottom());

            const float u0 = x0 / tileWidth;
            const float v0 = 1.0f - y0 / tileHeight;
            const float u1 = x1 / tileWidth;
            const float v1 = 1.0f - y1 / tileHeight;

            *(map++) = GLVertex2D{QVector2D(x0, y0), QVector2D(u0, v0)};
            *(map++) = GLVertex2D{QVector2D(x1, y1), QVector2D(u1, v1)};
            *(map++) = GLVertex2D{QVector2D(x0, y1), QVector2D(u0, v1)};
            *(map++) = GLVertex2D{QVector2D(x0, y0), QVector2D(u0, v0)};
            *(map++) = GLVertex2D{QVector2D(x1, y0), QVector2D(u1, v0)};
            *(map++) = GLVertex2D{QVector2D(x1, y1), QVector2D(u1, v1)};
        }
    }
}

void BlurTileCache::invalidate(const QRegion &logicalDamage, qreal scale, int expandSize)
{
    if (m_tiles.empty() || logicalDamage.isEmpty()) {
        return;
    }
    const int guard = int(std::ceil(expandSize * scale));
    const QRegion deviceDamage = scaledRegion(logicalDamage, scale);
    for (auto &[key, tile] : m_tiles) {
        if (!tile.valid) {
            continue;
        }
        const QRect guardRect = tile.deviceRect.adjusted(-guard, -guard, guard, guard);
        for (const QRect &rect : deviceDamage) {
            if (guardRect.intersects(rect)) {
                tile.valid = false;
                break;
            }
        }
    }
}

void BlurTileCache::invalidateAll()
{
    for (auto &[key, tile] : m_tiles) {
        tile.valid = false;
    }
}

void BlurTileCache::evictExpired(qint64 nowMs, qint64 timeoutMs)
{
    for (auto tile = m_tiles.begin(); tile != m_tiles.end();) {
        if (nowMs - tile->second.lastUsedMs > timeoutMs) {
            tile = m_tiles.erase(tile);
        } else {
            ++tile;
        }
    }
}

void BlurTileCache::clear()
{
    m_tiles.clear();
    resetFrame();
}

} // namespace KWin
