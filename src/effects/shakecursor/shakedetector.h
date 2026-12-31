// SPDX-FileCopyrightText: 2023 Vlad Zahorodnii <vlad.zahorodnii@kde.org>
// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QPointF>

#include <array>
#include <optional>

namespace KWin
{

class ShakeDetector
{
public:
    // A zero duration renews an already visible effect without repeating its initial wait.
    bool update(QPointF position, quint32 time, quint32 minimumDurationMs);
    void reset();

private:
    struct Stroke
    {
        QPointF start;
        QPointF tip;
        quint32 startTime;
        quint32 tipTime;
        bool pendingRenewal = false;
    };

    struct Turn
    {
        QPointF position;
        quint32 time;
        qreal distance;
    };

    bool recordTurn(const Turn &turn, quint32 minimumDurationMs);

    std::optional<Stroke> m_stroke;
    std::array<Turn, 4> m_turns;
    size_t m_turnCount = 0;
    quint32 m_activeTime = 0;
    quint32 m_lastSampleTime = 0;
    quint32 m_lastFullTurn = 0;
};

} // namespace KWin
