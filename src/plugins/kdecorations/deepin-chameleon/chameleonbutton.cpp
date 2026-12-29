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
#include "chameleonbutton.h"
#include "chameleon.h"
#include "kwinutils.h"
#include <KDecoration2/DecoratedClient>
#include <KDecoration2/Decoration>
#include <QDebug>
#include <QGuiApplication>
#include <QHoverEvent>
#include <QPainter>
#include <QTimer>
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
#include <QX11Info>
#else
#include <private/qtx11extras_p.h>
#endif

#include "workspace.h"

#define HOVER_DELAY_TIME    500
#define LONG_PRESS_TIME     300
#define OUT_RELEASE_EVENT   100

ChameleonButton::ChameleonButton(KDecoration2::DecorationButtonType type, const QPointer<KDecoration2::Decoration> &decoration, QObject *parent)
    : KDecoration2::DecorationButton(type, decoration, parent)
{
    auto c = decoration->client().toStrongRef().data();
    // qDebug()<<__FUNCTION__<<__LINE__<<"windowId: "<<c->windowId();

    m_type = type;

    switch (type) {
    case KDecoration2::DecorationButtonType::Menu:
        break;
    case KDecoration2::DecorationButtonType::Minimize:
        setVisible(c->isMinimizeable());
        connect(c, &KDecoration2::DecoratedClient::minimizeableChanged, this, &ChameleonButton::setVisible);
        break;
    case KDecoration2::DecorationButtonType::Maximize:
        setVisible(c->isMaximizeable());
        connect(c, &KDecoration2::DecoratedClient::maximizeableChanged, this, &ChameleonButton::setVisible);
        break;
    case KDecoration2::DecorationButtonType::Close:
        setVisible(c->isCloseable());
        connect(c, &KDecoration2::DecoratedClient::closeableChanged, this, &ChameleonButton::setVisible);
        break;
    default: // 隐藏不支持的按钮
        setVisible(false);
        break;
    }
    if (m_type == KDecoration2::DecorationButtonType::Maximize) {
        connect(KWinUtils::compositor(), SIGNAL(compositingToggled(bool)), this, SLOT(onCompositorChanged(bool)));
    }
}

ChameleonButton::~ChameleonButton()
{
    KWinUtils::setSplitMenuKeepShowing(false);
    KWinUtils::hideSplitMenu(false);
}

KDecoration2::DecorationButton *ChameleonButton::create(KDecoration2::DecorationButtonType type, KDecoration2::Decoration *decoration, QObject *parent)
{
    return new ChameleonButton(type, decoration, parent);
}

void ChameleonButton::paint(QPainter *painter, const QRect &repaintRegion)
{
    Q_UNUSED(repaintRegion)

    Chameleon *decoration = qobject_cast<Chameleon*>(this->decoration());

    if (!decoration)
        return;

    // The icon is a square centred on the button. Paint it on whole device
    // pixels: the button itself is laid out there, and rounding the square to
    // whole logical pixels would move it by up to half a device pixel - enough
    // to smear the background the icon carries into the next button.
    const qreal dpr = painter->device()->devicePixelRatioF();
    const int length = std::max(geometry().width(), geometry().height());
    const QRect button(qRound(geometry().x() * dpr), qRound(geometry().y() * dpr),
                       qRound(geometry().width() * dpr), qRound(geometry().height() * dpr));
    const int side = std::max(button.width(), button.height());
    QRect rect(0, 0, side, side);
    if (type() == KDecoration2::DecorationButtonType::Menu) {
        rect.setSize(QSize(qRound(decoration->menuIconWidth() * dpr), qRound(decoration->menuIconHeight() * dpr)));
    }
    rect.moveCenter(button.center());

    painter->save();

    auto c = decoration->client().toStrongRef().data();

    QIcon::Mode state = QIcon::Normal;

    if (!isEnabled()) {
        state = QIcon::Disabled;
    } else if (isPressed()) {
        state = QIcon::Selected;
    } else if (isHovered()) {
        state = QIcon::Active;
    }

    // Draw the button sprites one to one in device pixels: scaling them into the
    // button blends their border into the last pixel.
    //
    // QIcon::pixmap() multiplies the requested size by the application's device
    // pixel ratio, which is the ratio of the largest screen, not the ratio of
    // the output the button is rendered for. On a session with screens
    // of different scales the sprite would therefore be generated at the wrong
    // size; drawing only the top left part of it also cropped the icon. Request
    // the size that yields exactly this button's device rect and draw the whole
    // sprite into it, so the result does not depend on which output is current.
    const qreal iconRatio = QCoreApplication::testAttribute(Qt::AA_UseHighDpiPixmaps) ? qGuiApp->devicePixelRatio() : 1.0;
    const auto drawIcon = [&](const QIcon &icon) {
        if (icon.isNull()) {
            return;
        }
        painter->save();
        painter->setTransform(QTransform::fromScale(1.0 / dpr, 1.0 / dpr), true);
        QPixmap pm = icon.pixmap(QSize(qRound(rect.width() / iconRatio), qRound(rect.height() / iconRatio)), state);
        pm.setDevicePixelRatio(1.0);
        painter->drawPixmap(rect, pm, pm.rect());
        painter->restore();
    };

    switch (type()) {
    case KDecoration2::DecorationButtonType::Menu: {
        drawIcon(c->icon());
        break;
    }
    case KDecoration2::DecorationButtonType::ApplicationMenu: {
        drawIcon(decoration->menuIcon());
        break;
    }
    case KDecoration2::DecorationButtonType::Minimize: {
        drawIcon(decoration->minimizeIcon());
        break;
    }
    case KDecoration2::DecorationButtonType::Maximize: {
        if (isChecked())
            drawIcon(decoration->unmaximizeIcon());
        else
            drawIcon(decoration->maximizeIcon());
        break;
    }
    case KDecoration2::DecorationButtonType::Close: {
        drawIcon(decoration->closeIcon());
        break;
    }
    default:
        break;
    }

    painter->restore();
}

