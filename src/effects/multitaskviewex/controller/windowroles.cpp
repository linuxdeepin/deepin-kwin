/*
    SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "windowroles.h"
#include "model/scenemodel.h"
#include "view/screenview.h"

#include "effects.h"
#include "kwineffects.h"

namespace KWin
{

void WindowRoles::applyTo(EffectWindow &w, qreal radius)
{
    if (!m_savedRadius.contains(&w)) {
        m_savedRadius.insert(&w, w.data(WindowRadiusRole));
        m_savedScissor.insert(&w, w.isScissorForce());
    }
    w.setScissorForce(true);
    w.setData(WindowRadiusRole, QVariant::fromValue(QPointF(radius, radius)));
}

void WindowRoles::apply(ScreenView &view)
{
    const qreal radius = view.model.cornerRadius();
    for (int i = 0; i < view.model.windows().size(); ++i) {
        EffectWindow *w = view.model.windows().at(i);
        if (w) {
            applyTo(*w, radius);
        }
    }
}

void WindowRoles::applyRadius(qreal radius)
{
    for (auto it = m_savedRadius.constBegin(); it != m_savedRadius.constEnd(); ++it) {
        if (EffectWindow *w = it.key()) {
            applyTo(*w, radius);
        }
    }
}

void WindowRoles::refreshOriginalRoles()
{
    for (auto it = m_savedRadius.begin(); it != m_savedRadius.end(); ++it) {
        EffectWindow *w = it.key();
        if (w && !w->isDeleted()) {
            it.value() = w->data(WindowRadiusRole);
        }
    }
}

void WindowRoles::restore(EffectWindow &w)
{
    auto it = m_savedRadius.find(&w);
    if (it == m_savedRadius.end()) {
        return;
    }
    w.setData(WindowRadiusRole, it.value());
    m_savedRadius.erase(it);
    w.setScissorForce(m_savedScissor.take(&w));
}

void WindowRoles::restoreAll()
{
    for (auto it = m_savedRadius.constBegin(); it != m_savedRadius.constEnd(); ++it) {
        EffectWindow *w = it.key();
        if (!w) {
            continue;
        }
        w->setData(WindowRadiusRole, it.value());
        w->setScissorForce(m_savedScissor.value(w));
    }
    clear();
}

void WindowRoles::forget(EffectWindow &w)
{
    m_savedRadius.remove(&w);
    m_savedScissor.remove(&w);
}

void WindowRoles::clear()
{
    m_savedRadius.clear();
    m_savedScissor.clear();
}

}
