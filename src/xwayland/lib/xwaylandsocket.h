/*
    SPDX-FileCopyrightText: 2021 Vlad Zahorodnii <vlad.zahorodnii@kde.org>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

namespace KWin
{

// Returns the display number of an X display name of the form ":<number>" within
// the socket range, or -1 if the name does not denote a usable display number.
int xwaylandDisplayNumber(const QString &displayName);

class XwaylandSocket
{
public:
    enum class OperationMode {
        CloseFdsOnExec,
        TransferFdsOnExec
    };

    XwaylandSocket(OperationMode operationMode, int preferredDisplay = -1);
    ~XwaylandSocket();

    bool isValid() const;
    int display() const;
    QString name() const;

    QVector<int> fileDescriptors() const;

private:
    QVector<int> m_fileDescriptors;
    int m_display = -1;
    QString m_socketFilePath;
    QString m_lockFilePath;
};

} // namespace KWin
