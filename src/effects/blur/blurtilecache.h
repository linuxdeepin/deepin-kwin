/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include "libkwineffects/kwinglutils.h"
#include "libkwineffects/kwineffects.h"
#include <memory>
#include <vector>

namespace KWin
{

class BlurTileCache
{
public:
    static constexpr int kTileSize = 36;
    struct Tile {
        QRect rect;
        QRegion region;
        std::unique_ptr<GLTexture> texture;
        std::unique_ptr<GLFramebuffer> framebuffer;
        bool valid = false, recomputed = false;
        int vertexOffset = 0, vertexCount = 0;
    };
    void clear();
    void invalidate(const QRegion &damage, qreal scale, int expandSize);
    bool plan(const QRegion &shape, const QRect &output, int iterations, int offset, int expandSize, qreal scale, GLenum format);
    void store(GLFramebuffer *result);
    void writeVertices(GLVertex2D *&map, const QPoint &deviceOrigin) const;
    std::vector<Tile> tiles;
    int computed = 0, vertexCount = 0;
    QRect computeRect, backgroundRect;
private:
    QRect paddedRect(const QRect &tileRect) const;
    QSize textureSize(const QRect &rect) const;
    int m_iterations = 0, m_offset = 0, m_expandSize = 0;
    qreal m_scale = 1.0, m_texelScale = 1.0;
    GLenum m_format = GL_RGBA8;
    QRect m_output;
};

} // namespace KWin
