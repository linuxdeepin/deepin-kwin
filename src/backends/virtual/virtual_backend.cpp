/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2015 Martin Gräßlin <mgraesslin@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/
#include "virtual_backend.h"

#include "virtual_egl_backend.h"
#include "virtual_logging.h"
#include "virtual_output.h"
#include "virtual_qpainter_backend.h"

#include "../../platformsupport/scenes/xrender/xrenderbackend.h"
#include "../drm/gbm_dmabuf.h"
#include "backends/libinput/libinputbackend.h"
#include "core/dmabufattributes.h"
#include "core/session.h"
#include "dmabuftexture.h"

#include <QByteArray>
#include <QDir>
#include <fcntl.h>
#include <gbm.h>
#include <unistd.h>

#include <algorithm>

namespace KWin
{

KWIN_EXPORT quint64 normalizeDmaBufModifier(quint64 modifier)
{
    return modifier == DRM_FORMAT_MOD_INVALID ? DRM_FORMAT_MOD_LINEAR : modifier;
}

VirtualBackend::VirtualBackend(Session *session, QObject *parent)
    : OutputBackend(parent)
    , m_session(session)
{
}

VirtualBackend::~VirtualBackend()
{
    if (sceneEglDisplay() != EGL_NO_DISPLAY) {
        eglTerminate(sceneEglDisplay());
    }
    if (m_gbmDevice) {
        gbm_device_destroy(m_gbmDevice);
    }
}

bool VirtualBackend::initialize()
{
    return true;
}

gbm_device *VirtualBackend::gbmDevice()
{
    if (!ensureGbmDevice()) {
        return nullptr;
    }
    return m_gbmDevice;
}

bool VirtualBackend::ensureGbmDevice()
{
    if (m_gbmDevice) {
        return true;
    }
    const QDir driDir(QStringLiteral("/dev/dri"));
    const QStringList entries = driDir.entryList({QStringLiteral("renderD*")}, QDir::System);
    QList<int> minors;
    for (const QString &entry : entries) {
        bool ok = false;
        const int minor = entry.mid(7).toInt(&ok);
        if (ok) {
            minors.append(minor);
        }
    }
    std::sort(minors.begin(), minors.end());
    for (int minor : minors) {
        const QByteArray candidate = "/dev/dri/renderD" + QByteArray::number(minor);
        FileDescriptor descriptor(open(candidate.constData(), O_RDWR | O_CLOEXEC));
        if (!descriptor.isValid()) {
            continue;
        }
        gbm_device *device = gbm_create_device(descriptor.get());
        if (!device) {
            qCWarning(KWIN_VIRTUAL) << "Failed to create a gbm device for" << candidate;
            continue;
        }
        m_drmFileDescriptor = std::move(descriptor);
        m_gbmDevice = device;
        qCDebug(KWIN_VIRTUAL) << "Using render node" << candidate;
        return true;
    }
    qCWarning(KWIN_VIRTUAL) << "Failed to open a drm render node";
    return false;
}

std::unique_ptr<QPainterBackend> VirtualBackend::createQPainterBackend()
{
    return std::make_unique<VirtualQPainterBackend>(this);
}

std::unique_ptr<OpenGLBackend> VirtualBackend::createOpenGLBackend()
{
    return std::make_unique<VirtualEglBackend>(this);
}

std::unique_ptr<InputBackend> VirtualBackend::createInputBackend()
{
    if (!m_session) {
        return nullptr;
    }
    return std::make_unique<LibinputBackend>(m_session);
}

std::optional<DmaBufParams> VirtualBackend::testCreateDmaBuf(const QSize &size, quint32 format, const QVector<uint64_t> &modifiers)
{
    if (!ensureGbmDevice()) {
        return {};
    }
    gbm_bo *bo = createGbmBo(m_gbmDevice, size, format, modifiers);
    if (!bo) {
        return {};
    }
    auto ret = dmaBufParamsForBo(bo);
    gbm_bo_destroy(bo);
    ret.modifier = normalizeDmaBufModifier(ret.modifier);
    return ret;
}

std::shared_ptr<DmaBufTexture> VirtualBackend::createDmaBufTexture(const QSize &size, quint32 format, uint64_t modifier)
{
    if (!m_eglBackend || !ensureGbmDevice()) {
        return {};
    }
    gbm_bo *bo = createGbmBo(m_gbmDevice, size, format, {normalizeDmaBufModifier(modifier)});
    if (!bo) {
        return {};
    }
    // The bo will be kept around until the last fd is closed.
    DmaBufAttributes attributes = dmaBufAttributesForBo(bo);
    gbm_bo_destroy(bo);
    m_eglBackend->makeCurrent();
    auto texture = m_eglBackend->importDmaBufAsTexture(attributes);
    if (!texture) {
        return {};
    }
    return std::make_shared<DmaBufTexture>(std::move(texture), std::move(attributes));
}

Outputs VirtualBackend::outputs() const
{
    return m_outputs;
}

VirtualOutput *VirtualBackend::createOutput(const QPoint &position, const QSize &size, qreal scale)
{
    VirtualOutput *output = new VirtualOutput(this);
    output->init(position, size, scale);
    m_outputs.append(output);
    Q_EMIT outputAdded(output);
    output->updateEnabled(true);
    return output;
}

Output *VirtualBackend::addOutput(const QSize &size, qreal scale)
{
    VirtualOutput *output = createOutput(QPoint(), size * scale, scale);
    Q_EMIT outputsQueried();
    return output;
}

void VirtualBackend::setVirtualOutputs(const QVector<QRect> &geometries, QVector<qreal> scales)
{
    Q_ASSERT(scales.size() == 0 || scales.size() == geometries.size());

    const QVector<VirtualOutput *> removed = m_outputs;

    for (int i = 0; i < geometries.size(); i++) {
        createOutput(geometries[i].topLeft(), geometries[i].size(), scales.value(i, 1.0));
    }

    for (VirtualOutput *output : removed) {
        output->updateEnabled(false);
        m_outputs.removeOne(output);
        Q_EMIT outputRemoved(output);
        output->unref();
    }

    Q_EMIT outputsQueried();
}

} // namespace KWin
