/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2019 David Edmundson <davidedmundson@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include <QObject>
#include <QRect>
#include <QUrl>

#include <kwineffects_export.h>

#include "kwineffects.h"

#include <memory>

class QKeyEvent;
class QMouseEvent;

class QMouseEvent;
class QKeyEvent;

class QQmlContext;
class QQuickItem;
class QQuickWindow;

namespace KWin
{
/**
 * Presents the contents of an OffscreenQuickView on top of the workspace scene.
 *
 * The item belongs to the view and is created only for views that export their contents
 * via a texture or that are composited by the scene. Views in @ref
 * OffscreenQuickView::ExportMode::Image export mode grab the image themselves and don't
 * have an item.
 */
class KWINEFFECTS_EXPORT OffscreenQuickViewItem
{
public:
    virtual ~OffscreenQuickViewItem() = default;

    /**
     * Sets the rectangle the contents of the view occupy, in scene coordinates.
     */
    virtual void setGeometry(const QRect &geometry) = 0;

    virtual void setVisible(bool visible) = 0;

    virtual void setOpacity(qreal opacity) = 0;

    /**
     * Sets the texture holding the contents of the view. The texture is owned by the view,
     * the item must not delete it.
     *
     * @param bufferSize Size of the texture in pixels
     */
    virtual void setTexture(quint32 textureId, quint32 internalFormat, const QSize &bufferSize) = 0;

    /**
     * Sets the image holding the contents of the view, for views that render into an image
     * instead of a texture.
     */
    virtual void setImage(const QImage &image) = 0;
};

class OffscreenQuickView;
/**
 * @brief The KwinQuickView class provides a convenient API for exporting
 * QtQuick scenes as buffers that can be composited in any other fashion.
 *
 * Contents can be fetched as a GL Texture or as a QImage
 * If data is to be fetched as an image, it should be specified upfront as
 * blitting is performed when we update our FBO to keep kwin's render loop
 * as fast as possible.
 */
class KWINEFFECTS_EXPORT OffscreenQuickView : public QObject
{
    Q_OBJECT

public:
    enum class ExportMode {
        /** The contents will be available as a texture in the shared contexts. Image will be blank*/
        Texture,
        /** The contents will be blit during the update into a QImage buffer. */
        Image
    };

    /**
     * Construct a new KWinQuickView
     * Export mode will be determined by the current effectsHandler
     */
    OffscreenQuickView(QObject *parent);

    /**
     * Construct a new OffscreenQuickView with the specified @a parent and the
     * render window @a renderWindow. The render window can be used by QtQuick
     * to compute the scale factor.
     */
    OffscreenQuickView(QObject *parent, QWindow *renderWindow);

    /**
     * Construct a new OffscreenQuickView with the specified @a parent and the
     * render window @a renderWindow. The render window can be used by QtQuick
     * to compute the scale factor.
     */
    OffscreenQuickView(QObject *parent, QWindow *renderWindow, ExportMode exportMode);

    /**
     * Construct a new KWinQuickView explicitly stating an export mode
     */
    OffscreenQuickView(QObject *parent, ExportMode exportMode);

    /**
     * Note that this may change the current GL Context
     */
    ~OffscreenQuickView();

    QSize size() const;

    /**
     * The geometry of the current view
     * This may be out of sync with the current buffer size if an update is pending
     */
    void setGeometry(const QRect &rect);
    QRect geometry() const;

    void setOpacity(qreal opacity);
    qreal opacity() const;

    /**
     * Render the current scene graph into the FBO.
     * This is typically done automatically when the scene changes
     * albeit deffered by a timer
     *
     * It can be manually invoked to update the contents immediately.
     * Note this will change the GL context
     */
    void update();

    /** The invisble root item of the window*/
    QQuickItem *contentItem() const;
    QQuickWindow *window() const;

    /**
     * @brief Marks the window as visible/invisible
     * This can be used to release resources used by the window
     * The default is true.
     */
    void setVisible(bool visible);
    bool isVisible() const;

    void show();
    void hide();

    bool automaticRepaint() const;
    void setAutomaticRepaint(bool set);

    /**
     * Returns the current output of the scene graph
     */
    QImage bufferAsImage() const;

    /**
     * Inject any mouse event into the QQuickWindow.
     * Local co-ordinates are transformed
     * If it is handled the event will be accepted
     */
    void forwardMouseEvent(QEvent *mouseEvent);
    /**
     * Inject a key event into the window.
     * If it is handled the event will be accepted
     */
    void forwardKeyEvent(QKeyEvent *keyEvent);

    bool forwardTouchDown(qint32 id, const QPointF &pos, std::chrono::microseconds time);
    bool forwardTouchMotion(qint32 id, const QPointF &pos, std::chrono::microseconds time);
    bool forwardTouchUp(qint32 id, std::chrono::microseconds time);

Q_SIGNALS:
    /**
     * The frame buffer has changed, contents need re-rendering on screen
     */
    void repaintNeeded();
    void geometryChanged(const QRect &oldGeometry, const QRect &newGeometry);
    void renderRequested();
    void sceneChanged();

private:
    void handleRenderRequested();
    void handleSceneChanged();

    class Private;
    std::unique_ptr<Private> d;
};

/**
 * The KWinQuickScene class extends KWinQuickView
 * adding QML support. This will represent a context
 * powered by an engine
 */
class KWINEFFECTS_EXPORT OffscreenQuickScene : public OffscreenQuickView
{
public:
    OffscreenQuickScene(QObject *parent);
    OffscreenQuickScene(QObject *parent, ExportMode exportMode);
    OffscreenQuickScene(QObject *parent, QWindow *renderWindow);
    OffscreenQuickScene(QObject *parent, QWindow *renderWindow, ExportMode exportMode);
    ~OffscreenQuickScene();

    QQmlContext *rootContext() const;
    /** top level item in the given source*/
    QQuickItem *rootItem() const;

    void setSource(const QUrl &source);
    void setSource(const QUrl &source, const QVariantMap &initialProperties);

private:
    class Private;
    std::unique_ptr<Private> d;
};

}
