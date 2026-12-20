/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
    SPDX-License-Identifier: GPL-2.0-or-later
*/
#include "blur.h"
#include "blurtilecache.h"
#include <QHash>
#include <array>
namespace KWin
{
static constexpr QRgb kColours[] = { qRgba(0, 0, 0, 70), qRgba(255, 255, 255, 70), qRgba(0xff, 0x99, 0x00, 70), qRgba(0x66, 0xcc, 0xff, 160) };
static int floorDiv(int value, int divisor)
{
    return value >= 0 ? value / divisor : -((-value + divisor - 1) / divisor);
}
void paintBlurDebugOverlay(const QMatrix4x4 &projection, const QRect &outputDeviceRect, const std::vector<const BlurTileCache *> &caches)
{
    QHash<quint64, int> states;
    for (const BlurTileCache *cache : caches) {
        for (const BlurTileCache::Tile &tile : cache->tiles) {
            if (!tile.valid) continue;
            const quint64 key = (quint64(quint32(floorDiv(tile.rect.x(), BlurTileCache::kTileSize))) << 32) | quint32(floorDiv(tile.rect.y(), BlurTileCache::kTileSize));
            if (tile.recomputed || !states.contains(key)) states.insert(key, tile.recomputed ? 3 : 2);
        }
    }
    std::array<QRegion, 4> batches;
    for (int ty = floorDiv(outputDeviceRect.top(), BlurTileCache::kTileSize); ty <= floorDiv(outputDeviceRect.bottom(), BlurTileCache::kTileSize); ++ty) {
        for (int tx = floorDiv(outputDeviceRect.left(), BlurTileCache::kTileSize); tx <= floorDiv(outputDeviceRect.right(), BlurTileCache::kTileSize); ++tx) {
            const QRect cell = QRect(tx * BlurTileCache::kTileSize, ty * BlurTileCache::kTileSize, BlurTileCache::kTileSize, BlurTileCache::kTileSize) & outputDeviceRect;
            if (!cell.isEmpty()) batches[states.value((quint64(quint32(tx)) << 32) | quint32(ty), ((tx + ty) & 1) ? 1 : 0)] |= cell;
        }
    }
    const GLboolean blendEnabled = glIsEnabled(GL_BLEND);
    GLint srcRgb, dstRgb, srcAlpha, dstAlpha;
    glGetIntegerv(GL_BLEND_SRC_RGB, &srcRgb), glGetIntegerv(GL_BLEND_DST_RGB, &dstRgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &srcAlpha), glGetIntegerv(GL_BLEND_DST_ALPHA, &dstAlpha);
    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    vbo->reset(), vbo->setUseColor(true);
    ShaderBinder binder(ShaderTrait::UniformColor);
    binder.shader()->setUniform(GLShader::ModelViewProjectionMatrix, projection);
    glEnable(GL_BLEND), glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    for (int i = 0; i < 4; ++i) {
        if (batches[i].isEmpty()) continue;
        QVector<float> verts;
        for (const QRect &rect : batches[i]) {
            const float x0 = rect.x(), y0 = rect.y(), x1 = rect.x() + rect.width(), y1 = rect.y() + rect.height();
            verts << x1 << y0 << x0 << y0 << x0 << y1 << x0 << y1 << x1 << y1 << x1 << y0;
        }
        vbo->setColor(QColor::fromRgba(kColours[i]));
        vbo->setData(verts.size() / 2, 2, verts.constData(), nullptr);
        vbo->render(GL_TRIANGLES);
    }
    glBlendFuncSeparate(srcRgb, dstRgb, srcAlpha, dstAlpha);
    if (blendEnabled) glEnable(GL_BLEND); else glDisable(GL_BLEND);
}
} // namespace KWin
