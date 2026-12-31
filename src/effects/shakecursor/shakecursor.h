// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "backends/x11/common/kwinxrenderutils.h"
#include "input_event_spy.h"
#include "shakedetector.h"
#include "utils/xcursortheme.h"
#include <kwineffects.h>
#include <kwingltexture.h>

#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QHash>
#include <QTimer>

#include <optional>

class QDBusError;
class QDBusInterface;
class QDBusPendingCallWatcher;
class QDBusServiceWatcher;

namespace KWin
{
class ShakeCursorEffect : public Effect, private InputEventSpy
{
    Q_OBJECT

public:
    ShakeCursorEffect();
    ~ShakeCursorEffect() override;

    void reconfigure(ReconfigureFlags flags) override;
    void prePaintScreen(ScreenPrePaintData &data, std::chrono::milliseconds presentTime) override;
    void paintScreen(int mask, const QRegion &region, ScreenPaintData &data) override;
    void postPaintScreen() override;
    bool isActive() const override;

private Q_SLOTS:
    void reloadParameter(const QString &key);

private:
    void acquireConfig();
    void configAcquisitionFailed(const QDBusError &error);
    void applyParameter(const QString &key, double value);
    void pointerEvent(MouseEvent *event) override;
    void pointerMoved(const QPointF &position, quint32 time, Qt::MouseButtons buttons);
    void magnify();
    KXcursorSprite largerSprite(const PlatformCursorImage &cursor);
    bool updateCursor();
    void cursorChanged();
    void scheduleRepaint();
    void updateGeometry();
    void cancel();

    struct CursorLookup
    {
        QString themeName;
        KXcursorTheme theme;
        PlatformCursorImage source;
        int targetSize = 0;
        KXcursorSprite sprite;
    };
    QFutureWatcher<CursorLookup> m_lookup;
    ShakeDetector m_detector;
    QDBusInterface *m_config = nullptr;
    QDBusServiceWatcher *m_configService;
    QDBusPendingCallWatcher *m_configRequest = nullptr;
    QTimer m_configRetry;
    QHash<QString, quint64> m_parameterVersions;
    QElapsedTimer m_clock;
    QTimer m_timeout;
    TimeLine m_animation;
    std::chrono::milliseconds m_presentTime{0};
    QImage m_image;
    QSizeF m_cursorSize;
    QPointF m_hotspot;
    QPointF m_position;
    QRect m_rect;
    double m_magnification;
    quint32 m_minimumShakeMs;
    bool m_lookupPending = false;
    bool m_cursorDirty = false;
    bool m_repaintScheduled = false;
    std::optional<GLTexture> m_texture;
    std::optional<XRenderPicture> m_picture;
};
} // namespace KWin
