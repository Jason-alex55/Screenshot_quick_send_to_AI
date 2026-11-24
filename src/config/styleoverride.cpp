// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2020 Jeremy Borgman <borgman.jeremy@pm.me>
//
// Created by jeremy on 9/24/20.

#include "styleoverride.h"

#include <QImage>
#include <QPainter>
#include <QPixmap>
#include <QStyleOptionSlider>
#include <QVariant>
#include <QWidget>

namespace {
// ConfigWindow sets this dynamic property so only the scrollbars inside the
// settings window get the rounded handle.
const char* const kRoundedHandlesProperty = "roundedScrollbarHandles";
} // namespace

StyleOverride::StyleOverride(const QString& baseStyleKey)
  : QProxyStyle(baseStyleKey)
{}

int StyleOverride::styleHint(StyleHint hint,
                             const QStyleOption* option,
                             const QWidget* widget,
                             QStyleHintReturn* returnData) const
{
    if (hint == SH_ToolTip_WakeUpDelay) {
        return 600;
    } else {
        return baseStyle()->styleHint(hint, option, widget, returnData);
    }
}

void StyleOverride::drawComplexControl(ComplexControl control,
                                       const QStyleOptionComplex* option,
                                       QPainter* painter,
                                       const QWidget* widget) const
{
    const QStyleOptionSlider* scrollbar =
      control == CC_ScrollBar
        ? qstyleoption_cast<const QStyleOptionSlider*>(option)
        : nullptr;
    const QWidget* window = widget != nullptr ? widget->window() : nullptr;
    if (scrollbar == nullptr || window == nullptr || painter == nullptr ||
        (scrollbar->subControls & SC_ScrollBarSlider) == 0 ||
        !window->property(kRoundedHandlesProperty).toBool()) {
        QProxyStyle::drawComplexControl(control, option, painter, widget);
        return;
    }

    const bool vertical = scrollbar->orientation == Qt::Vertical;
    const QRect slider =
      subControlRect(control, scrollbar, SC_ScrollBarSlider, widget);
    if (slider.width() <= 6 || slider.height() <= 6) {
        QProxyStyle::drawComplexControl(control, option, painter, widget);
        return;
    }

    // Render the native scrollbar off screen: the frame, the arrow buttons and
    // the groove stay exactly as the base style paints them, and the colours of
    // the handle and the groove can be sampled from that render.
    const QRect bar = option->rect;
    QPixmap canvas(bar.size());
    canvas.fill(Qt::transparent);
    {
        QPainter canvasPainter(&canvas);
        canvasPainter.translate(-bar.topLeft());
        QProxyStyle::drawComplexControl(control, scrollbar, &canvasPainter, widget);
    }
    const QImage native = canvas.toImage();

    painter->drawPixmap(bar.topLeft(), canvas);

    // Repaint the handle as a rounded pill. Both colours are sampled from the
    // native render, so the light and the dark scheme keep their own shades:
    // the page next to the handle fills the square corners away and the handle
    // itself keeps the colour the base style gave it.
    // 1px in from the sides keeps the frame the base style draws; 1px out at
    // the ends swallows the handle's own border lines so the pill is clean.
    const QRect handle = vertical ? slider.adjusted(1, -1, -1, 1)
                                  : slider.adjusted(-1, 1, 1, -1);
    const QPoint center =
      QPoint(handle.center().x() - bar.left(),
             handle.center().y() - bar.top());
    const QRect subPage =
      subControlRect(control, scrollbar, SC_ScrollBarSubPage, widget);
    const QRect addPage =
      subControlRect(control, scrollbar, SC_ScrollBarAddPage, widget);

    QColor pageColor;
    if (vertical) {
        if (subPage.height() > 2) {
            pageColor = native.pixelColor(center.x(), subPage.top() - bar.top() + 2);
        } else if (addPage.height() > 2) {
            pageColor = native.pixelColor(center.x(), addPage.top() - bar.top() + 2);
        }
    } else {
        if (subPage.width() > 2) {
            pageColor = native.pixelColor(subPage.left() - bar.left() + 2, center.y());
        } else if (addPage.width() > 2) {
            pageColor = native.pixelColor(addPage.left() - bar.left() + 2, center.y());
        }
    }
    if (pageColor.isValid() && pageColor.alpha() > 0) {
        painter->fillRect(handle, pageColor);
    }

    const QColor handleColor = native.pixelColor(center);
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(Qt::NoPen);
    painter->setBrush(handleColor.isValid()
                        ? handleColor
                        : scrollbar->palette.midlight().color());
    const int radius = qMin(5, qMin(handle.width(), handle.height()) / 2);
    painter->drawRoundedRect(handle, radius, radius);
    painter->restore();
}
