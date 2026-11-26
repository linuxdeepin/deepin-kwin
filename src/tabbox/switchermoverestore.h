// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QRectF>

namespace KWin
{

enum class SwitcherRestoreAction {
    Forget,
    Keep,
    Restore,
};

struct SwitcherRestoreState
{
    bool tracking = false;
    bool nextActivateIsMovedWindow = false;
    bool originalOutputAvailable = false;
    bool stillOnMovedOutput = false;
};

inline SwitcherRestoreAction evaluateSwitcherRestore(const SwitcherRestoreState &state)
{
    if (!state.tracking) {
        return SwitcherRestoreAction::Forget;
    }
    if (state.nextActivateIsMovedWindow) {
        return SwitcherRestoreAction::Keep;
    }
    if (!state.originalOutputAvailable || !state.stillOnMovedOutput) {
        return SwitcherRestoreAction::Forget;
    }
    return SwitcherRestoreAction::Restore;
}

inline int stackingSuccessorIndex(int index, int count)
{
    if (index < 0 || index + 1 >= count) {
        return -1;
    }
    return index + 1;
}

inline QRectF centeredInArea(const QRectF &area, const QRectF &frame)
{
    return QRectF(area.x() + (area.width() - frame.width()) / 2.0,
                  area.y() + (area.height() - frame.height()) / 2.0,
                  frame.width(),
                  frame.height());
}

} // namespace KWin
