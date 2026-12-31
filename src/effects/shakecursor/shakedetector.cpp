// SPDX-FileCopyrightText: 2023 Vlad Zahorodnii <vlad.zahorodnii@kde.org>
// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "shakedetector.h"

#include <QLineF>

#include <cmath>
#include <utility>

namespace KWin
{

static constexpr quint32 interruptionMs = 500;
static constexpr quint32 windowMs = 1000;
static constexpr quint32 maxStrokeMs = windowMs / 4;
// X11 without XI2 reports the pointer every 50 ms.
static constexpr quint32 pollingIntervalMs = 50;
static constexpr quint32 triggerStrokeMs = 200;
static constexpr qreal minimumSpan = 100;
static constexpr qreal reversalDistance = minimumSpan / 2;

void ShakeDetector::reset()
{
    m_stroke.reset();
}

bool ShakeDetector::update(QPointF position, quint32 time, quint32 minimumDurationMs)
{
    // Clamp small timestamp reversals without breaking 32-bit clock wraparound.
    if (m_stroke && m_lastSampleTime - time < interruptionMs) {
        time = m_lastSampleTime;
    }
    const quint32 interval = time - std::exchange(m_lastSampleTime, time);

    // A sweep must never advance the initial dwell timer. Once enlarged, allow
    // a change of axis to span two strokes as long as the pointer keeps moving.
    if (!m_stroke || time - (minimumDurationMs ? m_stroke->startTime : m_stroke->tipTime) >= interruptionMs) {
        m_stroke = Stroke{position, position, time, time};
        m_turnCount = 0;
        return false;
    }

    // After a gap, credit at most one poll unless the report spans a full stroke.
    const QPointF step = position - m_stroke->tip;
    if (m_turnCount && minimumDurationMs) {
        if (interval <= 2 * pollingIntervalMs || QPointF::dotProduct(step, step) >= minimumSpan * minimumSpan) {
            m_activeTime += interval;
        } else if (m_turnCount == 1) {
            m_turnCount = 0;
        } else {
            m_activeTime += pollingIntervalMs;
        }
    }

    const QPointF stroke = m_stroke->tip - m_stroke->start;
    const qreal projection = QPointF::dotProduct(stroke, step);
    const qreal lengthSquared = QPointF::dotProduct(stroke, stroke);
    // Keep the peak across small backward steps until the return reaches 50 px.
    const bool reversed = projection < 0 && projection * projection >= reversalDistance * reversalDistance * lengthSquared;
    const QPointF travel = reversed ? step : position - m_stroke->start;
    const qreal travelSquared = QPointF::dotProduct(travel, travel);
    if (reversed) {
        const Turn turn{m_stroke->tip, m_stroke->tipTime, std::sqrt(lengthSquared)};
        m_stroke = Stroke{turn.position, position, turn.time, time};
        const bool matched = recordTurn(turn, minimumDurationMs);
        if (minimumDurationMs) {
            return matched;
        }
        m_stroke->pendingRenewal = matched;
    } else if (projection >= 0 || travelSquared > lengthSquared) {
        m_stroke->tip = position;
        m_stroke->tipTime = time;
    }

    // A partial return confirms a turn, but only a full stroke renews the hold.
    if (m_stroke->pendingRenewal && time - m_stroke->startTime <= maxStrokeMs && travelSquared >= minimumSpan * minimumSpan) {
        m_stroke->pendingRenewal = false;
        return true;
    }
    return false;
}

bool ShakeDetector::recordTurn(const Turn &turn, quint32 minimumDurationMs)
{
    const bool continuing = minimumDurationMs == 0;
    const bool fullStroke = turn.distance >= minimumSpan;
    // A series of short corrections must not borrow a much earlier full stroke.
    if (!continuing && turn.time - m_lastFullTurn >= windowMs) {
        m_turnCount = 0;
    }
    if (fullStroke) {
        m_lastFullTurn = turn.time;
    }

    if (m_turnCount == m_turns.size()) {
        // Two round trips, allowing one undersampled stroke and limited drift.
        const auto &[first, second, third, last] = m_turns;
        const qreal distance = second.distance + third.distance + last.distance + turn.distance;
        const bool matched = turn.time - first.time <= windowMs && distance >= minimumSpan * 3
            && QLineF(first.position, turn.position).length() * 3 <= distance;
        if (matched || continuing) {
            // The time spent confirming this peak is not part of the initial shake.
            const bool ready = fullStroke && m_activeTime >= minimumDurationMs + (m_lastSampleTime - turn.time)
                && turn.time - last.time <= triggerStrokeMs && turn.time - third.time <= 2 * maxStrokeMs;
            m_turns = {second, third, last, turn};
            return matched && (continuing || ready);
        }
        m_turnCount = 0;
    }
    if (m_turnCount == 0) {
        if (!fullStroke) {
            return false;
        }
        m_activeTime = 0;
    }
    m_turns[m_turnCount++] = turn;
    return false;
}

} // namespace KWin
