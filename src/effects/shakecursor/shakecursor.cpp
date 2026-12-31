// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "shakecursor.h"

#include "core/inputdevice.h"
#include "cursor.h"
#include "input_event.h"
#include "pointer_input.h"
#include "utils/dconfig_reader.h"

#include <kwinglutils.h>

#include <QCoreApplication>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QLoggingCategory>
#include <QPainter>
#include <QtConcurrentRun>

#include <algorithm>
#include <limits>
#include <utility>

namespace KWin
{

Q_LOGGING_CATEGORY(KWIN_SHAKECURSOR, "kwin_effect_shakecursor", QtWarningMsg)

static constexpr double defaultMagnification = 4.0;
static constexpr int defaultTriggerMs = 1000;
static constexpr int defaultHoldMs = 1000;
static constexpr int maxReferenceSize = 128;

static constexpr QLatin1String zoomFactorKey("shakeZoomFactor");
static constexpr QLatin1String triggerSecondsKey("shakeZoomTriggerSeconds");
static constexpr QLatin1String holdSecondsKey("shakeZoomHoldSeconds");

static bool isLockWindow(const EffectWindow *window)
{
    // On X11 dde-lock is an unmanaged window, independent of KScreenLocker.
    const bool lockWindow = window->isLockScreen() || window->windowClass() == QLatin1String("dde-lock org.deepin.dde.lock")
        || window->captionNormal() == QLatin1String("org.deepin.dde.lock");
    return lockWindow && !window->isDeleted() && window->isVisible();
}

ShakeCursorEffect::ShakeCursorEffect()
    : m_magnification(defaultMagnification)
    , m_minimumShakeMs(defaultTriggerMs)
{
    if (effects->waylandDisplay()) {
        input()->installInputEventSpy(this);
    } else {
        m_clock.start();
        connect(effects, &EffectsHandler::mouseChanged, this, [this](const QPoint &position, const QPoint &oldPosition, Qt::MouseButtons buttons, Qt::MouseButtons oldButtons) {
            if (position != oldPosition) {
                // A poll can report the last drag movement together with the release.
                pointerMoved(position, m_clock.elapsed(), buttons | oldButtons);
            }
        });
        effects->startMousePolling();
    }
    connect(&m_lookup, &QFutureWatcher<CursorLookup>::finished, this, [this] {
        if (isActive() && (m_lookupPending || !m_lookup.result().sprite.data().isNull())) {
            cursorChanged();
        }
    });
    connect(effects, &EffectsHandler::virtualScreenGeometryChanged, this, &ShakeCursorEffect::cancel);
    connect(effects, &EffectsHandler::screenRemoved, this, &ShakeCursorEffect::cancel);
    connect(effects, &EffectsHandler::screenAboutToLock, this, &ShakeCursorEffect::cancel);
    connect(effects, &EffectsHandler::screenLockingChanged, this, &ShakeCursorEffect::cancel);
    connect(effects, &EffectsHandler::windowAdded, this, [this](EffectWindow *window) {
        if (isLockWindow(window)) {
            cancel();
        }
    });

    m_timeout.setSingleShot(true);
    m_timeout.setInterval(defaultHoldMs);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        m_animation.setDirection(TimeLine::Backward);
        scheduleRepaint();
    });

    m_animation.setEasingCurve(QEasingCurve::InOutCubic);
    m_animation.setSourceRedirectMode(TimeLine::RedirectMode::Strict);
    m_animation.setTargetRedirectMode(TimeLine::RedirectMode::Relaxed);

    m_configService = new QDBusServiceWatcher(CONFIGMANAGER_SERVICE, QDBusConnection::systemBus(), QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(m_configService, &QDBusServiceWatcher::serviceOwnerChanged, this, [this](const QString &, const QString &oldOwner, const QString &newOwner) {
        if (!oldOwner.isEmpty()) {
            m_configRetry.stop();
            m_configRetry.setInterval(0);
            delete std::exchange(m_configRequest, nullptr);
            delete std::exchange(m_config, nullptr);
        }
        if (!newOwner.isEmpty()) {
            acquireConfig();
        }
    });
    m_configRetry.setSingleShot(true);
    connect(&m_configRetry, &QTimer::timeout, this, &ShakeCursorEffect::acquireConfig);
    reconfigure(ReconfigureAll);
}

