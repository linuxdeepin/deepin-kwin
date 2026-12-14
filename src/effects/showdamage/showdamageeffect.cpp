// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "showdamageeffect.h"

#include "effects.h"
#include "scene/decorationitem.h"
#include "scene/surfaceitem.h"
#include "scene/windowitem.h"
#include "window.h"

#include <kwinglutils.h>

#include <KGlobalAccel>
#include <KLocalizedString>

#include <QAction>
#include <QMatrix4x4>
#include <QPainter>
#include <QVector>
#include <QVector3D>

#include <algorithm>

namespace KWin
{

ShowDamageEffect::ShowDamageEffect()
    : m_clientColor(255, 0, 0, 115)
    , m_decoColor(0, 120, 255, 115)
{
    auto *toggleAction = new QAction(this);
    toggleAction->setObjectName(QStringLiteral("ShowDamage"));
    toggleAction->setText(i18n("Toggle Show Damage"));
    const QKeySequence shortcut(Qt::META | Qt::SHIFT | Qt::Key_D);
    KGlobalAccel::self()->setDefaultShortcut(toggleAction, {shortcut});
    KGlobalAccel::self()->setShortcut(toggleAction, {shortcut});

    connect(toggleAction, &QAction::triggered, this, &ShowDamageEffect::toggle);
}

void ShowDamageEffect::paintWindow(EffectWindow *w, int mask, QRegion region, WindowPaintData &data)
{
    // Damage is consumed by the renderer only when the window is actually painted (see
    // ItemRendererOpenGL::bindSurfaceTexture()), so this is the point where the reported
    // region still describes what the client just drew. prePaintWindow() runs for every
    // window in the stacking order regardless of occlusion, so collecting there reported
    // the accumulated, never consumed damage of fully occluded windows as fresh damage.
    // The paint region is what survived the occlusion pass, so anything outside of it is
    // not visible this frame and does not belong in the overlay.
    if (m_active) {
        collectWindowDamage(w, region);
    }
    effects->paintWindow(w, mask, region, data);
}

static QRegion mapDamageToGlobal(SurfaceItem *surfaceItem, const QRegion &bufferDamage)
{
    // SurfaceItem::damage() is expressed in buffer coordinates, while the item position is
    // in surface (device independent) coordinates and Item::mapToGlobal() only adds the root
    // position, so the surface-to-buffer matrix has to be undone first.
    const QMatrix4x4 surfaceToBuffer = surfaceItem->surfaceToBufferMatrix();
    const bool identity = surfaceToBuffer.isIdentity();
    bool invertible = true;
    const QMatrix4x4 inverse = identity ? QMatrix4x4() : surfaceToBuffer.inverted(&invertible);
    if (!identity && !invertible) {
        return QRegion();
    }

    QRegion region;
    for (const QRect &rect : bufferDamage) {
        QRectF local(rect);
        if (!identity) {
            local = inverse.mapRect(local);
        }
        region += surfaceItem->mapToGlobal(local).toAlignedRect();
    }
    return region;
}

void ShowDamageEffect::collectWindowDamage(EffectWindow *w, const QRegion &paintRegion)
{
    if (!w || w->isDeleted() || w->isMinimized()) {
        return;
    }
    Window *cw = static_cast<EffectWindowImpl *>(w)->window();
    if (!cw || !cw->readyForPainting()) {
        return;
    }
    SurfaceItem *surfaceItem = cw->surfaceItem();
    // Without valid contents nothing is ever uploaded, so the damage region of such a surface
    // only accumulates and no longer describes what the client painted.
    if (!surfaceItem || !surfaceItem->pixmap()) {
        return;
    }

    const QRegion bufferDamage = surfaceItem->damage();
    if (!bufferDamage.isEmpty()) {
        const QRegion region = mapDamageToGlobal(surfaceItem, bufferDamage) & paintRegion;
        if (!region.isEmpty()) {
            m_clientRecords[w] |= region;
        }
    }

    WindowItem *windowItem = cw->windowItem();
    if (!windowItem) {
        return;
    }
    DecorationItem *decorationItem = windowItem->decorationItem();
    if (!decorationItem) {
        return;
    }
    DecorationRenderer *renderer = decorationItem->renderer();
    if (!renderer) {
        return;
    }
    const QRegion decoDamage = renderer->damage();
    if (decoDamage.isEmpty()) {
        return;
    }
    // The renderer's damage covers the whole frame including the client hole, so mask it with
    // the decoration's border rects to only paint the parts that really are the decoration.
    QRegion decoShape;
    const QVector<QRectF> shape = decorationItem->shape();
    for (const QRectF &quad : shape) {
        decoShape += quad.toAlignedRect();
    }
    const QRegion decoRegion = decoShape.isEmpty() ? decoDamage : (decoDamage & decoShape);
    const QRegion region = decorationItem->mapToGlobal(decoRegion) & paintRegion;
    if (!region.isEmpty()) {
        m_decoRecords[w] |= region;
    }
}

QRegion ShowDamageEffect::mapThroughTransform(const QRegion &region, const QPointF &origin, const QMatrix4x4 &matrix, qreal scale)
{
    // Item::mapToGlobal() only accumulates positions and ignores the item transform, while the
    // renderer applies translate(origin * scale) * transform(local * scale) to it (see
    // ItemRendererOpenGL::createRenderNode()). Undo exactly that, so the overlay lands on the same
    // pixels as the window it describes, including while the window is being animated.
    if (region.isEmpty() || matrix.isIdentity() || scale <= 0.0) {
        return region;
    }

    QRegion mapped;
    for (const QRect &rect : region) {
        const QRectF source(rect);
        qreal minX = 0.0;
        qreal minY = 0.0;
        qreal maxX = 0.0;
        qreal maxY = 0.0;
        bool first = true;
        // A rotation cannot be expressed as a rectangle, so the corners are reduced to their
        // bounding rect: the overlay may then be larger than the damage, but never smaller.
        for (const QPointF &corner : {source.topLeft(), source.topRight(), source.bottomRight(), source.bottomLeft()}) {
            const QVector3D transformed = matrix.map(QVector3D((corner.x() - origin.x()) * scale,
                                                             (corner.y() - origin.y()) * scale,
                                                             0.0f));
            const qreal x = transformed.x() / scale + origin.x();
            const qreal y = transformed.y() / scale + origin.y();
            if (first) {
                minX = maxX = x;
                minY = maxY = y;
                first = false;
            } else {
                minX = std::min(minX, x);
                maxX = std::max(maxX, x);
                minY = std::min(minY, y);
                maxY = std::max(maxY, y);
            }
        }
        if (!first) {
            mapped += QRectF(QPointF(minX, minY), QPointF(maxX, maxY)).toAlignedRect();
        }
    }
    return mapped;
}

QRegion ShowDamageEffect::coveredRegion(EffectWindow *w, qreal scale, const EffectWindowList &order) const
{
    const int index = order.indexOf(w);
    if (index < 0 || index + 1 >= order.size()) {
        return QRegion();
    }

    QRegion covered;
    for (int i = index + 1; i < order.size(); ++i) {
        EffectWindow *above = order.at(i);
        if (!above || above->isDeleted() || above->isMinimized() || !above->isOnCurrentDesktop()) {
            continue;
        }
        if (above->opacity() < 0.999) {
            continue;
        }
        Window *window = static_cast<EffectWindowImpl *>(above)->window();
        if (!window || window->isDeleted() || !window->readyForPainting()) {
            continue;
        }
        WindowItem *item = window->windowItem();
        if (!item) {
            continue;
        }

        // Everything painted above the window hides its damage, whatever the covering window's
        // alpha channel claims: otherwise the overlay lands on top of it, which is exactly the
        // complaint this path exists for. The declared _NET_WM_OPAQUE_REGION is deliberately not
        // used: measured on this desktop, deepin-terminal and dde-file-manager are depth 32 without
        // any declaration, while the ones that do declare are unreliable (chrome declares the whole
        // frame, orca-ide only its borders). A window at opacity < 1 is skipped above, so real
        // translucency still lets the overlay through.
        const QRegion coverage = window->frameGeometry().toAlignedRect();
        if (coverage.isEmpty()) {
            continue;
        }
        covered += mapThroughTransform(coverage, item->position(), item->transform(), scale);
    }
    return covered;
}

QRegion ShowDamageEffect::paintedRegion(const RecordMap &records, qreal scale) const
{
    // A record outlives the pointer it is keyed by: EffectWindow is destroyed together with its
    // client, so a key that is no longer stacked may already be freed and must not be touched.
    // The stacking order is the only list of windows the compositor still guarantees alive.
    const EffectWindowList order = effects->stackingOrder();
    QRegion visible;
    for (auto it = records.cbegin(); it != records.cend(); ++it) {
        EffectWindow *w = it.key();
        if (!w || !order.contains(w) || w->isDeleted() || w->isMinimized() || !w->isOnCurrentDesktop()) {
            continue;
        }
        Window *window = static_cast<EffectWindowImpl *>(w)->window();
        if (!window || window->isDeleted() || !window->readyForPainting()) {
            continue;
        }
        // A record holds the damage of the frame that collected it; if the window moved since
        // then, its global coordinates are stale and clipping keeps the ghost off the screen.
        QRegion region = it.value() & window->frameGeometry().toAlignedRect();
        if (region.isEmpty()) {
            continue;
        }
        if (WindowItem *item = window->windowItem()) {
            region = mapThroughTransform(region, item->position(), item->transform(), scale);
        }
        // Subtracting from a large region is the expensive part of the frame, so it only runs
        // when something is actually above the window.
        const QRegion covered = coveredRegion(w, scale, order);
        if (!covered.isEmpty()) {
            region -= covered;
        }
        visible += region;
    }
    return visible;
}

void ShowDamageEffect::paintScreen(int mask, const QRegion &region, ScreenPaintData &data)
{
    effects->paintScreen(mask, region, data);

    if (!m_active || (m_clientRecords.isEmpty() && m_decoRecords.isEmpty())) {
        return;
    }
    const qreal scale = effects->renderTargetScale();
    const QRegion clients = paintedRegion(m_clientRecords, scale);
    const QRegion decorations = paintedRegion(m_decoRecords, scale);
    m_clientRecords.clear();
    m_decoRecords.clear();
    const QRegion painted = clients | decorations;
    if (painted.isEmpty()) {
        return;
    }
    if (effects->isOpenGLCompositing()) {
        const QMatrix4x4 projection = data.projectionMatrix();
        paintGL(projection, scale, clients, m_clientColor);
        paintGL(projection, scale, decorations, m_decoColor);
    } else if (effects->compositingType() == QPainterCompositing) {
        paintQPainter(clients, m_clientColor);
        paintQPainter(decorations, m_decoColor);
    }
    // The overlay covers exactly `painted` on screen now, and the records that produced it are
    // gone: one repaint of that area is enough to get it erased, because that frame collects no
    // damage of its own and therefore paints the area without an overlay.
    effects->addRepaint(painted);
}

void ShowDamageEffect::paintGL(const QMatrix4x4 &projection, qreal scale, const QRegion &region, const QColor &color)
{
    QVector<float> verts;
    for (const QRect &rect : region) {
        const QRectF deviceRect = scaledRect(rect, scale);
        verts << deviceRect.x() + deviceRect.width() << deviceRect.y();
        verts << deviceRect.x() << deviceRect.y();
        verts << deviceRect.x() << deviceRect.y() + deviceRect.height();
        verts << deviceRect.x() << deviceRect.y() + deviceRect.height();
        verts << deviceRect.x() + deviceRect.width() << deviceRect.y() + deviceRect.height();
        verts << deviceRect.x() + deviceRect.width() << deviceRect.y();
    }
    if (verts.isEmpty()) {
        return;
    }

    // Inside the effect chain of paintScreen() the blend state belongs to whatever ran before, so
    // the overlay draw saves it and puts it back instead of leaving its own settings behind.
    const GLboolean blendEnabled = glIsEnabled(GL_BLEND);
    GLint blendSrcAlpha = GL_ONE;
    GLint blendDstAlpha = GL_ZERO;
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &blendSrcAlpha);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &blendDstAlpha);

    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    vbo->reset();
    vbo->setUseColor(true);
    ShaderBinder binder(ShaderTrait::UniformColor);
    binder.shader()->setUniform(GLShader::ModelViewProjectionMatrix, projection);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    vbo->setColor(color);
    vbo->setData(verts.count() / 2, 2, verts.data(), nullptr);
    vbo->render(GL_TRIANGLES);
    glBlendFunc(blendSrcAlpha, blendDstAlpha);
    if (blendEnabled) {
        glEnable(GL_BLEND);
    } else {
        glDisable(GL_BLEND);
    }
}

void ShowDamageEffect::paintQPainter(const QRegion &region, const QColor &color)
{
    QPainter *painter = effects->scenePainter();
    if (!painter) {
        return;
    }
    for (const QRect &rect : region) {
        painter->fillRect(rect, color);
    }
}

void ShowDamageEffect::postPaintScreen()
{
    effects->postPaintScreen();
}

bool ShowDamageEffect::isActive() const
{
    return m_active;
}

void ShowDamageEffect::toggle()
{
    m_active = !m_active;
    if (!m_active) {
        m_clientRecords.clear();
        m_decoRecords.clear();
    }
    effects->addRepaintFull();
}

} // namespace KWin
