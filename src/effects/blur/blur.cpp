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
#include "scene/item.h"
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
static constexpr int s_menuVeilExtent = 200;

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

static QSize blurTextureSize(const QSize &size, int scale)
{
    return QSize((size.width() + scale - 1) / scale,
                 (size.height() + scale - 1) / scale)
        .expandedTo(QSize(1, 1));
}

static QRect blurScaleRect(const QRectF &rect, qreal scaleX, qreal scaleY)
{
    return QRectF(rect.x() * scaleX, rect.y() * scaleY,
                  rect.width() * scaleX, rect.height() * scaleY)
        .toAlignedRect();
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

    // The menu veil shader is optional: keep the existing blur effect working if it fails to load.
    m_veilPass.shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                          QStringLiteral(":/effects/blur/shaders/onscreen_rounded.vert"),
                                                                          QStringLiteral(":/effects/blur/shaders/menuveil.frag"));
    if (!m_veilPass.shader) {
        qCWarning(KWIN_BLUR) << "Failed to load menu veil pass shader";
    } else {
        m_veilPass.mvpMatrixLocation = m_veilPass.shader->uniformLocation("modelViewProjectionMatrix");
        m_veilPass.uvStepLocation = m_veilPass.shader->uniformLocation("kernelStep");
        m_veilPass.boxLocation = m_veilPass.shader->uniformLocation("box");
        m_veilPass.radiusLocation = m_veilPass.shader->uniformLocation("cornerRadius");
        m_veilPass.maxDistanceLocation = m_veilPass.shader->uniformLocation("maxDistance");
        m_veilPass.opacityLocation = m_veilPass.shader->uniformLocation("opacity");
    }

    initBlurStrengthValues();
    reconfigure(ReconfigureAll);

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
    connect(effects, &EffectsHandler::windowDecorationChanged, this, [this](EffectWindow *w) {
        setupDecorationConnections(w);
        updateBlurRegion(w);
    });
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

    effects->makeOpenGLContextCurrent();
    m_veils.clear();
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
    if (!m_decorationDconfigPath.path().isEmpty()) {
        QDBusConnection::systemBus().disconnect(CONFIGMANAGER_SERVICE, m_decorationDconfigPath.path(),
                                                CONFIGMANAGER_MANAGER_INTERFACE, "valueChanged",
                                                this, SLOT(onDecorationDConfigChanged(QString)));
        QDBusInterface manager(CONFIGMANAGER_SERVICE, m_decorationDconfigPath.path(),
                               CONFIGMANAGER_MANAGER_INTERFACE, QDBusConnection::systemBus());
        manager.setTimeout(DBUS_TIMEOUT);
        manager.call(QStringLiteral("release"));
        m_decorationDconfigPath = QDBusObjectPath();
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

    // The downsample start level comes from DConfig so a low-end machine can
    // raise it without a restart; the offset and noise level still come from KConfig.
    m_downsampleStartLevel = std::clamp(readDConfig<int>(QStringLiteral("downsampleStartLevel"), 0), 0, int(blurOffsets.size()) - 1);
    m_disableNormalWindowBlur = readDConfig<bool>(QStringLiteral("disableNormalWindowBlur"), false);

    const bool wasMenuVeilBlur = m_menuVeilBlur;
    m_menuVeilBlur = readMenuVeilBlur();
    if (!m_menuVeilBlur) {
        clearMenuVeils();
    } else if (!wasMenuVeilBlur) {
        for (auto &[window, veil] : m_veils) {
            veil.cacheValid = false;
        }
    }

    // BlurConfig::blurStrength() comes from kwinrc and can be set out of range
    // from outside, so bound it before it indexes blurStrengthValues.
    const int blurStrength = std::clamp(BlurConfig::blurStrength() - 1, 0, int(blurStrengthValues.size()) - 1);
    m_offset = blurStrengthValues[blurStrength].offset;
    // Keep the offset inside the range that is safe for the deepest level:
    // beyond it the dual Kawase blur shows blocky or diagonal artifacts.
    const OffsetStruct &limits = blurOffsets.back();
    m_offset = std::clamp(m_offset, int(std::ceil(limits.minOffset)), int(limits.maxOffset));
    m_expandSize = limits.expandSize;
    m_noiseStrength = BlurConfig::noiseStrength();

    // Sync expand size to existing background effect items.
    for (auto &[window, data] : m_windows) {
        if (data.effectItem) {
            data.effectItem->setExpandSize(m_expandSize);
        }
    }

    for (auto &[window, data] : m_windows) {
        for (auto &perScreen : data.render) {
            for (BlurRenderData &slot : perScreen.second) {
                slot.cache.valid = false;
            }
        }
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
    } else {
        m_dconfigPath = reply.value();

        QDBusConnection::systemBus().connect(CONFIGMANAGER_SERVICE, m_dconfigPath.path(),
                CONFIGMANAGER_MANAGER_INTERFACE, "valueChanged", this, SLOT(onDConfigChanged(QString)));
    }

    QDBusReply<QDBusObjectPath> decorationReply = interfaceRequire.call("acquireManager", "org.kde.kwin.decoration", "org.kde.kwin.decoration.titlebar", "");
    if (!decorationReply.isValid()) {
        qCWarning(KWIN_BLUR) << "Failed to acquire DConfig manager for decoration titlebar:" << decorationReply.error();
        return;
    }
    m_decorationDconfigPath = decorationReply.value();
    QDBusConnection::systemBus().connect(CONFIGMANAGER_SERVICE, m_decorationDconfigPath.path(),
            CONFIGMANAGER_MANAGER_INTERFACE, "valueChanged", this, SLOT(onDecorationDConfigChanged(QString)));
}