ShakeCursorEffect::~ShakeCursorEffect()
{
    if (!effects->waylandDisplay()) {
        effects->stopMousePolling();
    }
    cancel();
    if (m_config) {
        m_config->asyncCall(QStringLiteral("release"));
    } else if (m_configRequest) {
        // Release a late acquisition only while the original service still owns the name.
        m_configRequest->setParent(QCoreApplication::instance());
        m_configService->setParent(m_configRequest);
        connect(m_configService, &QDBusServiceWatcher::serviceOwnerChanged, m_configRequest, [request = m_configRequest](const QString &, const QString &oldOwner) {
            if (!oldOwner.isEmpty()) {
                request->disconnect();
                request->deleteLater();
            }
        });
        connect(m_configRequest, &QDBusPendingCallWatcher::finished, m_configRequest, [](QDBusPendingCallWatcher *call) {
            call->deleteLater();
            const QDBusPendingReply<QDBusObjectPath> reply = *call;
            if (!reply.isError()) {
                QDBusConnection::systemBus().send(QDBusMessage::createMethodCall(CONFIGMANAGER_SERVICE, reply.value().path(), CONFIGMANAGER_MANAGER_INTERFACE, QStringLiteral("release")));
            }
        });
    }
}

void ShakeCursorEffect::reconfigure(ReconfigureFlags)
{
    m_animation.setDuration(std::chrono::milliseconds(int(animationTime(200))));
    if (!m_config) {
        acquireConfig();
        return;
    }
    reloadParameter(triggerSecondsKey);
    reloadParameter(zoomFactorKey);
    reloadParameter(holdSecondsKey);
}

void ShakeCursorEffect::acquireConfig()
{
    if (m_config || m_configRequest) {
        return;
    }
    m_configRetry.stop();
    auto message = QDBusMessage::createMethodCall(CONFIGMANAGER_SERVICE, QStringLiteral("/"), CONFIGMANAGER_INTERFACE, QStringLiteral("acquireManager"));
    message << QStringLiteral("org.kde.kwin") << QStringLiteral("org.kde.kwin.cursor") << QString();
    const auto bus = QDBusConnection::systemBus();
    m_configRequest = new QDBusPendingCallWatcher(bus.asyncCall(message, DBUS_TIMEOUT), this);
    connect(m_configRequest, &QDBusPendingCallWatcher::finished, this, [this, bus](QDBusPendingCallWatcher *call) {
        call->deleteLater();
        m_configRequest = nullptr;
        const QDBusPendingReply<QDBusObjectPath> reply = *call;
        if (reply.isError()) {
            configAcquisitionFailed(reply.error());
            return;
        }
        m_configRetry.setInterval(0);
        m_config = new QDBusInterface(CONFIGMANAGER_SERVICE, reply.value().path(), CONFIGMANAGER_MANAGER_INTERFACE, bus, this);
        m_config->setTimeout(DBUS_TIMEOUT);
        connect(m_config, SIGNAL(valueChanged(QString)), this, SLOT(reloadParameter(QString)));
        reconfigure(ReconfigureAll);
    });
}

void ShakeCursorEffect::configAcquisitionFailed(const QDBusError &error)
{
    const int delay = m_configRetry.interval();
    if (!delay) {
        qCWarning(KWIN_SHAKECURSOR) << "Failed to acquire cursor settings:" << error;
    }
    // A timeout can recover without a change of service owner.
    if (error.type() == QDBusError::NoReply || error.type() == QDBusError::Timeout || error.type() == QDBusError::TimedOut) {
        m_configRetry.start(std::clamp(delay * 2, 1000, 30000));
    }
}

void ShakeCursorEffect::reloadParameter(const QString &key)
{
    if (key != triggerSecondsKey && key != zoomFactorKey && key != holdSecondsKey) {
        return;
    }
    const auto version = ++m_parameterVersions[key];
    auto *watcher = new QDBusPendingCallWatcher(m_config->asyncCall(QStringLiteral("value"), key), m_config);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, key, version](QDBusPendingCallWatcher *call) {
        call->deleteLater();
        const QDBusPendingReply<QDBusVariant> reply = *call;
        if (!reply.isError() && m_parameterVersions.value(key) == version) {
            applyParameter(key, reply.value().variant().toDouble());
        }
    });
}

void ShakeCursorEffect::applyParameter(const QString &key, double value)
{
    if (key == zoomFactorKey) {
        const double scale = value >= 1 && value <= 16 ? value : defaultMagnification;
        if (m_magnification != scale) {
            cancel();
            m_magnification = scale;
        }
    } else if (key == triggerSecondsKey) {
        const quint32 duration = value >= 0.001 && value <= 10 ? qRound(value * 1000) : defaultTriggerMs;
        if (m_minimumShakeMs != duration) {
            m_minimumShakeMs = duration;
            m_detector.reset();
        }
    } else {
        const int interval = value >= 0.001 && value <= std::numeric_limits<int>::max() / 1000.0 ? qRound(value * 1000) : defaultHoldMs;
        if (m_timeout.interval() != interval) {
            cancel();
            m_timeout.setInterval(interval);
        }
    }
}

bool ShakeCursorEffect::isActive() const
{
    return !m_rect.isEmpty();
}

