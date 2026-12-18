/*
    SPDX-FileCopyrightText: 2010 Fredrik Höglund <fredrik@kde.org>
    SPDX-FileCopyrightText: 2011 Philipp Knechtges <philipp-dev@knechtges.com>
    SPDX-FileCopyrightText: 2018 Alex Nemeth <alex.nemeth329@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "blur.h"
// KConfigSkeleton
#include "blurconfig.h"

#include "effects.h"
#include "scene/backgroundeffectitem.h"
#include "scene/windowitem.h"
#include "kwineffectsex.h"
#include "libkwineffects/kwinglplatform.h"
#include "utils/dconfig_reader.h"
#include "utils/xcbutils.h"
#include "wayland/blur_interface.h"
#include "wayland/display.h"
#include "wayland/surface_interface.h"
#include "window.h"

#include <QGuiApplication>
#include <QMatrix4x4>
#include <QScreen>
#include <QSizeF>
#include <QTime>
#include <QTimer>
#include <QWindow>
#include <QMatrix4x4>
#include <cmath> // for ceil()
#include <cstdlib>
#include <algorithm>

#include <KConfigGroup>
#include <KSharedConfig>

#include <KDecoration2/Decoration>

Q_LOGGING_CATEGORY(KWIN_BLUR, "kwin_effect_blur", QtWarningMsg)

static void ensureResources()
{
    // Must initialize resources manually because the effect is a static lib.
    Q_INIT_RESOURCE(blur);
}

namespace KWin
{

static const QByteArray s_blurAtomName = QByteArrayLiteral("_KDE_NET_WM_BLUR_BEHIND_REGION");

static QRegion blurCacheExpand(const QRegion &region, int radius)
{
    if (radius <= 0) {
        return region;
    }
    QRegion expanded;
    for (const QRect &rect : region) {
        expanded |= rect.adjusted(-radius, -radius, radius, radius);
    }
    return expanded;
}

static constexpr qint64 kBlurTileTimeoutMs = 10000;

static void blurQuadVertices(GLVertex2D *&map, const QSizeF &size)
{
    const float w = size.width();
    const float h = size.height();
    *(map++) = GLVertex2D{QVector2D(0, 0), QVector2D(0, 1)};
    *(map++) = GLVertex2D{QVector2D(w, h), QVector2D(1, 0)};
    *(map++) = GLVertex2D{QVector2D(0, h), QVector2D(0, 0)};
    *(map++) = GLVertex2D{QVector2D(0, 0), QVector2D(0, 1)};
    *(map++) = GLVertex2D{QVector2D(w, 0), QVector2D(1, 1)};
    *(map++) = GLVertex2D{QVector2D(w, h), QVector2D(1, 0)};
}

KWaylandServer::BlurManagerInterface *BlurEffect::s_blurManager = nullptr;
QTimer *BlurEffect::s_blurManagerRemoveTimer = nullptr;

BlurEffect::BlurEffect()
{
    initConfig<BlurConfig>();
    initDConfig();
    ensureResources();

    m_downsamplePass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                                QStringLiteral(":/effects/blur/shaders/vertex.vert"),
                                                                                QStringLiteral(":/effects/blur/shaders/downsample.frag"));
    if (!m_downsamplePass.shader) {
        qCWarning(KWIN_BLUR) << "Failed to load downsampling pass shader";
        return;
    } else {
        m_downsamplePass.mvpMatrixLocation = m_downsamplePass.shader->uniformLocation("modelViewProjectionMatrix");
        m_downsamplePass.offsetLocation = m_downsamplePass.shader->uniformLocation("offset");
        m_downsamplePass.halfpixelLocation = m_downsamplePass.shader->uniformLocation("halfpixel");
    }

    m_upsamplePass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                              QStringLiteral(":/effects/blur/shaders/vertex.vert"),
                                                                              QStringLiteral(":/effects/blur/shaders/upsample.frag"));
    if (!m_upsamplePass.shader) {
        qCWarning(KWIN_BLUR) << "Failed to load upsampling pass shader";
        return;
    } else {
        m_upsamplePass.mvpMatrixLocation = m_upsamplePass.shader->uniformLocation("modelViewProjectionMatrix");
        m_upsamplePass.offsetLocation = m_upsamplePass.shader->uniformLocation("offset");
        m_upsamplePass.halfpixelLocation = m_upsamplePass.shader->uniformLocation("halfpixel");
    }

    m_roundedOnscreenPass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                                     QStringLiteral(":/effects/blur/shaders/onscreen_rounded.vert"),
                                                                                     QStringLiteral(":/effects/blur/shaders/onscreen_rounded.frag"));
    if (!m_roundedOnscreenPass.shader) {
        qCWarning(KWIN_BLUR) << "Failed to load onscreen pass shader";
        return;
    } else {
        m_roundedOnscreenPass.mvpMatrixLocation = m_roundedOnscreenPass.shader->uniformLocation("modelViewProjectionMatrix");
        m_roundedOnscreenPass.colorMatrixLocation = m_roundedOnscreenPass.shader->uniformLocation("colorMatrix");
        m_roundedOnscreenPass.offsetLocation = m_roundedOnscreenPass.shader->uniformLocation("offset");
        m_roundedOnscreenPass.halfpixelLocation = m_roundedOnscreenPass.shader->uniformLocation("halfpixel");
        m_roundedOnscreenPass.boxLocation = m_roundedOnscreenPass.shader->uniformLocation("box");
        m_roundedOnscreenPass.cornerRadiusLocation = m_roundedOnscreenPass.shader->uniformLocation("cornerRadius");
        m_roundedOnscreenPass.opacityLocation = m_roundedOnscreenPass.shader->uniformLocation("opacity");
    }

    m_noisePass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                           QStringLiteral(":/effects/blur/shaders/vertex.vert"),
                                                                           QStringLiteral(":/effects/blur/shaders/noise.frag"));
    if (!m_noisePass.shader) {
        qCWarning(KWIN_BLUR) << "Failed to load noise pass shader";
        return;
    } else {
        m_noisePass.mvpMatrixLocation = m_noisePass.shader->uniformLocation("modelViewProjectionMatrix");
        m_noisePass.noiseTextureSizeLocation = m_noisePass.shader->uniformLocation("noiseTextureSize");
        m_noisePass.texStartPosLocation = m_noisePass.shader->uniformLocation("texStartPos");
    }

    initBlurStrengthValues();
    reconfigure(ReconfigureAll);
    m_tileCacheEnabled = qEnvironmentVariable("KWIN_BLUR_TILE") != QLatin1String("0");
    bool tileTimeoutOk = false;
    const qint64 tileTimeout = qEnvironmentVariable("KWIN_BLUR_TILE_TIMEOUT_MS").toLongLong(&tileTimeoutOk);
    m_tileTimeoutMs = (tileTimeoutOk && tileTimeout > 0) ? tileTimeout : kBlurTileTimeoutMs;

    if (effects->xcbConnection()) {
        net_wm_blur_region = effects->announceSupportProperty(s_blurAtomName, this);
    }

    if (effects->waylandDisplay()) {
        if (!s_blurManagerRemoveTimer) {
            s_blurManagerRemoveTimer = new QTimer(QCoreApplication::instance());
            s_blurManagerRemoveTimer->setSingleShot(true);
            s_blurManagerRemoveTimer->callOnTimeout([]() {
                s_blurManager->remove();
                s_blurManager = nullptr;
            });
        }
        s_blurManagerRemoveTimer->stop();
        if (!s_blurManager) {
            s_blurManager = new KWaylandServer::BlurManagerInterface(effects->waylandDisplay(), s_blurManagerRemoveTimer);
        }
    }

    connect(effects, &EffectsHandler::windowAdded, this, &BlurEffect::slotWindowAdded);
    connect(effects, &EffectsHandler::windowDeleted, this, &BlurEffect::slotWindowDeleted);
    connect(effects, &EffectsHandler::screenRemoved, this, &BlurEffect::slotScreenRemoved);
    connect(effects, &EffectsHandler::windowDecorationChanged, this, &BlurEffect::setupDecorationConnections);
    connect(effects, &EffectsHandler::propertyNotify, this, &BlurEffect::slotPropertyNotify);
    connect(effects, &EffectsHandler::xcbConnectionChanged, this, [this]() {
        net_wm_blur_region = effects->announceSupportProperty(s_blurAtomName, this);
    });
    connect(effects, &EffectsHandler::windowGeometryShapeChanged, this, &BlurEffect::slotWindowGeometryShapeChanged);

    // Fetch the blur regions for all windows
    const auto stackingOrder = effects->stackingOrder();
    for (EffectWindow *window : stackingOrder) {
        slotWindowAdded(window);
    }

    m_valid = true;
}

BlurEffect::~BlurEffect()
{
    // Clean up background effect items and clear blur role data.
    for (auto &[window, data] : m_windows) {
        data.effectItem.reset();
        window->setData(WindowBlurBehindRole, QVariant());
    }

    // Drop the DConfig manager reference this effect acquired; the daemon keeps
    // the manager object alive until every holder has released it.
    if (!m_dconfigPath.path().isEmpty()) {
        QDBusConnection::systemBus().disconnect(CONFIGMANAGER_SERVICE, m_dconfigPath.path(),
                                                CONFIGMANAGER_MANAGER_INTERFACE, "valueChanged",
                                                this, SLOT(onDConfigChanged(QString)));
        QDBusInterface manager(CONFIGMANAGER_SERVICE, m_dconfigPath.path(),
                               CONFIGMANAGER_MANAGER_INTERFACE, QDBusConnection::systemBus());
        manager.setTimeout(DBUS_TIMEOUT);
        manager.call(QStringLiteral("release"));
        m_dconfigPath = QDBusObjectPath();
    }

    // When compositing is restarted, avoid removing the manager immediately.
    if (s_blurManager) {
        s_blurManagerRemoveTimer->start(1000);
    }
}

void BlurEffect::initBlurStrengthValues()
{
    // This function creates an array of blur strength values that are evenly distributed

    // The range of the slider on the blur settings UI
    int numOfBlurSteps = 15;
    int remainingSteps = numOfBlurSteps;

    /*
     * Explanation for these numbers:
     *
     * The texture blur amount depends on the downsampling iterations and the offset value.
     * By changing the offset we can alter the blur amount without relying on further downsampling.
     * But there is a minimum and maximum value of offset per downsample iteration before we
     * get artifacts.
     *
     * The minOffset variable is the minimum offset value for an iteration before we
     * get blocky artifacts because of the downsampling.
     *
     * The maxOffset value is the maximum offset value for an iteration before we
     * get diagonal line artifacts because of the nature of the dual kawase blur algorithm.
     *
     * The expandSize value is the minimum value for an iteration before we reach the end
     * of a texture in the shader and sample outside of the area that was copied into the
     * texture from the screen.
     */

    // {minOffset, maxOffset, expandSize}
    blurOffsets.append({1.0, 2.0, 10}); // Down sample size / 2
    blurOffsets.append({2.0, 3.0, 20}); // Down sample size / 4
    blurOffsets.append({2.0, 5.0, 50}); // Down sample size / 8
    blurOffsets.append({3.0, 8.0, 150}); // Down sample size / 16
    // blurOffsets.append({5.0, 10.0, 400}); // Down sample size / 32
    // blurOffsets.append({7.0, ?.0});       // Down sample size / 64

    float offsetSum = 0;

    for (int i = 0; i < blurOffsets.size(); i++) {
        offsetSum += blurOffsets[i].maxOffset - blurOffsets[i].minOffset;
    }

    for (int i = 0; i < blurOffsets.size(); i++) {
        int iterationNumber = std::ceil((blurOffsets[i].maxOffset - blurOffsets[i].minOffset) / offsetSum * numOfBlurSteps);
        remainingSteps -= iterationNumber;

        if (remainingSteps < 0) {
            iterationNumber += remainingSteps;
        }

        float offsetDifference = blurOffsets[i].maxOffset - blurOffsets[i].minOffset;

        for (int j = 1; j <= iterationNumber; j++) {
            // {iteration, offset}
            blurStrengthValues.append({i + 1, blurOffsets[i].minOffset + (offsetDifference / iterationNumber) * j});
        }
    }
}

