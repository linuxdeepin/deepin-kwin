// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "snow.h"
#include "core/renderviewport.h"

#include "utils/dconfig_reader.h"

#include <kwinglutils.h>

#include <QLoggingCategory>
#include <QRandomGenerator>

#include <algorithm>
#include <cmath>

Q_LOGGING_CATEGORY(KWIN_SNOW, "kwin_effect_snow", QtWarningMsg)

static void initSnowResources()
{
    // 特效以静态库形式链接进 kwin 可执行文件，资源必须手动初始化。
    Q_INIT_RESOURCE(snow);
}

namespace KWin
{

namespace
{
constexpr qreal FullCircle = 6.283185307179586;
// 透明度只有三档，同档共用一次绘制：逐粒子上传会让每帧的顶点缓冲翻十倍。
constexpr int AlphaBinCount = 3;
constexpr qreal AlphaBins[AlphaBinCount] = {0.565, 0.735, 0.90};
// 连接线的粗细与组合内雪花的分散距离，都是相对雪花尺寸的比例。
constexpr qreal ConnectorWidth = 0.026;
constexpr qreal ClusterSpreadMin = 0.57;
constexpr qreal ClusterSpreadMax = 0.73;
// 两个三角形拼成的四边形；uv 同时就是片元着色器里的归一化局部坐标。
const qreal QuadUv[6][2] = {
    {-1.0, 1.0},
    {1.0, 1.0},
    {-1.0, -1.0},
    {-1.0, -1.0},
    {1.0, 1.0},
    {1.0, -1.0},
};

qreal randomUnit()
{
    return QRandomGenerator::global()->generateDouble();
}

qreal randomBetween(qreal low, qreal high)
{
    return low + randomUnit() * (high - low);
}

int binOf(qreal alpha)
{
    if (alpha < 0.65) {
        return 0;
    }
    return alpha < 0.82 ? 1 : 2;
}
} // namespace

SnowEffect::SnowEffect()
{
    initSnowResources();

    initDConfig();
    reconfigure(ReconfigureAll);

    if (effects->isOpenGLCompositing()) {
        m_shader = ShaderManager::instance()->generateShaderFromFile(ShaderTrait::MapTexture,
                                                                    QByteArray(),
                                                                    QStringLiteral(":/effects/snow/snowshader.frag"));
        if (!m_shader->isValid()) {
            qCWarning(KWIN_SNOW) << "Failed to load the snow shader";
            m_shader.reset();
        }
    }
}

SnowEffect::~SnowEffect()
{
    if (effects->isOpenGLCompositing()) {
        effects->makeOpenGLContextCurrent();
    }
    m_shader.reset();

    if (!m_dconfigPath.path().isEmpty()) {
        QDBusConnection::systemBus().disconnect(CONFIGMANAGER_SERVICE, m_dconfigPath.path(),
                                                CONFIGMANAGER_MANAGER_INTERFACE, QStringLiteral("valueChanged"),
                                                this, SLOT(onDConfigChanged(QString)));
        QDBusInterface manager(CONFIGMANAGER_SERVICE, m_dconfigPath.path(),
                               CONFIGMANAGER_MANAGER_INTERFACE, QDBusConnection::systemBus());
        manager.setTimeout(DBUS_TIMEOUT);
        manager.call(QStringLiteral("release"));
        m_dconfigPath = QDBusObjectPath();
    }
}

bool SnowEffect::supported()
{
    return effects->isOpenGLCompositing();
}

bool SnowEffect::hasShader() const
{
    return m_shader != nullptr;
}

bool SnowEffect::isPaintable() const
{
    if (!hasShader() || m_opacity <= 0.0 || m_field.isEmpty()) {
        return false;
    }
    const EffectWindow *active = effects->activeWindow();
    return !(active && active->isFullScreen());
}

void SnowEffect::reconfigure(ReconfigureFlags flags)
{
    Q_UNUSED(flags)

    SnowSettings settings;
    settings.particleCount = snowParticleCount(readDConfig<int>(QStringLiteral("snowDensity"), MediumLevel));
    settings.size = snowFlakeSize(readDConfig<int>(QStringLiteral("snowSize"), MediumLevel));
    settings.fallSpeed = readDConfig<double>(QStringLiteral("fallSpeed"), settings.fallSpeed);
    settings.rotationSpeed = readDConfig<double>(QStringLiteral("rotationSpeed"), settings.rotationSpeed);
    settings.opacity = readDConfig<double>(QStringLiteral("snowOpacity"), settings.opacity);
    settings.branchLength = readDConfig<double>(QStringLiteral("branchLength"), settings.branchLength);
    settings.branchWidth = readDConfig<double>(QStringLiteral("branchWidth"), settings.branchWidth);
    settings.glow = readDConfig<double>(QStringLiteral("glow"), settings.glow);
    settings.ambientWind = readDConfig<double>(QStringLiteral("ambientWind"), settings.ambientWind);
    settings.mouseWind = readDConfig<double>(QStringLiteral("mouseWind"), settings.mouseWind);
    settings.windRadius = readDConfig<double>(QStringLiteral("windRadius"), settings.windRadius);
    settings.clusterChance = readDConfig<double>(QStringLiteral("clusterChance"), settings.clusterChance);

    applySettings(sanitizeSnowSettings(settings));
}

void SnowEffect::applySettings(const SnowSettings &settings)
{
    m_configuredParticleCount = settings.particleCount;
    m_size = settings.size;
    m_fallSpeed = settings.fallSpeed;
    m_rotationSpeed = settings.rotationSpeed;
    m_opacity = settings.opacity;
    m_branchLength = settings.branchLength;
    m_branchWidth = settings.branchWidth;
    m_glow = settings.glow;
    m_breeze = settings.ambientWind;
    m_mouseWind = settings.mouseWind;
    m_windRadius = settings.windRadius;
    m_clusterChance = settings.clusterChance;
}

void SnowEffect::initDConfig()
{
    QDBusInterface interfaceRequire(CONFIGMANAGER_SERVICE, "/", CONFIGMANAGER_INTERFACE, QDBusConnection::systemBus());
    interfaceRequire.setTimeout(DBUS_TIMEOUT);
    const QDBusReply<QDBusObjectPath> reply =
        interfaceRequire.call(QStringLiteral("acquireManager"), QStringLiteral("org.kde.kwin"),
                              QStringLiteral("org.kde.kwin.effects.snow"), QString());
    if (!reply.isValid()) {
        qCWarning(KWIN_SNOW) << "Failed to acquire the DConfig manager:" << reply.error();
        return;
    }
    m_dconfigPath = reply.value();

    QDBusConnection::systemBus().connect(CONFIGMANAGER_SERVICE, m_dconfigPath.path(),
                                         CONFIGMANAGER_MANAGER_INTERFACE, QStringLiteral("valueChanged"),
                                         this, SLOT(onDConfigChanged(QString)));
}

void SnowEffect::onDConfigChanged(const QString &key)
{
    qCDebug(KWIN_SNOW) << "DConfig changed:" << key;
    reconfigure(ReconfigureAll);
}

template<typename T>
T SnowEffect::readDConfig(const QString &key, const T &fallback)
{
    if (m_dconfigPath.path().isEmpty()) {
        return fallback;
    }

    QDBusInterface manager(CONFIGMANAGER_SERVICE, m_dconfigPath.path(),
                           CONFIGMANAGER_MANAGER_INTERFACE, QDBusConnection::systemBus());
    manager.setTimeout(DBUS_TIMEOUT);
    const QDBusReply<QDBusVariant> reply = manager.call(QStringLiteral("value"), key);
    if (!reply.isValid()) {
        // 只在首次告警：schema 没装时每帧都会读失败，重复刷日志没有额外信息。
        static bool warned = false;
        if (!warned) {
            warned = true;
            qCWarning(KWIN_SNOW) << "DConfig read failed for" << key << reply.error();
        }
        return fallback;
    }
    const QVariant value = reply.value().variant();
    if (!value.canConvert<T>()) {
        qCWarning(KWIN_SNOW) << "DConfig value has an unexpected type for" << key << value;
        return fallback;
    }
    return value.value<T>();
}

int SnowEffect::clusterMemberCount() const
{
    if (randomUnit() > m_clusterChance) {
        return 1;
    }
    const qreal pick = randomUnit();
    if (pick < 0.58) {
        return 2;
    }
    return pick < 0.8824 ? 3 : 4;
}

void SnowEffect::spawn(Particle &particle, bool anywhere)
{
    particle = Particle();
    if (m_field.isEmpty()) {
        return;
    }

    particle.x = m_field.left() + randomUnit() * m_field.width();
    particle.y = anywhere ? m_field.top() + randomUnit() * m_field.height()
                          : m_field.top() - randomUnit() * 60.0;
    particle.fallSpeed = m_fallSpeed * randomBetween(0.64, 1.35);
    particle.drift = randomBetween(-13.0, 13.0);
    particle.vx = particle.drift;
    particle.vy = particle.fallSpeed;
    particle.rotation = randomBetween(0.0, FullCircle);
    particle.rotationSpeed = randomBetween(-1.0, 1.0);
    particle.swayFrequency = randomBetween(0.4, 1.8);
    particle.swayPhase = randomBetween(0.0, FullCircle);
    particle.alpha = randomBetween(0.48, 0.98);
    particle.size = m_size * randomBetween(0.85, 1.15);

    const int members = clusterMemberCount();
    for (int i = 0; i < members; ++i) {
        Snowflake flake;
        flake.angle = randomBetween(0.0, FullCircle);
        flake.spin = randomBetween(-0.09, 0.09);
        if (i == 0) {
            flake.scale = 0.73;
        } else {
            const qreal spread = particle.size * randomBetween(ClusterSpreadMin, ClusterSpreadMax);
            const qreal direction = FullCircle * qreal(i - 1) / qreal(std::max(members - 1, 1))
                + randomBetween(-0.5, 0.5);
            flake.offsetX = std::cos(direction) * spread;
            flake.offsetY = std::sin(direction) * spread;
            flake.scale = randomBetween(0.64, 0.74);
        }
        particle.flakes.append(flake);
    }
}

void SnowEffect::resizeParticles()
{
    if (m_field.isEmpty()) {
        return;
    }

    while (m_particles.size() < m_particleCount) {
        Particle particle;
        spawn(particle, true);
        m_particles.append(particle);
    }
    if (m_particles.size() > m_particleCount) {
        m_particles.resize(m_particleCount);
    }
}

void SnowEffect::advance(qreal dt)
{
    WindSample wind;
    wind.direction = m_windField.direction();
    wind.strength = m_mouseWind;

    for (Particle &particle : m_particles) {
        wind.influence = m_windField.influence(QPointF(particle.x, particle.y));
        updateMovement(particle, dt, m_elapsed, m_breeze, wind, m_rotationSpeed, m_field);

        const qreal margin = particle.size * 4.0;
        if (isOutside(particle, m_field) || particle.x < m_field.left() - margin
            || particle.x > m_field.right() + margin) {
            spawn(particle, false);
        }
    }
}

void SnowEffect::buildGeometry(int bin, bool connectors)
{
    m_vertices.clear();
    m_texcoords.clear();

    const QPointF origin = m_field.topLeft() * m_deviceScale;
    const auto emitVertex = [this, &origin](const QPointF &position, qreal u, qreal v) {
        m_vertices.append(float(position.x() - origin.x()));
        m_vertices.append(float(position.y() - origin.y()));
        m_texcoords.append(float(u));
        m_texcoords.append(float(v));
    };

    for (const Particle &particle : m_particles) {
        if (binOf(particle.alpha) != bin) {
            continue;
        }
        if (connectors && particle.flakes.size() < 2) {
            continue;
        }

        const qreal clusterCos = std::cos(particle.rotation);
        const qreal clusterSin = std::sin(particle.rotation);
        const QPointF center(particle.x * m_deviceScale, particle.y * m_deviceScale);
        const auto memberPosition = [&](const Snowflake &flake) {
            return QPointF(center.x() + (flake.offsetX * clusterCos - flake.offsetY * clusterSin) * m_deviceScale,
                           center.y() + (flake.offsetX * clusterSin + flake.offsetY * clusterCos) * m_deviceScale);
        };

        if (connectors) {
            const qreal halfWidth = std::max(particle.size * ConnectorWidth * m_deviceScale, 0.35);
            for (int i = 1; i < particle.flakes.size(); ++i) {
                const QPointF end = memberPosition(particle.flakes.at(i));
                const qreal dx = end.x() - center.x();
                const qreal dy = end.y() - center.y();
                const qreal length = std::hypot(dx, dy);
                if (length < 0.5) {
                    continue;
                }
                // 沿连线的法向把线段展开成一条窄带。
                const QPointF normal(-dy / length * halfWidth, dx / length * halfWidth);
                for (const auto &corner : QuadUv) {
                    const QPointF base = corner[0] < 0.0 ? center : end;
                    emitVertex(corner[1] > 0.0 ? base + normal : base - normal, corner[0], corner[1]);
                }
            }
            continue;
        }

        for (const Snowflake &flake : particle.flakes) {
            const QPointF memberCenter = memberPosition(flake);
            const qreal radius = std::max(particle.size * flake.scale * m_deviceScale, 0.5);
            const qreal ca = std::cos(flake.angle);
            const qreal sa = std::sin(flake.angle);
            for (const auto &corner : QuadUv) {
                const qreal lx = corner[0] * radius;
                const qreal ly = corner[1] * radius;
                emitVertex(memberCenter + QPointF(lx * ca - ly * sa, lx * sa + ly * ca), corner[0], corner[1]);
            }
        }
    }
}

void SnowEffect::drawGeometry(int bin, bool connectors)
{
    buildGeometry(bin, connectors);
    if (m_vertices.isEmpty()) {
        return;
    }

    ShaderBinder binder(m_shader.get());
    GLShader *shader = binder.shader();
    if (!shader) {
        return;
    }

    shader->setUniform(GLShader::ModelViewProjectionMatrix, m_projection);
    shader->setUniform("u_alpha", float(AlphaBins[bin] * m_opacity));
    // 形状在归一化坐标里画，抗锯齿宽度按雪花半径换算成约一个设备像素。
    const qreal radiusPixels = std::max(m_size * m_deviceScale, 0.5);
    shader->setUniform("u_aa", float(1.0 / radiusPixels));
    shader->setUniform("u_branchLength", float(m_branchLength));
    shader->setUniform("u_branchWidth", float(m_branchWidth));
    shader->setUniform("u_glow", float(m_glow));
    shader->setUniform("u_line", connectors ? 1.0f : 0.0f);

    GLVertexBuffer *vbo = GLVertexBuffer::streamingBuffer();
    vbo->reset();
    vbo->setData(m_vertices.size() / 2, 2, m_vertices.constData(), m_texcoords.constData());
    vbo->render(GL_TRIANGLES);
}

void SnowEffect::prePaintScreen(ScreenPrePaintData &data, std::chrono::milliseconds presentTime)
{
    const qreal dt = m_lastPresentTime.count()
        ? std::clamp<qreal>((presentTime - m_lastPresentTime).count() / 1000.0, 0.0, 0.1)
        : 0.0;
    m_lastPresentTime = presentTime;

    m_field = effects->virtualScreenGeometry();
    m_deviceScale = data.screen ? data.screen->devicePixelRatio() : 1.0;
    m_particleCount = effectiveParticleCount(m_configuredParticleCount, m_field.width() * m_field.height());
    resizeParticles();
    m_elapsed += dt;

    // 鼠标移动方向决定风向，鼠标位置决定影响范围。
    m_windField.updateCursor(QPointF(effects->cursorPos()), m_windRadius);
    m_windField.decay(dt);

    advance(dt);

    effects->prePaintScreen(data, presentTime);
}

void SnowEffect::paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const QRegion &region, Output *screen)
{
    effects->paintScreen(renderTarget, viewport, mask, region, screen);

    if (!isPaintable()) {
        return;
    }

    const QRegion clip = region & m_field.toAlignedRect();
    if (clip.isEmpty()) {
        return;
    }

    const QRectF target(viewport.renderRect());
    m_projection = QMatrix4x4();
    m_projection.ortho(QRectF(target.x() * m_deviceScale, target.y() * m_deviceScale,
                              target.width() * m_deviceScale, target.height() * m_deviceScale));

    const QRectF logicalClip(clip.boundingRect());
    const QRect deviceClip = QRectF(logicalClip.x() * m_deviceScale, logicalClip.y() * m_deviceScale,
                                    logicalClip.width() * m_deviceScale, logicalClip.height() * m_deviceScale)
                                 .toAlignedRect()
                                 .translated(-qRound(target.x() * m_deviceScale), -qRound(target.y() * m_deviceScale));

    GLint previousScissor[4] = {0, 0, 0, 0};
    const bool hadScissor = glIsEnabled(GL_SCISSOR_TEST);
    glGetIntegerv(GL_SCISSOR_BOX, previousScissor);
    const int targetHeight = qRound(target.height() * m_deviceScale);
    glEnable(GL_SCISSOR_TEST);
    glScissor(deviceClip.x(), targetHeight - (deviceClip.y() + deviceClip.height()), deviceClip.width(), deviceClip.height());

    const bool hadBlend = glIsEnabled(GL_BLEND);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    for (int bin = 0; bin < AlphaBinCount; ++bin) {
        drawGeometry(bin, false);
        drawGeometry(bin, true);
    }

    if (!hadBlend) {
        glDisable(GL_BLEND);
    }
    glScissor(previousScissor[0], previousScissor[1], previousScissor[2], previousScissor[3]);
    if (!hadScissor) {
        glDisable(GL_SCISSOR_TEST);
    }
}

void SnowEffect::postPaintScreen()
{
    effects->postPaintScreen();

    if (isPaintable()) {
        // 整屏都在动，每帧全屏重绘。
        effects->addRepaintFull();
    }
}

} // namespace KWin
