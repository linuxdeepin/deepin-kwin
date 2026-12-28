#include "scene/itemrenderer_xrender.h"

#include "utils/xcbutils.h"
#include "../backends/x11/common/kwinxrenderutils.h"
#include "platformsupport/scenes/xrender/xrendersurfacetexture.h"
#include "workspacescene_xrender.h"
#include "scene/imageitem.h"
#include "scene/windowitem.h"
#include "window.h"
#include "utils/common.h"
#include "scene/shadowitem.h"
#include "scene/decorationitem.h"
#include "scene/workspacescene_xrender.h"
#include <kwineffects.h>
#include "../platformsupport/scenes/xrender/xrendersurfacetexture_x11.h"


namespace KWin
{

XRenderPicture * ItemRendererXRender::s_fadeAlphaPicture = nullptr;

ItemRendererXRender::ItemRendererXRender()
{
}

ItemRendererXRender::~ItemRendererXRender()
{
}

std::unique_ptr<ImageItem> ItemRendererXRender::createImageItem(Item *parent)
{
    return std::make_unique<ImageItem>(parent);
}


xcb_render_picture_t ItemRendererXRender::xrenderBufferPicture() const
{
    return m_targetBuffer;
}

void ItemRendererXRender::beginFrame(const RenderTarget &renderTarget, const RenderViewport &viewport)
{
    const auto nativeHandle = renderTarget.nativeHandle();
    using PictureHandle = xcb_render_picture_t *;
    if (const PictureHandle *targetBuffer = std::get_if<PictureHandle>(&nativeHandle)) {
        if (*targetBuffer) {
            m_targetBuffer = **targetBuffer;
        }
    }
}

void ItemRendererXRender::endFrame()
{
}

void ItemRendererXRender::renderBackground(const RenderTarget &renderTarget, const RenderViewport &viewport, const QRegion &region)
{
    if (region.isEmpty()) {
        return;
    }
    xcb_render_color_t col = { 0, 0, 0, 0xffff }; // black
    const QVector<xcb_rectangle_t> &rects = Xcb::regionToRects(region);
    xcb_render_fill_rectangles(connection(), XCB_RENDER_PICT_OP_SRC, xrenderBufferPicture(), col, rects.count(), rects.data());
}

void ItemRendererXRender::renderItem(const RenderTarget &renderTarget, const RenderViewport &viewport, Item *item, int mask, const QRegion &_region, const WindowPaintData &data)
{
    QRegion region = _region;

    const QRect boundingRect = item->mapToScene(item->boundingRect()).toAlignedRect();
    if (!(mask & (Effect::PAINT_WINDOW_TRANSFORMED | Effect::PAINT_SCREEN_TRANSFORMED))) {
        region &= boundingRect;
    }

    if (region.isEmpty()) {
        return;
    }

    const QList<Item *> sortedChildItems = item->sortedChildItems();

    for (Item *childItem : sortedChildItems) {
        if (childItem->z() >= 0) {
            break;
        }
        if (childItem->explicitVisible()) {
            renderItem(renderTarget, viewport, childItem, mask, _region, data);
        }
    }

    item->preprocess();
    if (auto surfaceItem = qobject_cast<SurfaceItem *>(item)) {
        renderSurfaceItem(surfaceItem, mask, _region, data);
    } else if (auto decorationItem = qobject_cast<DecorationItem *>(item)) {
        renderDecorationItem(decorationItem, mask, _region, data);
    } else if (auto imageItem = qobject_cast<ImageItem *>(item)) {
        renderImageItem(imageItem);
    } else if (auto shadowItem = qobject_cast<ShadowItem *>(item)) {
        renderShadowItem(shadowItem, _region, data);
    }

    for (Item *childItem : sortedChildItems) {
        if (childItem->z() < 0) {
            continue;
        }
        if (childItem->explicitVisible()) {
            renderItem(renderTarget, viewport, childItem, mask, _region, data);
        }
    }

}

void ItemRendererXRender::setPictureFilter(xcb_render_picture_t pic, ImageFilterType filter) const
{
    QByteArray filterName;
    switch (filter) {
    case ImageFilterFast:
        filterName = QByteArray("fast");
        break;
    case ImageFilterGood:
        filterName = QByteArray("good");
        break;
    }
    xcb_render_set_picture_filter(connection(), pic, filterName.length(), filterName.constData(), 0, nullptr);
}

void ItemRendererXRender::renderSurfaceItem(SurfaceItem *surfaceItem, int mask, const QRegion &region, const WindowPaintData &data) const
{
    auto surfaceItemX11 = static_cast<SurfaceItemX11 *>(surfaceItem);
    if (!surfaceItemX11 || !surfaceItemX11->pixmap() || !surfaceItemX11->pixmap()->isValid()) {
        qCWarning(KWIN_CORE, "SurfaceItem is error!");
        return;
    }

    SurfacePixmap *surfacePixmap = surfaceItem->pixmap();
    auto surfacePixmapX11 = dynamic_cast<SurfacePixmapX11 *>(surfacePixmap);

    if (!surfacePixmapX11 || !surfacePixmapX11->isValid()) {
        qCWarning(KWIN_CORE, "surfacePixmapX11 is error!");
        return;
    }

    Window * win = surfaceItemX11->window();

    WorkspaceSceneXRender * xrenderScene = static_cast<WorkspaceSceneXRender *>(surfaceItem->scene());
    if ( win->window() == xrenderScene->backend()->overlayWindow()->window() ) {
        qWarning()<<__FILE__<< __FUNCTION__<<__LINE__<< "SurfaceItem is overlaywindow";
        return;
    }

    QRegion opaqueRegion = surfaceItemX11->opaque();

    XRenderSurfaceTextureX11 *platformSurfaceTexture =
            static_cast<XRenderSurfaceTextureX11 *>(surfacePixmap->texture());

    if (!platformSurfaceTexture)  {
        qCWarning(KWIN_CORE, "platformSurfaceTexture is null!");
        return;
    }

    if (platformSurfaceTexture && !platformSurfaceTexture->isValid()) {
        if (!platformSurfaceTexture->create()) {
            qCWarning(KWIN_CORE, "Failed to create platform surface texture for window 0x%x",
                      win->frameId());
            return;
        }
    }

    const xcb_render_picture_t pic = platformSurfaceTexture->picture();
    if (pic == XCB_RENDER_PICTURE_NONE)   // The render format can be null for GL and/or Xv visuals
        return;
    surfaceItemX11->resetDamage();

    // set picture filter
    ImageFilterType filter;
    if (options->isXrenderSmoothScale()) { // only when forced, it's slow
        if (mask & Effect::PAINT_WINDOW_TRANSFORMED)
            filter = ImageFilterGood;
        else if (mask & Effect::PAINT_SCREEN_TRANSFORMED)
            filter = ImageFilterGood;
        else
            filter = ImageFilterFast;
    } else
        filter = ImageFilterFast;

    // // do required transformations

    QRectF cr = QRectF(win->clientPos(), win->clientSize());
    QRectF dr = surfaceItem->mapToScene(cr).toAlignedRect();

    bool opaque = win->hasAlpha() ? (opaqueRegion == QRegion(cr.toRect())) : true;

    // clipping image by shape bounding
    QRegion transformed_shape;
    if (win && !win->noBorder()) {
        // decorated client
        transformed_shape = QRegion(0, 0, win->width(), win->height());
        if (win->shape()) {
            // "xeyes" + decoration
            transformed_shape -= cr.toRect();
            for (const QRectF &rect : surfaceItem->shape()) {
                transformed_shape = transformed_shape.united(rect.toRect());
            }
        }
    } else {
        for (const QRectF &rect : surfaceItem->shape()) {
            transformed_shape = transformed_shape.united(rect.toRect());
        }
    }
    xcb_xfixes_set_picture_clip_region(connection(), pic, XFixesRegion(transformed_shape), 0, 0);

    xcb_render_transform_t xform = {
        DOUBLE_TO_FIXED(1), DOUBLE_TO_FIXED(0), DOUBLE_TO_FIXED(0),
        DOUBLE_TO_FIXED(0), DOUBLE_TO_FIXED(1), DOUBLE_TO_FIXED(0),
        DOUBLE_TO_FIXED(0), DOUBLE_TO_FIXED(0), DOUBLE_TO_FIXED(1)
    };

    xcb_render_picture_t renderTarget = xrenderBufferPicture();

    xcb_render_set_picture_transform(connection(), pic, xform);
    setPictureFilter(pic, filter);

    //BEGIN OF STUPID RADEON HACK
    // This is needed to avoid hitting a fallback in the radeon driver.
    // The Render specification states that sampling pixels outside the
    // source picture results in alpha=0 pixels. This can be achieved by
    // setting the border color to transparent black, but since the border
    // color has the same format as the texture, it only works when the
    // texture has an alpha channel. So the driver falls back to software
    // when the repeat mode is RepeatNone, the picture has a non-identity
    // transformation matrix, and doesn't have an alpha channel.
    // Since we only scale the picture, we can work around this by setting
    // the repeat mode to RepeatPad.
    if (!win->hasAlpha()) {
        const uint32_t values[] = {XCB_RENDER_REPEAT_PAD};
        xcb_render_change_picture(connection(), pic, XCB_RENDER_CP_REPEAT, values);
    }

    const int clientRenderOp = opaque ? XCB_RENDER_PICT_OP_SRC : XCB_RENDER_PICT_OP_OVER;

    if (!(win && win->isShade())) {
        xcb_render_picture_t clientAlpha = XCB_RENDER_PICTURE_NONE;
        if (!opaque) {
            clientAlpha = XRenderUtils::xRenderBlendPicture(data.opacity());
        }
        XFixesRegion xregion(region);
        xcb_xfixes_set_picture_clip_region(connection(), renderTarget, xregion, 0, 0);

        // For shaped windows, we need to render each shape rectangle separately
        // to ensure correct clipping behavior
        const QList<QRectF> shapeRects = surfaceItem->shape();
        if (shapeRects.size() > 1 || (shapeRects.size() == 1 && shapeRects[0] != QRectF(0, 0, cr.width(), cr.height()))) {
            // Window has a custom shape, render each shape part separately
            for (const QRectF &shapeRect : shapeRects) {
                QRectF sourceRect = shapeRect;
                QRectF targetRect = surfaceItem->mapToScene(shapeRect);

                // Only render if the shape part intersects with the render region
                if (region.intersects(targetRect.toRect())) {
                    xcb_render_composite(connection(), clientRenderOp, pic, clientAlpha, renderTarget,
                                         sourceRect.x(), sourceRect.y(), 0, 0, 
                                         targetRect.x(), targetRect.y(), targetRect.width(), targetRect.height());
                }
            }
        } else {
            // Regular window without custom shape
            xcb_render_composite(connection(), clientRenderOp, pic, clientAlpha, renderTarget,
                                    cr.x(), cr.y(), 0, 0, dr.x(), dr.y(), dr.width(), dr.height());
        }

        // Reset target picture clipping
        xcb_xfixes_set_picture_clip_region(connection(), renderTarget, XCB_NONE, 0, 0);
    }

    // Reset source picture clipping
    xcb_xfixes_set_picture_clip_region(connection(), pic, XCB_NONE, 0, 0);
}

void ItemRendererXRender::renderDecorationItem(DecorationItem *decorationItem, int mask, const QRegion &region, const WindowPaintData &data) const
{
    // //BEGIN deco preparations
    bool noBorder = true;
    xcb_render_picture_t left   = XCB_RENDER_PICTURE_NONE;
    xcb_render_picture_t top    = XCB_RENDER_PICTURE_NONE;
    xcb_render_picture_t right  = XCB_RENDER_PICTURE_NONE;
    xcb_render_picture_t bottom = XCB_RENDER_PICTURE_NONE;
    QRectF dtr, dlr, drr, dbr;
    const SceneXRenderDecorationRenderer *renderer = nullptr;
    Window * win = decorationItem->window();
    if (decorationItem) {
        renderer = static_cast<const SceneXRenderDecorationRenderer *>(decorationItem->renderer());
        noBorder = false;
        if (win) {
            win->layoutDecorationRects(dlr, dtr, drr, dbr);
        }
    }
    if (renderer) {
        left   = renderer->picture(SceneXRenderDecorationRenderer::DecorationPart::Left);
        top    = renderer->picture(SceneXRenderDecorationRenderer::DecorationPart::Top);
        right  = renderer->picture(SceneXRenderDecorationRenderer::DecorationPart::Right);
        bottom = renderer->picture(SceneXRenderDecorationRenderer::DecorationPart::Bottom);
    }
    if (!noBorder) {
        dtr = decorationItem->mapToScene(dtr).toAlignedRect();
        dlr = decorationItem->mapToScene(dlr).toAlignedRect();
        drr = decorationItem->mapToScene(drr).toAlignedRect();
        dbr = decorationItem->mapToScene(dbr).toAlignedRect();
    }

    //END deco preparations
    xcb_render_picture_t renderTarget = xrenderBufferPicture();

    XFixesRegion xregion(region);
        xcb_xfixes_set_picture_clip_region(connection(), renderTarget, xregion, 0, 0);

    if (win) {
        if (!noBorder) {
            xcb_render_picture_t decorationAlpha = XRenderUtils::xRenderBlendPicture(data.opacity());
            auto renderDeco = [decorationAlpha, renderTarget](xcb_render_picture_t deco, const QRectF &rect) {
                if (deco == XCB_RENDER_PICTURE_NONE) {
                    return;
                }
                xcb_render_composite(connection(), XCB_RENDER_PICT_OP_OVER, deco, decorationAlpha, renderTarget,
                                        0, 0, 0, 0, rect.x(), rect.y(), rect.width(), rect.height());
            };
            renderDeco(top, dtr);
            renderDeco(left, dlr);
            renderDeco(right, drr);
            renderDeco(bottom, dbr);
        }
    }
    xcb_xfixes_set_picture_clip_region(connection(), renderTarget, XCB_NONE, 0, 0);
}

void ItemRendererXRender::renderShadowItem(ShadowItem *shadowItem, const QRegion &region, const WindowPaintData &data) const
{
    const auto provider = static_cast<const SceneXRenderShadowTextureProvider *>(shadowItem->textureProvider());
    const xcb_render_picture_t shadowPicture = provider->picture();
    if (shadowPicture == XCB_RENDER_PICTURE_NONE) {
        return;
    }

    const qreal opacity = shadowItem->opacity() * data.opacity();
    if (opacity <= 0.0) {
        return;
    }

    const xcb_render_picture_t renderTarget = xrenderBufferPicture();
    xcb_render_picture_t shadowAlpha = XCB_RENDER_PICTURE_NONE;
    if (opacity < 1.0) {
        shadowAlpha = XRenderUtils::xRenderBlendPicture(opacity);
    }

    XFixesRegion xregion(region);
    xcb_xfixes_set_picture_clip_region(connection(), renderTarget, xregion, 0, 0);

    const WindowQuadList quads = shadowItem->quads();
    for (const WindowQuad &quad : quads) {
        const qreal tx = quad[0].u();
        const qreal ty = quad[0].v();
        const qreal sw = quad[1].u() - tx;
        const qreal sh = quad[3].v() - ty;
        const QRect dest = shadowItem->mapToScene(quad.bounds()).toAlignedRect();
        if (sw <= 0.0 || sh <= 0.0 || dest.isEmpty()) {
            continue;
        }

        xcb_render_transform_t xform = {};
        xform.matrix11 = DOUBLE_TO_FIXED(sw / dest.width());
        xform.matrix22 = DOUBLE_TO_FIXED(sh / dest.height());
        xform.matrix33 = DOUBLE_TO_FIXED(1.0);
        xform.matrix13 = DOUBLE_TO_FIXED(tx);
        xform.matrix23 = DOUBLE_TO_FIXED(ty);
        xcb_render_set_picture_transform(connection(), shadowPicture, xform);

        xcb_render_composite(connection(), XCB_RENDER_PICT_OP_OVER, shadowPicture, shadowAlpha, renderTarget,
                             0, 0, 0, 0, dest.x(), dest.y(), dest.width(), dest.height());
    }

    xcb_render_transform_t identity = {};
    identity.matrix11 = DOUBLE_TO_FIXED(1.0);
    identity.matrix22 = DOUBLE_TO_FIXED(1.0);
    identity.matrix33 = DOUBLE_TO_FIXED(1.0);
    xcb_render_set_picture_transform(connection(), shadowPicture, identity);
    xcb_xfixes_set_picture_clip_region(connection(), renderTarget, XCB_NONE, 0, 0);
}

void ItemRendererXRender::renderImageItem(ImageItem *imageItem) const
{
}

void ItemRendererXRender::renderItem(Item *item) const
{
}

}