void BlurEffect::reconfigure([[maybe_unused]] ReconfigureFlags flags)
{
    // initBlurStrengthValues() is what fills these; a caller that runs before
    // it (a DConfig signal after a failed shader load, or a reconfigure from
    // the effect framework) must not index empty tables.
    if (blurStrengthValues.isEmpty() || blurOffsets.isEmpty()) {
        return;
    }

    BlurConfig::self()->read();

    // The downsample count comes from DConfig so a low-end machine can lower
    // it without a restart; the offset and noise level still come from KConfig.
    m_iterationCount = std::clamp(readDConfig<int>(QStringLiteral("iterationCount"), 4), 1, 4);
    m_disableNormalWindowBlur = readDConfig<bool>(QStringLiteral("disableNormalWindowBlur"), false);

    // BlurConfig::blurStrength() comes from kwinrc and can be set out of range
    // from outside, so bound it before it indexes blurStrengthValues.
    const int blurStrength = std::clamp(BlurConfig::blurStrength() - 1, 0, int(blurStrengthValues.size()) - 1);
    m_offset = blurStrengthValues[blurStrength].offset;
    // Keep the offset inside the range that is safe for the selected number of
    // downsample passes: beyond it the dual Kawase blur shows blocky or
    // diagonal artifacts.
    const OffsetStruct &limits = blurOffsets[m_iterationCount - 1];
    m_offset = std::clamp(m_offset, int(std::ceil(limits.minOffset)), int(limits.maxOffset));
    m_expandSize = limits.expandSize;
    m_noiseStrength = BlurConfig::noiseStrength();

    // Sync expand size to existing background effect items.
    for (auto &[window, data] : m_windows) {
        if (data.effectItem) {
            data.effectItem->setExpandSize(m_expandSize);
        }
    }

    effects->makeOpenGLContextCurrent();
    m_tileOutputs.clear();
    for (auto &[window, data] : m_windows) {
        data.lastShape = QRegion();
        data.ownDamage = QRegion();
        data.transientLayer.clear();
    }

    // Update all windows for the blur to take effect
    effects->addRepaintFull();
}

