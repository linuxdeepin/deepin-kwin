/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2015 Martin Gräßlin <mgraesslin@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/
#pragma once

#include "core/outputbackend.h"
#include "utils/filedescriptor.h"

#include <kwin_export.h>

#include <QObject>
#include <QRect>

struct gbm_device;

namespace KWin
{
KWIN_EXPORT quint64 normalizeDmaBufModifier(quint64 modifier);

class Session;
class VirtualBackend;
class VirtualEglBackend;
class VirtualOutput;
class KWIN_EXPORT VirtualBackend : public OutputBackend
{
    Q_OBJECT

public:
    explicit VirtualBackend(Session *session = nullptr, QObject *parent = nullptr);
    ~VirtualBackend() override;

    bool initialize() override;
    bool isVirtual() const override
    {
        return true;
    }

    std::unique_ptr<QPainterBackend> createQPainterBackend() override;
    std::unique_ptr<OpenGLBackend> createOpenGLBackend() override;
    std::unique_ptr<InputBackend> createInputBackend() override;
    std::optional<DmaBufParams> testCreateDmaBuf(const QSize &size, quint32 format, const QVector<uint64_t> &modifiers) override;
    std::shared_ptr<DmaBufTexture> createDmaBufTexture(const QSize &size, quint32 format, uint64_t modifier) override;

    Output *addOutput(const QSize &size, qreal scale);
    gbm_device *gbmDevice();

    Q_INVOKABLE void setVirtualOutputs(const QVector<QRect> &geometries, QVector<qreal> scales = QVector<qreal>());

    Outputs outputs() const override;

    QVector<CompositingType> supportedCompositors() const override
    {
        return QVector<CompositingType>{OpenGLCompositing, QPainterCompositing};
    }

Q_SIGNALS:
    void virtualOutputsSet(bool countChanged);

private:
    friend class VirtualEglBackend;

    bool ensureGbmDevice();
    VirtualOutput *createOutput(const QPoint &position, const QSize &size, qreal scale);
    void setEglBackend(VirtualEglBackend *eglBackend)
    {
        m_eglBackend = eglBackend;
    }

    Session *m_session = nullptr;
    VirtualEglBackend *m_eglBackend = nullptr;
    FileDescriptor m_drmFileDescriptor;
    gbm_device *m_gbmDevice = nullptr;
    QVector<VirtualOutput *> m_outputs;
};

} // namespace KWin
