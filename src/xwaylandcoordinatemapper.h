/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
    SPDX-License-Identifier: GPL-2.0-or-later
*/
#pragma once

#include <QObject>

namespace KWaylandServer
{
class Display;
}

namespace KWin
{
// Installs the protocol adapter. No input-method-specific state is held here.
void createXwaylandCoordinateMapper(KWaylandServer::Display *display);
}