void BlurEffect::onDConfigChanged(const QString &key)
{
    qCDebug(KWIN_BLUR) << "DConfig changed:" << key;
    reconfigure(ReconfigureAll);
}

void BlurEffect::onDecorationDConfigChanged(const QString &key)
{
    if (key == QLatin1String("menuVeilBlur")) {
        reconfigure(ReconfigureAll);
    }
}

bool BlurEffect::readMenuVeilBlur()
{
    if (m_decorationDconfigPath.path().isEmpty()) {
        return false;
    }
    QDBusInterface manager(CONFIGMANAGER_SERVICE, m_decorationDconfigPath.path(),
                           CONFIGMANAGER_MANAGER_INTERFACE, QDBusConnection::systemBus());
    manager.setTimeout(DBUS_TIMEOUT);
    const QDBusReply<QDBusVariant> reply = manager.call(QStringLiteral("value"), QStringLiteral("menuVeilBlur"));
    if (!reply.isValid()) {
        qCDebug(KWIN_BLUR) << "DConfig read failed for menuVeilBlur:" << reply.error();
        return false;
    }
    return reply.value().variant().toBool();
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

    QRegion decorationRegion;
    if (w->decorationHasAlpha() && decorationSupportsBlurBehind(w)) {
        decorationRegion = decorationBlurRegion(w);
    }

    if (valid || !decorationRegion.isEmpty()) {
        QRegion effectiveRegion;
        if (valid) {
            if (region.isEmpty()) {
                w->setData(WindowBlurBehindRole, 1);
                effectiveRegion = QRegion();
            } else {
                w->setData(WindowBlurBehindRole, region);
                effectiveRegion = decorationRegion;
                effectiveRegion |= region.translated(w->contentsRect().topLeft().toPoint()) & w->decorationInnerRect().toRect();
            }
        } else {
            effectiveRegion = decorationRegion;
            if (w->data(WindowBlurBehindRole).isValid()) {
                w->setData(WindowBlurBehindRole, QVariant());
            }
        }
        m_windows[w].region = effectiveRegion;
        updateBackgroundEffectItem(w, effectiveRegion, true);
    } else {
        if (auto it = m_windows.find(w); it != m_windows.end()) {
            updateBackgroundEffectItem(w, QRegion(), false);
            if (w->data(WindowBlurBehindRole).isValid()) {
                w->setData(WindowBlurBehindRole, QVariant());
            }
            effects->makeOpenGLContextCurrent();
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
    if (auto it = windowBlurChangedConnections.find(w); it != windowBlurChangedConnections.end()) {
        disconnect(*it);
        windowBlurChangedConnections.erase(it);
    }
    if (auto it = m_veils.find(w); it != m_veils.end()) {
        effects->makeOpenGLContextCurrent();
        it->second.geometryItem.reset();
        m_veils.erase(it);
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
    for (auto &[window, veil] : m_veils) {
        if (veil.output == screen) {
            veil.cacheValid = false;
        }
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

    disconnect(w->decoration(), nullptr, this, nullptr);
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
        if (value.isValid()) {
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
            return region;
        }
    }

    // If the client hasn't specified a blur region, we'll only enable
    // the effect behind the decoration.
    if (w->decorationHasAlpha() && decorationSupportsBlurBehind(w)) {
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

    auto it = m_windows.find(w);
    if (it != m_windows.end()) {
        it->second.transformed = data.mask & PAINT_WINDOW_TRANSFORMED;
    }
    if (it != m_windows.end() && !blurArea.isEmpty()) {
        const int slot = effects->captureFrameGeneration() ? 1 : 0;
        BlurCacheState &cache = it->second.render[m_currentScreen][slot].cache;
        const QRegion touched = (data.paint | m_frameDamage) & blurShape;
        if (!touched.isEmpty()) {
            data.paint |= blurCacheExpand(touched, m_expandSize) & blurShape;
        }
        if (cache.valid) {
            data.paint |= cache.blurShape - blurShape;
        }
        it->second.ownDamage = data.paint;
        it->second.belowDamage = m_frameDamage;
    }

    const QRegion damageBeforeVeil = data.paint;
    if (m_menuVeilBlur) {
        prePaintMenuVeil(w, data);
    }

    // Only real damage propagates to later windows; the synthetic halo ring is
    // private to this window's veil bookkeeping.
    m_frameDamage |= damageBeforeVeil;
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
    if (m_menuVeilBlur) {
        drawMenuVeil(w, mask, region, data);
    }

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
    BlurRenderData &renderInfo = blurInfo.render[m_currentScreen][effects->captureFrameGeneration() ? PROTECTED_FRAME : NORMAL_FRAME];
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

    if (transformed) {
        renderInfo.cache.valid = false;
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
        // Skip frames do not refresh the cache.
        if (!skip.isEmpty()) {
            renderInfo.cache.valid = false;
        }
        return;
    }

    // Maybe reallocate offscreen render targets. Keep in mind that the first one contains
    // original background behind the window, it's not blurred.
    GLenum textureFormat = GL_RGBA8;
    if (GLFramebuffer::currentFramebuffer() && GLFramebuffer::currentFramebuffer()->colorAttachment()) {
        textureFormat = GLFramebuffer::currentFramebuffer()->colorAttachment()->internalFormat();
    }

    const QRect backgroundRect = blurShape.boundingRect();
    const QRect deviceBackgroundRect = scaledRect(backgroundRect, effects->renderTargetScale()).toRect();
    const auto opacity = w->opacity() * data.opacity();

    const int passCount = int(blurOffsets.size()) - m_downsampleStartLevel;
    const int levelScale = 1 << m_downsampleStartLevel;

    bool needsReallocation = renderInfo.framebuffers.size() != static_cast<size_t>(passCount + 1)
        || renderInfo.textures.size() != static_cast<size_t>(passCount + 1);
    for (int i = 0; !needsReallocation && i <= passCount; ++i) {
        needsReallocation = renderInfo.textures[i]->size() != blurTextureSize(backgroundRect.size(), levelScale << i);
    }
    if (needsReallocation || renderInfo.textures[0]->internalFormat() != textureFormat) {
        renderInfo.framebuffers.clear();
        renderInfo.textures.clear();
        renderInfo.upFramebuffers.clear();
        renderInfo.upTextures.clear();
        renderInfo.cache.valid = false;

        for (size_t i = 0; i <= static_cast<size_t>(passCount); ++i) {
            QSize textureSize = blurTextureSize(backgroundRect.size(), levelScale << i);
            auto texture = std::make_unique<GLTexture>(textureFormat, textureSize);
            if (!texture) {
                qCWarning(KWIN_BLUR) << "Failed to allocate an offscreen texture";
                return;
            }
            texture->setFilter(GL_LINEAR);
            texture->setWrapMode(GL_CLAMP_TO_EDGE);

            auto framebuffer = std::make_unique<GLFramebuffer>(texture.get());
            if (!framebuffer->valid()) {
                qCWarning(KWIN_BLUR) << "Failed to create an offscreen framebuffer";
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
            texture->setFilter(GL_LINEAR);
            texture->setWrapMode(GL_CLAMP_TO_EDGE);

            auto framebuffer = std::make_unique<GLFramebuffer>(texture.get());
            if (!framebuffer->valid()) {
                qCWarning(KWIN_BLUR) << "Failed to create an upsample framebuffer";
                return;
            }
            renderInfo.upTextures[i] = std::move(texture);
            renderInfo.upFramebuffers[i] = std::move(framebuffer);
        }
    }

    BlurCacheState &cache = renderInfo.cache;
    const bool cacheFrame = !effects->captureFrameGeneration() && !transformed;
    const bool reusable = cache.valid
        && cache.blurShape == blurShape
        && cache.scale == effects->renderTargetScale()
        && cache.opacity == opacity
        && cache.output == m_currentOutput;

    bool hit = false;
    QRegion captureRegion;
    if (!cacheFrame || !reusable) {
        captureRegion = region & backgroundRect;
    } else {
        // blurShape, skipped part included: the cache covers the whole shape.
        const QRegion dirty = ((region - blurInfo.ownDamage) | blurInfo.belowDamage) & blurShape;
        if (dirty.isEmpty()) {
            hit = true;
        } else {
            captureRegion = blurCacheExpand(dirty, m_expandSize) & backgroundRect & region;
        }
    }
    captureRegion &= m_currentOutput->geometry();

    if (!hit) {
        const QSize captureSize = renderInfo.textures[0]->size();
        const qreal textureScaleX = qreal(captureSize.width()) / backgroundRect.width();
        const qreal textureScaleY = qreal(captureSize.height()) / backgroundRect.height();
        for (const QRect &dirtyRect : captureRegion) {
            // Map through texture0's actual scale so partial updates sample the
            // same coordinates as a full capture.
            const QRect local = dirtyRect.translated(-backgroundRect.topLeft());
            const QRect destination = blurScaleRect(QRectF(local), textureScaleX, textureScaleY) & QRect(QPoint(0, 0), captureSize);
            const QRect source = blurScaleRect(QRectF(destination), 1.0 / textureScaleX, 1.0 / textureScaleY).translated(backgroundRect.topLeft()) & backgroundRect;
            renderInfo.framebuffers[0]->blitFromFramebuffer(
                    effects->mapToRenderTarget(QRectF(source)).toRect(),
                    destination);
        }
    }

    // Upload the geometry: the first 6 vertices are used when downsampling and upsampling offscreen,
    // the remaining vertices are used when rendering on the screen.
    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    vbo->reset();
    vbo->setAttribLayout(GLVertexBuffer::GLVertex2DLayout, 2, sizeof(GLVertex2D));

    const int vertexCount = effectiveShape.rectCount() * 6;
    if (auto map = static_cast<GLVertex2D *>(vbo->map((6 + vertexCount) * sizeof(GLVertex2D)))) {
        // The geometry that will be blurred offscreen, in logical pixels.
        {
            const QRectF localRect = QRectF(0, 0, backgroundRect.width(), backgroundRect.height());

            const float x0 = localRect.left();
            const float y0 = localRect.top();
            const float x1 = localRect.right();
            const float y1 = localRect.bottom();

            const float u0 = x0 / backgroundRect.width();
            const float v0 = 1.0f - y0 / backgroundRect.height();
            const float u1 = x1 / backgroundRect.width();
            const float v1 = 1.0f - y1 / backgroundRect.height();

            // first triangle
            *(map++) = GLVertex2D{
                .position = QVector2D(x0, y0),
                .texcoord = QVector2D(u0, v0),
            };
            *(map++) = GLVertex2D{
                .position = QVector2D(x1, y1),
                .texcoord = QVector2D(u1, v1),
            };
            *(map++) = GLVertex2D{
                .position = QVector2D(x0, y1),
                .texcoord = QVector2D(u0, v1),
            };

            // second triangle
            *(map++) = GLVertex2D{
                .position = QVector2D(x0, y0),
                .texcoord = QVector2D(u0, v0),
            };
            *(map++) = GLVertex2D{
                .position = QVector2D(x1, y0),
                .texcoord = QVector2D(u1, v0),
            };
            *(map++) = GLVertex2D{
                .position = QVector2D(x1, y1),
                .texcoord = QVector2D(u1, v1),
            };
        }

        // The geometry that will be painted on screen, in device pixels.
        for (const QRect &rect : effectiveShape) {
            const QRectF localRect = scaledRect(rect, effects->renderTargetScale()).translated(-deviceBackgroundRect.topLeft());

            const float x0 = std::round(localRect.left());
            const float y0 = std::round(localRect.top());
            const float x1 = std::round(localRect.right());
            const float y1 = std::round(localRect.bottom());

            const float u0 = x0 / deviceBackgroundRect.width();
            const float v0 = 1.0f - y0 / deviceBackgroundRect.height();
            const float u1 = x1 / deviceBackgroundRect.width();
            const float v1 = 1.0f - y1 / deviceBackgroundRect.height();

            // first triangle
            *(map++) = GLVertex2D{
                .position = QVector2D(x0, y0),
                .texcoord = QVector2D(u0, v0),
            };
            *(map++) = GLVertex2D{
                .position = QVector2D(x1, y1),
                .texcoord = QVector2D(u1, v1),
            };
            *(map++) = GLVertex2D{
                .position = QVector2D(x0, y1),
                .texcoord = QVector2D(u0, v1),
            };

            // second triangle
            *(map++) = GLVertex2D{
                .position = QVector2D(x0, y0),
                .texcoord = QVector2D(u0, v0),
            };
            *(map++) = GLVertex2D{
                .position = QVector2D(x1, y0),
                .texcoord = QVector2D(u1, v0),
            };
            *(map++) = GLVertex2D{
                .position = QVector2D(x1, y1),
                .texcoord = QVector2D(u1, v1),
            };
        }

        vbo->unmap();
    } else {
        qCWarning(KWIN_BLUR) << "Failed to map vertex buffer";
        return;
    }

    vbo->bindArrays();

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

            if (!read->colorAttachment())
                continue;

            const QVector2D halfpixel(0.5 / read->colorAttachment()->width(),
                                      0.5 / read->colorAttachment()->height());
            m_downsamplePass.shader->setUniform(m_downsamplePass.halfpixelLocation, halfpixel);

            read->colorAttachment()->bind();

            GLFramebuffer::pushFramebuffer(draw.get());
            if (!hit) {
                vbo->draw(GL_TRIANGLES, 0, 6);
            }

            if (cacheFrame) {
                GLFramebuffer::popFramebuffer();
            }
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
            if (cacheFrame) {
                GLFramebuffer::pushFramebuffer(renderInfo.upFramebuffers[i - 1].get());
            } else {
                GLFramebuffer::popFramebuffer();
            }
            const auto &read = cacheFrame && !firstUpsampleStep
                ? renderInfo.upFramebuffers[i]
                : renderInfo.framebuffers[i];

            const QVector2D halfpixel(0.5 / read->colorAttachment()->width(),
                                      0.5 / read->colorAttachment()->height());
            m_upsamplePass.shader->setUniform(m_upsamplePass.halfpixelLocation, halfpixel);

            read->colorAttachment()->bind();

            if (!hit) {
                vbo->draw(GL_TRIANGLES, 0, 6);
            }

            if (cacheFrame) {
                GLFramebuffer::popFramebuffer();
            }
        }

        ShaderManager::instance()->popShader();
    }

    const float modulation = opacity * opacity;

    const QVariant valueRadius = w->data(WindowRadiusRole);
    if (valueRadius.isValid() || w->isScissorForce()) {
        ShaderManager::instance()->pushShader(m_roundedOnscreenPass.shader.get());

        QMatrix4x4 projectionMatrix = data.projectionMatrix();
        projectionMatrix.translate(deviceBackgroundRect.x(), deviceBackgroundRect.y());

        if (!cacheFrame) {
            GLFramebuffer::popFramebuffer();
        }
        // The upsample loop needs at least three levels.
        const auto &read = cacheFrame && renderInfo.textures.size() > 2
            ? renderInfo.upFramebuffers[1]
            : renderInfo.framebuffers[1];

        const QVector2D halfpixel(0.5 / read->colorAttachment()->width(),
                                  0.5 / read->colorAttachment()->height());

        const QRectF transformedRect = QRectF{
            w->frameGeometry().x() + data.xTranslation(),
            w->frameGeometry().y() + data.yTranslation(),
            w->frameGeometry().width() * data.xScale(),
            w->frameGeometry().height() * data.yScale(),
        };
        const QRectF nativeBox = scaledRect(transformedRect, effects->renderTargetScale())
                                     .translated(-deviceBackgroundRect.topLeft());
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

        m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.mvpMatrixLocation, projectionMatrix);
        m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.halfpixelLocation, halfpixel);
        m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.offsetLocation, float(m_offset));
        m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.boxLocation, QVector4D(nativeBox.x() + nativeBox.width() * 0.5, nativeBox.y() + nativeBox.height() * 0.5, nativeBox.width() * 0.5, nativeBox.height() * 0.5));
        m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.cornerRadiusLocation, QVector4D(radius, radius, radius, radius));
        m_roundedOnscreenPass.shader->setUniform(m_roundedOnscreenPass.opacityLocation, modulation);

        read->colorAttachment()->bind();

        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

        vbo->draw(GL_TRIANGLES, 6, vertexCount);

        glDisable(GL_BLEND);

        ShaderManager::instance()->popShader();
    } else {
        ShaderManager::instance()->pushShader(m_upsamplePass.shader.get());

        QMatrix4x4 projectionMatrix = data.projectionMatrix();
        projectionMatrix.translate(deviceBackgroundRect.x(), deviceBackgroundRect.y());

        if (!cacheFrame) {
            GLFramebuffer::popFramebuffer();
        }
        const auto &read = cacheFrame && renderInfo.textures.size() > 2
            ? renderInfo.upFramebuffers[1]
            : renderInfo.framebuffers[1];

        const QVector2D halfpixel(0.5 / read->colorAttachment()->width(),
                                  0.5 / read->colorAttachment()->height());

        projectionMatrix = data.projectionMatrix();
        projectionMatrix.translate(deviceBackgroundRect.x(), deviceBackgroundRect.y());
        m_upsamplePass.shader->setUniform(m_upsamplePass.mvpMatrixLocation, projectionMatrix);
        m_upsamplePass.shader->setUniform(m_upsamplePass.halfpixelLocation, halfpixel);
        m_upsamplePass.shader->setUniform(m_upsamplePass.offsetLocation, float(m_offset));

        read->colorAttachment()->bind();

        if (modulation < 1.0) {
            glEnable(GL_BLEND);
            glBlendColor(0, 0, 0, modulation);
            glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA);
        }

        vbo->draw(GL_TRIANGLES, 6, vertexCount);

        if (modulation < 1.0) {
            glEnable(GL_BLEND);
            float o = 1.0f - (opacity);
            o = 1.0f - o * o;
            glBlendColor(0, 0, 0, o);
            glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA);
        }

        vbo->draw(GL_TRIANGLES, 6, vertexCount);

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

            QMatrix4x4 projectionMatrix = data.projectionMatrix();
            projectionMatrix.translate(deviceBackgroundRect.x(), deviceBackgroundRect.y());

            m_noisePass.shader->setUniform(m_noisePass.mvpMatrixLocation, projectionMatrix);
            m_noisePass.shader->setUniform(m_noisePass.noiseTextureSizeLocation, QVector2D(noiseTexture->width(), noiseTexture->height()));
            m_noisePass.shader->setUniform(m_noisePass.texStartPosLocation, QVector2D(deviceBackgroundRect.topLeft()));

            noiseTexture->bind();

            vbo->draw(GL_TRIANGLES, 6, vertexCount);

            ShaderManager::instance()->popShader();
        }

        glDisable(GL_BLEND);
    }

    vbo->unbindArrays();

    if (cacheFrame) {
        cache.valid = true;
        cache.blurShape = blurShape;
        cache.scale = effects->renderTargetScale();
        cache.opacity = opacity;
        cache.output = m_currentOutput;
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
void BlurEffect::clearMenuVeils()
{
    if (m_veils.empty()) {
        return;
    }
    effects->makeOpenGLContextCurrent();
    m_veils.clear();
}

bool BlurEffect::isMenuVeilWindow(const EffectWindow *w) const
{
    return w->isPopupMenu() || w->isDropdownMenu() || w->isComboBox() || w->isMenu();
}

QRect BlurEffect::menuVeilFrameRect(const EffectWindow *w) const
{
    return w->frameGeometry().toAlignedRect();
}

void BlurEffect::updateMenuVeilGeometry(EffectWindow *w, MenuVeilData &data)
{
    if (!data.geometryItem) {
        auto *windowItem = static_cast<EffectWindowImpl *>(w)->windowItem();
        if (!windowItem) {
            return;
        }
        data.geometryItem = std::make_unique<Item>(windowItem->scene(), windowItem);
        // Invisible geometry-only item: widens the window item's bounding rect
        // so damage clipping does not drop the halo paint outside the frame.
        // It still participates in the bounding rect when hidden, which is
        // also why the menu's expandedGeometry() includes the halo while the
        // veil is active.
        data.geometryItem->setZ(-1);
        data.geometryItem->setVisible(false);
    }
    const QRectF localFrame = w->frameGeometry().translated(-w->pos());
    const QRectF localHalo = localFrame.adjusted(-s_menuVeilExtent, -s_menuVeilExtent, s_menuVeilExtent, s_menuVeilExtent);
    data.geometryItem->setPosition(localHalo.topLeft());
    data.geometryItem->setSize(localHalo.size());
}

void BlurEffect::prePaintMenuVeil(EffectWindow *w, WindowPrePaintData &data)
{
    auto it = m_veils.find(w);
    if (!isMenuVeilWindow(w)) {
        if (it != m_veils.end()) {
            // Window rules can turn a menu into another kind: clear the old
            // halo pixels and release its item and GL objects.
            data.paint |= it->second.ring;
            effects->makeOpenGLContextCurrent();
            it->second.geometryItem.reset();
            m_veils.erase(it);
        }
        return;
    }

    // Align with drawMenuVeil/shouldBlur: while transformed (unless forced) or
    // blocked nothing is drawn, so only drop the capture and repaint the halo
    // once the window renders normally again.
    const bool transformed = (data.mask & PAINT_WINDOW_TRANSFORMED) && !w->data(WindowForceBlurRole).toBool();
    if (transformed || !hasBlur(w)) {
        if (it != m_veils.end()) {
            it->second.cacheValid = false;
        }
        return;
    }

    MenuVeilData &veil = m_veils[w];
    updateMenuVeilGeometry(w, veil);
    if (!veil.geometryItem) {
        return;
    }

    const QRect frameRect = menuVeilFrameRect(w);
    const QRect haloRect = frameRect.adjusted(-s_menuVeilExtent, -s_menuVeilExtent, s_menuVeilExtent, s_menuVeilExtent) & effects->virtualScreenGeometry();
    const QRegion ring = (QRegion(haloRect) - QRegion(frameRect)) & effects->virtualScreenGeometry();
    if (veil.haloRect != haloRect || veil.ring != ring) {
        if (!veil.ring.isEmpty()) {
            data.paint |= veil.ring;
        }
        veil.haloRect = haloRect;
        veil.ring = ring;
        veil.cacheValid = false;
    }

    if (!veil.cacheValid) {
        // Repaint the ring until a valid capture exists; the menu frame itself
        // is painted by the client and needs no halo damage.
        data.paint |= veil.ring;
    } else if (!((data.paint | m_frameDamage) & veil.ring).isEmpty()) {
        // Backdrop damage inside the ring makes the cached capture stale. The
        // menu's own frame is outside the ring, so menu repaints (hover, text
        // updates) do not invalidate the veil.
        data.paint |= veil.ring;
        veil.cacheValid = false;
    }
}

void BlurEffect::drawMenuVeil(EffectWindow *w, int mask, const QRegion &region, WindowPaintData &data)
{
    if (!m_veilPass.shader || !isMenuVeilWindow(w)) {
        return;
    }
    auto it = m_veils.find(w);
    if (it == m_veils.end() || !it->second.geometryItem) {
        return;
    }
    MenuVeilData &veil = it->second;
    if (veil.haloRect.isNull() || !m_currentOutput || !shouldBlur(w, mask, data)) {
        return;
    }

    const QRegion haloShape = QRegion(veil.haloRect) & effects->virtualScreenGeometry();
    // Only the ring outside the menu frame is veiled; the menu paints over its own rect.
    const QRegion haloRing = haloShape - QRegion(menuVeilFrameRect(w));
    const QRegion effectiveShape = haloRing & region;
    if (effectiveShape.isEmpty()) {
        return;
    }

    const qreal scale = effects->renderTargetScale();
    const QRect deviceHaloRect = scaledRect(QRectF(veil.haloRect), scale).toRect();
    const QSize textureSize = deviceHaloRect.size();
    if (textureSize.isEmpty()) {
        return;
    }

    GLenum textureFormat = GL_RGBA8;
    if (GLFramebuffer::currentFramebuffer() && GLFramebuffer::currentFramebuffer()->colorAttachment()) {
        textureFormat = GLFramebuffer::currentFramebuffer()->colorAttachment()->internalFormat();
    }
    if (!veil.texture || veil.textureSize != textureSize || veil.textureFormat != textureFormat) {
        veil.cacheValid = false;
        veil.framebuffer.reset();
        veil.texture.reset();
        auto texture = std::make_unique<GLTexture>(textureFormat, textureSize);
        if (!texture) {
            qCWarning(KWIN_BLUR) << "Failed to allocate the menu veil texture";
            return;
        }
        texture->setFilter(GL_LINEAR);
        texture->setWrapMode(GL_CLAMP_TO_EDGE);
        auto framebuffer = std::make_unique<GLFramebuffer>(texture.get());
        if (!framebuffer->valid()) {
            qCWarning(KWIN_BLUR) << "Failed to create the menu veil framebuffer";
            return;
        }
        veil.texture = std::move(texture);
        veil.framebuffer = std::move(framebuffer);
        veil.textureSize = textureSize;
        veil.textureFormat = textureFormat;
    }

    const bool reusable = veil.cacheValid && veil.scale == scale && veil.output == m_currentOutput;
    if (!reusable) {
        // Capture the whole halo backdrop in one blit; the halo is redrawn
        // only when damage touches it, so a partial capture is not worth it.
        const qreal textureScaleX = qreal(textureSize.width()) / veil.haloRect.width();
        const qreal textureScaleY = qreal(textureSize.height()) / veil.haloRect.height();
        const QRegion captureRegion = QRegion(veil.haloRect) & m_currentOutput->geometry();
        for (const QRect &rect : captureRegion) {
            const QRect local = rect.translated(-veil.haloRect.topLeft());
            const QRect destination = blurScaleRect(QRectF(local), textureScaleX, textureScaleY) & QRect(QPoint(0, 0), textureSize);
            if (destination.isEmpty()) {
                continue;
            }
            const QRect source = blurScaleRect(QRectF(destination), 1.0 / textureScaleX, 1.0 / textureScaleY).translated(veil.haloRect.topLeft()) & veil.haloRect;
            veil.framebuffer->blitFromFramebuffer(effects->mapToRenderTarget(QRectF(source)).toRect(), destination);
        }
    }

    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    vbo->reset();
    vbo->setAttribLayout(GLVertexBuffer::GLVertex2DLayout, 2, sizeof(GLVertex2D));

    const int vertexCount = effectiveShape.rectCount() * 6;
    if (auto map = static_cast<GLVertex2D *>(vbo->map(vertexCount * sizeof(GLVertex2D)))) {
        for (const QRect &rect : effectiveShape) {
            const QRectF localRect = scaledRect(rect, scale).translated(-deviceHaloRect.topLeft());

            const float x0 = std::round(localRect.left());
            const float y0 = std::round(localRect.top());
            const float x1 = std::round(localRect.right());
            const float y1 = std::round(localRect.bottom());

            const float u0 = x0 / deviceHaloRect.width();
            const float v0 = 1.0f - y0 / deviceHaloRect.height();
            const float u1 = x1 / deviceHaloRect.width();
            const float v1 = 1.0f - y1 / deviceHaloRect.height();

            *(map++) = GLVertex2D{
                .position = QVector2D(x0, y0),
                .texcoord = QVector2D(u0, v0),
            };
            *(map++) = GLVertex2D{
                .position = QVector2D(x1, y1),
                .texcoord = QVector2D(u1, v1),
            };
            *(map++) = GLVertex2D{
                .position = QVector2D(x0, y1),
                .texcoord = QVector2D(u0, v1),
            };

            *(map++) = GLVertex2D{
                .position = QVector2D(x0, y0),
                .texcoord = QVector2D(u0, v0),
            };
            *(map++) = GLVertex2D{
                .position = QVector2D(x1, y0),
                .texcoord = QVector2D(u1, v0),
            };
            *(map++) = GLVertex2D{
                .position = QVector2D(x1, y1),
                .texcoord = QVector2D(u1, v1),
            };
        }
        vbo->unmap();
    } else {
        qCWarning(KWIN_BLUR) << "Failed to map the menu veil vertex buffer";
        return;
    }

    vbo->bindArrays();
    ShaderManager::instance()->pushShader(m_veilPass.shader.get());

    QMatrix4x4 projectionMatrix = data.projectionMatrix();
    projectionMatrix.translate(deviceHaloRect.x(), deviceHaloRect.y());

    const QRectF deviceMenu = scaledRect(QRectF(menuVeilFrameRect(w)), scale).translated(-deviceHaloRect.topLeft());
    // Same radius convention as the existing onscreen_rounded pass: the role
    // and getOsRadius()*getOsScale() values are used as-is against the scaled box.
    qreal radius = 0.0;
    const QVariant valueRadius = w->data(WindowRadiusRole);
    if (valueRadius.isValid()) {
        radius = valueRadius.toPointF().x();
    } else if (w->isScissorForce()) {
        radius = effectsEx->getOsRadius() * effectsEx->getOsScale();
    }
    radius = std::min(radius, std::min(deviceMenu.width(), deviceMenu.height()) * 0.5);

    m_veilPass.shader->setUniform(m_veilPass.mvpMatrixLocation, projectionMatrix);
    m_veilPass.shader->setUniform(m_veilPass.uvStepLocation, QVector2D(1.5 * scale / deviceHaloRect.width(), 1.5 * scale / deviceHaloRect.height()));
    m_veilPass.shader->setUniform(m_veilPass.boxLocation, QVector4D(deviceMenu.x() + deviceMenu.width() * 0.5, deviceMenu.y() + deviceMenu.height() * 0.5, deviceMenu.width() * 0.5, deviceMenu.height() * 0.5));
    m_veilPass.shader->setUniform(m_veilPass.radiusLocation, float(radius));
    m_veilPass.shader->setUniform(m_veilPass.maxDistanceLocation, float(s_menuVeilExtent * scale));
    m_veilPass.shader->setUniform(m_veilPass.opacityLocation, float(w->opacity() * data.opacity()));

    veil.texture->bind();

    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    vbo->draw(GL_TRIANGLES, 0, vertexCount);
    glDisable(GL_BLEND);

    ShaderManager::instance()->popShader();
    vbo->unbindArrays();

    veil.cacheValid = true;
    veil.scale = scale;
    veil.output = m_currentOutput;
}


void BlurEffect::slotWindowGeometryShapeChanged(KWin::EffectWindow *w, const QRectF &old)
{
    if(w) {
        updateBlurRegion(w);
    }

}
} // namespace KWin
