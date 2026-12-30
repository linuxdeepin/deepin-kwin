// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "snowflake.h"
#include "snowsettings.h"

#include "libkwineffects/kwineffects.h"

#include <QDBusObjectPath>
#include <QMatrix4x4>
#include <QRectF>
#include <QVector>

#include <chrono>
#include <memory>

namespace KWin
{

class GLShader;
class GLVertexBuffer;

class SnowEffect : public Effect
{
    Q_OBJECT
public:
    SnowEffect();
    ~SnowEffect() override;

    void reconfigure(ReconfigureFlags flags) override;
    void prePaintScreen(ScreenPrePaintData &data, std::chrono::milliseconds presentTime) override;
    void paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const QRegion &region, Output *screen) override;
    void postPaintScreen() override;

    bool hasShader() const;
    bool isPaintable() const;
    static bool supported();

private Q_SLOTS:
    void onDConfigChanged(const QString &key);

private:
    void initDConfig();
    void applySettings(const SnowSettings &settings);
    template<typename T>
    T readDConfig(const QString &key, const T &fallback);

    void resizeParticles();
    void spawn(Particle &particle, bool anywhere);
    int clusterMemberCount() const;
    void advance(qreal dt);
    void drawGeometry(int bin, bool connectors);
    void buildGeometry(int bin, bool connectors);

    std::unique_ptr<GLShader> m_shader;
    QMatrix4x4 m_projection;

    QVector<Particle> m_particles;
    QVector<float> m_vertices;
    QVector<float> m_texcoords;

    WindField m_windField;

    QDBusObjectPath m_dconfigPath;

    QRectF m_field;
    qreal m_deviceScale = 1.0;
    std::chrono::milliseconds m_lastPresentTime{0};
    qreal m_elapsed = 0.0;

    int m_configuredParticleCount = 300;
    qreal m_size = 9.0;
    qreal m_fallSpeed = 76.0;
    qreal m_rotationSpeed = 0.65;
    qreal m_opacity = 0.9;
    int m_particleCount = 300;
    qreal m_branchLength = 0.22;
    qreal m_branchWidth = 0.045;
    qreal m_glow = 0.22;
    qreal m_breeze = 8.0;
    qreal m_mouseWind = 210.0;
    qreal m_windRadius = 190.0;
    qreal m_clusterChance = 0.28;
};

} // namespace KWin
