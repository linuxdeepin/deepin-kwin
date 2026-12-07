/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "imageprovider.h"
#include "glpaintrenderer.h"
#include "imagedecoder.h"

#include "model/imagepath.h"

#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QPixmap>
#include <QScreen>
#include <QThreadPool>
#include <QtConcurrent>
#include <QtMath>

namespace KWin
{

ImageProvider::ImageProvider(QObject *parent)
    : QObject(parent)
{
    m_predecodePool.setMaxThreadCount(1);
}

static QString textureKey(const QString &source, const QSize &size)
{
    return QStringLiteral("%1@%2x%3").arg(toRealPath(source)).arg(size.width()).arg(size.height());
}


ImageProvider::TextureInfo ImageProvider::textureFor(const QString &source, const QSize &targetSize)
{
    return textureForImpl(source, targetSize, true, true);
}

ImageProvider::TextureInfo ImageProvider::textureForReady(const QString &source, const QSize &targetSize, bool smooth)
{
    return textureForImpl(source, targetSize, false, smooth);
}

QString ImageProvider::textureKeyFor(const QString &source, const QSize &size)
{
    return textureKey(source, size);
}

ImageProvider::TextureInfo ImageProvider::textureForImpl(const QString &source, const QSize &targetSize,
                                                         bool allowSyncLoad, bool smooth)
{
    const QString path = toRealPath(source);
    const QString key = textureKey(path, targetSize);
    TextureInfo info;
    info.source = path;

    auto it = m_resources.find(key);
    if (it == m_resources.end() || it.value().image.isNull()) {
        const auto scaledCached = m_decodedScaled.constFind(key);
        QImage img;
        if (scaledCached != m_decodedScaled.constEnd()) {
            img = scaledCached.value();
        } else if (allowSyncLoad) {
            img = decodeImage(path, targetSize);
        } else {
            return info;
        }
        if (img.isNull()) {
            return info;
        }
        QSize need = img.size();
        if (targetSize.isValid() && targetSize.width() > 0 && targetSize.height() > 0) {
            const QSize scaled = img.size().scaled(targetSize, Qt::KeepAspectRatio);
            if (scaled.width() < img.width() || scaled.height() < img.height()) {
                need = scaled;
            }
        }
        if (need.isEmpty()) {
            need = img.size();
        }
        const Qt::TransformationMode mode = smooth ? Qt::SmoothTransformation : Qt::FastTransformation;
        const QImage scaledImg = need == img.size() ? img : img.scaled(need, Qt::KeepAspectRatio, mode);
        if (it == m_resources.end()) {
            Resource res;
            res.source = path;
            res.image = scaledImg;
            res.imageSize = res.image.size();
            res.textureSize = res.image.size();
            it = m_resources.insert(key, std::move(res));
        } else {
            it.value().source = path;
            it.value().image = scaledImg;
            it.value().imageSize = it.value().image.size();
            it.value().textureSize = it.value().image.size();
            it.value().dirty = true;
        }
    }
    if (!m_renderer) {
        m_renderer = &GLPaintRenderer::instance();
    }
    ensureTexture(&it.value());

    info.texture = it.value().texture.get();
    info.imageSize = it.value().imageSize;
    info.textureSize = it.value().textureSize;
    return info;
}

void ImageProvider::acquireTexture(const QString &source, const QSize &targetSize)
{
    const QString key = textureKey(source, targetSize);
    auto it = m_resources.find(key);
    if (it == m_resources.end()) {
        Resource res;
        res.source = toRealPath(source);
        it = m_resources.insert(key, std::move(res));
    }
    it.value().useCount++;
}

void ImageProvider::releaseTexture(const QString &source, const QSize &targetSize)
{
    const QString key = textureKey(source, targetSize);
    auto it = m_resources.find(key);
    if (it == m_resources.end()) {
        return;
    }
    if (it.value().useCount > 0) {
        it.value().useCount--;
    }
}

void ImageProvider::pin(const QString &source, const QSize &targetSize)
{
    const QString key = textureKey(source, targetSize);
    auto it = m_resources.find(key);
    if (it == m_resources.end()) {
        Resource res;
        res.source = toRealPath(source);
        res.pinned = true;
        m_resources.insert(key, std::move(res));
    } else {
        it.value().pinned = true;
    }
}

void ImageProvider::unpin(const QString &source, const QSize &targetSize)
{
    const QString key = textureKey(source, targetSize);
    auto it = m_resources.find(key);
    if (it != m_resources.end()) {
        it.value().pinned = false;
    }
}

ImageProvider::TextureInfo ImageProvider::publishImage(Resource &res)
{
    TextureInfo info;
    info.source = res.source;
    if (res.textureSize != res.imageSize) {
        res.textureSize = res.imageSize;
        res.dirty = true;
    }
    if (!m_renderer) {
        m_renderer = &GLPaintRenderer::instance();
    }
    ensureTexture(&res);

    info.texture = res.texture.get();
    info.imageSize = res.imageSize;
    info.textureSize = res.textureSize;
    return info;
}

ImageProvider::TextureInfo ImageProvider::textTexture(const QString &text, const QFont &font, const QColor &color)
{
    if (text.isEmpty()) {
        return TextureInfo{};
    }
    qreal dpi = 96.0;
    if (QScreen *scr = QGuiApplication::primaryScreen()) {
        dpi = scr->logicalDotsPerInch();
    }
    const QString key = QStringLiteral("text:%1|%2|%3|%4|%5|%6")
                            .arg(text, font.family())
                            .arg(font.pointSize())
                            .arg(int(font.weight()))
                            .arg(color.name())
                            .arg(dpi);
    auto it = m_resources.find(key);
    if (it == m_resources.end()) {
        const QFontMetricsF fm(font);
        const QRectF br = fm.boundingRect(QRectF(0, 0, 4096, 256), Qt::AlignLeft | Qt::AlignTop, text);
        const QSize size(qCeil(br.width()) + 2, qCeil(fm.height()));
        if (size.isEmpty()) {
            return TextureInfo{};
        }
        QImage img(size, QImage::Format_RGBA8888);
        img.setDotsPerMeterX(qRound(dpi / 0.0254));
        img.setDotsPerMeterY(qRound(dpi / 0.0254));
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setFont(font);
        p.setPen(color);
        p.drawText(QRect(QPoint(0, 0), size), Qt::AlignLeft | Qt::AlignVCenter, text);
        p.end();
        Resource res;
        res.source = key;
        res.imageSize = img.size();
        res.image = img;
        it = m_resources.insert(key, std::move(res));
    }
    return publishImage(it.value());
}

ImageProvider::TextureInfo ImageProvider::iconTexture(const QString &windowId, const QIcon &icon,
                                                       const QSize &targetSize, bool reuseCached)
{
    if (windowId.isEmpty() || targetSize.isEmpty()) {
        return TextureInfo{};
    }
    const QString key = QStringLiteral("window-icon:%1@%2x%3")
                            .arg(windowId)
                            .arg(targetSize.width())
                            .arg(targetSize.height());
    auto it = m_resources.find(key);
    if (icon.isNull()) {
        if (!reuseCached) {
            if (it != m_resources.end()) {
                it.value().image = QImage();
                it.value().imageSize = QSize();
                it.value().textureSize = QSize();
                it.value().iconCacheKey = 0;
                it.value().texture.reset();
                it.value().dirty = true;
            }
            return TextureInfo{};
        }
        if (it == m_resources.end() || it.value().image.isNull()) {
            return TextureInfo{};
        }
        return publishImage(it.value());
    }
    const qint64 iconCacheKey = icon.cacheKey();
    if (it == m_resources.end() || it.value().iconCacheKey != iconCacheKey) {
        const QPixmap pixmap = icon.pixmap(targetSize);
        if (pixmap.isNull()) {
            if (it != m_resources.end()) {
                it.value().image = QImage();
                it.value().imageSize = QSize();
                it.value().textureSize = QSize();
                it.value().iconCacheKey = 0;
                it.value().texture.reset();
                it.value().dirty = true;
            }
            return TextureInfo{};
        }
        const QImage image = pixmap.toImage().convertToFormat(QImage::Format_RGBA8888);
        if (it == m_resources.end()) {
            Resource res;
            res.source = key;
            res.image = image;
            res.imageSize = image.size();
            res.textureSize = image.size();
            res.iconCacheKey = iconCacheKey;
            it = m_resources.insert(key, std::move(res));
        } else {
            it.value().image = image;
            it.value().imageSize = image.size();
            it.value().textureSize = image.size();
            it.value().iconCacheKey = iconCacheKey;
            it.value().dirty = true;
        }
    }
    if (it == m_resources.end()) {
        return TextureInfo{};
    }
    return publishImage(it.value());
}

void ImageProvider::clearWindowIcons()
{
    const QString prefix = QStringLiteral("window-icon:");
    for (auto it = m_resources.begin(); it != m_resources.end();) {
        if (it.value().source.startsWith(prefix)) {
            it = m_resources.erase(it);
        } else {
            ++it;
        }
    }
}

void ImageProvider::invalidate()
{
    for (auto &res : m_resources) {
        res.texture.reset();
        res.dirty = true;
    }
}

void ImageProvider::trimUnused()
{
    for (auto it = m_resources.begin(); it != m_resources.end();) {
        if (it.value().useCount > 0 || it.value().pinned) {
            ++it;
            continue;
        }
        it = m_resources.erase(it);
    }
}

QString ImageProvider::decodeKey(const QString &source, const QSize &targetSize)
{
    return textureKey(source, targetSize);
}

void ImageProvider::retainDecoded(const QSet<QString> &liveKeys)
{
    if (liveKeys.isEmpty()) {
        return;
    }
    for (auto it = m_decodedScaled.begin(); it != m_decodedScaled.end();) {
        if (liveKeys.contains(it.key())) {
            ++it;
        } else {
            it = m_decodedScaled.erase(it);
        }
    }
}

void ImageProvider::ensureTexture(Resource *res)
{
    if (!res->dirty) {
        return;
    }
    if (!m_renderer) {
        return;
    }
    res->texture.reset();
    res->texture = m_renderer->uploadImage(res->image, !res->source.endsWith(QStringLiteral(".svg")));
    if (!res->texture) {
        res->textureSize = QSize();
    }
    res->dirty = false;
}

void ImageProvider::predecode(const QStringList &sources, const QSize &targetSize)
{
    for (const QString &raw : sources) {
        const QString path = toRealPath(raw);
        if (path.isEmpty() || !targetSize.isValid() || targetSize.isEmpty()) {
            continue;
        }
        const QString key = textureKey(path, targetSize);
        if (m_decodedScaled.contains(key) || m_predecoding.contains(key)) {
            continue;
        }
        m_predecoding.append(key);
        const auto decode = [this, path, key, targetSize]() {
            QImage img = decodeImage(path, targetSize);
            if (!img.isNull()) {
                const QSize scaled = img.size().scaled(targetSize, Qt::KeepAspectRatio);
                if (scaled.width() < img.width() || scaled.height() < img.height()) {
                    img = img.scaled(scaled, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                }
            }
            QMetaObject::invokeMethod(
                this,
                [this, path, key, img]() {
                    m_predecoding.removeAll(key);
                    if (!img.isNull()) {
                        m_decodedScaled.insert(key, img);
                        Q_EMIT predecoded(path);
                    }
                },
                Qt::QueuedConnection);
        };
        // Rendering an SVG touches the font database, which is GUI-thread only; raster
        // decoding is what the first frame waits for and is safe on the pool.
        if (path.endsWith(QStringLiteral(".svg"))) {
            QMetaObject::invokeMethod(this, decode, Qt::QueuedConnection);
        } else {
            m_predecodeSync.addFuture(QtConcurrent::run(&m_predecodePool, decode));
        }
    }
}

ImageProvider::~ImageProvider()
{
    m_predecodeSync.waitForFinished();
}

}