void BlurEffect::initDConfig()
{
    QDBusInterface interfaceRequire(CONFIGMANAGER_SERVICE, "/", CONFIGMANAGER_INTERFACE, QDBusConnection::systemBus());
    interfaceRequire.setTimeout(DBUS_TIMEOUT);
    QDBusReply<QDBusObjectPath> reply = interfaceRequire.call("acquireManager", "org.kde.kwin", "org.kde.kwin.effects.blur", "");
    if (!reply.isValid()) {
        qCWarning(KWIN_BLUR) << "Failed to acquire DConfig manager for blur:" << reply.error();
        return;
    }
    m_dconfigPath = reply.value();

    QDBusConnection::systemBus().connect(CONFIGMANAGER_SERVICE, m_dconfigPath.path(),
            CONFIGMANAGER_MANAGER_INTERFACE, "valueChanged", this, SLOT(onDConfigChanged(QString)));
}

void BlurEffect::onDConfigChanged(const QString &key)
{
    qCDebug(KWIN_BLUR) << "DConfig changed:" << key;
    reconfigure(ReconfigureAll);
}

template <typename T>
T BlurEffect::readDConfig(const QString &key, const T &defaultValue)
{
    // Reuse the manager object acquired in initDConfig(); acquiring a new one
    // for every read costs an extra D-Bus round trip per key.
    if (m_dconfigPath.path().isEmpty()) {
        return defaultValue;
    }

    QDBusInterface manager(CONFIGMANAGER_SERVICE, m_dconfigPath.path(),
                           CONFIGMANAGER_MANAGER_INTERFACE, QDBusConnection::systemBus());
    manager.setTimeout(DBUS_TIMEOUT);
    const QDBusReply<QDBusVariant> reply = manager.call(QStringLiteral("value"), key);
    if (!reply.isValid()) {
        qCDebug(KWIN_BLUR) << "DConfig read failed for" << key << reply.error();
        return defaultValue;
    }
    const QVariant value = reply.value().variant();
    if (!value.canConvert<T>()) {
        qCDebug(KWIN_BLUR) << "DConfig value has an unexpected type for" << key << value;
        return defaultValue;
    }
    return value.value<T>();
}

void BlurEffect::updateBlurRegion(EffectWindow *w)
{
    QRegion region;
    bool valid = false;

    if (net_wm_blur_region != XCB_ATOM_NONE) {
        const QByteArray value = w->readProperty(net_wm_blur_region, XCB_ATOM_CARDINAL, 32);
        if (value.size() > 0 && !(value.size() % (4 * sizeof(uint32_t)))) {
            const uint32_t *cardinals = reinterpret_cast<const uint32_t *>(static_cast<const void *>(value.constData()));
            for (unsigned int i = 0; i < value.size() / sizeof(uint32_t);) {
                int x = cardinals[i++];
                int y = cardinals[i++];
                int w = cardinals[i++];
                int h = cardinals[i++];
                region += Xcb::fromXNative(QRect(x, y, w, h)).toRect();
            }
        }
        valid = !value.isNull();
    }

    KWaylandServer::SurfaceInterface *surf = w->surface();

    if (surf && surf->blur()) {
        region = surf->blur()->region();
        valid = true;
    }

    if (auto internal = w->internalWindow()) {
        const auto property = internal->property("kwin_blur");
        if (property.isValid()) {
            region = property.value<QRegion>();
            valid = true;
        }
    }
    if (!valid && w->isSwitcherWin())
        valid = true;

    if (valid) {
        m_windows[w].region = region;
        if (region.isEmpty()) {
            w->setData(WindowBlurBehindRole, 1);
        } else {
            w->setData(WindowBlurBehindRole, region);
        }
        updateBackgroundEffectItem(w, region, true);
    } else {
        if (auto it = m_windows.find(w); it != m_windows.end()) {
            updateBackgroundEffectItem(w, QRegion(), false);
            w->setData(WindowBlurBehindRole, QVariant());
            effects->makeOpenGLContextCurrent();
            for (auto &[screen, output] : m_tileOutputs) {
                output.layers.erase(w);
            }
            m_windows.erase(it);
        }
    }
}

