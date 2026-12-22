/*
    SPDX-FileCopyrightText: 2021 Vlad Zahorodnii <vlad.zahorodnii@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "libinputbackend.h"
#include "connection.h"
#include "device.h"
#include "libinput_logging.h"

namespace KWin
{

LibinputBackend::LibinputBackend(Session *session, QObject *parent)
    : InputBackend(parent)
{
    m_thread.setObjectName(QStringLiteral("libinput-connection"));
    m_thread.start();

    m_connection = LibInput::Connection::create(session);
    if (!m_connection) {
        qCWarning(KWIN_LIBINPUT) << "Failed to create a libinput connection";
        return;
    }
    m_connection->moveToThread(&m_thread);

    connect(
        m_connection.get(), &LibInput::Connection::eventsRead, this, [this]() {
            m_connection->processEvents();
        },
        Qt::QueuedConnection);

    // Direct connection because the deviceAdded() and the deviceRemoved() signals are emitted
    // from the main thread.
    connect(m_connection.get(), &LibInput::Connection::deviceAdded,
            this, &InputBackend::deviceAdded, Qt::DirectConnection);
    connect(m_connection.get(), &LibInput::Connection::deviceRemoved,
            this, &InputBackend::deviceRemoved, Qt::DirectConnection);
}

LibinputBackend::~LibinputBackend()
{
    m_thread.quit();
    m_thread.wait();
}

void LibinputBackend::initialize()
{
    if (!m_connection) {
        return;
    }
    m_connection->setInputConfig(config());
    m_connection->setup();
}

void LibinputBackend::updateScreens()
{
    if (!m_connection) {
        return;
    }
    m_connection->updateScreens();
}

} // namespace KWin
