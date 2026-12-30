// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <kwineffects.h>

#include <memory>

class QAction;
class QWindow;

namespace KWin
{
class OffscreenQuickScene;

class LocatePointerEffect : public Effect
{
    Q_OBJECT

public:
    LocatePointerEffect();
    ~LocatePointerEffect() override;
    bool isActive() const override;
    void paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const QRegion &region, Output *screen) override;

public Q_SLOTS:
    Q_SCRIPTABLE void show();

private Q_SLOTS:
    void hide();

private:
    bool createScene();
    void updateShortcut();
    void unregisterShortcut();
    std::unique_ptr<QAction> m_shortcut;
    std::unique_ptr<QWindow> m_renderWindow;
    std::unique_ptr<OffscreenQuickScene> m_scene;
};

} // namespace KWin