void BlurEffect::updateBackgroundEffectItem(EffectWindow *w, const QRegion &region, bool valid)
{
    auto it = m_windows.find(w);
    if (it == m_windows.end()) {
        return;
    }

    BlurEffectData &data = it->second;

    if (valid) {
        QRegion effectiveRegion = region;
        if (effectiveRegion.isEmpty()) {
            // Empty region means blur the whole window.
            effectiveRegion = w->rect().toRect();
        }

        if (!data.effectItem) {
            auto *windowItem = static_cast<EffectWindowImpl *>(w)->windowItem();
            if (windowItem) {
                data.effectItem = std::make_unique<BackgroundEffectItem>(windowItem->scene(), windowItem);
            }
        }
        if (data.effectItem) {
            data.effectItem->setExpandSize(m_expandSize);
            data.effectItem->setRegion(effectiveRegion);
        }
    } else {
        data.effectItem.reset();
    }
}

void BlurEffect::slotWindowAdded(EffectWindow *w)
{
    KWaylandServer::SurfaceInterface *surf = w->surface();

    if (surf) {
        windowBlurChangedConnections[w] = connect(surf, &KWaylandServer::SurfaceInterface::blurChanged, this, [this, w]() {
            if (w) {
                updateBlurRegion(w);
            }
        });
    }
    if (auto internal = w->internalWindow()) {
        internal->installEventFilter(this);
    }

    setupDecorationConnections(w);
    updateBlurRegion(w);
}

void BlurEffect::slotWindowDeleted(EffectWindow *w)
{
    if (auto it = m_windows.find(w); it != m_windows.end()) {
        effects->makeOpenGLContextCurrent();
        m_windows.erase(it);
    }
    for (auto &[screen, output] : m_tileOutputs) {
        if (auto layer = output.layers.find(w); layer != output.layers.end()) {
            effects->makeOpenGLContextCurrent();
            output.layers.erase(layer);
        }
    }
    if (auto it = windowBlurChangedConnections.find(w); it != windowBlurChangedConnections.end()) {
        disconnect(*it);
        windowBlurChangedConnections.erase(it);
    }
}

void BlurEffect::slotScreenRemoved(KWin::EffectScreen *screen)
{
    for (auto &[window, data] : m_windows) {
        if (auto it = data.render.find(screen); it != data.render.end()) {
            effects->makeOpenGLContextCurrent();
            data.render.erase(it);
        }
    }
    if (auto it = m_tileOutputs.find(screen); it != m_tileOutputs.end()) {
        effects->makeOpenGLContextCurrent();
        m_tileOutputs.erase(it);
    }
}

void BlurEffect::slotPropertyNotify(EffectWindow *w, long atom)
{
    if (w && atom == net_wm_blur_region && net_wm_blur_region != XCB_ATOM_NONE) {
        updateBlurRegion(w);
    }
}

void BlurEffect::setupDecorationConnections(EffectWindow *w)
{
    if (!w->decoration()) {
        return;
    }

    connect(w->decoration(), &KDecoration2::Decoration::blurRegionChanged, this, [this, w]() {
        updateBlurRegion(w);
    });
}

bool BlurEffect::eventFilter(QObject *watched, QEvent *event)
{
    auto internal = qobject_cast<QWindow *>(watched);
    if (internal && event->type() == QEvent::DynamicPropertyChange) {
        QDynamicPropertyChangeEvent *pe = static_cast<QDynamicPropertyChangeEvent *>(event);
        if (pe->propertyName() == "kwin_blur") {
            if (auto w = effects->findWindow(internal)) {
                updateBlurRegion(w);
            }
        }
    }
    return false;
}

bool BlurEffect::enabledByDefault()
{
    GLPlatform *gl = GLPlatform::instance();

    if (gl->isIntel() && gl->chipClass() < SandyBridge) {
        return false;
    }
    if (gl->isPanfrost() && gl->chipClass() <= MaliT8XX) {
        return false;
    }
    // The blur effect works, but is painfully slow (FPS < 5) on Mali and VideoCore
    if (gl->isLima() || gl->isVideoCore4() || gl->isVideoCore3D()) {
        return false;
    }
    if (gl->isSoftwareEmulation()) {
        return false;
    }

    return true;
}

bool BlurEffect::supported()
{
    return effects->isOpenGLCompositing() && GLFramebuffer::supported() && GLFramebuffer::blitSupported();
}

bool BlurEffect::decorationSupportsBlurBehind(const EffectWindow *w) const
{
    return w->decoration() && !w->decoration()->blurRegion().isNull();
}

QRegion BlurEffect::decorationBlurRegion(const EffectWindow *w) const
{
    if (!decorationSupportsBlurBehind(w)) {
        return QRegion();
    }
    QRegion decorationRegion = QRegion(w->decoration()->rect()) - w->decorationInnerRect().toRect();
    //! we return only blurred regions that belong to decoration region
    return decorationRegion.intersected(w->decoration()->blurRegion());
}

QRegion BlurEffect::blurRegion(EffectWindow *w) const
{
    QRegion region;

    if (auto it = m_windows.find(w); it != m_windows.end()) {
        const QVariant value = w->data(WindowBlurBehindRole);
        const QRegion &appRegion = qvariant_cast<QRegion>(value);
        if (!appRegion.isEmpty()) {
            if (w->decorationHasAlpha() && decorationSupportsBlurBehind(w)) {
                region = decorationBlurRegion(w);
            }
            region |= appRegion.translated(w->contentsRect().topLeft().toPoint()) & w->decorationInnerRect().toRect();
        } else {
            // An empty region means that the blur effect should be enabled
            // for the whole window.
            region = w->rect().toRect();
        }
    } else if (w->decorationHasAlpha() && decorationSupportsBlurBehind(w)) {
        // If the client hasn't specified a blur region, we'll only enable
        // the effect behind the decoration.
        region = decorationBlurRegion(w);
    }

    return region;
}

void BlurEffect::prePaintScreen(ScreenPrePaintData &data, std::chrono::milliseconds presentTime)
{
    m_currentBlur = QRegion();
    m_currentScreen = effects->waylandDisplay() ? data.screen : nullptr;
    m_currentOutput = data.screen;
    m_frameDamage = QRegion();
    m_stackingOrder = effects->stackingOrder();

    effects->prePaintScreen(data, presentTime);
    m_genericPaint = data.mask & (PAINT_SCREEN_TRANSFORMED | PAINT_SCREEN_WITH_TRANSFORMED_WINDOWS);
}

