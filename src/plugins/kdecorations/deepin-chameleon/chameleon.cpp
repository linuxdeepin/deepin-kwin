/*
 * Copyright (C) 2017 ~ 2019 Deepin Technology Co., Ltd.
 *
 * Author:     zccrs <zccrs@live.com>
 *
 * Maintainer: zccrs <zhangjide@deepin.com>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
#include "chameleon.h"
#include "chameleonbutton.h"
#include "chameleonconfig.h"
#include "chameleonshadow.h"
#include "chameleontheme.h"
#include "chameleonwindowtheme.h"
#include "kwinutils.h"
#include "windowmenu.h"

#include <KDecoration2/DecorationButton>
#include <KLocalizedString>

#include <KDecoration2/DecoratedClient>
#include <KDecoration2/DecorationButtonGroup>
#include <KDecoration2/DecorationSettings>

#include <KConfig>
#include <KConfigGroup>

#include <QApplication>
#include <QMouseEvent>
#include <QObject>
#include <QPainter>
#include <QRegion>
#include <QDebug>
#include <QScreen>
#include <QGuiApplication>
#include <QtDBus>
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
#include <QX11Info>
#else
#include <private/qtx11extras_p.h>
#endif
#include <QMap>

#include "window.h"
#include "composite.h"
#include "core/renderbackend.h"
#include "main.h"
#include "workspace.h"

Q_DECLARE_METATYPE(QPainterPath)

namespace
{
class MenuButton : public KDecoration2::DecorationButton
{
public:
    MenuButton(KDecoration2::Decoration *decoration, QAction *action)
        : DecorationButton(KDecoration2::DecorationButtonType::Custom, decoration)
        , m_action(action)
    {
        setEnabled(action->isEnabled());
    }

    void paint(QPainter *painter, const QRect &) override
    {
        if (!m_action) {
            return;
        }
        if (isHovered() || isPressed()) {
            QColor color = painter->pen().color();
            color.setAlpha(35);
            painter->fillRect(geometry(), color);
        }
        painter->drawText(geometry(), Qt::AlignCenter | Qt::TextHideMnemonic, m_action->text());
    }

    QAction *menuAction() const
    {
        return m_action.data();
    }

private:
    QPointer<QAction> m_action;
};
}

Chameleon::Chameleon(QObject *parent, const QVariantList &args)
    : KDecoration2::Decoration(parent, args)
    , m_client(parent)
{
}

Chameleon::~Chameleon()
{
    closeApplicationMenu();
    delete m_overflow;
}

void Chameleon::init()
{
    if (m_initialized)
        return;

    auto c = client().toStrongRef().data();

    if (!m_client)
        m_client = KWinUtils::findClient(KWinUtils::Predicate::WindowMatch, c->windowId());
    else
        KWinUtils::insertChameleon(c, m_client);

    initButtons();

    // 要放到updateTheme调用之前初始化此对象
    auto global_config = ChameleonConfig::instance();
    if (auto *window = qobject_cast<KWin::Window *>(m_client); window && global_config->globalMenuEnabled()) {
        m_menuButtons = new KDecoration2::DecorationButtonGroup(this);
        m_overflow = new QMenu(i18nd("kwin_clients", "More"));
        m_applicationMenu = new WindowMenu(window, this);
        connect(m_applicationMenu, &WindowMenu::changed, this, &Chameleon::rebuildMenuButtons);
        connect(c, &KDecoration2::DecoratedClient::activeChanged, this, [this](bool active) {
            if (!active) {
                closeApplicationMenu();
            }
        });
        // Open windows drop the menu immediately. New windows pick up the setting in init().
        connect(global_config, &ChameleonConfig::globalMenuEnabledChanged, this, [this](bool enabled) {
            if (!enabled) {
                closeApplicationMenu();
                delete m_applicationMenu;
                m_applicationMenu = nullptr;
                rebuildMenuButtons();
            }
        });
    }
    m_theme = new ChameleonWindowTheme(m_client, this);

    m_font = qGuiApp->font();
    updateTheme();

    if (!QX11Info::isPlatformX11() && m_client) {
        m_ddeShellSurface = KWinUtils::getDDEShellSurface(m_client);
        if (m_ddeShellSurface) {
            connect(m_ddeShellSurface, &KWaylandServer::DDEShellSurfaceInterface::noTitleBarPropertyRequested, this,
                    [this](qint32 value) {
                        if (value != m_noTitleBar) {
                            m_noTitleBar = value;
                            updateTitleBarArea();
                        }
                    });
            connect(m_ddeShellSurface, &KWaylandServer::DDEShellSurfaceInterface::windowRadiusPropertyRequested, this,
                [this] (QPointF windowRadius) {
                    m_theme->setValidProperties(ChameleonWindowTheme::WindowRadiusProperty);
                    if (m_theme->propertyIsValid(ChameleonWindowTheme::WindowRadiusProperty)) {
                        if (windowRadius != m_theme->windowRadius()) {
                            m_theme->setProperty("windowRadius", windowRadius);
                            updateBorderPath();
                            updateShadow();
                        }
                    }
                }
            );
        }
    }

    connect(global_config, &ChameleonConfig::themeChanged, this, &Chameleon::updateTheme);
    connect(global_config, &ChameleonConfig::windowNoTitlebarPropertyChanged, this, &Chameleon::onNoTitlebarPropertyChanged);
    connect(settings().data(), &KDecoration2::DecorationSettings::alphaChannelSupportedChanged,
            this, &Chameleon::updateConfig, Qt::QueuedConnection);
    connect(c, &KDecoration2::DecoratedClient::activeChanged, this, &Chameleon::updateConfig);
    connect(c, &KDecoration2::DecoratedClient::widthChanged, this, &Chameleon::onClientWidthChanged);
    connect(c, &KDecoration2::DecoratedClient::heightChanged, this, &Chameleon::onClientHeightChanged);
    if (QX11Info::isPlatformX11()) {
        connect(c, &KDecoration2::DecoratedClient::maximizedChanged, this, &Chameleon::updateTitleBarArea);
    } else {
        connect(c, &KDecoration2::DecoratedClient::maximizedChanged, this, &Chameleon::updateTitleBarArea, Qt::QueuedConnection);
    }
    connect(c, &KDecoration2::DecoratedClient::adjacentScreenEdgesChanged, this, &Chameleon::updateBorderPath);
    connect(c, &KDecoration2::DecoratedClient::maximizedHorizontallyChanged, this, &Chameleon::updateBorderPath);
    connect(c, &KDecoration2::DecoratedClient::maximizedVerticallyChanged, this, &Chameleon::updateBorderPath);
    connect(c, &KDecoration2::DecoratedClient::captionChanged, this, &Chameleon::updateTitleGeometry);
    connect(c, &KDecoration2::DecoratedClient::maximizeableChanged, this, &Chameleon::updateTitleBarArea);
    connect(c, &QObject::destroyed, this, [this]() {
        disconnect(settings().data(), nullptr, this, nullptr);
    });
    connect(this, &Chameleon::noTitleBarChanged, this, &Chameleon::updateTitleBarArea, Qt::QueuedConnection);
    connect(m_theme, &ChameleonWindowTheme::themeChanged, this, &Chameleon::updateTheme);
    connect(m_theme, &ChameleonWindowTheme::windowRadiusChanged, this, &Chameleon::updateBorderPath);
    connect(m_theme, &ChameleonWindowTheme::windowRadiusChanged, this, &Chameleon::updateShadow);
    connect(m_theme, &ChameleonWindowTheme::borderWidthChanged, this, &Chameleon::updateShadow);
    connect(m_theme, &ChameleonWindowTheme::borderColorChanged, this, &Chameleon::updateShadow);
    connect(m_theme, &ChameleonWindowTheme::shadowRadiusChanged, this, &Chameleon::updateShadow);
    connect(m_theme, &ChameleonWindowTheme::shadowOffectChanged, this, &Chameleon::updateShadow);
    connect(m_theme, &ChameleonWindowTheme::shadowColorChanged, this, &Chameleon::updateShadow);
    connect(m_theme, &ChameleonWindowTheme::mouseInputAreaMarginsChanged, this, &Chameleon::updateMouseInputAreaMargins);
    connect(m_theme, &ChameleonWindowTheme::windowPixelRatioChanged, this, &Chameleon::updateShadow);
    connect(m_theme, &ChameleonWindowTheme::windowPixelRatioChanged, this, &Chameleon::updateTitleBarArea);
    connect(qGuiApp, &QGuiApplication::fontChanged, this, &Chameleon::updateTitleGeometry);
    connect(KWin::Workspace::self(), &KWin::Workspace::osRadiusChanged, this, &Chameleon::updateBorderPath);
    connect(ChameleonConfig::instance(), &ChameleonConfig::titlebarHeightChanged, this, &Chameleon::handleTitlebarHeightChanged);
    connect(global_config, &ChameleonConfig::decorationBlurChanged, this, [this]() {
        updateBlurRegion();
        update();
    });
    if (m_client) {
        KWin::Window* c = dynamic_cast<KWin::Window*>(m_client);
        connect(c, &KWin::Window::scissorForceChange, this, &Chameleon::updateBorderPath);
    }

    m_initialized = true;

    KWinUtils::instance()->setInitialized();
}

void Chameleon::updateFont(QString updateType,QString val)
{
    if (updateType == "standardfont") {
        m_font.setFamily(val);
        updateTitleGeometry();
    } else if (updateType == "fontsize") {
        double value = val.toDouble();
        if (value <= 0)
            return;
        m_font.setPointSizeF(value);
        updateTitleGeometry();
    }
}

void Chameleon::handleTitlebarHeightChanged()
{
    updateTitleBarArea();
}

void Chameleon::paint(QPainter *painter, const QRect &repaintArea)
{
    painter->setClipPath(m_borderPath);

    if (windowNeedBorder()) {
        qreal border_width = borderWidth();

        // 支持alpha通道时在阴影上绘制border
        if (!qIsNull(border_width)) {
            painter->fillPath(m_borderPath, borderColor());//m_borderPath
            //painter->fillRect(repaintArea, borderColor());//m_borderPath
        }
    }

    if (!noTitleBar()) {
        painter->setFont(m_font);

        painter->fillRect(titleBar() & repaintArea, getBackgroundColor());
        painter->setPen(getTextColor());
        painter->drawText(m_titleArea, Qt::AlignCenter, m_title);

        if (m_menuButtons) {
            m_menuButtons->paint(painter, repaintArea);
        }
        // draw all buttons
        m_leftButtons->paint(painter, repaintArea);
        m_rightButtons->paint(painter, repaintArea);
    }
}

const ChameleonTheme::ThemeConfig *Chameleon::themeConfig() const
{
    return m_config;
}

KWin::EffectWindow *Chameleon::effect() const
{
    if (m_effect)
        return m_effect.data();

    if (!m_client)
        return nullptr;

    Chameleon *self = const_cast<Chameleon*>(this);
    KWin::Window* c = dynamic_cast<KWin::Window*>(m_client);
    self->m_effect = reinterpret_cast<KWin::EffectWindow*>(c->effectWindow());
    Q_EMIT self->effectInitialized(m_effect.data());

    return m_effect.data();
}

bool Chameleon::noTitleBar() const
{
    if (m_noTitleBar < 0) {
        // 需要初始化
        const QByteArray &data = KWinUtils::instance()->readWindowProperty(client().toStrongRef().data()->windowId(),
                                                                           ChameleonConfig::instance()->atomDeepinNoTitlebar(),
                                                                           XCB_ATOM_CARDINAL);

        qint8 no_titlebar = !data.isEmpty() && data.at(0);

        if (no_titlebar != m_noTitleBar) {
            const_cast<Chameleon*>(this)->m_noTitleBar = no_titlebar;

            Q_EMIT const_cast<Chameleon*>(this)->noTitleBarChanged(m_noTitleBar);
        }
    }

    return m_noTitleBar;
}

qreal Chameleon::borderWidth() const
{
    if (m_theme->propertyIsValid(ChameleonWindowTheme::BorderWidthProperty)) {
        return m_theme->borderWidth();
    }

    return m_config->borderConfig.borderWidth;
}

qreal Chameleon::titleBarHeight() const
{
    return ChameleonConfig::m_titlebarHeight * m_theme->windowPixelRatio();
}

qreal Chameleon::shadowRadius() const
{
    if (m_theme->propertyIsValid(ChameleonWindowTheme::ShadowRadiusProperty)) {
        return m_theme->shadowRadius();
    }

    return m_config->shadowConfig.shadowRadius;
}

QPointF Chameleon::shadowOffset() const
{
    if (m_theme->propertyIsValid(ChameleonWindowTheme::ShadowOffsetProperty)) {
        return m_theme->shadowOffset();
    }

    return m_config->shadowConfig.shadowOffset;
}

QPointF Chameleon::windowRadius() const
{
    if (m_theme->propertyIsValid(ChameleonWindowTheme::WindowRadiusProperty)) {
        return m_theme->windowRadius();
    }

    return m_config->radius;
}

QMarginsF Chameleon::mouseInputAreaMargins() const
{
    if (m_theme->propertyIsValid(ChameleonWindowTheme::MouseInputAreaMargins)) {
        return m_theme->mouseInputAreaMargins();
    }

    return m_config->mouseInputAreaMargins;
}

QColor Chameleon::shadowColor() const
{
    if (m_theme->propertyIsValid(ChameleonWindowTheme::ShadowColorProperty)) {
        return m_theme->shadowColor();
    }

    return m_config->shadowConfig.shadowColor;
}

QColor Chameleon::borderColor() const
{
    if (m_theme->propertyIsValid(ChameleonWindowTheme::BorderColorProperty)) {
        return m_theme->borderColor();
    }

    return m_config->borderConfig.borderColor;
}

QIcon Chameleon::menuIcon() const
{
    return m_config->titlebarConfig.menuBtn.btnIcon;
}

QIcon Chameleon::minimizeIcon() const
{
    return m_config->titlebarConfig.minimizeBtn.btnIcon;
}

QIcon Chameleon::maximizeIcon() const
{
    return m_config->titlebarConfig.maximizeBtn.btnIcon;
}

QIcon Chameleon::unmaximizeIcon() const
{
    return m_config->titlebarConfig.unmaximizeBtn.btnIcon;
}

QIcon Chameleon::closeIcon() const
{
    return m_config->titlebarConfig.closeBtn.btnIcon;
}

QPointF Chameleon::menuIconPos() const
{
    return m_config->titlebarConfig.menuBtn.pos;
}

qint32 Chameleon::menuIconWidth() const
{
    return m_config->titlebarConfig.menuBtn.width;
}

qint32 Chameleon::menuIconHeight() const
{
    return m_config->titlebarConfig.menuBtn.height;
}

void Chameleon::initButtons()
{
    m_leftButtons = new KDecoration2::DecorationButtonGroup(KDecoration2::DecorationButtonGroup::Position::Left, this, &ChameleonButton::create);
    m_rightButtons = new KDecoration2::DecorationButtonGroup(KDecoration2::DecorationButtonGroup::Position::Right, this, &ChameleonButton::create);
    connect(settings().data(), &KDecoration2::DecorationSettings::decorationButtonsLeftChanged,
            this, &Chameleon::updateButtonsGeometry, Qt::QueuedConnection);
    connect(m_rightButtons, &KDecoration2::DecorationButtonGroup::geometryChanged,
            this, &Chameleon::updateTitleBarArea, Qt::QueuedConnection);
}

void Chameleon::updateButtonsGeometry()
{
    auto s = settings();
    auto c = client().toStrongRef().data();

    // adjust button position
    const int bHeight = noTitleBar() ? 0 : titleBarHeight();
    const bool isNativeX11 = KWin::kwinApp()->operationMode() == KWin::Application::OperationModeX11;

    // Lay the buttons out on whole device pixels. At fractional scales a button
    // boundary that falls between two device pixels makes the background of the
    // button fade out over one pixel, which reads as a light seam between two
    // buttons as soon as one of them is hovered.
    qreal dpr = 1.0;
    if (KWin::Window *kwinWindow = dynamic_cast<KWin::Window *>(m_client)) {
        if (const KWin::Output *output = kwinWindow->output()) {
            dpr = output->scale();
        }
    }
    const auto snapToDevice = [dpr](qreal value) {
        return qRound(value * dpr) / dpr;
    };

    // Native X11 already carries the complete UI scale in windowPixelRatio.
    // Preserve its pre-port integer width and positions instead of snapping them
    // again with the native output's fixed scale of 1.
    const int nativeX11ButtonWidth = 50 * m_theme->windowPixelRatio();
    const qreal bWidth = isNativeX11 ? nativeX11ButtonWidth : snapToDevice(50 * m_theme->windowPixelRatio());
    const auto alignButtonX = [isNativeX11, &snapToDevice](qreal value) {
        return isNativeX11 ? value : snapToDevice(value);
    };

    if (m_leftButtons->buttons().isEmpty()) {
        m_leftButtons->addButton(ChameleonButton::create(KDecoration2::DecorationButtonType::Menu, this, m_leftButtons));
    }

    for (const QPointer<KDecoration2::DecorationButton> &button : m_leftButtons->buttons() + m_rightButtons->buttons()) {
        button.data()->setGeometry(QRectF(QPoint(0, 0), QSizeF(bWidth, bHeight)));
    }

    // left buttons
    if (m_leftButtons->hasButton(KDecoration2::DecorationButtonType::Menu)) {
        m_leftButtons->setPos(QPointF(c->isMaximizedHorizontally() ? 0 : borderLeft(), 0));
    } else {
        // spacing
        m_leftButtons->setSpacing(0);

        // padding
        const int vPadding = noTitleBar() ? 0 : (titleBarHeight() - bHeight) / 2;
        const int hPadding = s->smallSpacing();

        m_leftButtons->buttons().front()->setGeometry(QRectF(menuIconPos(), QSizeF(menuIconWidth(), menuIconHeight())));
        if (c->isMaximizedHorizontally()) {
            // add offsets on the side buttons, to preserve padding, but satisfy Fitts law
            m_leftButtons->setPos(QPointF(alignButtonX(menuIconPos().x()), menuIconPos().y() + vPadding));
        } else {
            m_leftButtons->setPos(QPointF(alignButtonX(menuIconPos().x() + hPadding + borderLeft()), menuIconPos().y() + vPadding));
        }
    }

    // right buttons
    if (!m_rightButtons->buttons().isEmpty()) {
        // spacing
        m_rightButtons->setSpacing(0);

        // padding
        const int vPadding = noTitleBar() ? 0 : -(bHeight - titleBarHeight()) / 2;
        const int hPadding = 0;

        if (c->isMaximizedHorizontally()) {
            m_rightButtons->buttons().back()->setGeometry(QRectF(QPoint(0, 0), QSizeF(bWidth + hPadding, bHeight)));
            m_rightButtons->setPos(QPointF(alignButtonX(size().width() - m_rightButtons->geometry().width()), vPadding));
        } else {
            m_rightButtons->setPos(QPointF(alignButtonX(size().width() - m_rightButtons->geometry().width() - hPadding - borderRight()), vPadding));
        }
    }

    updateTitleGeometry();
}

void Chameleon::rebuildMenuButtons()
{
    for (const auto &button : m_menuButtons->buttons()) {
        m_menuButtons->removeButton(button);
        delete button.data();
    }
    if (m_applicationMenu) {
        auto actions = m_applicationMenu->actions();
        if (!actions.isEmpty()) {
            actions.append(m_overflow->menuAction());
        }
        for (auto *action : actions) {
            auto *button = new MenuButton(this, action);
            m_menuButtons->addButton(button);
            connect(button, &KDecoration2::DecorationButton::clicked, this, [this, button] {
                auto *action = button->menuAction();
                auto *window = qobject_cast<KWin::Window *>(m_client);
                if (!action || !window) {
                    return;
                }
                KWin::Workspace::self()->activateWindow(window);
                if (auto *menu = action->menu()) {
                    popupApplicationMenu(menu, (window->pos() + button->geometry().bottomLeft()).toPoint());
                } else {
                    action->trigger();
                }
            });
        }
    }
    updateTitleGeometry();
}

void Chameleon::popupApplicationMenu(QMenu *menu, const QPoint &position)
{
    m_pendingMenu = menu;
    const auto request = ++m_menuRequest;
    m_applicationMenu->popup(menu, position, [this, request] {
        if (request != m_menuRequest || !m_pendingMenu) {
            return false;
        }
        const QPointer<QMenu> pendingMenu = m_pendingMenu;
        closeApplicationMenu();
        m_openMenu = pendingMenu;
        qApp->installEventFilter(this);
        return true;
    });
}

void Chameleon::closeApplicationMenu()
{
    ++m_menuRequest;
    m_pendingMenu.clear();
    qApp->removeEventFilter(this);
    if (auto *menu = m_openMenu.data()) {
        m_openMenu.clear();
        menu->close();
    }
}

bool Chameleon::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::Hide && watched == m_openMenu.data()) {
        m_openMenu.clear();
        closeApplicationMenu();
    }
    if (event->type() != QEvent::MouseMove || !m_openMenu) {
        return false;
    }
    const auto *popup = qobject_cast<QMenu *>(watched);
    if (!popup || popup != QApplication::activePopupWidget()) {
        return false;
    }

    const auto *mouse = static_cast<QMouseEvent *>(event);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    const QPoint globalPos = mouse->globalPos();
#else
    const QPoint globalPos = mouse->globalPosition().toPoint();
#endif
    if (popup->geometry().contains(globalPos)) {
        return false;
    }

    // While a popup has the pointer grab, the decoration receives no hover events.
    const auto *window = qobject_cast<KWin::Window *>(m_client);
    if (!window) {
        return false;
    }
    const QPointF pos = globalPos - window->pos();
    for (const auto &button : m_menuButtons->buttons()) {
        if (!button->isVisible() || !button->isEnabled() || !button->contains(pos)) {
            continue;
        }
        auto *action = static_cast<MenuButton *>(button.data())->menuAction();
        auto *menu = action ? action->menu() : nullptr;
        if (menu == m_openMenu && m_pendingMenu) {
            ++m_menuRequest;
            m_pendingMenu.clear();
        } else if (menu && menu != m_pendingMenu && menu != m_openMenu) {
            popupApplicationMenu(menu, (window->pos() + button->geometry().bottomLeft()).toPoint());
            return true;
        }
        break;
    }
    return false;
}

void Chameleon::layoutMenuButtons(QRect &area)
{
    const auto buttons = m_menuButtons->buttons();
    const QFontMetrics metrics(m_font);
    const int padding = 2 * settings()->smallSpacing();
    auto widthOf = [&](const QPointer<KDecoration2::DecorationButton> &button) {
        const auto action = static_cast<MenuButton *>(button.data())->menuAction();
        return action ? metrics.size(Qt::TextHideMnemonic, action->text()).width() + padding : 0;
    };
    const int budget = area.width() - qMin(area.width() / 2, metrics.horizontalAdvance(m_title) + padding);
    int total = 0;
    for (int i = 0; i + 1 < buttons.size(); ++i) {
        total += widthOf(buttons[i]);
    }
    const bool overflow = total > budget;
    int remaining = budget - (overflow ? widthOf(buttons.last()) : 0);
    m_overflow->clear();
    for (int i = 0; i < buttons.size(); ++i) {
        const auto &button = buttons[i];
        const int width = widthOf(button);
        const bool more = i == buttons.size() - 1;
        const bool visible = more ? overflow : remaining >= width;
        button->setVisible(visible);
        button->setGeometry(QRectF(button->geometry().topLeft(), QSizeF(width, area.height())));
        if (!more) {
            remaining -= width;
            if (!visible) {
                if (auto *action = static_cast<MenuButton *>(button.data())->menuAction()) {
                    m_overflow->addAction(action);
                }
            }
        }
    }
    m_menuButtons->setPos(area.topLeft());
    area.setLeft(area.left() + qRound(m_menuButtons->geometry().width()) + padding);
}

void Chameleon::updateTitleGeometry()
{
    auto s = settings();

    m_titleArea = titleBar();

    m_title = client().toStrongRef().data()->caption();
    // 使用系统字体，不要使用 settings() 中的字体
    const QFontMetricsF fontMetrics(m_font);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    int full_width = fontMetrics.width(m_title) * m_theme->windowPixelRatio();
#else
    int full_width = fontMetrics.horizontalAdvance(m_title) * m_theme->windowPixelRatio();
#endif

    if (m_config->titlebarConfig.area == Qt::TopEdge || m_config->titlebarConfig.area == Qt::BottomEdge) {
        int buttons_width = m_leftButtons->geometry().width()
            + m_rightButtons->geometry().width() + 2 * s->smallSpacing();

        m_titleArea.setWidth(m_titleArea.width() - buttons_width);
        m_titleArea.moveLeft(m_leftButtons->geometry().right() + s->smallSpacing());

        if (m_menuButtons && !m_menuButtons->buttons().isEmpty()) {
            layoutMenuButtons(m_titleArea);
            m_title = fontMetrics.elidedText(m_title, Qt::ElideRight, qMax(0, m_titleArea.width()));
            update();
            return;
        }

        if (full_width < (m_titleArea.right() - titleBar().center().x()) * 2) {
            m_titleArea.setWidth(full_width);
            m_titleArea.moveCenter(titleBar().center());

        } else if (full_width > m_titleArea.width()) {
            m_title = fontMetrics.elidedText(m_title,
                    Qt::ElideRight, qMax(m_titleArea.width(), m_titleArea.height()));
            m_titleArea.moveRight(m_rightButtons->geometry().left() + s->smallSpacing());

        } else {
            m_titleArea.setWidth(full_width);
            m_titleArea.moveRight(m_rightButtons->geometry().left() + s->smallSpacing());
        }

    } else  {
        int buttons_height = m_leftButtons->geometry().height()
            + m_rightButtons->geometry().height() + 2 * s->smallSpacing();

        m_titleArea.setHeight(m_titleArea.height() - buttons_height);
        m_titleArea.moveTop(m_leftButtons->geometry().bottom() + s->smallSpacing());

        if (full_width < (m_titleArea.bottom() - titleBar().center().y()) * 2) {
            m_titleArea.setHeight(full_width);
            m_titleArea.moveCenter(titleBar().center());

        } else if (full_width > m_titleArea.height()) {
            m_title = fontMetrics.elidedText(m_title,
                    Qt::ElideRight, qMax(m_titleArea.width(), m_titleArea.height()));
            m_titleArea.moveBottom(m_rightButtons->geometry().top() + s->smallSpacing());

        } else {
            m_titleArea.setWidth(full_width);
            m_titleArea.moveBottom(m_rightButtons->geometry().top() + s->smallSpacing());
        }
    }

    update();
}

void Chameleon::updateTheme()
{
    QString theme_name;

    if (m_theme->propertyIsValid(ChameleonWindowTheme::ThemeProperty)) {
        theme_name = m_theme->theme();
    }

    KWin::Window* client = dynamic_cast<KWin::Window*>(m_client);
    if (!client) {
        qCCritical(CHAMELEON) << "The Window corresponding to chameleon is nullptr";
    }

    qCDebug(CHAMELEON) << "windowId: " << QString("0x%1").arg(client->property("windowId").toULongLong(), 0, 16) << " windowType: " << client->windowType();

    ChameleonTheme::ConfigGroup* configGroup;

    if (!theme_name.isEmpty()) {
        ChameleonTheme::instance()->loadTheme(theme_name);
    }

    configGroup = ChameleonTheme::instance()->themeConfig(client->windowType());

    if (m_configGroup == configGroup) {
        return;
    }

    m_configGroup = configGroup;
    updateConfig();
}

void Chameleon::updateConfig()
{
    auto strongClient = client().toStrongRef();
    if (strongClient.isNull()) {
        return;
    }
    auto c = strongClient.data();

    bool active = c->isActive();

    m_config = active ? &m_configGroup->normal : &m_configGroup->inactive;

    updateMouseInputAreaMargins();
    updateTitleBarArea();
    // 解决关闭应用更新shadow闪屏的问题(bug87758)
    // if ((c == sender()) && !active) {
    //     return;
    // }
    // 窗口边框特效-阴影
    KConfig config("kwinrc", KConfig::CascadeConfig);
    KConfigGroup group_shadow(&config, "Compositing");
    if (group_shadow.hasKey("window_border_effect")) {
        if (group_shadow.readEntry("window_border_effect") == "true") {
            updateShadow();
        }
    } else {
        updateShadow();
    }
    update();
}

void Chameleon::updateTitleBarArea()
{
    auto c = client().toStrongRef().data();

    m_titleBarAreaMargins.setLeft(0);
    m_titleBarAreaMargins.setTop(0);
    m_titleBarAreaMargins.setRight(0);
    m_titleBarAreaMargins.setBottom(0);

    qreal border_width = windowNeedBorder() ? borderWidth() : 0;
    qreal titlebar_height = noTitleBar() ? 0 : titleBarHeight();

    switch (m_config->titlebarConfig.area) {
    case Qt::LeftEdge:
        m_titleBarAreaMargins.setLeft(titlebar_height);
        setTitleBar(QRect(border_width, border_width, titlebar_height, c->height()));
        setBorders(QMargins(border_width + titlebar_height, border_width,
                            border_width, border_width));
        break;
    case Qt::RightEdge:
        m_titleBarAreaMargins.setRight(titlebar_height);
        setTitleBar(QRect(border_width + c->width() - titlebar_height, border_width,
                          titlebar_height, c->height()));
        setBorders(QMargins(border_width, border_width,
                            border_width + titlebar_height, border_width));
        break;
    case Qt::TopEdge:
        m_titleBarAreaMargins.setTop(titlebar_height);
        setTitleBar(QRect(border_width, border_width,
                          c->width(), titlebar_height));
        setBorders(QMargins(border_width, border_width + titlebar_height,
                            border_width, border_width));
        break;
    case Qt::BottomEdge:
        m_titleBarAreaMargins.setBottom(titlebar_height);
        setTitleBar(QRect(border_width, border_width + c->height() - titlebar_height,
                          c->width(), titlebar_height));
        setBorders(QMargins(border_width, border_width,
                            border_width, border_width + titlebar_height));
        break;
    default:
        return;
    }

    updateBorderPath();
    updateButtonsGeometry();
}

void Chameleon::updateBorderPath()
{
    auto c = client().toStrongRef().data();
    QRectF client_rect(0, 0, c->width(), c->height());
        client_rect += borders();
        client_rect.moveTopLeft(QPointF(0, 0));

        QPainterPath path;

        if (windowNeedRadius()) {
            float r = KWin::Workspace::self()->getWindowRadius();
            if (KWin::kwinApp()->operationMode() == KWin::Application::OperationModeX11) {
                r *= KWin::Workspace::self()->getOsScreenScale();
            }
            QPointF window_radius(r, r);
            path.addRoundedRect(client_rect, window_radius.x(), window_radius.y());
        } else {
            path.addRect(client_rect);
        }

    m_borderPath = path;

    updateBlurRegion();
    update();
}

void Chameleon::updateBlurRegion()
{
    QRegion region;

    auto strongClient = client().toStrongRef();
    if (!strongClient.isNull()) {
        if (ChameleonConfig::instance()->decorationBlurEnabled() && !noTitleBar()) {
            region = titleBar();
            if (windowNeedRadius()) {
                region &= QRegion(m_borderPath.toFillPolygon().toPolygon());
            }
        }
    }

    setBlurRegion(region);
}

void Chameleon::updateShadow()
{
    if (!effect()) {
        qCDebug(CHAMELEON) << " has not effect window";
        return;
    }
    QPointF radius;
    if (effect()) {
        const QVariant &window_radius = effect()->data(ChameleonConfig::WindowRadiusRole);
        if (window_radius.isValid()) {
            radius = window_radius.toPointF();
        }
        if (radius.isNull()) {
            radius = QPointF(0.0, 0.0);
        }
        m_config->radius = radius;
    }
    if (m_config && settings()->isAlphaChannelSupported()) {
        if (m_theme->validProperties() == ChameleonWindowTheme::PropertyFlags()) {
            const QVariant &data_clip_path = effect()->data(ChameleonConfig::WindowClipPathRole);
            if (data_clip_path.isValid()) {
                return;
            }

            { /* set shadow image for scissor effect */
                auto shadow1 = ChameleonShadow::instance()->getShadow(m_config, m_theme->windowPixelRatio());
                effect()->setData(ChameleonConfig::ShadowMaskRole, QVariant(shadow1->shadow()));
                effect()->setData(ChameleonConfig::ShadowOffsetRole, QVariant(shadow1->paddingTop()));
	    }
            return setShadow(ChameleonShadow::instance()->getShadow(m_config, m_theme->windowPixelRatio()));
        }

        qreal scale = m_theme->windowPixelRatio();
        // 优先使用窗口自己设置的属性
        // if (m_theme->propertyIsValid(ChameleonWindowTheme::WindowRadiusProperty)) {
        //     m_config->radius = m_theme->windowRadius();
        //     // 这里的数据是已经缩放过的，因此scale值需要为1
        //     scale = 1.0;
        // }

        if (m_theme->propertyIsValid(ChameleonWindowTheme::BorderWidthProperty)) {
            m_config->borderConfig.borderWidth = m_theme->borderWidth();
        }

        if (m_theme->propertyIsValid(ChameleonWindowTheme::BorderColorProperty)) {
            m_config->borderConfig.borderColor = m_theme->borderColor();
        }

        if (m_theme->propertyIsValid(ChameleonWindowTheme::ShadowRadiusProperty)) {
            m_config->shadowConfig.shadowRadius = m_theme->shadowRadius();
        }

        if (m_theme->propertyIsValid(ChameleonWindowTheme::ShadowOffsetProperty)) {
            m_config->shadowConfig.shadowOffset = m_theme->shadowOffset();
        }

        if (m_theme->propertyIsValid(ChameleonWindowTheme::ShadowColorProperty)) {
            m_config->shadowConfig.shadowColor = m_theme->shadowColor();
        }

        const QVariant &data_clip_path = effect()->data(ChameleonConfig::WindowClipPathRole);
        if (data_clip_path.isValid()) {
            return;
        }

        setShadow(ChameleonShadow::instance()->getShadow(m_config, scale));

        { /* set shadow image for scissor effect */
            auto shadow1 = ChameleonShadow::instance()->getShadow(m_config, scale);
            effect()->setData(ChameleonConfig::ShadowMaskRole, QVariant(shadow1->shadow()));
            effect()->setData(ChameleonConfig::ShadowOffsetRole, QVariant(shadow1->paddingTop()));
        }
    }
}

