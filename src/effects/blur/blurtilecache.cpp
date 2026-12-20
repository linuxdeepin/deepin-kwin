/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
    SPDX-License-Identifier: GPL-2.0-or-later
*/
#include "blurtilecache.h"
#include <algorithm>
#include <cmath>
namespace KWin
{
static int tileFloor(int v) { return v >= 0 ? v / BlurTileCache::kTileSize : -((-v + BlurTileCache::kTileSize - 1) / BlurTileCache::kTileSize); }
void BlurTileCache::clear() { tiles.clear(); computed = vertexCount = 0; computeRect = backgroundRect = QRect(); }
QRect BlurTileCache::paddedRect(const QRect &tileRect) const
{
    const int guard = int(std::ceil((m_offset + 1) * m_texelScale));
    return tileRect.adjusted(-guard, -guard, guard, guard) & m_output;
}
QSize BlurTileCache::textureSize(const QRect &rect) const
{
    return QSize(std::max(1, int(std::lround(rect.width() / m_texelScale))), std::max(1, int(std::lround(rect.height() / m_texelScale))));
}
void BlurTileCache::invalidate(const QRegion &damage, qreal scale, int expandSize)
{
    QRegion deviceDamage;
    for (const QRect &rect : damage) deviceDamage |= scaledRect(QRectF(rect), scale).toAlignedRect();
    const int guard = int(std::ceil(expandSize * scale));
    for (Tile &tile : tiles) {
        if (tile.valid && !deviceDamage.intersected(QRegion(tile.rect.adjusted(-guard, -guard, guard, guard))).isEmpty()) tile.valid = false;
    }
}
bool BlurTileCache::plan(const QRegion &shape, const QRect &output, int iterations, int offset, int expandSize, qreal scale, GLenum format)
{
    if (iterations != m_iterations || offset != m_offset || expandSize != m_expandSize || !qFuzzyCompare(scale, m_scale) || format != m_format || output != m_output) {
        clear();
        m_iterations = iterations, m_offset = offset, m_expandSize = expandSize, m_scale = scale, m_format = format;
    }
    m_output = output, m_texelScale = scale * 2, computed = vertexCount = 0, computeRect = QRect();
    for (Tile &tile : tiles) tile.region = QRegion(), tile.recomputed = false, tile.vertexOffset = tile.vertexCount = 0;
    for (const QRect &rect : shape) {
        const QRect deviceRect = scaledRect(QRectF(rect), scale).toAlignedRect();
        for (int ty = tileFloor(deviceRect.top()); ty <= tileFloor(deviceRect.bottom()); ++ty) {
            for (int tx = tileFloor(deviceRect.left()); tx <= tileFloor(deviceRect.right()); ++tx) {
                const QRect tileRect = QRect(tx * kTileSize, ty * kTileSize, kTileSize, kTileSize) & output;
                const QRect part = tileRect & deviceRect;
                if (part.isEmpty()) continue;
                auto it = std::find_if(tiles.begin(), tiles.end(), [&](const Tile &tile) { return tile.rect == tileRect; });
                if (it == tiles.end()) it = tiles.insert(tiles.end(), Tile{.rect = tileRect});
                it->region |= part;
            }
        }
    }
    // Keep valid tiles at positions the window has left: they can be reused when it
// comes back, as long as damage below has not invalidated them. Only dead
// tiles (invalidated and not recomputed) are discarded.
    tiles.erase(std::remove_if(tiles.begin(), tiles.end(), [](const Tile &tile) { return tile.region.isEmpty() && !tile.valid; }), tiles.end());
    for (Tile &tile : tiles) {
        const QSize size = textureSize(paddedRect(tile.rect));
        if (tile.valid && tile.texture && tile.texture->size() == size && tile.texture->internalFormat() == format && tile.framebuffer && tile.framebuffer->valid()) continue;
        if (!tile.texture || tile.texture->size() != size || tile.texture->internalFormat() != format) {
            tile.framebuffer.reset();
            tile.texture = std::make_unique<GLTexture>(format, size);
            tile.texture->setFilter(GL_LINEAR);
            tile.texture->setWrapMode(GL_CLAMP_TO_EDGE);
            tile.framebuffer = std::make_unique<GLFramebuffer>(tile.texture.get());
            if (!tile.framebuffer->valid()) { clear(); return false; }
        }
        tile.valid = false, tile.recomputed = true, computeRect |= tile.rect, ++computed;
    }
    if (computed > 0) {
        const int guard = int(std::ceil(m_expandSize * m_scale / m_texelScale) * m_texelScale);
        computeRect = computeRect.adjusted(-guard, -guard, guard, guard) & output;
        backgroundRect = scaledRect(QRectF(computeRect), 1.0 / m_scale).toAlignedRect();
    }
    for (Tile &tile : tiles) {
        if (tile.region.isEmpty()) continue;
        tile.vertexOffset = vertexCount;
        tile.vertexCount = tile.region.rectCount() * 6;
        vertexCount += tile.vertexCount;
    }
    return true;
}
void BlurTileCache::store(GLFramebuffer *result)
{
    if (computed == 0) return;
    const QRect resultRect(QPoint(0, 0), result->colorAttachment()->size());
    GLFramebuffer::pushFramebuffer(result);
    for (Tile &tile : tiles) {
        if (!tile.recomputed) continue;
        const QRect padded = paddedRect(tile.rect);
        const QRectF source((padded.left() - computeRect.left()) / m_texelScale, (padded.top() - computeRect.top()) / m_texelScale,
                            padded.width() / m_texelScale, padded.height() / m_texelScale);
        tile.framebuffer->blitFromFramebuffer(source.toAlignedRect() & resultRect, QRect(QPoint(0, 0), tile.texture->size()));
        tile.valid = true;
    }
    GLFramebuffer::popFramebuffer();
}
void BlurTileCache::writeVertices(GLVertex2D *&map, const QPoint &deviceOrigin) const
{
    for (const Tile &tile : tiles) {
        if (tile.vertexCount == 0) continue;
        const QRect padded = paddedRect(tile.rect);
        for (const QRect &rect : tile.region) {
            const float x0 = rect.left() - deviceOrigin.x(), y0 = rect.top() - deviceOrigin.y();
            const float x1 = rect.right() + 1 - deviceOrigin.x(), y1 = rect.bottom() + 1 - deviceOrigin.y();
            const float u0 = float(rect.left() - padded.left()) / padded.width(), u1 = float(rect.right() + 1 - padded.left()) / padded.width();
            const float v0 = 1.0f - float(rect.top() - padded.top()) / padded.height(), v1 = 1.0f - float(rect.bottom() + 1 - padded.top()) / padded.height();
            *(map++) = GLVertex2D{QVector2D(x0, y0), QVector2D(u0, v0)};
            *(map++) = GLVertex2D{QVector2D(x1, y1), QVector2D(u1, v1)};
            *(map++) = GLVertex2D{QVector2D(x0, y1), QVector2D(u0, v1)};
            *(map++) = GLVertex2D{QVector2D(x0, y0), QVector2D(u0, v0)};
            *(map++) = GLVertex2D{QVector2D(x1, y0), QVector2D(u1, v0)};
            *(map++) = GLVertex2D{QVector2D(x1, y1), QVector2D(u1, v1)};
        }
    }
}
} // namespace KWin