void ChameleonButton::hoverEnterEvent(QHoverEvent *event)
{
    if (!m_isMaxAvailble)
        return;

    if (KWinUtils::instance()->isCompositing()) {
        Chameleon *decoration = qobject_cast<Chameleon*>(this->decoration());
        if (decoration) {
            effect = decoration->effect();
            if (effect && !effect->isUserMove()) {
                KDecoration2::DecorationButton::hoverEnterEvent(event);

                if (!contains(event->posF()) || !isVisible() || !isEnabled()) {
                    return;
                }
                if (m_type == KDecoration2::DecorationButtonType::Maximize) {
                    if (KWinUtils::workspace() && !KWinUtils::isShowSplitMenu()) {
                        if (!max_hover_timer) {
                            max_hover_timer = new QTimer(this);
                            max_hover_timer->setSingleShot(true);
                            connect(max_hover_timer, &QTimer::timeout, this, [this] {
                                if (!isHovered() || !isVisible() || !isEnabled() || !KWinUtils::instance()->isCompositing()) {
                                    return;
                                }
                                auto *decoration = qobject_cast<Chameleon *>(this->decoration());
                                if (!decoration) {
                                    return;
                                }
                                effect = decoration->effect();
                                if (!effect || effect->isUserMove()) {
                                    return;
                                }
                                auto c = decoration->client().toStrongRef();
                                if (!c) {
                                    return;
                                }
                                uint32_t wid = effect->isWaylandClient() ? c->decorationId() : c->windowId();
                                QRect button_rect(QPoint(geometry().x() + effect->pos().x(), effect->pos().y()),
                                                  QSize(geometry().width(), decoration->titleBarHeight()));
                                KWinUtils::showSplitMenu(button_rect, wid);
                            });
                        }
                        max_hover_timer->start(HOVER_DELAY_TIME);
                    }
                    decoration->requestHideToolTip();
                }
            }
        }
    } else {
        KDecoration2::DecorationButton::hoverEnterEvent(event);
    }
}

void ChameleonButton::hoverLeaveEvent(QHoverEvent *event)
{
    if (KWinUtils::instance()->isCompositing()) {
        Chameleon *decoration = qobject_cast<Chameleon*>(this->decoration());
        if (decoration) {
            effect = decoration->effect();
            if (max_hover_timer && m_type == KDecoration2::DecorationButtonType::Maximize) {
                max_hover_timer->stop();
            }
            if (effect && !effect->isUserMove()) {
                KDecoration2::DecorationButton::hoverLeaveEvent(event);
                if (m_type == KDecoration2::DecorationButtonType::Maximize) {
                    KWinUtils::hideSplitMenu(true);
                }
            }
        }
    } else {
        KDecoration2::DecorationButton::hoverLeaveEvent(event);
    }
}

void ChameleonButton::mousePressEvent(QMouseEvent *event)
{
    KDecoration2::DecorationButton::mousePressEvent(event);
    if (m_type == KDecoration2::DecorationButtonType::Maximize) {
        if (!max_timer) {
            max_timer = new QTimer();
            max_timer->setSingleShot(true);
            connect(max_timer, &QTimer::timeout, [this] {
                if (m_isMaxAvailble) {
                    m_isMaxAvailble = false;
                    Chameleon *decoration = qobject_cast<Chameleon*>(this->decoration());
                    if (decoration) {
                        effect = decoration->effect();
                        if (effect) {
                            auto c = decoration->client().toStrongRef().data();
                            if (c) {
                                uint32_t wid = effect->isWaylandClient() ? c->decorationId() : c->windowId();
                                KWinUtils::setSplitMenuKeepShowing(true);
                                QRect button_rect(QPoint(geometry().x() + effect->pos().x(), effect->pos().y()),
                                                  QSize(geometry().width(), decoration->titleBarHeight()));
                                KWinUtils::showSplitMenu(button_rect, wid);
                            }
                        }
                    }
                }
            });
            max_timer->start(LONG_PRESS_TIME);
            m_mousePosX = event->pos().x();
        } else {
            max_timer->start(LONG_PRESS_TIME);
            m_mousePosX = event->pos().x();
        }
    }
}

void ChameleonButton::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_type == KDecoration2::DecorationButtonType::Maximize) {
        if (max_timer) {
            max_timer->stop();
        }
        if (!geometry().contains(event->localPos()))
            KWinUtils::setSplitMenuKeepShowing(false);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
        if (!m_isMaxAvailble) {
            event->setLocalPos(QPointF(event->localPos().x() - OUT_RELEASE_EVENT, event->localPos().y()));
        }
#endif
        KWinUtils::hideSplitMenu(false);
        KWinUtils::setSplitMenuKeepShowing(false);
    }

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    KDecoration2::DecorationButton::mouseReleaseEvent(event);
#else
    if (!m_isMaxAvailble) {
        QMouseEvent newEvent(
            event->type(),
            QPointF(event->position().x() - OUT_RELEASE_EVENT, event->position().y()), // 新的局部位置
            event->scenePosition(),
            event->globalPosition(),
            event->button(),
            event->buttons(),
            event->modifiers());
        KDecoration2::DecorationButton::mouseReleaseEvent(&newEvent);
    } else {
        KDecoration2::DecorationButton::mouseReleaseEvent(event);
    }
#endif
    m_isMaxAvailble = true;
}

void ChameleonButton::onCompositorChanged(bool active)
{
    if (!active) {
        KWinUtils::hideSplitMenu(false);
    }
}