void Chameleon::updateMouseInputAreaMargins()
{
    setResizeOnlyBorders(mouseInputAreaMargins().toMargins());
}

void Chameleon::onClientWidthChanged()
{
    updateTitleBarArea();
}

void Chameleon::onClientHeightChanged()
{
    updateTitleBarArea();
}

void Chameleon::onNoTitlebarPropertyChanged(quint32 windowId)
{
    if (client().toStrongRef().data()->windowId() != windowId)
        return;

    // 标记为未初始化状态
    m_noTitleBar = -1;
}

bool Chameleon::windowNeedRadius() const
{
    if (settings()->isAlphaChannelSupported() &&
        KWin::Compositor::self()->backend()->compositingType() == KWin::XRenderCompositing ) {
        return false;
    }
    KWin::EffectWindow *effect = this->effect();
    if (effect && effect->isScissorForce()) {
        return true;
    }

    auto c = client().toStrongRef().data();
    return KWinUtils::instance()->isCompositing() && c->adjacentScreenEdges() == Qt::Edges();
}

bool Chameleon::windowNeedBorder() const
{
    if (client().toStrongRef().data()->isMaximized()) {
        return false;
    }

    // 开启窗口混成时可以在阴影图片中绘制窗口边框
    if (settings()->isAlphaChannelSupported() &&
        KWin::Compositor::self()->backend()->compositingType() != KWin::XRenderCompositing ) {
        return false;
    }

    return true;
}

QColor Chameleon::getTextColor() const
{
    if (m_config->titlebarConfig.font.textColor.isValid())
        return m_config->titlebarConfig.font.textColor;

    auto c = client().toStrongRef().data();

    return c->color(c->isActive() ? KDecoration2::ColorGroup::Active : KDecoration2::ColorGroup::Inactive, KDecoration2::ColorRole::Foreground);
}

QColor Chameleon::getBackgroundColor() const
{
    QColor color;

    if (m_config->titlebarConfig.backgroundColor.isValid()) {
        color = m_config->titlebarConfig.backgroundColor;
    } else {
        auto c = client().toStrongRef().data();
        color = c->color(c->isActive() ? KDecoration2::ColorGroup::Active : KDecoration2::ColorGroup::Inactive, KDecoration2::ColorRole::TitleBar);
    }

    if (!ChameleonConfig::instance()->decorationBlurEnabled()) {
        color.setAlpha(255);
    }

    return color;
}
