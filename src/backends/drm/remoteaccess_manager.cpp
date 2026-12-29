/********************************************************************
 *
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

#include "remoteaccess_manager.h"
#include "drm_backend.h"
#include "drm_buffer_gbm.h"
#include "drm_dumb_buffer.h"
#include "drm_output.h"
#include "wayland_server.h"
#include "workspace.h"

#include "core/output.h"
#include "core/outputbackend.h"
#include "main.h"
#include "wayland/output_interface.h"

// system
#include <gbm.h>

#include <libdrm/drm_fourcc.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cstring>

#include <cerrno>

namespace KWin
{

static constexpr size_t MAX_DUMP_BUFFER_POOL_SIZE = 4;

RemoteAccessManager::DumpBufferPool::~DumpBufferPool()
{
    for (auto *shmbuf : available) {
        destroyDumpBuffer(shmbuf);
    }
}

void RemoteAccessManager::destroyDumpBuffer(Output::shm_rp_buffer *shmbuf)
{
    if (!shmbuf) {
        return;
    }
    if (shmbuf->data && shmbuf->data != MAP_FAILED) {
        munmap(shmbuf->data, shmbuf->maxSize);
    }
    if (shmbuf->fd != -1) {
        close(shmbuf->fd);
    }
    delete shmbuf;
}

RemoteAccessManager::RemoteAccessManager(QObject *parent)
    : QObject(parent)
{
    if (waylandServer()) {
        m_interface = new RemoteAccessManagerInterface(waylandServer()->display());

        connect(m_interface, &RemoteAccessManagerInterface::screenRecordStatusChanged, this, [=](bool isScreenRecording) {
            Q_EMIT screenRecordStatusChanged(isScreenRecording);
        });
        connect(m_interface, &RemoteAccessManagerInterface::addedClient, this, [=]() {
            Q_EMIT addedClient();
        });

        connect(m_interface, &RemoteAccessManagerInterface::bufferReleased,
                this, &RemoteAccessManager::releaseBuffer);
    }

    if (kwinApp() && kwinApp()->outputBackend()) {
        connect(kwinApp()->outputBackend(), &OutputBackend::outputRemoved, this, &RemoteAccessManager::removeOutputDumpBuffers);
    }
}

RemoteAccessManager::~RemoteAccessManager()
{
    for (auto &entry : m_dumpBufferPools) {
        entry.second->removed = true;
        for (auto *shmbuf : entry.second->available) {
            destroyDumpBuffer(shmbuf);
        }
        entry.second->available.clear();
    }
    m_dumpBufferPools.clear();

    if (m_interface) {
        delete m_interface;
    }
}

void RemoteAccessManager::releaseBuffer(QPointer<BufferHandle> buf)
{
    if (!buf) {
        qCWarning(KWIN_CORE) << "buf is already released.";
        return;
    }
    delete buf;
}

void RemoteAccessManager::passBuffer(Output *output, std::shared_ptr<DrmGpuBuffer> buffer)
{
    if (!buffer) {
        qWarning(KWIN_CORE) << "Original buffer has been destroyed!";
        return;
    }

    if (!hasConnections()) {
        return;
    }

    if (std::shared_ptr<GbmBuffer> gbmbuf = std::dynamic_pointer_cast<GbmBuffer>(buffer)) {
        passGbmBuffer(output, gbmbuf);
    } else if (std::shared_ptr<DrmDumbBuffer> dumbuf = std::dynamic_pointer_cast<DrmDumbBuffer>(buffer)) {
        passDumbBuffer(output, dumbuf);
    }
}

bool RemoteAccessManager::hasConnections() const
{
    return m_interface && m_interface->isBound();
}

void RemoteAccessManager::passGbmBuffer(Output *output, std::shared_ptr<GbmBuffer> gbmbuf)
{
    auto bo = gbmbuf->bo();
    if (!bo) {
        return;
    }

    auto buf = new BufferHandle;
    buf->setSize(gbm_bo_get_width(bo), gbm_bo_get_height(bo));
    buf->setFormat(gbm_bo_get_format(bo));
    buf->setFd(gbm_bo_get_fd(bo));
    buf->setStride(gbm_bo_get_stride(bo));

    if (buf->fd() == -1) {
        delete buf;
        return;
    }
    buf->setRetainedObject(gbmbuf);

    m_interface->sendBufferReady(waylandServer()->findWaylandOutput(output), buf);
}

Output::shm_rp_buffer *RemoteAccessManager::acquireDumpBuffer(Output *output, DrmDumbBuffer *dumbBuffer, const DumpBufferPoolPtr &pool)
{
    const uint32_t stride = dumbBuffer->strides()[0];
    const size_t frameSize = size_t(stride) * dumbBuffer->size().height();
    while (!pool->available.empty()) {
        auto *shmbuf = pool->available.back();
        pool->available.pop_back();
        if (shmbuf->outputSize == dumbBuffer->size() && shmbuf->maxSize == frameSize) {
            memcpy(shmbuf->data, dumbBuffer->data(), frameSize);
            return shmbuf;
        }
        destroyDumpBuffer(shmbuf);
    }
    return output->creatForDumpBuffer(dumbBuffer->size(), dumbBuffer->data(), stride);
}

void RemoteAccessManager::returnDumpBuffer(const DumpBufferPoolPtr &pool, Output::shm_rp_buffer *shmbuf)
{
    if (!shmbuf) {
        return;
    }
    if (pool->removed || pool->available.size() >= MAX_DUMP_BUFFER_POOL_SIZE) {
        destroyDumpBuffer(shmbuf);
        return;
    }
    pool->available.push_back(shmbuf);
}

void RemoteAccessManager::removeOutputDumpBuffers(Output *output)
{
    const auto it = m_dumpBufferPools.find(output);
    if (it == m_dumpBufferPools.end()) {
        return;
    }
    const auto pool = it->second;
    m_dumpBufferPools.erase(it);
    pool->removed = true;
    for (auto *shmbuf : pool->available) {
        destroyDumpBuffer(shmbuf);
    }
    pool->available.clear();
}

void RemoteAccessManager::passDumbBuffer(Output *output, std::shared_ptr<DrmDumbBuffer> dumbuf)
{
    auto buf = new BufferHandle;
    uint32_t stride = dumbuf->strides()[0];


    buf->setSize(dumbuf->size().width(), dumbuf->size().height());
    buf->setFormat(dumbuf->format());
    buf->setStride(stride);

    auto &pool = m_dumpBufferPools[output];
    if (!pool) {
        pool = std::make_shared<DumpBufferPool>();
    }
    Output::shm_rp_buffer *shmbuf = acquireDumpBuffer(output, dumbuf.get(), pool);
    if (!shmbuf) {
        delete buf;
        return;
    }
    const int fd = fcntl(shmbuf->fd, F_DUPFD_CLOEXEC, 0);
    if (fd == -1) {
        returnDumpBuffer(pool, shmbuf);
        delete buf;
        return;
    }
    buf->setFd(fd);

    connect(buf, &BufferHandle::aboutToBeDestroyed, this, [this, pool, shmbuf](bool inUse) {
        if (inUse) {
            destroyDumpBuffer(shmbuf);
        } else {
            returnDumpBuffer(pool, shmbuf);
        }
    });

    m_interface->sendBufferReady(waylandServer()->findWaylandOutput(output), buf);
}

void RemoteAccessManager::incrementRenderSequence()
{
    m_interface->incrementRenderSequence();
}

} // KWin namespace
