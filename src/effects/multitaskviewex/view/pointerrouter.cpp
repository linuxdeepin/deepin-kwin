/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "view/pointerrouter.h"

#include "model/pointerrouting.h"

namespace KWin
{

PointerRouter::PointerRouter(ScreenViewSet &set)
    : m_set(set)
{
}


ScreenView *PointerRouter::strokeView(const QPointF &globalPos) const
{
    return m_set.at(pointerScreen(m_set.screenRects(), m_set.index(m_set.pressedView()), globalPos));
}

void PointerRouter::press(const QPointF &globalPos)
{
    if (ScreenView *view = m_set.at(pointerScreen(m_set.screenRects(), -1, globalPos))) {
        view->scene->dispatchPress(globalPos - view->model.origin());
    }
}

void PointerRouter::move(const QPointF &globalPos)
{
    if (ScreenView *view = strokeView(globalPos)) {
        view->scene->dispatchMove(globalPos - view->model.origin());
    }
}

void PointerRouter::release(const QPointF &globalPos)
{
    if (ScreenView *view = strokeView(globalPos)) {
        view->scene->dispatchRelease(globalPos - view->model.origin());
    }
}

}