KXcursorSprite ShakeCursorEffect::largerSprite(const PlatformCursorImage &cursor)
{
    const QImage image = cursor.image();
    // Limit the size of the reference theme for arbitrary client-provided images.
    const int size = std::max(image.width(), image.height());
    const int targetSize = qRound(size * m_magnification);
    if (size > maxReferenceSize || targetSize <= size) {
        return {};
    }
    // Coalesce shape changes while the worker is reading the theme.
    m_lookupPending = m_lookup.isRunning();
    if (m_lookupPending) {
        return {};
    }

    const QString name = Cursors::self()->mouse()->themeName();
    const auto previous = m_lookup.future().resultCount() ? m_lookup.result() : CursorLookup();
    const auto source = previous.source.image();
    const bool reuseTheme = previous.themeName == name && source.size() == image.size();
    if (reuseTheme && previous.targetSize == targetSize && previous.source.hotSpot() == cursor.hotSpot()
        && source.devicePixelRatio() == image.devicePixelRatio() && source == image) {
        return previous.sprite;
    }
    m_lookup.setFuture(QtConcurrent::run([name, cursor, targetSize, size, reuseTheme, cached = previous.theme] {
        const auto theme = reuseTheme ? cached : KXcursorTheme(name, size, 1);
        const auto sprite = theme.largerSprite(cursor.image(), cursor.hotSpot(), targetSize);
        return CursorLookup{name, theme, cursor, targetSize, sprite};
    }));
    return {};
}

bool ShakeCursorEffect::updateCursor()
{
    const auto cursor = effects->cursorImage();
    if (cursor.isNull()) {
        return false;
    }
    QImage image = cursor.image();
    m_cursorSize = QSizeF(image.size()) / image.devicePixelRatio();
    m_hotspot = cursor.hotSpot();
    if (const auto sprite = largerSprite(cursor); !sprite.data().isNull()) {
        // Larger rasters can have a different hotspot. Keep the original logical bounds.
        image = sprite.data();
        const QSizeF size = QSizeF(image.size()) / image.devicePixelRatio();
        m_hotspot = QPointF(sprite.hotspot().x() * m_cursorSize.width() / size.width(),
                            sprite.hotspot().y() * m_cursorSize.height() / size.height());
    }

    const bool reuseTexture = m_texture && m_image.size() == image.size() && m_image.format() == image.format();
    m_image = image;
    if (effects->isOpenGLCompositing()) {
        if (!effects->makeOpenGLContextCurrent()) {
            return false;
        }
        if (reuseTexture) {
            m_texture->update(m_image);
            return true;
        }
        if (m_texture.emplace(m_image).isNull()) {
            m_texture.reset();
            return false;
        }
        m_texture->setWrapMode(GL_CLAMP_TO_EDGE);
    } else if (effects->compositingType() == XRenderCompositing) {
        if (!m_picture.emplace(m_image)) {
            m_picture.reset();
            return false;
        }
        xcb_render_set_picture_filter(xcbConnection(), *m_picture, 8, "bilinear", 0, nullptr);
    }
    return true;
}

void ShakeCursorEffect::cursorChanged()
{
    m_cursorDirty = true;
    scheduleRepaint();
}

void ShakeCursorEffect::pointerEvent(MouseEvent *event)
{
    if (event->type() != QEvent::MouseMove) {
        return;
    }
    // Ignore warps and synthesized motion, but accept absolute pointing devices.
    const auto device = event->device();
    auto *pointer = input()->pointer();
    if (!device || !device->isPointer() || device->isFakeinput() || pointer->isConstrained()) {
        cancel();
    } else {
        pointerMoved(pointer->pos(), std::chrono::duration_cast<std::chrono::milliseconds>(event->timestamp()).count(), event->buttons());
    }
}

void ShakeCursorEffect::pointerMoved(const QPointF &position, quint32 time, Qt::MouseButtons buttons)
{
    if (m_magnification == 1 || position == m_position) {
        return;
    }
    if (effects->isScreenLocked() || (!isActive() && effects->isCursorHidden())) {
        cancel();
        return;
    }
    m_position = position;
    scheduleRepaint();
    // Drags still move the enlarged cursor, but must not start or extend the hold.
    if (buttons) {
        m_detector.reset();
    } else if (m_detector.update(position, time, isActive() ? 0 : m_minimumShakeMs)) {
        magnify();
    }
}

void ShakeCursorEffect::magnify()
{
    m_animation.setDirection(TimeLine::Forward);
    if (!isActive()) {
        const auto windows = effects->stackingOrder();
        if (std::any_of(windows.cbegin(), windows.cend(), isLockWindow) || !updateCursor()) {
            m_detector.reset();
            return;
        }
        m_animation.reset();
        updateGeometry();
        connect(effects, &EffectsHandler::cursorShapeChanged, this, &ShakeCursorEffect::cursorChanged);
        effects->hideCursor();
        connect(Cursors::self(), &Cursors::cursorHideRequested, this, &ShakeCursorEffect::cancel);
    }
    // The hold may expire before the first animation frame, including on a renewed shake.
    if (m_timeout.interval() < m_animation.duration().count()) {
        m_animation.setElapsed(m_animation.duration());
    }
    m_timeout.start();
}