void BlurEffect::prePaintWindow(EffectWindow *w, WindowPrePaintData &data, std::chrono::milliseconds presentTime)
{
    // this effect relies on prePaintWindow being called in the bottom to top order

    effects->prePaintWindow(w, data, presentTime);

    if (data.opaque.intersects(m_currentBlur)) {
        // to blur an area partially we have to shrink the opaque area of a window
        QRegion newOpaque;
        for (const QRect &rect : data.opaque) {
            newOpaque |= rect.adjusted(m_expandSize, m_expandSize, -m_expandSize, -m_expandSize);
        }
        data.opaque = newOpaque;

        // we don't have to blur a region we don't see
        m_currentBlur -= newOpaque;
    }

    const QRegion region = blurRegion(w).translated(w->pos().toPoint());
    const QRegion blurShape = region & effects->virtualScreenGeometry();
    const QRegion blurArea = region.boundingRect();
    // A generic paint repaints every window over the whole screen, so data.paint
    // carries no damage information; treating it as damage would invalidate all
    // tiles on every animation frame.
    const bool genericPaint = m_genericPaint;

    auto it = m_windows.find(w);
    if (it != m_windows.end()) {
        it->second.transformed = data.mask & PAINT_WINDOW_TRANSFORMED;
    }
    if (it != m_windows.end() && !blurArea.isEmpty()) {
        if (it->second.genericPaint && !genericPaint) {
            // The framebuffer may have changed during the generic paint frames
            // without any damage being attributed to the windows.
            for (auto &[screen, output] : m_tileOutputs) {
                if (auto layer = output.layers.find(w); layer != output.layers.end()) {
                    layer->second.invalidateAll();
                }
            }
        }
        if (!genericPaint) {
            const QRegion touched = (data.paint | m_frameDamage) & blurShape;
            if (!touched.isEmpty()) {
                data.paint |= blurCacheExpand(touched, m_expandSize) & blurShape;
            }
            if (!it->second.lastShape.isEmpty()) {
                data.paint |= it->second.lastShape - blurShape;
            }
        }
        it->second.genericPaint = genericPaint;
        it->second.ownDamage = genericPaint ? QRegion() : data.paint;
        it->second.belowDamage = genericPaint ? QRegion() : m_frameDamage;
        if (!genericPaint && m_tileCacheEnabled && !it->second.belowDamage.isEmpty()) {
            if (auto output = m_tileOutputs.find(m_currentOutput); output != m_tileOutputs.end()) {
                if (auto layer = output->second.layers.find(w); layer != output->second.layers.end()) {
                    layer->second.invalidate(it->second.belowDamage, effects->renderTargetScale(), m_expandSize);
                }
            }
        }
    }

    if (!genericPaint) {
        m_frameDamage |= data.paint;
    }
    m_currentBlur |= blurArea;
}

bool BlurEffect::hasBlur(const EffectWindow *w) const
{
    for (const auto &data : effects->blockEffects()) {
        if (data.effect == "blur" && data.window == w) {
            return false;
        }
    }

    if (effects->activeFullScreenEffect() && !w->data(WindowForceBlurRole).toBool()) {
        return false;
    }

    if (w->isDesktop()) {
        return false;
    }

    // The switch only suppresses the blur of ordinary windows; every other
    // window kind (docks, dialogs, ...) keeps the blur the user asked for, and
    // a fullscreen effect forcing the blur role still wins.
    if (m_disableNormalWindowBlur && w->isNormalWindow() && !w->data(WindowForceBlurRole).toBool()) {
        return false;
    }

    return true;
}

bool BlurEffect::shouldBlur(const EffectWindow *w, int mask, const WindowPaintData &data) const
{
    if (!hasBlur(w)) {
        return false;
    }

    bool scaled = !qFuzzyCompare(data.xScale(), 1.0) && !qFuzzyCompare(data.yScale(), 1.0);
    bool translated = data.xTranslation() || data.yTranslation();

    if ((scaled || (translated || (mask & PAINT_WINDOW_TRANSFORMED))) && !w->data(WindowForceBlurRole).toBool()) {
        return false;
    }

    return true;
}

void BlurEffect::drawWindow(EffectWindow *w, int mask, const QRegion &region, WindowPaintData &data)
{
    blur(w, mask, region, data);

    // Draw the window over the blurred area
    effects->drawWindow(w, mask, region, data);
}

GLTexture *BlurEffect::ensureNoiseTexture()
{
    if (m_noiseStrength == 0) {
        return nullptr;
    }

    const qreal scale = std::max(1.0, QGuiApplication::primaryScreen()->logicalDotsPerInch() / 96.0);
    if (!m_noisePass.noiseTexture || m_noisePass.noiseTextureScale != scale || m_noisePass.noiseTextureStength != m_noiseStrength) {
        // Init randomness based on time
        std::srand(static_cast<unsigned int>(QTime::currentTime().msec()));

        QImage noiseImage(QSize(256, 256), QImage::Format_Grayscale8);

        for (int y = 0; y < noiseImage.height(); y++) {
            uint8_t *noiseImageLine = (uint8_t *)noiseImage.scanLine(y);

            for (int x = 0; x < noiseImage.width(); x++) {
                noiseImageLine[x] = std::rand() % m_noiseStrength;
            }
        }

        noiseImage = noiseImage.scaled(noiseImage.size() * scale);

        m_noisePass.noiseTexture = std::make_unique<GLTexture>(noiseImage);
        if (!m_noisePass.noiseTexture) {
            return nullptr;
        }
        m_noisePass.noiseTexture->setFilter(GL_NEAREST);
        m_noisePass.noiseTexture->setWrapMode(GL_REPEAT);
        m_noisePass.noiseTextureScale = scale;
        m_noisePass.noiseTextureStength = m_noiseStrength;
    }

    return m_noisePass.noiseTexture.get();
}

