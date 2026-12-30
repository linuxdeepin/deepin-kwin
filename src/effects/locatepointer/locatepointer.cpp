// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "locatepointer.h"

#include "options.h"
#include "utils/xcbutils.h"
#include <kwinoffscreenquickview.h>

#include <KGlobalAccel>
#include <KLocalizedString>

#include <QAction>
#include <QDBusConnection>
#include <QQuickItem>
#include <QStandardPaths>
#include <QWindow>

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
#include <QX11Info>
#else
#include <QGuiApplication>
#endif

#include <X11/extensions/XInput2.h>

#include <algorithm>

namespace KWin
{

LocatePointerEffect::LocatePointerEffect()
{
    QDBusConnection::sessionBus().registerObject(QStringLiteral("/org/kde/KWin/Effect/LocatePointer1"),
                                                 QStringLiteral("org.kde.KWin.Effect.LocatePointer1"), this,
                                                 QDBusConnection::ExportScriptableSlots);
    if (!effects->waylandDisplay()) {
        connect(options, &Options::configChanged, this, &LocatePointerEffect::updateShortcut);
        updateShortcut();
    }
    connect(effects, &EffectsHandler::screenLockingChanged, this, [this](bool locked) {
        if (locked) {
            hide();
        }
    });
}

LocatePointerEffect::~LocatePointerEffect()
{
    unregisterShortcut();
    hide();
}

static bool maskIsClear(const uint8_t *mask, size_t length)
{
    return std::all_of(mask, mask + length, [](uint8_t bits) {
        return bits == 0;
    });
}

static bool pointerButtonsReleased()
{
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    Display *display = QX11Info::display();
#else
    auto *x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    Display *display = x11 ? x11->display() : nullptr;
#endif
    int pointerId;
    if (!display || !XIGetClientPointer(display, None, &pointerId)) {
        return false;
    }

    ::Window root, child;
    double rootX, rootY, winX, winY;
    XIButtonState buttons{};
    XIModifierState mods;
    XIGroupState group;
    const bool sameScreen = XIQueryPointer(display, pointerId, effects->x11RootWindow(), &root, &child,
                                           &rootX, &rootY, &winX, &winY, &buttons, &mods, &group);
    if (!buttons.mask) {
        return false;
    }
    const bool released = sameScreen && maskIsClear(buttons.mask, buttons.mask_len);
    XFree(buttons.mask);
    return released;
}

void LocatePointerEffect::updateShortcut()
{
    if (effects->config()->group(QStringLiteral("ModifierOnlyShortcuts")).hasKey("Control")) {
        unregisterShortcut();
        return;
    }
    if (m_shortcut) {
        return;
    }

    m_shortcut = std::make_unique<QAction>();
    m_shortcut->setObjectName(QStringLiteral("LocatePointer"));
    m_shortcut->setText(i18n("Locate Pointer"));
    const QList<QKeySequence> shortcuts{QKeySequence(Qt::ControlModifier)};
    KGlobalAccel::self()->setDefaultShortcut(m_shortcut.get(), shortcuts);
    KGlobalAccel::self()->setShortcut(m_shortcut.get(), shortcuts);
    connect(m_shortcut.get(), &QAction::triggered, this, [this] {
        // kglobalacceld can also trigger when Ctrl is tapped during an existing chord or drag.
        Xcb::QueryKeymap keymap;
        if (keymap && maskIsClear(keymap->keys, sizeof(keymap->keys)) && pointerButtonsReleased()) {
            show();
        }
    });
}

void LocatePointerEffect::unregisterShortcut()
{
    if (m_shortcut) {
        KGlobalAccel::self()->removeAllShortcuts(m_shortcut.get());
        m_shortcut.reset();
    }
}

bool LocatePointerEffect::isActive() const
{
    return m_scene && m_scene->isVisible();
}

bool LocatePointerEffect::createScene()
{
    // Qt Quick needs a render window to resolve the screen scale on Qt 5.
    auto renderWindow = std::make_unique<QWindow>();
    renderWindow->create();
    const auto mode = effects->isOpenGLCompositing() ? OffscreenQuickView::ExportMode::Texture : OffscreenQuickView::ExportMode::Image;
    auto scene = std::make_unique<OffscreenQuickScene>(this, renderWindow.get(), mode);
    const auto url = QUrl::fromLocalFile(QStandardPaths::locate(QStandardPaths::GenericDataLocation, QStringLiteral("kwin/effects/locatepointer/qml/Ring.qml")));
    scene->setSource(url);
    if (!scene->rootItem()) {
        return false;
    }

    m_renderWindow = std::move(renderWindow);
    m_scene = std::move(scene);
    connect(m_scene->rootItem(), SIGNAL(finished()), this, SLOT(hide()));
    connect(m_scene.get(), &OffscreenQuickView::repaintNeeded, this, [this] {
        if (isActive()) {
            effects->addRepaint(m_scene->geometry());
        }
    });
    return true;
}

void LocatePointerEffect::show()
{
    if (isActive() || effects->isScreenLocked()) {
        return;
    }

    const QPoint center = effects->cursorPos();
    if (!m_scene && !createScene()) {
        return;
    }

    auto *root = m_scene->rootItem();
    QRect area(QPoint(), QSize(qRound(root->implicitWidth()), qRound(root->implicitHeight())));
    area.moveCenter(center);
    m_renderWindow->setPosition(center);
    m_scene->setGeometry(area);
    m_scene->show();
    QMetaObject::invokeMethod(root, "play");
    // Render the restarted animation before the compositor can sample the previous frame.
    m_scene->update();
}

void LocatePointerEffect::hide()
{
    if (isActive()) {
        QMetaObject::invokeMethod(m_scene->rootItem(), "stop");
        m_scene->hide();
        effects->addRepaint(m_scene->geometry());
    }
}

void LocatePointerEffect::paintScreen(const RenderTarget &renderTarget, const RenderViewport &viewport, int mask, const QRegion &region, Output *screen)
{
    effects->paintScreen(renderTarget, viewport, mask, region, screen);
    if (isActive() && region.intersects(m_scene->geometry())) {
        effects->renderOffscreenQuickView(renderTarget, viewport, m_scene.get());
    }
}

} // namespace KWin