void ShakeCursorEffect::scheduleRepaint()
{
    // Multiple input reports in one frame only need to erase the last painted rectangle once.
    if (isActive() && !std::exchange(m_repaintScheduled, true)) {
        effects->addRepaint(m_rect);
    }
}

void ShakeCursorEffect::updateGeometry()
{
    const qreal scale = 1 + (m_magnification - 1) * m_animation.value();
    const QSize size = (m_cursorSize * scale).toSize().expandedTo(QSize(1, 1));
    const QRect rect((m_position - m_hotspot * scale).toPoint(), size);
    if (m_picture && (m_cursorDirty || size != m_rect.size())) {
        const xcb_render_fixed_t one = 1 << 16;
        const auto sx = qRound(qreal(one) * m_image.width() / size.width());
        const auto sy = qRound(qreal(one) * m_image.height() / size.height());
        const xcb_render_transform_t transform = {sx, 0, 0, 0, sy, 0, 0, 0, one};
        xcb_render_set_picture_transform(xcbConnection(), *m_picture, transform);
    }
    if (m_rect != rect) {
        m_rect = rect;
        effects->addRepaint(m_rect);
    }
}

void ShakeCursorEffect::prePaintScreen(ScreenPrePaintData &data, std::chrono::milliseconds presentTime)
{
    if (isActive()) {
        m_presentTime = presentTime;
        m_repaintScheduled = false;
        m_animation.advance(presentTime);
        if ((m_animation.done() && m_animation.direction() == TimeLine::Backward) || (m_cursorDirty && !updateCursor())) {
            cancel();
        } else {
            updateGeometry();
            m_cursorDirty = false;
        }
    }
    effects->prePaintScreen(data, presentTime);
}

void ShakeCursorEffect::postPaintScreen()
{
    if (!m_animation.done()) {
        scheduleRepaint();
    }
    effects->postPaintScreen();
}

void ShakeCursorEffect::cancel()
{
    m_detector.reset();
    m_timeout.stop();
    if (!isActive()) {
        return;
    }
    effects->addRepaint(m_rect);
    m_rect = {};
    m_cursorDirty = false;
    m_repaintScheduled = false;
    disconnect(effects, &EffectsHandler::cursorShapeChanged, this, &ShakeCursorEffect::cursorChanged);
    disconnect(Cursors::self(), &Cursors::cursorHideRequested, this, &ShakeCursorEffect::cancel);
    effects->showCursor();
    m_image = {};
    if (m_texture) {
        effects->makeOpenGLContextCurrent();
        m_texture.reset();
    }
    m_picture.reset();
}

void ShakeCursorEffect::paintScreen(int mask, const QRegion &region, ScreenPaintData &data)
{
    effects->paintScreen(mask, region, data);
    const QRegion damage = region.intersected(m_rect);
    if (damage.isEmpty()) {
        return;
    }
    if (m_texture) {
        const qreal scale = effects->renderTargetScale();
        ShaderBinder binder(ShaderTrait::MapTexture);
        QMatrix4x4 matrix(data.projectionMatrix());
        matrix.translate(m_rect.x() * scale, m_rect.y() * scale);
        matrix.scale(m_rect.width() * scale / m_image.width(), m_rect.height() * scale / m_image.height());
        binder.shader()->setUniform(GLShader::ModelViewProjectionMatrix, matrix);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glEnable(GL_SCISSOR_TEST);
        m_texture->bind();
        m_texture->render(effects->mapToRenderTarget(damage), m_image.rect(), 1, true);
        m_texture->unbind();
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_BLEND);
    } else if (m_picture) {
        for (const QRect &rect : damage) {
            const QPoint src = rect.topLeft() - m_rect.topLeft();
            xcb_render_composite(xcbConnection(), XCB_RENDER_PICT_OP_OVER, *m_picture, XCB_NONE, effects->xrenderBufferPicture(),
                                 src.x(), src.y(), 0, 0, rect.x(), rect.y(), rect.width(), rect.height());
        }
    } else if (QPainter *painter = effects->scenePainter()) {
        painter->save();
        painter->setClipRegion(damage, Qt::IntersectClip);
        painter->setRenderHint(QPainter::SmoothPixmapTransform);
        painter->drawImage(m_rect, m_image);
        painter->restore();
    }
    // The normal Wayland cursor layer skips frame callbacks while hidden.
    if (effects->waylandDisplay()) {
        Cursors::self()->mouse()->markAsRendered(m_presentTime);
    }
}

} // namespace KWin
