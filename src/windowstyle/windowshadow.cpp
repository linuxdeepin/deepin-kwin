/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2024 zhang yu <zhangyud@uniontech.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/
#include "windowshadow.h"
#include "core/output.h"
#include "decorationstyle.h"
#include "main.h"
#include "window.h"
#include "workspace.h"
#include <QPainter>

namespace KWin
{
QMap<QString, QVector<QImage>> WindowShadow::m_cacheShadow;

WindowShadow::WindowShadow(Window *window)
    : m_window(window)
{
    connect(m_window->windowStyleObj(), &DecorationStyle::borderWidthChanged, this, &WindowShadow::onUpdateBorderWidthChanged);
    connect(m_window->windowStyleObj(), &DecorationStyle::borderColorChanged, this, &WindowShadow::onUpdateBorderColorChanged);
    connect(m_window->windowStyleObj(), &DecorationStyle::shadowColorChanged, this, &WindowShadow::onUpdateShadowColorChanged);
}

WindowShadow::~WindowShadow()
{
}

QString WindowShadow::buildShadowCacheKey(shadowConfig &config)
{
    const QPoint shadow_overlap(qMax(config.windowRadius.x(), 3), qMax(config.windowRadius.y(), 3));
    const QMargins &paddings = QMargins(config.shadowRadius - config.shadowOffset.x() - shadow_overlap.x(),
                                        config.shadowRadius - config.shadowOffset.y() - shadow_overlap.y(),
                                        config.shadowRadius - shadow_overlap.x(),
                                        config.shadowRadius - shadow_overlap.y());

    return QString("%1_%2.%3_%4_%5_%6.%7.%8.%9").arg(config.windowRadius.x()).arg(config.windowRadius.y())
                                                .arg(paddings.left()).arg(paddings.top()).arg(paddings.right()).arg(paddings.bottom())
                                                .arg(config.shadowColor.name(QColor::HexArgb))
                                                .arg(config.borderWidth).arg(config.borderColor.name(QColor::HexArgb));
}

bool WindowShadow::updateWindowShadow()
{
    if (!m_window || !m_window->windowStyleObj())
        return true;

    if (m_window->rules() && m_window->rules()->checkEnableWindowShadow(false))
        return getShadow();

    if (m_window->windowStyleObj()->isCancelShadow()
        || (m_window->hasAlpha() && !m_window->borderRedrawable() && !m_window->windowStyleObj()->propertyIsValid(DecorationStyle::WindowRadiusProperty))
        || (m_window->rules() && m_window->rules()->checkDisableCorner(false))) {
        resetShadowKey();
        return true;
    }

    if (!getShadow())
        return false;
    return true;
}

QPointF WindowShadow::getWindowRadius()
{
    QPointF radius(0.0, 0.0);
    if (m_window->windowRadiusObj())
        radius = m_window->windowRadiusObj()->windowRadius();
    return radius;
}

QString WindowShadow::getDefaultShadowColor()
{
    QString color;
    bool isDark = workspace()->self()->isDarkTheme();
    if (m_window->isActive()) {
        color = isDark ? "#a9000000" : "#80000000";
    } else {
        if (isDark) {
            color = isSpecialWindow() ? "#80000000" : "#69000000";
        } else {
            color = isSpecialWindow() ? "#33000000" : "#40000000";
        }
    }
    return color;
}

qreal WindowShadow::getDefaultShadowRadius()
{
    return isSpecialWindow() ? 12 : 50;
}

float WindowShadow::getDefaultShadowOffset()
{
    return isSpecialWindow() ? 6 : 22;
}

QString WindowShadow::getDefaultBorderColor()
{
    QString color;
    color = workspace()->self()->isDarkTheme() ? "#1affffff" : "#10000000";
    return color;
}

bool WindowShadow::getShadow()
{
    shadowConfig st;
    st.windowRadius = getWindowRadius().toPoint();
    const bool nativeX11 = kwinApp()->operationMode() == Application::OperationModeX11;
    const qreal osScreenScale = workspace()->getOsScreenScale();

    // Native X11 renders the shadow item directly in physical coordinates.
    // Preserve the pre-port logical growth here, while Wayland continues to
    // bake at the render-target scale below.
    if (m_window->windowStyleObj()->propertyIsValid(DecorationStyle::ShadowOffsetProperty)) {
        st.shadowOffset = m_window->windowStyleObj()->shadowOffset().toPoint();
    } else {
        st.shadowOffset = QPoint(0, getDefaultShadowOffset() * (nativeX11 ? osScreenScale : 1.0));
    }

    if (m_window->windowStyleObj()->propertyIsValid(DecorationStyle::ShadowColorProperty)) {
        st.shadowColor = m_window->windowStyleObj()->shadowColor();
    } else {
        st.shadowColor = QColor(getDefaultShadowColor());
    }

    if (m_window->windowStyleObj()->propertyIsValid(DecorationStyle::ShadowRadiusProperty)) {
        st.shadowRadius = m_window->windowStyleObj()->shadowRadius();
    } else {
        st.shadowRadius = getDefaultShadowRadius() * (nativeX11 ? osScreenScale : 1.0);
    }

    if (m_window->windowStyleObj()->propertyIsValid(DecorationStyle::BorderWidthProperty)) {
        st.borderWidth = m_window->windowStyleObj()->borderWidth();
    } else {
        st.borderWidth = nativeX11 ? osScreenScale : 1;
    }

    if (m_window->windowStyleObj()->propertyIsValid(DecorationStyle::BorderColorProperty)) {
        st.borderColor = m_window->windowStyleObj()->borderColor();
    } else {
        st.borderColor = QColor(getDefaultBorderColor());
    }

    int shadow_size = st.shadowRadius + st.windowRadius.x() + st.windowRadius.y();
    if (nativeX11) {
        // Preserve the last device pixel of the pre-port logical bake after
        // converting the nine-patch padding to QMarginsF.
        ++shadow_size;
    }

    const QPoint shadow_overlap(qMax(st.windowRadius.x(), 3), qMax(st.windowRadius.y(), 3));
    const QMargins logicalPadding(shadow_size - st.shadowOffset.x() - shadow_overlap.x(),
                                  shadow_size - st.shadowOffset.y() - shadow_overlap.y(),
                                  shadow_size - shadow_overlap.x(),
                                  shadow_size - shadow_overlap.y());

    // Window content is rendered at the output's fractional scale, so bake the
    // shadow/border image at the same device resolution (1 texel == 1 physical
    // pixel). Otherwise the logical-resolution bake would be bilinearly upsampled
    // by the compositor, leaving the rounded corners soft and the border ring
    // looking larger than the window corners.
    const qreal scaleFactor = nativeX11 ? 1.0 : osScreenScale;
    const qreal fractionalScale = nativeX11 || !m_window->output() ? 1.0 : m_window->output()->scale();
    m_scale = qMax(1.0, scaleFactor * fractionalScale);

    // Snap the padding to whole device pixels. The renderer rounds the shadow
    // item's origin to device pixels, so a padding that is a fractional number
    // of device pixels (e.g. 62 * 1.25 = 77.5) puts the shadow's window hole
    // half a physical pixel off the window edge - the shadow then does not
    // coincide with the window border. With an integral device padding the hole
    // always lands exactly on the window's device-pixel edge; integer scales
    // are unaffected as the padding is already integral there.
    const qreal snapScale = m_scale == 0.0 ? 1.0 : m_scale;
    m_padding = QMarginsF(qRound(logicalPadding.left() * snapScale) / snapScale,
                          qRound(logicalPadding.top() * snapScale) / snapScale,
                          qRound(logicalPadding.right() * snapScale) / snapScale,
                          qRound(logicalPadding.bottom() * snapScale) / snapScale);

    m_key = buildShadowCacheKey(st) + QStringLiteral("_s%1").arg(m_scale);
    if (m_key == m_lastKey)
        return false;

    m_lastKey = m_key;
    if (m_cacheShadow.contains(m_key))
        return true;

    bool no_shadow = st.shadowColor.alpha() == 0 || st.shadowRadius == 0;

    // All painting below happens in device pixels so that the baked image is
    // resolved at the same density the window content is displayed at.
    const qreal s = m_scale == 0.0 ? 1.0 : m_scale;
    const int imageSize = qMax(1, qRound(2 * shadow_size * s));

    {
        // create image
        qreal shadowStrength = st.shadowColor.alpha();
        QImage image(imageSize, imageSize, QImage::Format_ARGB32);
        image.fill(Qt::transparent);

        if (!no_shadow) {
            // create gradient
            // gaussian delta function
            auto alpha = [](qreal x) { return std::exp(-x * x / 0.15); };

            // color calculation delta function
            auto gradientStopColor = [] (QColor color, int alpha) {
                color.setAlpha(alpha);
                return color;
            };

            QRadialGradient radialGradient(shadow_size * s, shadow_size * s, shadow_size * s);

            for(int i = 0; i < 10; ++i) {
                const qreal x(qreal(i) / 9);
                radialGradient.setColorAt(x, gradientStopColor(st.shadowColor, alpha(x) * shadowStrength * 0.6));
            }

            radialGradient.setColorAt(1, gradientStopColor(st.shadowColor, 0));

            // fill
            QPainter painter(&image);
            painter.setRenderHint( QPainter::Antialiasing, true);
            painter.fillRect(image.rect(), radialGradient);
        }

        // contrast pixel
        // The window region of the baked image: the left/top edges come from
        // the left/top paddings, the right/bottom edges from the right/bottom
        // paddings measured from the image's far edge. The nine-patch anchors
        // the left/top tiles to the item's left/top edge and the right/bottom
        // tiles to its right/bottom edge, so only this formulation keeps every
        // side of the shadow ending exactly at the window edge.
        const QRectF innerRect = QRectF(m_padding.left() * s, m_padding.top() * s,
                                        imageSize - (m_padding.left() + m_padding.right()) * s,
                                        imageSize - (m_padding.top() + m_padding.bottom()) * s);

        QPainter painter(&image);

        if (st.windowRadius.x() > 0 && st.windowRadius.y() > 0) {
            painter.setRenderHint(QPainter::Antialiasing, true);
        }

        if (st.borderWidth > 0 && st.borderColor.alpha() != 0) {
            painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
            const qreal borderPenWidth = nativeX11 ? st.borderWidth + osScreenScale : (st.borderWidth + 1) * s;
            const qreal borderRadiusBackoff = nativeX11 ? 0.5 * osScreenScale : 0.0;
            painter.setPen(QPen(st.borderColor, borderPenWidth));
            painter.setBrush(Qt::NoBrush);
            if (st.windowRadius.x() > 0 && st.windowRadius.y() > 0) {
                painter.drawRoundedRect(innerRect,
                                        st.windowRadius.x() * s - borderRadiusBackoff,
                                        st.windowRadius.y() * s - borderRadiusBackoff);
            } else {
                painter.drawRect(innerRect);
            }
        }

        if (!no_shadow) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(Qt::black);
            painter.setCompositionMode(QPainter::CompositionMode_DestinationOut);
            if (st.windowRadius.x() > 0 && st.windowRadius.y() > 0) {
                const qreal radiusAdjustment = nativeX11 ? 0.5 : 0.0;
                painter.drawRoundedRect(innerRect,
                                        st.windowRadius.x() * s + radiusAdjustment,
                                        st.windowRadius.y() * s + radiusAdjustment);
            } else {
                painter.drawRect(innerRect);
            }
        }

        const int innerShadowPos = qRound(shadow_size * s);
        QRect innerShadowRect(innerShadowPos, innerShadowPos, 1, 1);
        QRect top(innerShadowRect.left(), 0, innerShadowRect.width(), innerShadowRect.top());
        kwin_popup_shadow_top = image.copy(top);
        QRect topright(innerShadowRect.left() + innerShadowRect.width(), 0,
                 image.width() - innerShadowRect.width() - innerShadowRect.left(),
                 innerShadowRect.top());
        kwin_popup_shadow_top_right = image.copy(topright);
        QRect right(innerShadowRect.left() + innerShadowRect.width(),
                 innerShadowRect.top(),
                 image.width() - innerShadowRect.width() - innerShadowRect.left(),
                 innerShadowRect.height());
        kwin_popup_shadow_right = image.copy(right);
        QRect bottomright(innerShadowRect.left() + innerShadowRect.width(),
                 innerShadowRect.top() + innerShadowRect.height(),
                 image.width() - innerShadowRect.width() - innerShadowRect.left(),
                 image.height() - innerShadowRect.top() - innerShadowRect.height());
        kwin_popup_shadow_bottom_right = image.copy(bottomright);
        QRect bottom(innerShadowRect.left(),
                 innerShadowRect.top() + innerShadowRect.height(),
                 innerShadowRect.width(),
                 image.height() - innerShadowRect.top() - innerShadowRect.height());
        kwin_popup_shadow_bottom = image.copy(bottom);
        QRect bottomleft(0, innerShadowRect.top() + innerShadowRect.height(),
                 innerShadowRect.left(),
                 image.height() - innerShadowRect.top() - innerShadowRect.height());
        kwin_popup_shadow_bottom_left = image.copy(bottomleft);
        QRect left(0, innerShadowRect.top(), innerShadowRect.left(), innerShadowRect.height());
        kwin_popup_shadow_left = image.copy(left);
        QRect topleft(0, 0, innerShadowRect.left(), innerShadowRect.top());
        kwin_popup_shadow_top_left = image.copy(topleft);

        WindowShadow::m_cacheShadow[m_key].append(kwin_popup_shadow_top);
        WindowShadow::m_cacheShadow[m_key].append(kwin_popup_shadow_top_right);
        WindowShadow::m_cacheShadow[m_key].append(kwin_popup_shadow_right);
        WindowShadow::m_cacheShadow[m_key].append(kwin_popup_shadow_bottom_right);
        WindowShadow::m_cacheShadow[m_key].append(kwin_popup_shadow_bottom);
        WindowShadow::m_cacheShadow[m_key].append(kwin_popup_shadow_bottom_left);
        WindowShadow::m_cacheShadow[m_key].append(kwin_popup_shadow_left);
        WindowShadow::m_cacheShadow[m_key].append(kwin_popup_shadow_top_left);
    }
    return true;
}

void WindowShadow::resetShadowKey()
{
    m_key = "";
}

QString WindowShadow::getShadowKey()
{
    return m_key;
}

QMarginsF WindowShadow::getPadding()
{
    return m_padding;
}

qreal WindowShadow::getScale() const
{
    return m_scale;
}

bool WindowShadow::isSpecialWindow()
{
    if (m_window->isPopupMenu()
        || m_window->isMenu()
        || m_window->isTooltip()
        || m_window->isDropdownMenu())
        return true;
    return false;
}

void WindowShadow::onUpdateBorderWidthChanged()
{
    m_window->updateWindowShadow();
}

void WindowShadow::onUpdateBorderColorChanged()
{
    m_window->updateWindowShadow();
}

void WindowShadow::onUpdateShadowColorChanged()
{
    m_window->updateWindowShadow();
}

}
