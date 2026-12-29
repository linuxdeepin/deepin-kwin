/********************************************************************
 KWin - the KDE window manager
 This file is part of the KDE project.

Copyright (C) 2016 Oleg Chernovskiy <kanedias@xaker.ru>

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.
*********************************************************************/
#ifndef REMOTEACCESSMANAGER_H
#define REMOTEACCESSMANAGER_H

// DWayland
#include "wayland/remote_access_interface.h"

// KWin
#include "core/output.h"

// Qt
#include <QObject>
#include <QPointer>
#include <memory>
#include <map>
#include <vector>

struct gbm_bo;
struct gbm_surface;

namespace KWin
{

class DrmOutput;
class DrmBuffer;
class DrmGpuBuffer;
class Display;
class Output;
class DrmDumbBuffer;
class GbmBuffer;
class DrmGpuBuffer;

using KWaylandServer::RemoteAccessManagerInterface;
using KWaylandServer::BufferHandle;

class RemoteAccessManager : public QObject
{
    Q_OBJECT
public:
    explicit RemoteAccessManager(QObject *parent = nullptr);
    ~RemoteAccessManager() override;

    void passBuffer(Output *output, std::shared_ptr<DrmGpuBuffer> buffer);
    void passGbmBuffer(Output *output, std::shared_ptr<GbmBuffer> buffer);
    void passDumbBuffer(Output *output, std::shared_ptr<DrmDumbBuffer> buffer);
    void incrementRenderSequence();

    /** @return true if the RemoteAccess interface exists and has clients bound */
    bool hasConnections() const;

Q_SIGNALS:
    void bufferNoLongerNeeded(qint32 gbm_handle);
    void screenRecordStatusChanged(bool isScreenRecording);
    void addedClient();

private:
    void releaseBuffer(QPointer<BufferHandle> buf);

    struct DumpBufferPool
    {
        ~DumpBufferPool();
        std::vector<Output::shm_rp_buffer *> available;
        bool removed = false;
    };
    using DumpBufferPoolPtr = std::shared_ptr<DumpBufferPool>;

    Output::shm_rp_buffer *acquireDumpBuffer(Output *output, DrmDumbBuffer *dumbBuffer, const DumpBufferPoolPtr &pool);
    void returnDumpBuffer(const DumpBufferPoolPtr &pool, Output::shm_rp_buffer *shmbuf);
    void removeOutputDumpBuffers(Output *output);
    static void destroyDumpBuffer(Output::shm_rp_buffer *shmbuf);

    RemoteAccessManagerInterface *m_interface = nullptr;
    std::map<Output *, DumpBufferPoolPtr> m_dumpBufferPools;
};

} // KWin namespace

#endif // REMOTEACCESSMANAGER_H