void BlurEffect::blur(EffectWindow *w, int mask, const QRegion &region, WindowPaintData &data)
{
    auto it = m_windows.find(w);
    if (it == m_windows.end()) {
        return;
    }

    constexpr int NORMAL_FRAME = 0;
    constexpr int PROTECTED_FRAME = 1;
    BlurEffectData &blurInfo = it->second;
    const bool protectedFrame = effects->captureFrameGeneration();
    BlurRenderData &renderInfo = blurInfo.render[m_currentScreen][protectedFrame ? PROTECTED_FRAME : NORMAL_FRAME];
    if (!shouldBlur(w, mask, data)) {
        return;
    }
    QRect screen = effects->virtualScreenGeometry();
    const bool scaled = data.xScale() != 1 || data.yScale() != 1;
    const bool translated = data.xTranslation() || data.yTranslation();
    const bool transformed = scaled || translated;
    // Compute the effective blur shape. Note that if the window is transformed, so will be the blur shape.
    QRegion blurShape = blurRegion(w).translated(w->pos().toPoint()) & screen;
    if (scaled) {
        QPoint pt = blurShape.boundingRect().topLeft();
        QRegion scaledShape;
        for (const QRect &r : blurShape) {
            const QPointF topLeft(pt.x() + (r.x() - pt.x()) * data.xScale() + data.xTranslation(),
                                  pt.y() + (r.y() - pt.y()) * data.yScale() + data.yTranslation());
            const QPoint bottomRight(std::floor(topLeft.x() + r.width() * data.xScale()) - 1,
                                     std::floor(topLeft.y() + r.height() * data.yScale()) - 1);
            scaledShape |= QRect(QPoint(std::floor(topLeft.x()), std::floor(topLeft.y())), bottomRight);
        }
        blurShape = scaledShape;
    } else if (translated) {
        QRegion translatedShape;
        for (const QRect &r : blurShape) {
            const QRectF t = QRectF(r).translated(data.xTranslation(), data.yTranslation());
            const QPoint topLeft(std::ceil(t.x()), std::ceil(t.y()));
            const QPoint bottomRight(std::floor(t.x() + t.width() - 1), std::floor(t.y() + t.height() - 1));
            translatedShape |= QRect(topLeft, bottomRight);
        }
        blurShape = translatedShape;
    }

    // covered[i] is the area covered by at least i + 1 blur layers above.
    QRegion skip;
    if (!transformed && !blurInfo.transformed) {
        QRegion covered[3];
        for (auto stacked = m_stackingOrder.crbegin(); stacked != m_stackingOrder.crend();
             ++stacked) {
            EffectWindow *other = *stacked;
            if (other == w) {
                skip = blurShape & covered[2];
                break;
            }
            auto found = m_windows.find(other);
            if (found == m_windows.end() || found->second.transformed || !other->isVisible()
                || !hasBlur(other)) {
                continue;
            }
            const QRegion shape = blurRegion(other).translated(other->pos().toPoint()) & screen;
            covered[2] |= covered[1] & shape;
            covered[1] |= covered[0] & shape;
            covered[0] |= shape;
        }
    }

    // Get the effective shape that will be actually blurred. It's possible that all of it will be clipped.
    const QRegion effectiveShape = (blurShape & region) - skip;
    if (effectiveShape.isEmpty()) {
        return;
    }

    GLenum textureFormat = GL_RGBA8;
    if (GLFramebuffer::currentFramebuffer() && GLFramebuffer::currentFramebuffer()->colorAttachment()) {
        textureFormat = GLFramebuffer::currentFramebuffer()->colorAttachment()->internalFormat();
    }

    const qreal scale = effects->renderTargetScale();
    const auto opacity = w->opacity() * data.opacity();
    const QRect outputDeviceRect = scaledRect(QRectF(m_currentOutput->geometry()), scale).toAlignedRect();
    const QRectF transformedRect = QRectF{
        w->frameGeometry().x() + data.xTranslation(),
        w->frameGeometry().y() + data.yTranslation(),
        w->frameGeometry().width() * data.xScale(),
        w->frameGeometry().height() * data.yScale(),
    };
    const QPointF noiseAnchor = scaledRect(QRectF(blurShape.boundingRect()), scale).topLeft();

    const bool cacheTiles = !protectedFrame && m_tileCacheEnabled;
    const qint64 nowMs = BlurTileCache::nowMs();
    const BlurTileProfile profile{
        .iterationCount = m_iterationCount,
        .offset = m_offset,
        .scale = scale,
        .expandSize = m_expandSize,
        .format = textureFormat,
    };
    BlurTileCache *layer = cacheTiles ? &m_tileOutputs[m_currentOutput].layers[w] : &blurInfo.transientLayer;
    if (cacheTiles) {
        layer->evictExpired(nowMs, m_tileTimeoutMs);
    }
    if (!cacheTiles) {
        // Keep the allocations for reuse, but never trust their content without a cache.
        layer->invalidateAll();
    } else {
        if (blurInfo.lastShape != blurShape) {
            // In a simple repaint only the damaged region is fresh in the
            // framebuffer, so tiles cached for the old shape may hold stale
            // pixels once the shape changes.
            if (!blurInfo.genericPaint) {
                layer->invalidateAll();
            }
            blurInfo.lastShape = blurShape;
        }
        if (!blurInfo.genericPaint) {
            QRegion extraDamage = region & blurShape;
            extraDamage -= blurInfo.ownDamage;
            if (!extraDamage.isEmpty()) {
                layer->invalidate(extraDamage, scale, m_expandSize);
            }
        }
    }

    if (!layer->plan(effectiveShape, outputDeviceRect, profile, nowMs)) {
        return;
    }
    const bool hasMisses = layer->computedCount() > 0;
    const QRect &computeDeviceRect = layer->computeDeviceRect();
    const QRect &backgroundRect = layer->backgroundRect();
    const int vertexCount = layer->vertexCount();

    // Upload the geometry: the first 6 vertices are used when downsampling and upsampling offscreen,
    // the remaining vertices are used when rendering on the screen.
    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    vbo->reset();
    vbo->setAttribLayout(GLVertexBuffer::GLVertex2DLayout, 2, sizeof(GLVertex2D));

    if (auto map = static_cast<GLVertex2D *>(vbo->map((6 + vertexCount) * sizeof(GLVertex2D)))) {
        if (hasMisses) {
            blurQuadVertices(map, backgroundRect.size());
        } else {
            map += 6;
        }
        layer->writeVertices(map);
        vbo->unmap();
    } else {
        qCWarning(KWIN_BLUR) << "Failed to map vertex buffer";
        return;
    }

    vbo->bindArrays();

    if (hasMisses) {
        // Maybe reallocate offscreen render targets. Keep in mind that the first one contains
        // original background behind the window, it's not blurred.
        const auto levelSize = [&](size_t level) {
            return (backgroundRect.size() / (1 << level)).expandedTo(QSize(1, 1));
        };
        const QSize baseTextureSize = levelSize(0);
        bool reallocate = renderInfo.framebuffers.size() != static_cast<std::vector<std::unique_ptr<GLFramebuffer>>::size_type>(m_iterationCount + 1)
            || renderInfo.textures[0]->internalFormat() != textureFormat;
        for (size_t i = 0; !reallocate && i <= static_cast<size_t>(m_iterationCount); ++i) {
            reallocate = renderInfo.textures[i]->size() != levelSize(i);
        }

        if (reallocate) {
            renderInfo.framebuffers.clear();
            renderInfo.textures.clear();
            renderInfo.upFramebuffers.clear();
            renderInfo.upTextures.clear();

            for (size_t i = 0; i <= static_cast<size_t>(m_iterationCount); ++i) {
                const QSize textureSize = levelSize(i);
                auto texture = std::make_unique<GLTexture>(textureFormat, textureSize);
                if (!texture) {
                    qCWarning(KWIN_BLUR) << "Failed to allocate an offscreen texture";
                    vbo->unbindArrays();
                    return;
                }
                texture->setFilter(GL_LINEAR);
                texture->setWrapMode(GL_CLAMP_TO_EDGE);

                auto framebuffer = std::make_unique<GLFramebuffer>(texture.get());
                if (!framebuffer->valid()) {
                    qCWarning(KWIN_BLUR) << "Failed to create an offscreen framebuffer";
                    vbo->unbindArrays();
                    return;
                }
                renderInfo.textures.push_back(std::move(texture));
                renderInfo.framebuffers.push_back(std::move(framebuffer));
            }

            renderInfo.upTextures.resize(renderInfo.textures.size());
            renderInfo.upFramebuffers.resize(renderInfo.textures.size());
            for (size_t i = 1; i + 1 < renderInfo.textures.size(); ++i) {
                const auto &source = renderInfo.textures[i];
                auto texture = std::make_unique<GLTexture>(textureFormat, source->size());
                if (!texture) {
                    qCWarning(KWIN_BLUR) << "Failed to allocate an upsample texture";
                    vbo->unbindArrays();
                    return;
                }
                texture->setFilter(GL_LINEAR);
                texture->setWrapMode(GL_CLAMP_TO_EDGE);

                auto framebuffer = std::make_unique<GLFramebuffer>(texture.get());
                if (!framebuffer->valid()) {
                    qCWarning(KWIN_BLUR) << "Failed to create an upsample framebuffer";
                    vbo->unbindArrays();
                    return;
                }
                renderInfo.upTextures[i] = std::move(texture);
                renderInfo.upFramebuffers[i] = std::move(framebuffer);
            }
        }

        const QPoint renderTargetOrigin = scaledRect(QRectF(effects->renderTargetRect()), scale).topLeft().toPoint();
        const QRect captureSource(computeDeviceRect.topLeft() - renderTargetOrigin, computeDeviceRect.size());
        renderInfo.framebuffers[0]->blitFromFramebuffer(captureSource, QRect(QPoint(0, 0), baseTextureSize));

        // The downsample pass of the dual Kawase algorithm: the background will be scaled down 50% every iteration.
        {
            ShaderManager::instance()->pushShader(m_downsamplePass.shader.get());

            QMatrix4x4 projectionMatrix;
            projectionMatrix.ortho(QRectF(0.0, 0.0, backgroundRect.width(), backgroundRect.height()));

            m_downsamplePass.shader->setUniform(m_downsamplePass.mvpMatrixLocation, projectionMatrix);
            m_downsamplePass.shader->setUniform(m_downsamplePass.offsetLocation, float(m_offset));

            for (size_t i = 1; i < renderInfo.framebuffers.size(); ++i) {
                const auto &read = renderInfo.framebuffers[i - 1];
                const auto &draw = renderInfo.framebuffers[i];

                if (!read->colorAttachment()) {
                    continue;
                }

                const QVector2D halfpixel(0.5 / read->colorAttachment()->width(),
                                          0.5 / read->colorAttachment()->height());
                m_downsamplePass.shader->setUniform(m_downsamplePass.halfpixelLocation, halfpixel);

                read->colorAttachment()->bind();

                GLFramebuffer::pushFramebuffer(draw.get());
                vbo->draw(GL_TRIANGLES, 0, 6);
                GLFramebuffer::popFramebuffer();
            }

            ShaderManager::instance()->popShader();
        }

        // The upsample pass of the dual Kawase algorithm: the background will be scaled up 200% every iteration.
        {
            ShaderManager::instance()->pushShader(m_upsamplePass.shader.get());

            QMatrix4x4 projectionMatrix;
            projectionMatrix.ortho(QRectF(0.0, 0.0, backgroundRect.width(), backgroundRect.height()));

            m_upsamplePass.shader->setUniform(m_upsamplePass.mvpMatrixLocation, projectionMatrix);
            m_upsamplePass.shader->setUniform(m_upsamplePass.offsetLocation, float(m_offset));

            for (size_t i = renderInfo.framebuffers.size() - 1; i > 1; --i) {
                const bool firstUpsampleStep = i == renderInfo.framebuffers.size() - 1;
                GLFramebuffer::pushFramebuffer(renderInfo.upFramebuffers[i - 1].get());
                const auto &read = firstUpsampleStep
                    ? renderInfo.framebuffers[i]
                    : renderInfo.upFramebuffers[i];

                const QVector2D halfpixel(0.5 / read->colorAttachment()->width(),
                                          0.5 / read->colorAttachment()->height());
                m_upsamplePass.shader->setUniform(m_upsamplePass.halfpixelLocation, halfpixel);

                read->colorAttachment()->bind();

                vbo->draw(GL_TRIANGLES, 0, 6);

                GLFramebuffer::popFramebuffer();
            }

            ShaderManager::instance()->popShader();
        }

        // Copy the blurred result of every missing tile out of the chain result.
        const auto &resultFramebuffer = renderInfo.textures.size() > 2
            ? renderInfo.upFramebuffers[1]
            : renderInfo.framebuffers[1];
        layer->storeComputed(resultFramebuffer.get());
    }

    const float modulation = opacity * opacity;
    const QVariant valueRadius = w->data(WindowRadiusRole);
    if (valueRadius.isValid() || w->isScissorForce()) {
        ShaderManager::instance()->pushShader(m_roundedOnscreenPass.shader.get());

        QPointF cornerRadius;
        if (valueRadius.isValid()) {
            cornerRadius = valueRadius.toPointF();
            const qreal xMin{ std::min(cornerRadius.x(), w->width() / 2.0) };
            const qreal yMin{ std::min(cornerRadius.y(), w->height() / 2.0) };
            const qreal minRadius{ std::min(xMin, yMin) };
            cornerRadius = QPointF(minRadius, minRadius);
        } else if (w->isScissorForce()) {
            float r = effectsEx->getOsRadius() * effectsEx->getOsScale();
            cornerRadius = QPointF(r, r);
        }

        const int radius = cornerRadius.x();

        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

        for (const BlurTileSlot &slot : layer->slots()) {
            QMatrix4x4 projectionMatrix = data.projectionMatrix();
            projectionMatrix.translate(slot.deviceRect.x(), slot.deviceRect.y());

            const QVector2D halfpixel(0.5 / slot.tile->texture->width(),
                                      0.5 / slot.tile->texture->height());
            const QRectF nativeBox = scaledRect(transformedRect, scale).translated(-slot.deviceRect.topLeft());

            m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.mvpMatrixLocation, projectionMatrix);
            m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.halfpixelLocation, halfpixel);
            m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.offsetLocation, float(m_offset));
            m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.boxLocation, QVector4D(nativeBox.x() + nativeBox.width() * 0.5, nativeBox.y() + nativeBox.height() * 0.5, nativeBox.width() * 0.5, nativeBox.height() * 0.5));
            m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.cornerRadiusLocation, QVector4D(radius, radius, radius, radius));
            m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.opacityLocation, modulation);

            slot.tile->texture->bind();
            vbo->draw(GL_TRIANGLES, 6 + slot.vertexOffset, slot.vertexCount);
        }

        glDisable(GL_BLEND);

        ShaderManager::instance()->popShader();
    } else {
        ShaderManager::instance()->pushShader(m_upsamplePass.shader.get());

        const int passes = modulation < 1.0 ? 2 : 1;
        for (int pass = 0; pass < passes; ++pass) {
            if (modulation < 1.0) {
                glEnable(GL_BLEND);
                const float alpha = pass == 0
                    ? modulation
                    : 1.0f - (1.0f - opacity) * (1.0f - opacity);
                glBlendColor(0, 0, 0, alpha);
                glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA);
            }
            for (const BlurTileSlot &slot : layer->slots()) {
                QMatrix4x4 projectionMatrix = data.projectionMatrix();
                projectionMatrix.translate(slot.deviceRect.x(), slot.deviceRect.y());

                const QVector2D halfpixel(0.5 / slot.tile->texture->width(),
                                          0.5 / slot.tile->texture->height());

                m_upsamplePass.shader->setUniform(m_upsamplePass.mvpMatrixLocation, projectionMatrix);
                m_upsamplePass.shader->setUniform(m_upsamplePass.halfpixelLocation, halfpixel);
                m_upsamplePass.shader->setUniform(m_upsamplePass.offsetLocation, float(m_offset));

                slot.tile->texture->bind();
                vbo->draw(GL_TRIANGLES, 6 + slot.vertexOffset, slot.vertexCount);
            }
        }
        if (modulation < 1.0) {
            glDisable(GL_BLEND);
        }

        ShaderManager::instance()->popShader();
    }

    if (m_noiseStrength > 0) {
        // Apply an additive noise onto the blurred image. The noise is useful to mask banding
        // artifacts, which often happens due to the smooth color transitions in the blurred image.

        glEnable(GL_BLEND);
        if (data.opacity() < 1.0) {
            glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE);
        } else {
            glBlendFunc(GL_ONE, GL_ONE);
        }

        if (GLTexture *noiseTexture = ensureNoiseTexture()) {
            ShaderManager::instance()->pushShader(m_noisePass.shader.get());

            m_noisePass.shader->setUniform(m_noisePass.noiseTextureSizeLocation, QVector2D(noiseTexture->width(), noiseTexture->height()));
            m_noisePass.shader->setUniform(m_noisePass.texStartPosLocation, QVector2D(noiseAnchor));
            noiseTexture->bind();

            for (const BlurTileSlot &slot : layer->slots()) {
                QMatrix4x4 projectionMatrix = data.projectionMatrix();
                projectionMatrix.translate(slot.deviceRect.x(), slot.deviceRect.y());
                m_noisePass.shader->setUniform(m_noisePass.mvpMatrixLocation, projectionMatrix);
                vbo->draw(GL_TRIANGLES, 6 + slot.vertexOffset, slot.vertexCount);
            }

            ShaderManager::instance()->popShader();
        }

        glDisable(GL_BLEND);
    }

    vbo->unbindArrays();

    const int tiles = int(layer->slots().size());
    qCDebug(KWIN_BLUR) << "tile blur" << w->caption()
                       << "tiles" << tiles
                       << "hits" << tiles - layer->computedCount()
                       << "new" << layer->computedCount()
                       << "cache" << cacheTiles;

    if (!protectedFrame) {
        blurInfo.lastShape = blurShape;
    }
}

bool BlurEffect::isActive() const
{
    return m_valid && !effects->isScreenLocked();
}

bool BlurEffect::blocksDirectScanout() const
{
    return false;
}

void BlurEffect::slotWindowGeometryShapeChanged(KWin::EffectWindow *w, const QRectF &old)
{
    if(w) {
        updateBlurRegion(w);
    }

}
} // namespace KWin
